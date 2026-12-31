/*
 * XJS Engine — ES2024 RegExp (libregexp) + Binary Buffers (ArrayBuffer, DataView, TypedArrays)
 * projects/xjs/src/xjs_stdlib_extra.c
 */
#include "xjs_stdlib.h"
#include "xjs_regex.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static XjsVal mk_str(XjsVm *vm, const char *s) { return xjs_string(vm, s, strlen(s)); }

static void def_fn(XjsVm *vm, XjsVal obj, const char *name, uint8_t length, XjsNativeFn fn, void *ud) {
    XjsVal fv = xjs_native_info(vm, xjs_new_native_function(vm, fn, ud), name, length);
    XjsVal k = mk_str(vm, name);
    xjs_obj_define_prop(vm, obj, k, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE, fv, xjs_undefined(), xjs_undefined());
}

#ifdef XJS_WITH_REGEXP
/* -1 and -2 select the Unicode default upper/lower mappings. Nonnegative
 * operations use libunicode's four normalization forms. Keep temporary
 * buffers on the VM allocator, including partial decompositions on error. */
static uint32_t text_next(const uint8_t **scan, const uint8_t *end) {
    const uint8_t *p = *scan;
    int cp = unicode_from_utf8(p, end - p > 4 ? 4 : (int)(end - p), scan);
    if (cp < 0 || cp > 0x10ffff) { *scan = p + 1; return 0xfffd; }
    return (uint32_t)cp;
}

static bool followed_by_cased(const uint8_t *p, const uint8_t *end) {
    while (p < end) {
        uint32_t c = text_next(&p, end);
        if (!lre_is_case_ignorable(c)) return lre_is_cased(c);
    }
    return false;
}

static int append_codepoint(DynBuf *s, uint32_t c) {
    uint8_t buf[UTF8_CHAR_LEN_MAX];
    int n = unicode_to_utf8(buf, c);
    return dbuf_put(s, buf, (size_t)n);
}

XjsVal xjs_unicode_transform(XjsVm *vm, XjsVal text, int op) {
    size_t size = 0;
    const uint8_t *p = (const uint8_t *)xjs_as_cstr(vm, text, &size);
    if (!p || !size) return text;
    const uint8_t *start_text = p, *end = p + size;
    XjsReCode alloc = {.resize = xjs_stdlib_resize, .mem = vm};
    XjsReScope scope = {.code = &alloc};
    XjsVal result = xjs_undefined();
    DynBuf out;
    dbuf_init2(&out, &scope, xjs_re_resize);
    if (op < 0) {
        bool lower = op == -2, cased = false;
        while (p < end) {
            uint32_t c = text_next(&p, end);
            if (c < 128) {
                bool a = c >= 'a' && c <= 'z', b = c >= 'A' && c <= 'Z';
                uint8_t mapped = (uint8_t)(lower ? (b ? c+32 : c) : (a ? c-32 : c));
                if (dbuf_putc(&out, mapped)) goto done;
                if (!lre_is_case_ignorable(c)) cased = a || b;
                continue;
            }
            uint32_t mapped[LRE_CC_RES_LEN_MAX];
            int n;
            if (lower && c == 0x03a3 && cased && !followed_by_cased(p, end)) {
                mapped[0] = 0x03c2;
                n = 1;
            } else n = lre_case_conv(mapped, c, lower);
            for (int i = 0; i < n; ++i) if (append_codepoint(&out, mapped[i])) goto done;
            if (!lre_is_case_ignorable(c)) cased = lre_is_cased(c);
        }
    } else {
        const uint8_t *start = p;
        while (p < end && *p < 128) ++p;
        if (p == end) return text;
        size_t count = (size_t)(p-start);
        while (p < end) { text_next(&p, end); ++count; }
        if (count > INT32_MAX || count > SIZE_MAX/sizeof(uint32_t)) {
            xjs_throw(vm, xjs_new_error(vm, 2, "String too large to normalize"));
            goto done;
        }
        uint32_t *input = xjs_re_resize(&scope, NULL, count * sizeof(uint32_t)), *output = NULL;
        if (!input) goto done;
        for (size_t i = 0; i < count; i++) input[i] = text_next(&start, end);
        int n = unicode_normalize(&output, input, (int)count, (UnicodeNormalizationEnum)op,
                                  &scope, xjs_re_resize);
        xjs_re_resize(&scope, input, 0);
        if (n < 0) goto done;
        for (int i = 0; i < n; ++i) if (append_codepoint(&out, output[i])) goto done;
        xjs_re_resize(&scope, output, 0);
    }
    result = out.size == size && !memcmp(start_text, out.buf, size)
        ? text : xjs_string(vm, (const char *)out.buf, out.size);
done:
    xjs_re_finish(&scope, NULL);
    return result;
}
#else
/* Self-contained C11 case transform when built standalone without libunicode/libregexp. */
XjsVal xjs_unicode_transform(XjsVm *vm, XjsVal text, int op) {
    size_t size = 0;
    const uint8_t *p = (const uint8_t *)xjs_as_cstr(vm, text, &size);
    if (!p || !size || op >= 0) return text;
    bool lower = (op == -2);
    bool changed = false;
    for (size_t i = 0; i < size; i++) {
        uint8_t c = p[i];
        if (lower ? (c >= 'A' && c <= 'Z') : (c >= 'a' && c <= 'z')) {
            changed = true;
            break;
        }
    }
    if (!changed) return text;
    uint8_t *buf = (uint8_t *)xjs_stdlib_resize(vm, NULL, 0, size);
    if (!buf) return xjs_undefined();
    for (size_t i = 0; i < size; i++) {
        uint8_t c = p[i];
        if (lower && c >= 'A' && c <= 'Z') c = (uint8_t)(c + 32u);
        else if (!lower && c >= 'a' && c <= 'z') c = (uint8_t)(c - 32u);
        buf[i] = c;
    }
    XjsVal out = xjs_string(vm, (const char *)buf, size);
    xjs_stdlib_resize(vm, buf, size, 0);
    return out;
}
#endif

static XjsVal regexp_static(XjsVm *vm, void *data, XjsVal receiver, int argc, const XjsVal *argv) {
    return xjs_regexp_static(vm, receiver, (uint32_t)(uintptr_t)data, argc ? argv[0] : xjs_undefined());
}

static void install_regexp_statics(XjsVm *vm, XjsVal ctor) {
    static const struct { const char *name; uintptr_t slot; } fields[] = {
        {"input", 0}, {"$_", 0}, {"$1", 1}, {"$2", 2}, {"$3", 3}, {"$4", 4}, {"$5", 5},
        {"$6", 6}, {"$7", 7}, {"$8", 8}, {"$9", 9}, {"lastParen", 10}, {"$+", 10},
        {"lastMatch", 11}, {"$&", 11}, {"leftContext", 12}, {"$`", 12}, {"rightContext", 13}, {"$'", 13}
    };
    for (size_t i = 0; i < sizeof(fields)/sizeof(fields[0]); i++) {
        char label[24];
        snprintf(label, sizeof(label), "get %s", fields[i].name);
        XjsVal get = xjs_native_info(vm, xjs_new_native_function(vm, regexp_static, (void *)fields[i].slot), label, 0);
        XjsVal set = xjs_undefined();
        if (!fields[i].slot) {
            label[0] = 's';
            set = xjs_native_info(vm, xjs_new_native_function(vm, regexp_static, (void *)14), label, 1);
        }
        xjs_obj_define_prop(vm, ctor, mk_str(vm, fields[i].name), XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                            xjs_undefined(), get, set);
    }
}

/* ─── ArrayBuffer, DataView, TypedArrays ─────────────────────────── */

/* The shared %TypedArray%.prototype accessors must also work when
 * extracted via Object.getOwnPropertyDescriptor and called explicitly. */
static XjsVal typed_getter(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc;
    (void)argv;
    int kind = xjs_typed_kind(vm, self);
    uintptr_t op = (uintptr_t)data;
    if (kind < 0 || (op < 4 ? !xjs_typed_elements(kind) : kind != (op < 8 ? 11 : op < 12 ? 12 : 14))) {
        xjs_throw(vm, xjs_new_error(vm, 1, "Invalid binary data receiver"));
        return xjs_undefined();
    }
    if ((op & 3) == 2 && (xjs_typed_state(vm, self, NULL) & XJS_INVALID_VIEW)) return xjs_i32(0);
    uint32_t length, bytes, offset;
    XjsVal backing = xjs_undefined();
    xjs_typed_info(vm, self, NULL, &length, &bytes, &offset,
                   (op & 3) == 3 ? &backing : NULL);
    switch (op & 3) {
        case 0: return xjs_f64(length);
        case 1: return xjs_f64(bytes);
        case 2: return xjs_f64(offset);
        default: return backing;
    }
}

static void install_accessors(XjsVm *vm, XjsVal proto, uintptr_t base) {
    static const char *const getters[] = {"length", "byteLength", "byteOffset", "buffer"};
    for (uintptr_t i = base ? 1 : 0; i < (base >= 8 ? 2 : 4); ++i) {
        char name[32];
        snprintf(name, sizeof(name), "get %s", getters[i]);
        XjsVal get = xjs_native_info(vm, xjs_new_native_function(vm, typed_getter, (void *)(base + i)), name, 0);
        xjs_obj_define_prop(vm, proto, mk_str(vm, getters[i]), XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                            xjs_undefined(), get, xjs_undefined());
    }
    if (base) xjs_obj_define_prop(vm, proto, xjs_well_known_symbol(2), XJS_PROP_CONFIGURABLE,
        mk_str(vm, base == 4 ? "DataView" : base == 8 ? "ArrayBuffer" : "SharedArrayBuffer"), xjs_undefined(), xjs_undefined());
}

static const char *const typed_names[] = {
    "Uint8Array", "Int32Array", "Float32Array", "Float64Array", "Uint32Array", "Int8Array",
    "Uint8ClampedArray", "Int16Array", "Uint16Array", "BigInt64Array", "BigUint64Array", "DataView",
    NULL, "Float16Array"
};

static XjsVal typed_tag(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    (void)data; (void)argc; (void)argv;
    int kind = xjs_typed_kind(vm, self);
    return !xjs_typed_elements(kind) ? xjs_undefined() : mk_str(vm, typed_names[kind]);
}

static XjsVal typed_abstract_ctor(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    (void)data; (void)self; (void)argc; (void)argv;
    xjs_throw(vm, xjs_new_error(vm, 1, "TypedArray is an abstract constructor"));
    return xjs_undefined();
}

static bool view_index(XjsVm *vm, XjsVal value, double *result);

static XjsVal typed_error(XjsVm *vm, unsigned type, const char *message) {
    xjs_throw(vm, xjs_new_error(vm, type, message));
    return xjs_undefined();
}

static XjsVal typed_prototype(XjsVm *vm) {
    XjsVal target = xjs_get_new_target(vm);
    XjsVal proto = xjs_obj_get(vm, target, "prototype");
    if (xjs_is_object(proto) || xjs_is_function(proto) || xjs_is_array(proto) ||
        xjs_is_typed_array(proto) || xjs_is_promise(proto)) return proto;
    return xjs_undefined();
}

static XjsVal typed_result(XjsVm *vm, XjsVal value, XjsVal proto) {
    if (!xjs_is_undefined(proto) && xjs_is_typed_array(value) && !xjs_has_exception(vm))
        xjs_set_proto(vm, value, proto);
    return value;
}

static XjsVal fn_ArrayBuffer_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    if (xjs_is_undefined(xjs_get_new_target(vm))) return typed_error(vm, 1, "ArrayBuffer requires new");
    double size = 0, max = 0;
    if (argc && !view_index(vm, argv[0], &size)) return xjs_undefined();
    uint32_t flags = 0;
    if (argc > 1 && (xjs_is_object(argv[1]) || xjs_is_array(argv[1]) || xjs_is_function(argv[1]) ||
                     xjs_is_typed_array(argv[1]) || xjs_is_promise(argv[1]))) {
        XjsVal value = xjs_obj_get(vm, argv[1], "maxByteLength");
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (!xjs_is_undefined(value)) {
            if (!view_index(vm, value, &max)) return xjs_undefined();
            if (size > max) return typed_error(vm, 2, "Exceeds maximum ArrayBuffer length");
            flags = XJS_RESIZABLE;
        }
    }
    XjsVal proto = typed_prototype(vm);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (size > UINT32_MAX || max > UINT32_MAX) return typed_error(vm, 2, "Invalid ArrayBuffer length");
    XjsVal result = xjs_buffer_create(vm, ud ? 14 : 12, (uint32_t)size, (uint32_t)(flags ? max : size), flags);
    return typed_result(vm, result, proto);
}

enum { AB_DETACHED, AB_IMMUTABLE, AB_RESIZABLE, AB_MAX, SAB_GROWABLE, SAB_MAX };

static XjsVal buffer_getter(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    uintptr_t op = (uintptr_t)ud;
    if (xjs_typed_kind(vm, self) != (op >= SAB_GROWABLE ? 14 : 12))
        return typed_error(vm, 1, "Invalid buffer receiver");
    uint32_t maximum;
    unsigned flags = xjs_typed_state(vm, self, &maximum);
    switch (op) {
        case AB_DETACHED: return xjs_bool(flags & XJS_DETACHED);
        case AB_IMMUTABLE: return xjs_bool(flags & XJS_IMMUTABLE);
        case AB_RESIZABLE: case SAB_GROWABLE: return xjs_bool(flags & XJS_RESIZABLE);
        default: return xjs_f64(maximum);
    }
}

static XjsVal buffer_resize(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    uint32_t maximum;
    if (xjs_typed_kind(vm, self) != (ud ? 14 : 12) || !(xjs_typed_state(vm, self, &maximum) & XJS_RESIZABLE))
        return typed_error(vm, 1, "Resizable buffer required");
    double length = 0;
    if (argc && !view_index(vm, argv[0], &length)) return xjs_undefined();
    if (xjs_typed_state(vm, self, NULL) & XJS_DETACHED) return typed_error(vm, 1, "Detached ArrayBuffer");
    size_t bytes = 0;
    xjs_typed_data(vm, self, &bytes);
    if (length > maximum || (ud && length < bytes)) return typed_error(vm, 2, "Invalid buffer size");
    xjs_buffer_resize(vm, self, (uint32_t)length);
    return xjs_undefined();
}

enum { AB_MOVE, AB_FIXED, AB_FREEZE };

static XjsVal buffer_transfer(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    if (xjs_typed_kind(vm, self) != 12) return typed_error(vm, 1, "ArrayBuffer required");
    double length;
    if (!argc || xjs_is_undefined(argv[0])) {
        size_t bytes = 0;
        xjs_typed_data(vm, self, &bytes);
        length = bytes;
    } else if (!view_index(vm, argv[0], &length)) return xjs_undefined();
    uint32_t maximum;
    unsigned flags = xjs_typed_state(vm, self, &maximum);
    if (flags & (XJS_DETACHED | XJS_IMMUTABLE)) return typed_error(vm, 1, "Buffer cannot be transferred");
    uintptr_t op = (uintptr_t)ud;
    if (op != AB_MOVE) flags = op == AB_FREEZE ? XJS_IMMUTABLE : 0;
    if (length > UINT32_MAX || ((flags & XJS_RESIZABLE) && length > maximum))
        return typed_error(vm, 2, "Invalid transfer size");
    if (!(flags & XJS_RESIZABLE)) maximum = (uint32_t)length;
    return xjs_buffer_transfer(vm, self, (uint32_t)length, maximum, flags);
}

static void buffer_methods(XjsVm *vm, XjsVal proto, bool shared) {
    static const char *const keys[] = {"detached", "immutable", "resizable", "maxByteLength",
                                       "growable", "maxByteLength"};
    for (uintptr_t i = shared ? SAB_GROWABLE : AB_DETACHED; i <= (shared ? SAB_MAX : AB_MAX); ++i) {
        char name[32];
        snprintf(name, sizeof(name), "get %s", keys[i]);
        XjsVal get = xjs_native_info(vm, xjs_new_native_function(vm, buffer_getter, (void *)i), name, 0);
        xjs_obj_define_prop(vm, proto, mk_str(vm, keys[i]), XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                            xjs_undefined(), get, xjs_undefined());
    }
    if (shared) def_fn(vm, proto, "grow", 1, buffer_resize, (void *)1);
    else {
        def_fn(vm, proto, "resize", 1, buffer_resize, NULL);
        def_fn(vm, proto, "transfer", 0, buffer_transfer, (void *)AB_MOVE);
        def_fn(vm, proto, "transferToFixedLength", 0, buffer_transfer, (void *)AB_FIXED);
        def_fn(vm, proto, "transferToImmutable", 0, buffer_transfer, (void *)AB_FREEZE);
    }
}

static XjsVal fn_ArrayBuffer_isView(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1 || !xjs_is_typed_array(argv[0])) return xjs_bool(false);
    return xjs_bool(!xjs_is_buffer_kind(xjs_typed_kind(vm, argv[0])));
}

/* Convert the index before converting a setter's value. Do the final
 * bounds check afterwards because either conversion can run user code. */
static bool view_index(XjsVm *vm, XjsVal value, double *result) {
    double n = xjs_coerce_number(vm, value);
    if (xjs_has_exception(vm)) return false;
    double index = isnan(n) ? 0 : trunc(n);
    if (index < 0 || index > 9007199254740991.0) {
        xjs_throw(vm, xjs_new_error(vm, 2, "Invalid DataView index"));
        return false;
    }
    *result = index;
    return true;
}

static XjsVal make_data_view(XjsVm *vm, int argc, const XjsVal *argv) {
    if (!argc || !xjs_is_buffer_kind(xjs_typed_kind(vm, argv[0])))
        return typed_error(vm, 1, "DataView requires a buffer");
    double offset = 0;
    if (argc > 1 && !view_index(vm, argv[1], &offset)) return xjs_undefined();
    unsigned state = xjs_typed_state(vm, argv[0], NULL);
    if (state & XJS_DETACHED) return typed_error(vm, 1, "Detached ArrayBuffer");
    size_t n = 0;
    xjs_typed_data(vm, argv[0], &n);
    if (offset > n) return typed_error(vm, 2, "Invalid DataView offset");
    bool omitted = argc < 3 || xjs_is_undefined(argv[2]);
    bool tracking = omitted && (state & XJS_RESIZABLE);
    double size = n - offset;
    if (!omitted && !view_index(vm, argv[2], &size)) return xjs_undefined();
    if (size > n - offset) return typed_error(vm, 2, "Invalid DataView length");
    XjsVal proto = typed_prototype(vm);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (xjs_typed_state(vm, argv[0], NULL) & XJS_DETACHED) return typed_error(vm, 1, "Detached ArrayBuffer");
    xjs_typed_data(vm, argv[0], &n);
    if (offset > n) return typed_error(vm, 2, "Invalid DataView offset");
    if (tracking) size = n - offset;
    XjsVal view = xjs_new_typed_view(vm, 11, argv[0], (uint32_t)offset, (uint32_t)size);
    return typed_result(vm, tracking ? xjs_view_tracking(vm, view) : view, proto);
}

static XjsVal make_typed_array(XjsVm *vm, uint8_t kind, int argc, const XjsVal *argv) {
    if (argc == 0) return xjs_new_typed_array(vm, kind, 0);
    uint32_t width = xjs_typed_width(kind);
    int source_kind = xjs_typed_kind(vm, argv[0]);
    if (xjs_is_buffer_kind(source_kind)) {
        double off = 0, count = 0;
        if (argc > 1 && !view_index(vm, argv[1], &off)) return xjs_undefined();
        if (off > UINT32_MAX || (uint32_t)off % width) return typed_error(vm, 2, "Invalid typed array offset");
        bool explicit_length = argc > 2 && !xjs_is_undefined(argv[2]);
        if (explicit_length && !view_index(vm, argv[2], &count)) return xjs_undefined();
        unsigned state = xjs_typed_state(vm, argv[0], NULL);
        if (state & XJS_DETACHED) return typed_error(vm, 1, "Detached ArrayBuffer");
        bool tracking = !explicit_length && (state & XJS_RESIZABLE);
        size_t bytes = 0;
        xjs_typed_data(vm, argv[0], &bytes);
        if (off > bytes || (!tracking && !explicit_length && bytes % width)) return typed_error(vm, 2, "Invalid view bounds");
        uint32_t available = ((uint32_t)bytes - (uint32_t)off) / width;
        if (count > available) return typed_error(vm, 2, "Invalid view length");
        XjsVal view = xjs_new_typed_view(vm, kind, argv[0], (uint32_t)off, explicit_length ? (uint32_t)count : available);
        return tracking ? xjs_view_tracking(vm, view) : view;
    }
    if (xjs_typed_elements(source_kind)) {
        if (xjs_typed_state(vm, argv[0], NULL) & XJS_INVALID_VIEW) return typed_error(vm, 1, "Invalid source view");
        if (xjs_typed_bigint(kind) != xjs_typed_bigint(source_kind)) return typed_error(vm, 1, "Incompatible typed array contents");
        uint32_t n = 0, bytes = 0;
        uint8_t *src = xjs_typed_info(vm, argv[0], NULL, &n, &bytes, NULL, NULL);
        XjsVal out = xjs_new_typed_array(vm, kind, n);
        if (xjs_is_undefined(out)) return out;
        if (source_kind == kind) {
            if (bytes) memcpy(xjs_typed_data(vm, out, NULL), src, bytes);
        } else {
            for (uint32_t i = 0; i < n; i++) {
                XjsVal key = xjs_f64(i);
                XjsVal item = xjs_obj_get_val(vm, argv[0], key);
                if (xjs_has_exception(vm) || !xjs_obj_set_val(vm, out, key, item)) return xjs_undefined();
            }
        }
        return out;
    }
    return xjs_typed_from_items(vm, kind, argv[0]);
}

static XjsVal fn_TypedArray_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    uint8_t kind = (uint8_t)(uintptr_t)ud;
    if (xjs_is_undefined(xjs_get_new_target(vm))) return typed_error(vm, 1, "Typed array requires new");
    if (kind == 11) return make_data_view(vm, argc, argv);
    /* Primitive lengths are converted before GetPrototypeFromConstructor.
       Object arguments are read only after the prototype is selected. */
    if (argc && !xjs_is_object(argv[0]) && !xjs_is_function(argv[0]) && !xjs_is_array(argv[0]) &&
        !xjs_is_typed_array(argv[0]) && !xjs_is_promise(argv[0])) {
        double size;
        if (!view_index(vm, argv[0], &size)) return xjs_undefined();
        XjsVal proto = typed_prototype(vm);
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (size > UINT32_MAX / xjs_typed_width(kind)) return typed_error(vm, 2, "Invalid typed array length");
        return typed_result(vm, xjs_new_typed_array(vm, kind, (uint32_t)size), proto);
    }
    XjsVal proto = typed_prototype(vm);
    if (xjs_has_exception(vm)) return xjs_undefined();
    xjs_pin(vm, proto);
    XjsVal result = typed_result(vm, make_typed_array(vm, kind, argc, argv), proto);
    xjs_unpin(vm, proto);
    return result;
}

static XjsVal fn_TypedArray_from(XjsVm *vm, void *ud, XjsVal ctor, int argc, const XjsVal *argv) {
    (void)ud;
    if (!xjs_is_constructor(vm, ctor)) return typed_error(vm, 1, "TypedArray.from requires a constructor");
    XjsVal map = argc > 1 ? argv[1] : xjs_undefined();
    if (!xjs_is_undefined(map) && !xjs_is_callable(vm, map))
        return typed_error(vm, 1, "TypedArray.from requires a callable mapper");
    return xjs_typed_from(vm, ctor, argc ? argv[0] : xjs_undefined(), map, argc > 2 ? argv[2] : xjs_undefined());
}

static XjsVal data_view_access(XjsVm *vm, void *ud, XjsVal self, int argc,
                               const XjsVal *argv, bool write) {
    if (xjs_typed_kind(vm, self) != 11) {
        xjs_throw(vm, xjs_new_error(vm, 1, "DataView receiver required"));
        return xjs_undefined();
    }
    if (write && (xjs_typed_state(vm, self, NULL) & XJS_IMMUTABLE))
        return typed_error(vm, 1, "Immutable DataView");
    unsigned op = (unsigned)(uintptr_t)ud;
    unsigned width = op < 2 ? 1 : op < 4 || op == 8 ? 2 : op < 7 ? 4 : 8;
    double index = 0, value = 0;
    uint64_t bits = 0;
    if (argc && !view_index(vm, argv[0], &index)) return xjs_undefined();
    if (write) {
        XjsVal input = argc >= 2 ? argv[1] : xjs_undefined();
        if (op >= 9) {
            XjsVal big = xjs_typed_value(vm, (uint8_t)op, input);
            if (!xjs_is_bigint(big)) return xjs_undefined();
            bits = xjs_bigint_bits(vm, big);
        } else {
            value = xjs_coerce_number(vm, input);
        }
        if (xjs_has_exception(vm)) return xjs_undefined();
    }
    size_t size = 0;
    if (xjs_typed_state(vm, self, NULL) & XJS_INVALID_VIEW)
        return typed_error(vm, 1, "Invalid DataView access");
    uint8_t *data = xjs_typed_data(vm, self, &size);
    if (!data || width > size || index > size - width) {
        xjs_throw(vm, xjs_new_error(vm, 2, "DataView access out of range"));
        return xjs_undefined();
    }
    data += (size_t)index;
    int endian = write ? 2 : 1;
    bool le = argc > endian && xjs_to_boolean(vm, argv[endian]);
    if (write) {
        if (op == 8) {
            bits = xjs_float_to_half(value);
        } else if (op == 7) {
            memcpy(&bits, &value, sizeof(bits));
        } else if (op == 6) {
            float f = (float)value;
            uint32_t word;
            memcpy(&word, &f, sizeof(word));
            bits = word;
        } else if (op < 6 && isfinite(value)) {
            double word = fmod(trunc(value), 4294967296.0);
            bits = (uint32_t)(word < 0 ? word + 4294967296.0 : word);
        }
        for (unsigned i = 0; i < width; ++i)
            data[le ? i : width - 1 - i] = (uint8_t)(bits >> (8 * i));
        return xjs_undefined();
    }
    for (unsigned i = 0; i < width; ++i)
        bits |= (uint64_t)data[le ? i : width - 1 - i] << (8 * i);
    switch (op) {
        case 0: return xjs_i32((int8_t)bits);
        case 1: return xjs_i32((uint8_t)bits);
        case 2: return xjs_i32((int16_t)bits);
        case 3: return xjs_i32((uint16_t)bits);
        case 4: return xjs_i32((int32_t)bits);
        case 5: return xjs_f64((double)bits);
        case 6: {
            uint32_t word = (uint32_t)bits;
            float f;
            memcpy(&f, &word, sizeof(f));
            return xjs_f64(f);
        }
        case 8: return xjs_f64(xjs_half_to_float((uint16_t)bits));
        case 9: case 10: return xjs_bigint_from_bits(vm, bits, op == 9);
        default:
            memcpy(&value, &bits, sizeof(value));
            return xjs_f64(value);
    }
}

static XjsVal fn_DataView_get(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    return data_view_access(vm, ud, self, argc, argv, false);
}

static XjsVal fn_DataView_set(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    return data_view_access(vm, ud, self, argc, argv, true);
}

static XjsVal fn_TypedProto_join(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    return xjs_join_list(vm, this_v, argc && !ud ? argv[0] : xjs_undefined(), ud != NULL, true);
}

#include "xjs_uint8.inc"
#include "xjs_atomics.inc"
#ifndef XJS_WITH_REGEXP
#include "xjs_rx_standalone.inc"
#endif

void xjs_install_stdlib_extra(XjsVm *vm, XjsVal global_obj, XjsVal obj_proto) {
    (void)global_obj;

#ifdef XJS_WITH_REGEXP
    void *rx_drv = xjs_rx_default();
#else
    void *rx_drv = xjs_c11_rx_driver();
#endif
    XjsVal re_ctor = xjs_install_regexp_driver(vm, rx_drv);
    xjs_set_proto(vm, xjs_class_get_proto(vm, re_ctor), obj_proto);
    xjs_install_species(vm, re_ctor);
    install_regexp_statics(vm, re_ctor);
    xjs_set_builtin_global(vm, "RegExp", re_ctor);

    /* ArrayBuffer & SharedArrayBuffer */
    XjsVal ab_ctor = xjs_stdlib_ctor(vm, "ArrayBuffer", 1, fn_ArrayBuffer_ctor, NULL);
    XjsVal ab_proto = xjs_class_get_proto(vm, ab_ctor);
    xjs_set_proto(vm, ab_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_TYPED_KIND(12), ab_proto);
    install_accessors(vm, ab_proto, 8);
    xjs_install_species(vm, ab_ctor);

    def_fn(vm, ab_ctor, "isView", 1, fn_ArrayBuffer_isView, NULL);
    xjs_set_builtin_global(vm, "ArrayBuffer", ab_ctor);
    buffer_methods(vm, ab_proto, false);

    XjsVal sab_ctor = xjs_stdlib_ctor(vm, "SharedArrayBuffer", 1, fn_ArrayBuffer_ctor, (void *)1);
    XjsVal sab_proto = xjs_class_get_proto(vm, sab_ctor);
    xjs_set_proto(vm, sab_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_TYPED_KIND(14), sab_proto);
    install_accessors(vm, sab_proto, 12);
    xjs_install_species(vm, sab_ctor);
    xjs_set_builtin_global(vm, "SharedArrayBuffer", sab_ctor);
    buffer_methods(vm, sab_proto, true);
    install_atomics(vm, obj_proto);

    /* Each concrete array prototype inherits the common methods. */
    XjsVal ta_ctor = xjs_stdlib_ctor(vm, "TypedArray", 0, typed_abstract_ctor, NULL);
    XjsVal ta_proto = xjs_class_get_proto(vm, ta_ctor);
    xjs_set_proto(vm, ta_proto, obj_proto);

    xjs_set_builtin_proto(vm, XJS_PROTO_TYPED, ta_proto);
    install_accessors(vm, ta_proto, 0);
    XjsVal tag = xjs_native_info(vm, xjs_new_native_function(vm, typed_tag, NULL), "get [Symbol.toStringTag]", 0);
    xjs_obj_define_prop(vm, ta_proto, xjs_well_known_symbol(2), XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                        xjs_undefined(), tag, xjs_undefined());
    XjsVal array_proto = xjs_class_get_proto(vm, xjs_get_global(vm, "Array"));
    xjs_obj_define_prop(vm, ta_proto, mk_str(vm, "toString"), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_obj_get(vm, array_proto, "toString"), xjs_undefined(), xjs_undefined());
    xjs_install_binary_methods(vm, ta_ctor, ta_proto, ab_proto, sab_proto);
    def_fn(vm, ta_ctor, "from", 1, fn_TypedArray_from, NULL);
    xjs_install_species(vm, ta_ctor);
    xjs_install_indexed_methods(vm, ta_proto, true);
    def_fn(vm, ta_proto, "join", 1, fn_TypedProto_join, NULL);
    def_fn(vm, ta_proto, "toLocaleString", 0, fn_TypedProto_join, (void *)1);
    xjs_obj_define_prop(vm, ta_proto, mk_str(vm, "values"), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_native_info(vm, xjs_iterator_builtin(XJS_TYPED_VALUES), "values", 0), xjs_undefined(), xjs_undefined());
    xjs_obj_define_prop(vm, ta_proto, mk_str(vm, "keys"), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_native_info(vm, xjs_iterator_builtin(XJS_TYPED_KEYS), "keys", 0), xjs_undefined(), xjs_undefined());
    xjs_obj_define_prop(vm, ta_proto, mk_str(vm, "entries"), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_native_info(vm, xjs_iterator_builtin(XJS_TYPED_ENTRIES), "entries", 0), xjs_undefined(), xjs_undefined());
    xjs_obj_define_prop(vm, ta_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_native_info(vm, xjs_iterator_builtin(XJS_TYPED_VALUES), "values", 0), xjs_undefined(), xjs_undefined());
    for (uint8_t i = 0; i < sizeof typed_names / sizeof *typed_names; i++) {
        if (!typed_names[i]) continue;
        XjsVal c = xjs_stdlib_ctor(vm, typed_names[i], i == 11 ? 1 : 3, fn_TypedArray_ctor, (void *)(uintptr_t)i);
        XjsVal proto = xjs_class_get_proto(vm, c);
        xjs_set_proto(vm, proto, i == 11 ? obj_proto : ta_proto);
        xjs_set_builtin_proto(vm, XJS_PROTO_TYPED_KIND(i), proto);
        if (i == 0) install_uint8_codecs(vm, c, proto);

        if (i != 11) {
            xjs_set_proto(vm, c, ta_ctor);
            XjsVal bytes = xjs_i32((int32_t)xjs_typed_width(i));
            XjsVal key = mk_str(vm, "BYTES_PER_ELEMENT");
            xjs_obj_define_prop(vm, c, key, 0, bytes, xjs_undefined(), xjs_undefined());
            xjs_obj_define_prop(vm, proto, key, 0, bytes, xjs_undefined(), xjs_undefined());
        }
        xjs_set_builtin_global(vm, typed_names[i], c);
        xjs_obj_define_prop(vm, global_obj, mk_str(vm, typed_names[i]), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                            c, xjs_undefined(), xjs_undefined());
    }
    XjsVal dv_proto = xjs_class_get_proto(vm, xjs_get_global(vm, "DataView"));
    install_accessors(vm, dv_proto, 4);
    static const char *const types[] = { "Int8", "Uint8", "Int16", "Uint16", "Int32", "Uint32",
                                        "Float32", "Float64", "Float16", "BigInt64", "BigUint64" };
    for (uintptr_t i = 0; i < sizeof types / sizeof *types; ++i) {
        char name[24];
        snprintf(name, sizeof(name), "get%s", types[i]);
        def_fn(vm, dv_proto, name, 1, fn_DataView_get, (void *)i);
        snprintf(name, sizeof(name), "set%s", types[i]);
        def_fn(vm, dv_proto, name, 2, fn_DataView_set, (void *)i);
    }
}
