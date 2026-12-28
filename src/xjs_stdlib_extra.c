/*
 * XJS Engine — ES2024 RegExp (libregexp) + Binary Buffers (ArrayBuffer, DataView, TypedArrays)
 * projects/xjs/src/xjs_stdlib_extra.c
 */
#include "xjs_stdlib.h"
#define XJS_WITH_REGEXP 1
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

/* ─── ArrayBuffer, DataView, All 11 TypedArrays ─────────────────────────── */

static uint32_t kind_elem_size(uint8_t k) {
    if (k == 7 || k == 8) return 2;
    if (k == 1 || k == 2 || k == 4) return 4;
    if (k == 3 || k == 9 || k == 10) return 8;
    return 1;
}

/* The shared %TypedArray%.prototype accessors must also work when
 * extracted via Object.getOwnPropertyDescriptor and called explicitly. */
static XjsVal typed_getter(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc;
    (void)argv;
    int kind = xjs_typed_kind(vm, self);
    if (kind < 0 || kind >= 11) {
        xjs_throw(vm, xjs_new_error(vm, 1, "TypedArray receiver required"));
        return xjs_undefined();
    }
    uint32_t length, bytes, offset;
    XjsVal backing = xjs_undefined();
    xjs_typed_info(vm, self, NULL, &length, &bytes, &offset,
                   (uintptr_t)data == 3 ? &backing : NULL);
    switch ((uintptr_t)data) {
        case 0: return xjs_f64(length);
        case 1: return xjs_f64(bytes);
        case 2: return xjs_f64(offset);
        default: return backing;
    }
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
    (void)ud; (void)this_v;
    if (xjs_is_undefined(xjs_get_new_target(vm))) return typed_error(vm, 1, "ArrayBuffer requires new");
    double size = 0;
    if (argc && !view_index(vm, argv[0], &size)) return xjs_undefined();
    XjsVal proto = typed_prototype(vm);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (size > UINT32_MAX) return typed_error(vm, 2, "Invalid ArrayBuffer length");
    return typed_result(vm, xjs_new_typed_array(vm, 12, (uint32_t)size), proto);
}

static XjsVal fn_ArrayBuffer_isView(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1 || !xjs_is_typed_array(argv[0])) return xjs_bool(false);
    return xjs_bool(xjs_typed_kind(vm, argv[0]) != 12);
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
    if (!argc || xjs_typed_kind(vm, argv[0]) != 12) {
        xjs_throw(vm, xjs_new_error(vm, 1, "DataView requires an ArrayBuffer"));
        return xjs_undefined();
    }
    double offset = 0, size;
    if (argc > 1 && !view_index(vm, argv[1], &offset)) return xjs_undefined();
    size_t n = 0;
    xjs_typed_data(vm, argv[0], &n);
    if (offset <= n) {
        size = n - offset;
        if (argc > 2 && !xjs_is_undefined(argv[2]) && !view_index(vm, argv[2], &size))
            return xjs_undefined();
        if (size <= n - offset) {
            XjsVal proto = typed_prototype(vm);
            if (xjs_has_exception(vm)) return xjs_undefined();
            return typed_result(vm, xjs_new_typed_view(vm, 11, argv[0], (uint32_t)offset, (uint32_t)size), proto);
        }
    }
    xjs_throw(vm, xjs_new_error(vm, 2, "Invalid DataView bounds"));
    return xjs_undefined();
}

static XjsVal make_typed_array(XjsVm *vm, uint8_t kind, int argc, const XjsVal *argv) {
    if (argc == 0) return xjs_new_typed_array(vm, kind, 0);
    uint32_t width = kind_elem_size(kind);
    int source_kind = xjs_typed_kind(vm, argv[0]);
    if (source_kind == 12) {
        double off = 0, count = 0;
        if (argc > 1 && !view_index(vm, argv[1], &off)) return xjs_undefined();
        if (off > UINT32_MAX || (uint32_t)off % width) return typed_error(vm, 2, "Invalid typed array offset");
        bool explicit_length = argc > 2 && !xjs_is_undefined(argv[2]);
        if (explicit_length && !view_index(vm, argv[2], &count)) return xjs_undefined();
        size_t bytes = 0;
        xjs_typed_data(vm, argv[0], &bytes);
        if (off > bytes || (!explicit_length && bytes % width)) return typed_error(vm, 2, "Invalid view bounds");
        uint32_t available = ((uint32_t)bytes - (uint32_t)off) / width;
        if (count > available) return typed_error(vm, 2, "Invalid view length");
        return xjs_new_typed_view(vm, kind, argv[0], (uint32_t)off, explicit_length ? (uint32_t)count : available);
    }
    if (source_kind >= 0 && source_kind < 11) {
        if ((kind >= 9) != (source_kind >= 9)) return typed_error(vm, 1, "Incompatible typed array contents");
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
        if (size > UINT32_MAX / kind_elem_size(kind)) return typed_error(vm, 2, "Invalid typed array length");
        return typed_result(vm, xjs_new_typed_array(vm, kind, (uint32_t)size), proto);
    }
    XjsVal proto = typed_prototype(vm);
    if (xjs_has_exception(vm)) return xjs_undefined();
    xjs_pin(vm, proto);
    XjsVal result = typed_result(vm, make_typed_array(vm, kind, argc, argv), proto);
    xjs_unpin(vm, proto);
    return result;
}

static XjsVal fn_TypedProto_subarray(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    uint8_t kind = 0; uint32_t len = 0, blen = 0, boff = 0; XjsVal backing = xjs_undefined();
    if (!xjs_typed_info(vm, this_v, &kind, &len, &blen, &boff, &backing)) return xjs_undefined();
    int32_t ilen = (int32_t)len;
    int32_t s = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    int32_t e = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : ilen;
    if (s < 0) { s += ilen; if (s < 0) s = 0; } if (s > ilen) s = ilen;
    if (e < 0) { e += ilen; if (e < 0) e = 0; } if (e > ilen) e = ilen;
    if (e < s) e = s;
    return xjs_new_typed_view(vm, kind, backing, boff + (uint32_t)s * kind_elem_size(kind), (uint32_t)(e - s));
}

static XjsVal fn_TypedProto_set(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc < 1 || !xjs_is_typed_array(this_v)) return xjs_undefined();
    uint32_t off = argc > 1 ? (uint32_t)xjs_as_i32(argv[1]) : 0;
    if (xjs_is_typed_array(argv[0])) {
        uint8_t dk = 0, sk = 0; uint32_t dlen = 0, slen = 0, dbytes = 0, sbytes = 0;
        uint8_t *dp = xjs_typed_info(vm, this_v, &dk, &dlen, &dbytes, NULL, NULL);
        uint8_t *sp = xjs_typed_info(vm, argv[0], &sk, &slen, &sbytes, NULL, NULL);
        if (dk == sk && dp && sp && off + slen <= dlen) {
            memmove(dp + off * kind_elem_size(dk), sp, sbytes);
        } else {
            for (uint32_t i = 0; i < slen && off + i < dlen; i++)
                xjs_obj_set_val(vm, this_v, xjs_i32((int32_t)(off + i)), xjs_obj_get_val(vm, argv[0], xjs_i32((int32_t)i)));
        }
    } else if (xjs_is_array(argv[0])) {
        uint32_t n = xjs_arr_len(vm, argv[0]);
        for (uint32_t i = 0; i < n; i++)
            xjs_obj_set_val(vm, this_v, xjs_i32((int32_t)(off + i)), xjs_arr_get(vm, argv[0], i));
    }
    return xjs_undefined();
}

static XjsVal data_view_access(XjsVm *vm, void *ud, XjsVal self, int argc,
                               const XjsVal *argv, bool write) {
    if (xjs_typed_kind(vm, self) != 11) {
        xjs_throw(vm, xjs_new_error(vm, 1, "DataView receiver required"));
        return xjs_undefined();
    }
    double index = 0, value = 0;
    if (argc && !view_index(vm, argv[0], &index)) return xjs_undefined();
    if (write) {
        value = xjs_coerce_number(vm, argc >= 2 ? argv[1] : xjs_undefined());
        if (xjs_has_exception(vm)) return xjs_undefined();
    }
    unsigned op = (unsigned)(uintptr_t)ud;
    unsigned width = op < 2 ? 1 : op < 4 ? 2 : op < 7 ? 4 : 8;
    size_t size = 0;
    uint8_t *data = xjs_typed_data(vm, self, &size);
    if (!data || width > size || index > size - width) {
        xjs_throw(vm, xjs_new_error(vm, 2, "DataView access out of range"));
        return xjs_undefined();
    }
    data += (size_t)index;
    int endian = write ? 2 : 1;
    bool le = argc > endian && xjs_to_boolean(vm, argv[endian]);
    uint64_t bits = 0;
    if (write) {
        if (op == 7) {
            memcpy(&bits, &value, sizeof(bits));
        } else if (op == 6) {
            float f = (float)value;
            uint32_t word;
            memcpy(&word, &f, sizeof(word));
            bits = word;
        } else if (isfinite(value)) {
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

static XjsVal fn_TypedProto_slice(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    uint8_t kind = 0; uint32_t len = 0;
    uint8_t *sp = xjs_typed_info(vm, this_v, &kind, &len, NULL, NULL, NULL);
    if (!sp) return xjs_undefined();
    int32_t ilen = (int32_t)len;
    int32_t s = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    int32_t e = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : ilen;
    if (s < 0) { s += ilen; if (s < 0) s = 0; } if (s > ilen) s = ilen;
    if (e < 0) { e += ilen; if (e < 0) e = 0; } if (e > ilen) e = ilen;
    if (e < s) e = s;
    uint32_t cnt = (uint32_t)(e - s);
    XjsVal out = xjs_new_typed_array(vm, kind, cnt);
    uint8_t *dp = xjs_typed_data(vm, out, NULL);
    uint32_t esz = kind_elem_size(kind);
    if (dp && cnt > 0) memcpy(dp, sp + (uint32_t)s * esz, cnt * esz);
    return out;
}

static XjsVal fn_TypedProto_forEach(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int mode = (int)(intptr_t)ud; /* 0=forEach, 1=map, 2=every, 3=some */
    uint8_t kind = 0; uint32_t len = 0;
    if (argc < 1 || !xjs_typed_info(vm, this_v, &kind, &len, NULL, NULL, NULL))
        return mode == 2 ? xjs_bool(true) : (mode == 3 ? xjs_bool(false) : xjs_undefined());
    XjsVal fn = argv[0], targ = argc > 1 ? argv[1] : xjs_undefined();
    XjsVal out = (mode == 1) ? xjs_new_typed_array(vm, kind, len) : xjs_undefined();
    for (uint32_t i = 0; i < len; i++) {
        XjsVal v = xjs_obj_get_val(vm, this_v, xjs_i32((int32_t)i));
        XjsVal a[3] = { v, xjs_i32((int32_t)i), this_v }, r = xjs_undefined();
        xjs_call(vm, fn, targ, 3, a, &r);
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (mode == 1) xjs_obj_set_val(vm, out, xjs_i32((int32_t)i), r);
        else if (mode == 2 && !xjs_to_boolean(vm, r)) return xjs_bool(false);
        else if (mode == 3 && xjs_to_boolean(vm, r)) return xjs_bool(true);
    }
    if (mode == 1) return out;
    if (mode == 2) return xjs_bool(true);
    if (mode == 3) return xjs_bool(false);
    return xjs_undefined();
}

static XjsVal fn_TypedProto_indexOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int is_inc = (int)(intptr_t)ud;
    uint32_t len = 0;
    if (argc < 1 || !xjs_typed_info(vm, this_v, NULL, &len, NULL, NULL, NULL))
        return is_inc ? xjs_bool(false) : xjs_i32(-1);
    double target = xjs_as_f64(argv[0]);
    for (uint32_t i = 0; i < len; i++) {
        double v = xjs_as_f64(xjs_obj_get_val(vm, this_v, xjs_i32((int32_t)i)));
        if (v == target || (is_inc && isnan(v) && isnan(target)))
            return is_inc ? xjs_bool(true) : xjs_i32((int32_t)i);
    }
    return is_inc ? xjs_bool(false) : xjs_i32(-1);
}

static XjsVal fn_TypedProto_join(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    return xjs_join_list(vm, this_v, argc && !ud ? argv[0] : xjs_undefined(), ud != NULL, true);
}

void xjs_install_stdlib_extra(XjsVm *vm, XjsVal global_obj, XjsVal obj_proto) {
    (void)global_obj;

    XjsVal re_ctor = xjs_install_regexp_driver(vm, xjs_rx_default());
    xjs_set_proto(vm, xjs_class_get_proto(vm, re_ctor), obj_proto);
    xjs_set_global(vm, "RegExp", re_ctor);

    /* ArrayBuffer & SharedArrayBuffer */
    XjsVal ab_ctor = xjs_stdlib_ctor(vm, "ArrayBuffer", 1, fn_ArrayBuffer_ctor, NULL);
    XjsVal ab_proto = xjs_class_get_proto(vm, ab_ctor);
    xjs_set_proto(vm, ab_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_TYPED_KIND(12), ab_proto);

    def_fn(vm, ab_proto, "slice", 2, fn_TypedProto_slice, NULL);
    def_fn(vm, ab_ctor, "isView", 1, fn_ArrayBuffer_isView, NULL);
    xjs_set_global(vm, "ArrayBuffer", ab_ctor);
    xjs_set_global(vm, "SharedArrayBuffer", ab_ctor);

    /* Each concrete array prototype inherits the common methods. */
    XjsVal ta_ctor = xjs_stdlib_ctor(vm, "TypedArray", 0, typed_abstract_ctor, NULL);
    XjsVal ta_proto = xjs_class_get_proto(vm, ta_ctor);
    xjs_set_proto(vm, ta_proto, obj_proto);

    xjs_set_builtin_proto(vm, XJS_PROTO_TYPED, ta_proto);
    static const char *const getters[] = {"length", "byteLength", "byteOffset", "buffer"};
    for (uintptr_t i = 0; i < sizeof(getters) / sizeof(*getters); ++i) {
        char name[32];
        snprintf(name, sizeof(name), "get %s", getters[i]);
        XjsVal get = xjs_native_info(vm, xjs_new_native_function(vm, typed_getter, (void *)i), name, 0);
        xjs_obj_define_prop(vm, ta_proto, mk_str(vm, getters[i]),
                            XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                            xjs_undefined(), get, xjs_undefined());
    }
    def_fn(vm, ta_proto, "subarray", 2, fn_TypedProto_subarray, NULL);
    def_fn(vm, ta_proto, "slice", 2, fn_TypedProto_slice, NULL);
    def_fn(vm, ta_proto, "set", 1, fn_TypedProto_set, NULL);
    def_fn(vm, ta_proto, "forEach", 1, fn_TypedProto_forEach, (void *)0);
    def_fn(vm, ta_proto, "map", 1, fn_TypedProto_forEach, (void *)1);
    def_fn(vm, ta_proto, "every", 1, fn_TypedProto_forEach, (void *)2);
    def_fn(vm, ta_proto, "some", 1, fn_TypedProto_forEach, (void *)3);
    def_fn(vm, ta_proto, "indexOf", 1, fn_TypedProto_indexOf, (void *)0);
    def_fn(vm, ta_proto, "includes", 1, fn_TypedProto_indexOf, (void *)1);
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
    static const struct { const char *name; uint8_t kind; } ta_list[12] = {
        {"Uint8Array", 0}, {"Int32Array", 1}, {"Float32Array", 2}, {"Float64Array", 3},
        {"Uint32Array", 4}, {"Int8Array", 5}, {"Uint8ClampedArray", 6}, {"Int16Array", 7},
        {"Uint16Array", 8}, {"BigInt64Array", 9}, {"BigUint64Array", 10}, {"DataView", 11}
    };
    for (int i = 0; i < 12; i++) {
        XjsVal c = xjs_stdlib_ctor(vm, ta_list[i].name, ta_list[i].kind == 11 ? 1 : 3, fn_TypedArray_ctor, (void *)(uintptr_t)ta_list[i].kind);
        XjsVal proto = xjs_class_get_proto(vm, c);
        xjs_set_builtin_proto(vm, XJS_PROTO_TYPED_KIND(ta_list[i].kind), proto);
        xjs_set_proto(vm, proto, ta_list[i].kind == 11 ? obj_proto : ta_proto);

        if (ta_list[i].kind != 11) {
            xjs_set_proto(vm, c, ta_ctor);
            XjsVal bytes = xjs_i32((int32_t)kind_elem_size(ta_list[i].kind));
            XjsVal key = mk_str(vm, "BYTES_PER_ELEMENT");
            xjs_obj_define_prop(vm, c, key, 0, bytes, xjs_undefined(), xjs_undefined());
            xjs_obj_define_prop(vm, proto, key, 0, bytes, xjs_undefined(), xjs_undefined());
        }
        xjs_set_global(vm, ta_list[i].name, c);
    }
    XjsVal dv_proto = xjs_class_get_proto(vm, xjs_get_global(vm, "DataView"));
    def_fn(vm, dv_proto, "getInt8", 1, fn_DataView_get, (void *)0);
    def_fn(vm, dv_proto, "getUint8", 1, fn_DataView_get, (void *)1);
    def_fn(vm, dv_proto, "getInt16", 1, fn_DataView_get, (void *)2);
    def_fn(vm, dv_proto, "getUint16", 1, fn_DataView_get, (void *)3);
    def_fn(vm, dv_proto, "getInt32", 1, fn_DataView_get, (void *)4);
    def_fn(vm, dv_proto, "getUint32", 1, fn_DataView_get, (void *)5);
    def_fn(vm, dv_proto, "getFloat32", 1, fn_DataView_get, (void *)6);
    def_fn(vm, dv_proto, "getFloat64", 1, fn_DataView_get, (void *)7);
    def_fn(vm, dv_proto, "setInt8", 2, fn_DataView_set, (void *)0);
    def_fn(vm, dv_proto, "setUint8", 2, fn_DataView_set, (void *)1);
    def_fn(vm, dv_proto, "setInt16", 2, fn_DataView_set, (void *)2);
    def_fn(vm, dv_proto, "setUint16", 2, fn_DataView_set, (void *)3);
    def_fn(vm, dv_proto, "setInt32", 2, fn_DataView_set, (void *)4);
    def_fn(vm, dv_proto, "setUint32", 2, fn_DataView_set, (void *)5);
    def_fn(vm, dv_proto, "setFloat32", 2, fn_DataView_set, (void *)6);
    def_fn(vm, dv_proto, "setFloat64", 2, fn_DataView_set, (void *)7);
}
