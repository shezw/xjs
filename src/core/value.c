/*
 * XJS Engine
 * src/core/value.c    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#include "internal.h"

XJS_LOCAL bool typed_buffer_kind(uint8_t kind) {
    return kind == TYPED_ARRAYBUF || kind == TYPED_SHARED;
}

XJS_LOCAL bool typed_elements(uint8_t kind) {
    return kind < TYPED_DATAVIEW || kind == TYPED_FLOAT16;
}

// Round directly from binary64. An intermediate float32 can turn a value
// on either side of a halfway point into an exact tie.
uint16_t xjs_float_to_half(double value) {
    union {
        uint64_t u;
        double d;
    } pun = {.d = value};
    uint64_t bits = pun.u;
    uint16_t sign = (uint16_t)(bits >> 48 & 0x8000ull);
    uint32_t exp = (uint32_t)(bits >> 52 & 2047ull);
    uint64_t mant = bits & 0xFFFFFFFFFFFFFull;
    if (exp == 2047 && mant != 0) {
        return 0x7E00;
    }
    if (exp >= 1039) {
        return (uint16_t)(sign | 0x7C00);
    }
    if (exp < 998) {
        return sign;
    }
    uint32_t shift = exp < 1009 ? 42 + 1009 - exp : 42;
    uint32_t base = exp < 1009 ? 0 : (exp - 1009) << 10;
    mant |= 0x10000000000000ull;
    uint64_t halfway = 1ull << (shift - 1);
    uint64_t tail = mant & (halfway * 2ull - 1ull);
    uint32_t units = (uint32_t)(mant >> shift);
    if (tail > halfway || (tail == halfway && (units & 1) != 0)) {
        units += 1;
    }
    return (uint16_t)(sign | (base + units));
}

double xjs_half_to_float(uint16_t word) {
    uint32_t exp = word >> 10 & 31;
    uint32_t mant = word & 1023;
    if (exp == 0) {
        double magnitude = (double)mant / 16777216.0;
        return (word & 0x8000) != 0 ? -magnitude : magnitude;
    }
    uint64_t bits = ((uint64_t)word & 0x8000ull) << 48;
    bits |= (exp == 31 ? 2047ull : (uint64_t)exp + 1008ull) << 52 | (uint64_t)mant << 42;
    union {
        uint64_t u;
        double d;
    } pun = {.u = bits};
    return pun.d;
}

// Numeric stringification for JSON, property keys and ToString. Retain
// round-trip precision and use fixed notation in the JS range [1e-6, 1e21).
// The caller provides at least 32 bytes including the trailing NUL.
XJS_LOCAL uint32_t js_number_text(char *out, double d) {
    union {
        double d;
        uint64_t u;
    } pun = {.d = d};
    uint64_t u = pun.u;
    if ((u << 1) == 0) {
        out[0] = '0';
        out[1] = '\0';
        return 1;
    }
    uint32_t bexp = (uint32_t)(u >> 52) & 0x7FFu;
    if (bexp == 0x7FFu) {
        if ((u & UINT64_C(0xFFFFFFFFFFFFF)) != 0) {
            memcpy(out, "NaN", 4);
            return 3;
        }
        if (u >> 63) {
            memcpy(out, "-Infinity", 10);
            return 9;
        }
        memcpy(out, "Infinity", 9);
        return 8;
    }
    if (bexp >= 1023u && bexp <= 1075u) {
        uint32_t shift = 1075u - bexp;
        uint64_t mant = (u & UINT64_C(0xFFFFFFFFFFFFF)) | UINT64_C(0x10000000000000);
        if (shift == 0 || (mant & ((UINT64_C(1) << shift) - 1u)) == 0) {
            uint64_t mag = mant >> shift;
            char rev[24];
            uint32_t ri = 24u;
            if (mag <= UINT64_C(0xFFFFFFFF)) {
                uint32_t m32 = (uint32_t)mag;
                do {
                    rev[--ri] = (char)('0' + (m32 % 10u));
                    m32 /= 10u;
                } while (m32 != 0);
            } else {
                do {
                    rev[--ri] = (char)('0' + (uint32_t)(mag % 10ull));
                    mag /= 10ull;
                } while (mag != 0);
            }
            if (u >> 63) {
                rev[--ri] = '-';
            }
            uint32_t len = 24u - ri;
            memcpy(out, &rev[ri], len);
            out[len] = '\0';
            return len;
        }
    }
    char tmp[32] = {0};
    int32_t n = 0;
    if (fabs(d) < 2.2250738585072014e-308) {
        // Adjacent subnormals can differ in the first significant digit.
        for (int digits = 1; digits <= 17; digits++) {
            n = snprintf(tmp, 32, "%.*g", digits, d);
            if (strtod(tmp, NULL) == d) {
                break;
            }
        }
    } else {
        n = snprintf(tmp, 32, "%.15g", d);
    }
    if (strtod(tmp, NULL) != d) {
        n = snprintf(tmp, 32, "%.16g", d);
        if (strtod(tmp, NULL) != d) {
            n = snprintf(tmp, 32, "%.17g", d);
        }
    }
    int32_t e = 0;
    while (e < n && tmp[checked_index(e, 32)] != 'e') {
        e += 1;
    }
    if (e == n) {
        memcpy(out, tmp, (size_t)(n + 1));
        return (uint32_t)n;
    }
    int32_t exp = atoi(&tmp[checked_index((e + 1), 32)]);
    if (exp < -6 || exp >= 21) {
        memcpy(out, tmp, (size_t)e);
        return (uint32_t)(e + snprintf(&out[e], (size_t)(32 - e), "e%+d", (int)exp));
    }
    int32_t pos = 0;
    if (d < 0.0) {
        out[0] = '-';
        pos = 1;
    }
    int32_t digits = 0;
    if (exp < 0) {
        out[pos] = '0';
        out[pos + 1] = '.';
        pos += 2;
        while (exp < -1) {
            out[pos] = '0';
            pos += 1;
            exp += 1;
        }
    }
    for (int32_t i = d < 0.0 ? 1 : 0; i < e; i++) {
        if (tmp[checked_index(i, 32)] == '.') {
            continue;
        }
        if (exp >= 0 && digits == exp + 1) {
            out[pos] = '.';
            pos += 1;
        }
        out[pos] = tmp[checked_index(i, 32)];
        pos += 1;
        digits += 1;
    }
    while (digits <= exp) {
        out[pos] = '0';
        pos += 1;
        digits += 1;
    }
    out[pos] = (char)0;
    return (uint32_t)pos;
}

// Binary, octal and hex integer strings. Keep the top 53 bits, the
// rounding bit and a sticky bit instead of rounding after each digit.
XJS_LOCAL JsVal radix_number(const uint8_t *p, uint32_t n, uint32_t bits, bool literal) {
    if (n == 0) {
        return VAL_CANON_NAN;
    }
    uint64_t top = 0;
    uint32_t count = 0;
    bool sticky = false;
    for (uint32_t i = 0; i < n; i++) {
        if (literal && p[i] == 95) {
            continue; // Placement checked by the lexer.
        }
        uint32_t v = (uint32_t)p[i];
        if (v >= 48 && v <= 57) {
            v -= 48;
        } else if ((v | 32u) >= 97 && (v | 32u) <= 102) {
            v = (v | 32u) - 87;
        } else {
            return VAL_CANON_NAN;
        }
        if (v >= 1u << bits) {
            return VAL_CANON_NAN;
        }
        if (count >= 54) {
            if (v != 0) {
                sticky = true;
            }
            if (count < 1025) {
                count += bits;
            }
        } else {
            for (uint32_t k = bits; k != 0; k--) {
                uint32_t bit = v >> (k - 1) & 1u;
                if (count == 0 && bit == 0) {
                    continue;
                }
                if (count < 54) {
                    top = top << 1 | (uint64_t)bit;
                } else if (bit != 0) {
                    sticky = true;
                }
                count += 1;
            }
        }
    }
    if (count <= 53) {
        return val_num((double)top);
    }
    if ((top & 1ull) != 0 && (sticky || (top & 2ull) != 0)) {
        top += 2ull;
    }
    return val_num(ldexp((double)(top >> 1), (int32_t)(count - 53)));
}

XJS_LOCAL JsVal val_num(double d) {
    if (d >= -2147483648.0 && d <= 2147483647.0) {
        int32_t iv = (int32_t)d;
        if ((double)iv == d) {
            if (iv != 0) {
                return val_i32(iv);
            }
            union {
                uint64_t u;
                double d;
            } pun = {.d = d};
            if (pun.u == 0ull) {
                return val_i32(0);
            }
        }
    }
    return val_f64(d);
}

XJS_LOCAL JsVal val_typed(uint32_t idx) {
    return VAL_TAG_TYPED | (uint64_t)idx;
}

XJS_LOCAL JsVal val_promise_resolver(uint32_t promise_id, bool is_reject) {
    uint32_t bits = FUNC_RESOLVER_BIT | (promise_id & FUNC_RESOLVER_ID_MASK);
    if (is_reject) {
        bits |= FUNC_RESOLVER_REJ_BIT;
    }
    return VAL_TAG_FUNC | (uint64_t)bits;
}

XJS_LOCAL JsVal val_shared_str(uint32_t atom_idx) {
    return VAL_TAG_STR | (uint64_t)(atom_idx | STR_SHARED_BIT);
}

XJS_LOCAL JsVal val_local_str(uint32_t local_idx) {
    return VAL_TAG_STR | (uint64_t)local_idx;
}

XJS_LOCAL JsVal val_func(uint32_t proto_idx) {
    return VAL_TAG_FUNC | (uint64_t)proto_idx;
}

XJS_LOCAL JsVal val_closure(uint32_t closure_idx) {
    return VAL_TAG_FUNC | (uint64_t)(closure_idx | FUNC_CLOSURE_BIT);
}

XJS_LOCAL JsVal val_class(uint32_t class_id) {
    return VAL_TAG_FUNC | (uint64_t)(class_id | FUNC_CLASS_BIT);
}

XJS_LOCAL JsVal val_native_func(uint32_t native_id) {
    return VAL_TAG_FUNC | (uint64_t)(native_id | FUNC_NATIVE_BIT);
}

XJS_LOCAL JsVal val_symbol(uint32_t sym_id) {
    return VAL_TAG_PRIM | (uint64_t)(sym_id | PRIM_SYMBOL_BIT);
}

XJS_LOCAL JsVal val_bigint(uint32_t bi_id) {
    return VAL_TAG_PRIM | (uint64_t)(bi_id | PRIM_BIGINT_BIT);
}

XJS_LOCAL bool val_is_symbol(JsVal v) {
    return (v & VAL_TAG_MASK) == VAL_TAG_PRIM && (val_as_u32(v) & PRIM_SYMBOL_BIT) != 0;
}

XJS_LOCAL bool val_is_bigint(JsVal v) {
    return (v & 0xFFFF0000C0000000ull) == JS_BIGINT_ZERO;
}

XJS_LOCAL bool val_is_heap_bigint(JsVal v) {
    return (v & 0xFFFF0000D0000000ull) == 0xFFF9000050000000ull;
}

XJS_LOCAL JsVal val_big_negate(JsVal v) {
    return v == JS_BIGINT_ZERO ? v : v ^ (uint64_t)BIG_SIGN_BIT;
}

XJS_LOCAL uint32_t val_symbol_id(JsVal v) {
    return val_as_u32(v) & PRIM_ID_MASK;
}

XJS_LOCAL uint32_t val_bigint_id(JsVal v) {
    return val_as_u32(v) & PRIM_ID_MASK;
}

XJS_LOCAL bool val_is_resolver(JsVal v) {
    return val_is_func(v) && (val_as_u32(v) & FUNC_KIND_MASK) == FUNC_RESOLVER_BIT;
}

XJS_LOCAL bool val_is_closure(JsVal v) {
    return val_is_func(v) && (val_as_u32(v) & FUNC_KIND_MASK) == FUNC_CLOSURE_BIT;
}

XJS_LOCAL bool val_is_class(JsVal v) {
    return val_is_func(v) && (val_as_u32(v) & FUNC_KIND_MASK) == FUNC_CLASS_BIT;
}

XJS_LOCAL double val_as_f64(JsVal v) {
    if (val_is_i32(v)) {
        return (double)val_as_i32(v);
    }
    if (val_is_f64(v)) {
        return val_raw_f64(v);
    }
    if (v == JS_TRUE) {
        return 1.0;
    }
    if (v == JS_FALSE || v == JS_NULL) {
        return 0.0;
    }
    return val_raw_f64(VAL_CANON_NAN);
}

XJS_LOCAL int32_t val_to_i32(JsVal v) {
    if (val_is_i32(v)) {
        return val_as_i32(v);
    }
    if (val_is_f64(v)) {
        double d = val_as_f64(v);
        // Every finite double of magnitude >= 2^84 is a multiple of 2^32.
        // Keep the cast defined for NaN, infinity and very large Numbers.
        uint64_t mag = v & 0x7FFFFFFFFFFFFFFFull;
        if (mag >= 0x4530000000000000ull) {
            return 0;
        }
        if (mag >= 0x43E0000000000000ull) {
            d = fmod(d, 4294967296.0);
        }
        int64_t i64v = (int64_t)d;
        return (int32_t)(uint32_t)i64v;
    }
    if (v == JS_TRUE) {
        return 1;
    }
    return 0;
}

XJS_LOCAL bool val_truthy(JsVal v) {
    if ((uint64_t)(v - JS_UNDEFINED) <= 2ull) {
        return false;
    }
    if (val_is_i32(v)) {
        return (uint32_t)v != 0u;
    }
    if (v < VAL_TAG_INT32) {
        return ((v << 1) - 1ull) < UINT64_C(0xFFE0000000000000);
    }
    return v != JS_BIGINT_ZERO;
}
