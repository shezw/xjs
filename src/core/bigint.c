/*
 * XJS Engine
 * src/core/bigint.c    2026-12-30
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

static bool big_init(BigDigits *self, XjsMem *mem, uint32_t size) {
    self->len = 0;
    self->neg = false;
    if (size == 0) {
        return true;
    }
    // Bit positions and output lengths must remain representable in u32.
    if (size >= 0x07FFFFFFu) {
        mem->oom = true;
        return false;
    }
    {
        void *p = mem_zalloc(mem, (size_t)size * sizeof(uint32_t));
        if (p) {
            self->words = (uint32_t *)p;
            self->cap = size;
            return true;
        }
    }
    return false;
}

XJS_LOCAL void big_release(BigDigits *self, XjsMem *mem) {
    if (self->cap != 0) {
        mem_free_sized(mem, self->words, (size_t)self->cap * sizeof(uint32_t));
    }
    self->cap = 0;
    self->words = NULL;
    self->len = 0;
}

static void big_normalize(BigDigits *self) {
    while (self->len > 0 && self->words[self->len - 1] == 0) {
        self->len -= 1;
    }
    if (self->len == 0) {
        self->neg = false;
    }
}

static uint32_t big_word(const BigDigits *self, uint32_t pos) {
    return pos < self->len ? self->words[pos] : 0;
}

XJS_LOCAL uint64_t big_low64(const BigDigits *self) {
    uint64_t v = (uint64_t)big_word((BigDigits *)self, 0) | (uint64_t)big_word((BigDigits *)self, 1) << 32;
    return self->neg ? 0ull - v : v;
}

XJS_LOCAL bool big_set_u64(BigDigits *self, XjsMem *mem, uint64_t value, bool negative) {
    if (!big_init(self, mem, 2)) {
        return false;
    }
    self->words[0] = (uint32_t)value;
    self->words[1] = (uint32_t)(value >> 32);
    self->neg = negative;
    self->len = 2;
    big_normalize(self);
    return true;
}

// A literal has already lost its n suffix, but can contain separators.
// String conversion accepts a decimal sign, or an unsigned base prefix.
XJS_LOCAL bool big_parse(BigDigits *self, XjsMem *mem, const uint8_t *s, uint32_t n, bool literal) {
    uint32_t i = 0;
    if (!literal) {
        trim_numeric_string(s, &i, &n);
    }
    if (i == n) {
        return !literal;
    }
    bool sign = false;
    uint32_t base = 10;
    if (!literal && (s[i] == 43 || s[i] == 45)) {
        sign = s[i] == 45;
        i += 1;
    } else if (s[i] == 48 && n - i > 1) {
        uint8_t c = s[i + 1] | 32u;
        if (c == 120) {
            base = 16;
        } else if (c == 98) {
            base = 2;
        } else if (c == 111) {
            base = 8;
        }
        if (base != 10) {
            i += 2;
        } else if (literal) {
            return false;
        }
    }
    if (i == n || !big_init(self, mem, (n - i) / 8 + 1)) {
        return false;
    }
    bool digit = false;
    for (; i < n; i++) {
        uint32_t c = (uint32_t)s[i];
        if (c == 95 && literal && digit) {
            digit = false;
            continue;
        }
        if (c >= 48 && c <= 57) {
            c -= 48;
        } else if ((c | 32u) >= 97 && (c | 32u) <= 102) {
            c = (c | 32u) - 87;
        } else {
            return false;
        }
        if (c >= base) {
            return false;
        }
        digit = true;
        uint64_t carry = (uint64_t)c;
        for (uint32_t j = 0; j < self->len; j++) {
            carry += (uint64_t)self->words[j] * (uint64_t)base;
            self->words[j] = (uint32_t)carry;
            carry >>= 32;
        }
        if (carry != 0) {
            self->words[self->len] = (uint32_t)carry;
            self->len += 1;
        }
    }
    self->neg = sign && self->len > 0;
    return digit;
}

XJS_LOCAL bool big_from_number(BigDigits *self, XjsMem *mem, double d) {
    if (d != d || d > 1.7976931348623157e308 || d < -1.7976931348623157e308 || trunc(d) != d) {
        return false;
    }
    if (d > -9007199254740992.0 && d < 9007199254740992.0) {
        return big_set_u64(self, mem, (uint64_t)fabs(d), d < 0.0);
    }
    // %.0f emits every digit of the integer actually represented by d.
    char buf[312] = {0};
    int32_t n = snprintf(buf, 312, "%.0f", d);
    return n > 0 && n < 312 && big_parse(self, mem, (const uint8_t *)buf, (uint32_t)n, false);
}

static int32_t big_compare_abs(const BigDigits *self, const BigDigits *other) {
    if (self->len != other->len) {
        return self->len < other->len ? -1 : 1;
    }
    uint32_t i = self->len;
    while (i != 0) {
        i -= 1;
        if (self->words[i] != other->words[i]) {
            return self->words[i] < other->words[i] ? -1 : 1;
        }
    }
    return 0;
}

XJS_LOCAL int32_t big_compare(const BigDigits *self, const BigDigits *other) {
    if (self->neg != other->neg) {
        return self->neg ? -1 : 1;
    }
    int32_t cmp = big_compare_abs((BigDigits *)self, other);
    return self->neg ? -cmp : cmp;
}

// The destination never aliases either operand.
XJS_LOCAL bool big_add(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b, bool subtract) {
    bool bneg = b->neg != subtract;
    bool diff = a->neg != bneg;
    bool swap = diff && big_compare_abs((BigDigits *)a, b) < 0;
    const BigDigits *x = swap ? b : a;
    const BigDigits *y = swap ? a : b;
    uint32_t n = x->len > y->len ? x->len : y->len;
    if (!big_init(self, mem, n + 1)) {
        return false;
    }
    self->neg = swap ? bneg : a->neg;
    uint64_t carry = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t u = (uint64_t)big_word((BigDigits *)x, i);
        uint64_t v = (uint64_t)big_word((BigDigits *)y, i);
        uint64_t r = diff ? u - v - carry : u + v + carry;
        self->words[i] = (uint32_t)r;
        carry = r >> 32 & 1ull;
    }
    self->words[n] = (uint32_t)carry;
    self->len = n + 1;
    big_normalize(self);
    return true;
}

XJS_LOCAL bool big_multiply(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b) {
    if (a->len == 0 || b->len == 0) {
        return true;
    }
    if (!big_init(self, mem, a->len + b->len)) {
        return false;
    }
    for (uint32_t i = 0; i < a->len; i++) {
        uint64_t carry = 0;
        for (uint32_t j = 0; j < b->len; j++) {
            carry += (uint64_t)a->words[i] * (uint64_t)b->words[j] + (uint64_t)self->words[i + j];
            self->words[i + j] = (uint32_t)carry;
            carry >>= 32;
        }
        self->words[i + b->len] = (uint32_t)carry;
    }
    self->neg = a->neg != b->neg;
    self->len = a->len + b->len;
    big_normalize(self);
    return true;
}

XJS_LOCAL bool big_divide(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b, bool modulo) {
    if (b->len == 0) {
        return false;
    }
    BigDigits temp = {0};
    BigDigits *rem = modulo ? self : &temp;
    if (!big_init(rem, mem, b->len + 1)) {
        big_release(&temp, mem);
        return false;
    }
    if (!modulo && !big_init(self, mem, a->len)) {
        big_release(&temp, mem);
        return false;
    }
    uint32_t bit = a->len * 32;
    while (bit > 0) {
        bit -= 1;
        uint32_t carry = a->words[bit >> 5] >> (bit & 31u) & 1u;
        for (uint32_t i = 0; i < rem->len; i++) {
            uint32_t w = rem->words[i];
            rem->words[i] = w << 1 | carry;
            carry = w >> 31;
        }
        if (carry != 0) {
            rem->words[rem->len] = carry;
            rem->len += 1;
        }
        if (big_compare_abs(rem, b) >= 0) {
            uint64_t borrow = 0;
            for (uint32_t i = 0; i < rem->len; i++) {
                uint64_t d = (uint64_t)rem->words[i] - (uint64_t)big_word((BigDigits *)b, i) - borrow;
                rem->words[i] = (uint32_t)d;
                borrow = d >> 63;
            }
            big_normalize(rem);
            if (!modulo) {
                self->words[bit >> 5] |= 1u << (bit & 31u);
            }
        }
    }
    if (!modulo) {
        self->len = a->len;
    }
    self->neg = modulo ? a->neg : a->neg != b->neg;
    big_normalize(self);
    big_release(&temp, mem);
    return true;
}

XJS_LOCAL bool big_power(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b) {
    if (b->neg) {
        return false;
    }
    if (b->len == 0) {
        return big_set_u64(self, mem, 1, false);
    }
    if (a->len == 0) {
        return true;
    }
    if (a->len == 1 && a->words[0] == 1) {
        return big_set_u64(self, mem, 1, a->neg && (b->words[0] & 1u) != 0);
    }
    if (b->len > 1 || b->words[0] >= 0x80000000u) {
        return false;
    }
    uint32_t exp = b->words[0];
    // Reject results that cannot fit before starting the squaring loop.
    uint32_t high = a->words[a->len - 1];
    uint32_t log2_floor = 32 * (a->len - 1);
    while (high > 1) {
        high >>= 1;
        log2_floor += 1;
    }
    uint64_t min_bits = (uint64_t)log2_floor * (uint64_t)exp + 1;
    uint64_t min_words = (min_bits + 31) >> 5;
    if (min_words >= 0x07FFFFFFull) {
        return false;
    }
    if (mem->limit != 0 && min_words * 4 > (uint64_t)(mem->limit - mem->live_bytes)) {
        mem->oom = true;
        return false;
    }
    if (a->len == 1 && (a->words[0] & (a->words[0] - 1)) == 0) {
        if (!big_init(self, mem, (uint32_t)min_words)) {
            return false;
        }
        self->len = (uint32_t)min_words;
        self->words[self->len - 1] = 1u << ((uint32_t)(min_bits - 1) & 31u);
        self->neg = a->neg && (exp & 1u) != 0;
        return true;
    }
    if (!big_set_u64(self, mem, 1, false)) {
        return false;
    }
    uint32_t mask = 1;
    while (mask <= exp / 2) {
        mask <<= 1;
    }
    while (mask > 0) {
        BigDigits sq = {0};
        if (!big_multiply(&sq, mem, self, self)) {
            return false;
        }
        big_release(self, mem);
        if ((exp & mask) != 0) {
            bool ok = big_multiply(self, mem, &sq, a);
            big_release(&sq, mem);
            if (!ok) {
                return false;
            }
        } else {
            *self = sq;
        }
        mask >>= 1;
    }
    return true;
}

XJS_LOCAL bool big_shift(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b, bool left) {
    if (a->len == 0) {
        return true;
    }
    if (b->neg) {
        left = !left;
    }
    uint32_t n = b->len > 1 ? 0xFFFFFFFFu : big_word((BigDigits *)b, 0);
    uint32_t skip = n / 32;
    uint32_t bits = n & 31u;
    if (left) {
        if (skip >= 0x07FFFFFFu - a->len - 1) {
            return false;
        }
        if (!big_init(self, mem, a->len + skip + 1)) {
            return false;
        }
        uint64_t carry = 0;
        for (uint32_t i = 0; i < a->len; i++) {
            carry |= (uint64_t)a->words[i] << bits;
            self->words[i + skip] = (uint32_t)carry;
            carry >>= 32;
        }
        self->words[a->len + skip] = (uint32_t)carry;
    } else {
        if (skip >= a->len) {
            return big_set_u64(self, mem, a->neg ? 1ull : 0ull, a->neg);
        }
        if (!big_init(self, mem, a->len - skip + 1)) {
            return false;
        }
        bool lost = (a->words[skip] & ((1u << bits) - 1u)) != 0;
        for (uint32_t i = 0; i < skip; i++) {
            if (a->words[i] != 0) {
                lost = true;
            }
        }
        uint64_t carry = (a->neg && lost) ? 1ull : 0ull;
        for (uint32_t i = skip; i < a->len; i++) {
            uint64_t pair = (uint64_t)big_word((BigDigits *)a, i + 1) << 32 | (uint64_t)a->words[i];
            carry += pair >> bits & 0xFFFFFFFFull;
            self->words[i - skip] = (uint32_t)carry;
            carry >>= 32;
        }
        self->words[a->len - skip] = (uint32_t)carry;
    }
    self->len = self->cap;
    self->neg = a->neg;
    big_normalize(self);
    return true;
}

static uint32_t big_twos_word(const BigDigits *self, uint32_t i, uint64_t *carry) {
    uint32_t w = big_word((BigDigits *)self, i);
    if (!self->neg) {
        return w;
    }
    uint64_t v = (uint64_t)~w + *carry;
    *carry = v >> 32;
    return (uint32_t)v;
}

XJS_LOCAL bool big_narrow(BigDigits *self, XjsMem *mem, const BigDigits *a, uint32_t bits, bool signed_result) {
    if (bits == 0) {
        return true;
    }
    uint32_t n = (bits - 1) / 32 + 1;
    if (!big_init(self, mem, n)) {
        return false;
    }
    uint64_t carry = 1;
    for (uint32_t i = 0; i < n; i++) {
        self->words[i] = big_twos_word((BigDigits *)a, i, &carry);
    }
    uint32_t sign = 1u << ((bits - 1) & 31u);
    uint32_t mask = sign | (sign - 1u);
    self->len = n;
    if (signed_result && (self->words[n - 1] & sign) != 0) {
        self->words[n - 1] |= ~mask;
        self->neg = true;
        carry = 1;
        for (uint32_t i = 0; i < n; i++) {
            self->words[i] = big_twos_word(self, i, &carry);
        }
    } else {
        self->words[n - 1] &= mask;
    }
    big_normalize(self);
    return true;
}

XJS_LOCAL bool big_bitwise(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b, uint8_t op) {
    uint32_t n = (a->len > b->len ? a->len : b->len) + 1;
    if (!big_init(self, mem, n)) {
        return false;
    }
    uint64_t ac = 1;
    uint64_t bc = 1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t x = big_twos_word((BigDigits *)a, i, &ac);
        uint32_t y = big_twos_word((BigDigits *)b, i, &bc);
        self->words[i] = op == OP_BIT_AND ? x & y : (op == OP_BIT_OR ? x | y : x ^ y);
    }
    self->len = n;
    if (self->words[n - 1] != 0) {
        self->neg = true;
        uint64_t carry = 1;
        for (uint32_t i = 0; i < n; i++) {
            self->words[i] = big_twos_word(self, i, &carry);
        }
    }
    big_normalize(self);
    return true;
}

// Caller provides 32 * len + 2 bytes, including sign and trailing NUL.
XJS_LOCAL uint32_t big_format(const BigDigits *self, XjsMem *mem, uint32_t base, uint8_t *out) {
    BigDigits tmp = {0};
    if (!big_init(&tmp, mem, self->len)) {
        return 0;
    }
    if (self->len > 0) {
        memcpy(tmp.words, self->words, (size_t)self->len * sizeof(uint32_t));
    }
    tmp.len = self->len;
    uint32_t pos = 0;
    if (tmp.len == 0) {
        out[pos] = 48;
        pos += 1;
    }
    while (tmp.len > 0) {
        uint64_t rem = 0;
        uint32_t i = tmp.len;
        while (i > 0) {
            i -= 1;
            rem = rem << 32 | (uint64_t)tmp.words[i];
            tmp.words[i] = (uint32_t)(rem / (uint64_t)base);
            rem %= (uint64_t)base;
        }
        out[pos] = (uint8_t)(rem < 10 ? rem + 48 : rem + 87);
        pos += 1;
        big_normalize(&tmp);
    }
    if (self->neg) {
        out[pos] = 45;
        pos += 1;
    }
    out[pos] = 0;
    for (uint32_t i = 0; i < pos / 2; i++) {
        uint8_t c = out[i];
        out[i] = out[pos - i - 1];
        out[pos - i - 1] = c;
    }
    uint32_t result = pos;
    big_release(&tmp, mem);
    return result;
}
