/*
 * XJS Engine
 * src/xjs_uint8.inc    2026-12-28
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 *
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

/* Included by xjs_stdlib_extra.c. Decode straight into a target view,
   committing only complete chunks. Factories first measure the output,
   so whitespace and padding don't inflate the new ArrayBuffer. */
enum { U8_FROM_HEX, U8_FROM_64, U8_SET_HEX, U8_SET_64, U8_TO_HEX, U8_TO_64 };
enum { CHUNK_LOOSE, CHUNK_STRICT, CHUNK_STOP };

typedef struct {
    bool url, omit;
    unsigned last;
} Base64Options;

static bool option_equals(XjsVm *vm, XjsVal v, const char *s) {
    size_t n = 0;
    const char *p = xjs_as_cstr(vm, v, &n);
    return p && n == strlen(s) && !memcmp(p, s, n);
}

static bool base64_options(XjsVm *vm, XjsVal options, bool encode, Base64Options *o) {
    if (xjs_is_undefined(options)) return true;
    if (!xjs_is_object(options) && !xjs_is_array(options) && !xjs_is_function(options) &&
        !xjs_is_typed_array(options) && !xjs_is_promise(options)) {
        typed_error(vm, 1, "Base64 options must be an object");
        return false;
    }
    XjsVal alphabet = xjs_obj_get(vm, options, "alphabet");
    if (xjs_has_exception(vm)) return false;
    if (option_equals(vm, alphabet, "base64url")) o->url = true;
    else if (!xjs_is_undefined(alphabet) && !option_equals(vm, alphabet, "base64")) {
        typed_error(vm, 1, "Invalid base64 alphabet");
        return false;
    }
    XjsVal v = xjs_obj_get(vm, options, encode ? "omitPadding" : "lastChunkHandling");
    if (xjs_has_exception(vm)) return false;
    if (encode) o->omit = xjs_to_boolean(vm, v);
    else if (option_equals(vm, v, "strict")) o->last = CHUNK_STRICT;
    else if (option_equals(vm, v, "stop-before-partial")) o->last = CHUNK_STOP;
    else if (!xjs_is_undefined(v) && !option_equals(vm, v, "loose")) {
        typed_error(vm, 1, "Invalid base64 lastChunkHandling");
        return false;
    }
    return true;
}

static XjsVal uint8_encode(XjsVm *vm, const uint8_t *src, size_t len, bool hex, Base64Options o) {
    static const char digits[] = "0123456789abcdef";
    const char *alphabet = o.url ?
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_" :
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint64_t n = len;
    uint64_t size = hex ? 2 * n : o.omit ? (4 * n + 2) / 3 : (n + 2) / 3 * 4;
    if (size >= UINT32_MAX) return typed_error(vm, 2, "Encoded string too long");
    uint8_t *p = xjs_stdlib_resize(vm, NULL, 0, (size_t)size + 1);
    if (!p) return xjs_undefined();
    if (hex) {
        for (size_t i = 0; i < len; ++i) {
            p[i * 2] = digits[src[i] >> 4];
            p[i * 2 + 1] = digits[src[i] & 15];
        }
    } else {
        size_t at = 0;
        for (size_t i = 0; i < len; i += 3) {
            size_t left = len - i;
            uint32_t bits = (uint32_t)src[i] << 16;
            if (left >= 2) bits |= (uint32_t)src[i + 1] << 8;
            if (left >= 3) bits |= src[i + 2];
            p[at++] = alphabet[bits >> 18];
            p[at++] = alphabet[(bits >> 12) & 63];
            if (left >= 2 || !o.omit) p[at++] = left >= 2 ? alphabet[(bits >> 6) & 63] : '=';
            if (left >= 3 || !o.omit) p[at++] = left >= 3 ? alphabet[bits & 63] : '=';
        }
    }
    return xjs_adopt_ascii(vm, p, (uint32_t)size);
}

typedef struct {
    uint8_t *dst;
    size_t limit, read, written;
} ByteTarget;

static int hex_digit(unsigned c) {
    if (c >= '0' && c <= '9') return (int)c - '0';
    c |= 32;
    return c >= 'a' && c <= 'f' ? (int)c - 'a' + 10 : -1;
}

static bool read_hex(ByteTarget *out, const uint8_t *p, size_t n) {
    while (out->read < n && out->written < out->limit) {
        if (n - out->read < 2) return false;
        int a = hex_digit(p[out->read]), b = hex_digit(p[out->read + 1]);
        if (a < 0 || b < 0) return false;
        if (out->dst) out->dst[out->written] = (uint8_t)(a * 16 + b);
        out->read += 2;
        ++out->written;
    }
    return true;
}

static int base64_digit(unsigned c, bool url) {
    if (c >= 'A' && c <= 'Z') return (int)c - 'A';
    if (c >= 'a' && c <= 'z') return (int)c - 'a' + 26;
    if (c >= '0' && c <= '9') return (int)c - '0' + 52;
    if (c == (url ? '-' : '+')) return 62;
    if (c == (url ? '_' : '/')) return 63;
    return -1;
}

static size_t skip_ascii_ws(const uint8_t *p, size_t n, size_t i) {
    while (i < n && (p[i] == 32 || p[i] == 9 || p[i] == 10 || p[i] == 12 || p[i] == 13)) ++i;
    return i;
}

static bool read_base64(ByteTarget *out, const uint8_t *p, size_t n, Base64Options o) {
    size_t i = 0;
    unsigned count = 0, bits = 0;
    while (out->written < out->limit) {
        i = skip_ascii_ws(p, n, i);
        if (i == n) {
            if (!count) { out->read = i; return true; }
            if (o.last == CHUNK_STOP) return true;
            if (o.last == CHUNK_STRICT || count < 2) return false;
        } else if (p[i] == '=') {
            if (count < 2) return false;
            i = skip_ascii_ws(p, n, i + 1);
            if (count == 2) {
                if (i == n) return o.last == CHUNK_STOP;
                if (p[i] != '=') return false;
                i = skip_ascii_ws(p, n, i + 1);
            }
            if (i != n || (o.last == CHUNK_STRICT && (bits & (count == 2 ? 15 : 3)))) return false;
        } else {
            int digit = base64_digit(p[i++], o.url);
            if (digit < 0) return false;
            if (count > out->limit - out->written) return true;
            bits = (bits << 6) | (unsigned)digit;
            if (++count < 4) continue;
        }
        bits <<= 6 * (4 - count);
        if (out->dst) {
            for (unsigned k = 0; k < count - 1; ++k)
                out->dst[out->written + k] = (uint8_t)(bits >> (16 - 8 * k));
        }
        out->written += count - 1;
        out->read = i;
        if (count < 4) break;
        count = bits = 0;
    }
    return true;
}

static XjsVal invalid_bytes(XjsVm *vm) {
    XjsVal message = mk_str(vm, "Invalid Uint8Array encoding"), err;
    if (xjs_construct(vm, xjs_error_constructor(vm, "SyntaxError"), 1, &message, &err) == XJS_OK)
        xjs_throw(vm, err);
    return xjs_undefined();
}

static XjsVal uint8_codec(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    uintptr_t op = (uintptr_t)data;
    bool factory = op <= U8_FROM_64, encode = op >= U8_TO_HEX;
    bool hex = op == U8_FROM_HEX || op == U8_SET_HEX || op == U8_TO_HEX;
    if (!factory && xjs_typed_kind(vm, self) != 0) return typed_error(vm, 1, "Uint8Array required");
    if (!factory && !encode && (xjs_typed_state(vm, self, NULL) & XJS_IMMUTABLE))
        return typed_error(vm, 1, "Immutable Uint8Array");
    if (!encode && (!argc || !xjs_is_string(argv[0]))) return typed_error(vm, 1, "Expected a string");
    Base64Options options = {0};
    int pos = encode ? 0 : 1;
    if (!hex && argc > pos && !base64_options(vm, argv[pos], encode, &options)) return xjs_undefined();

    if (!factory && (xjs_typed_state(vm, self, NULL) & XJS_INVALID_VIEW))
        return typed_error(vm, 1, "Invalid Uint8Array view");
    ByteTarget out = {NULL, SIZE_MAX, 0, 0};
    if (!factory) out.dst = xjs_typed_data(vm, self, &out.limit);
    if (encode) return uint8_encode(vm, out.dst, out.limit, hex, options);
    size_t n = 0;
    const uint8_t *p = (const uint8_t *)xjs_as_cstr(vm, argv[0], &n);
    if (!p && n) return xjs_undefined();
    /* The initial even-length check is in UTF-16 code units, even for a
       zero-length target. All successfully consumed characters are ASCII. */
    if (hex && (xjs_as_i32(xjs_obj_get(vm, argv[0], "length")) & 1)) return invalid_bytes(vm);
    if (!(hex ? read_hex(&out, p, n) : read_base64(&out, p, n, options))) return invalid_bytes(vm);
    if (factory) {
        XjsVal array = xjs_new_typed_array(vm, 0, (uint32_t)out.written);
        if (out.written && !xjs_is_undefined(array)) {
            ByteTarget dest = {xjs_typed_data(vm, array, NULL), out.written, 0, 0};
            if (hex) read_hex(&dest, p, n);
            else read_base64(&dest, p, n, options);
        }
        return array;
    }
    XjsVal result = xjs_new_object(vm);
    xjs_create_data(vm, result, mk_str(vm, "read"), xjs_f64((double)out.read));
    xjs_create_data(vm, result, mk_str(vm, "written"), xjs_f64((double)out.written));
    return result;
}

static void install_uint8_codecs(XjsVm *vm, XjsVal ctor, XjsVal proto) {
    def_fn(vm, ctor, "fromHex", 1, uint8_codec, (void *)U8_FROM_HEX);
    def_fn(vm, ctor, "fromBase64", 1, uint8_codec, (void *)U8_FROM_64);
    def_fn(vm, proto, "setFromHex", 1, uint8_codec, (void *)U8_SET_HEX);
    def_fn(vm, proto, "setFromBase64", 1, uint8_codec, (void *)U8_SET_64);
    def_fn(vm, proto, "toHex", 0, uint8_codec, (void *)U8_TO_HEX);
    def_fn(vm, proto, "toBase64", 0, uint8_codec, (void *)U8_TO_64);
}
