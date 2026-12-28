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

static void def_fn(XjsVm *vm, XjsVal obj, const char *name, XjsNativeFn fn, void *ud) {
    XjsVal fv = xjs_new_native_function(vm, fn, ud);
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

static XjsVal fn_ArrayBuffer_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    int32_t blen = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    if (blen < 0) blen = 0;
    return xjs_new_typed_array(vm, 12 /* TYPED_ARRAYBUF */, (uint32_t)blen);
}

static XjsVal fn_ArrayBuffer_isView(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1 || !xjs_is_typed_array(argv[0])) return xjs_bool(false);
    return xjs_bool(xjs_typed_kind(vm, argv[0]) != 12);
}

static XjsVal fn_TypedArray_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    uint8_t kind = (uint8_t)(uintptr_t)ud;
    if (argc == 0) return xjs_new_typed_array(vm, kind, 0);
    if (xjs_is_number(argv[0])) {
        int32_t n = xjs_as_i32(argv[0]);
        return xjs_new_typed_array(vm, kind, n > 0 ? (uint32_t)n : 0u);
    }
    if (xjs_is_typed_array(argv[0])) {
        uint8_t bk = 0; uint32_t blen = 0, bbytes = 0, boff = 0; XjsVal backing = xjs_undefined();
        uint8_t *src_data = xjs_typed_info(vm, argv[0], &bk, &blen, &bbytes, &boff, &backing);
        if (bk == 12 /* ArrayBuffer */) {
            uint32_t off = argc > 1 && !xjs_is_undefined(argv[1]) ? (uint32_t)xjs_as_i32(argv[1]) : 0;
            uint32_t esz = kind_elem_size(kind);
            uint32_t elen = argc > 2 && !xjs_is_undefined(argv[2])
                ? (uint32_t)xjs_as_i32(argv[2])
                : (bbytes > off ? (bbytes - off) / esz : 0);
            return xjs_new_typed_view(vm, kind, argv[0], off, elen);
        }
        /* Copy from another TypedArray */
        XjsVal out = xjs_new_typed_array(vm, kind, blen);
        uint8_t *dst_data = xjs_typed_data(vm, out, NULL);
        if (bk == kind && src_data && dst_data) {
            memcpy(dst_data, src_data, bbytes);
        } else {
            for (uint32_t i = 0; i < blen; i++)
                xjs_obj_set_val(vm, out, xjs_i32((int32_t)i), xjs_obj_get_val(vm, argv[0], xjs_i32((int32_t)i)));
        }
        return out;
    }
    if (xjs_is_array(argv[0])) {
        uint32_t n = xjs_arr_len(vm, argv[0]);
        XjsVal out = xjs_new_typed_array(vm, kind, n);
        for (uint32_t i = 0; i < n; i++)
            xjs_obj_set_val(vm, out, xjs_i32((int32_t)i), xjs_arr_get(vm, argv[0], i));
        return out;
    }
    return xjs_new_typed_array(vm, kind, 0);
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

static XjsVal fn_DataView_get(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int op = (int)(intptr_t)ud;
    size_t blen = 0; uint8_t *p = xjs_typed_data(vm, this_v, &blen);
    uint32_t off = argc > 0 ? (uint32_t)xjs_as_i32(argv[0]) : 0;
    bool le = argc > 1 && xjs_as_bool(argv[1]);
    uint32_t acc_sz = (op <= 1) ? 1u : (op <= 3) ? 2u : (op <= 6) ? 4u : 8u;
    if (!p || off + acc_sz > blen) return xjs_i32(0);
    switch (op) {
        case 0: return xjs_i32((int8_t)p[off]);
        case 1: return xjs_i32(p[off]);
        case 2: { uint16_t u = le ? (uint16_t)(p[off] | (p[off+1]<<8)) : (uint16_t)((p[off]<<8) | p[off+1]); return xjs_i32((int16_t)u); }
        case 3: { uint16_t u = le ? (uint16_t)(p[off] | (p[off+1]<<8)) : (uint16_t)((p[off]<<8) | p[off+1]); return xjs_i32((int32_t)u); }
        case 4: { uint32_t u = le ? (p[off]|(p[off+1]<<8)|(p[off+2]<<16)|(p[off+3]<<24)) : ((p[off]<<24)|(p[off+1]<<16)|(p[off+2]<<8)|p[off+3]); return xjs_i32((int32_t)u); }
        case 5: { uint32_t u = le ? (p[off]|(p[off+1]<<8)|(p[off+2]<<16)|(p[off+3]<<24)) : ((p[off]<<24)|(p[off+1]<<16)|(p[off+2]<<8)|p[off+3]); return xjs_f64((double)u); }
        case 6: { uint32_t u = le ? (p[off]|(p[off+1]<<8)|(p[off+2]<<16)|(p[off+3]<<24)) : ((p[off]<<24)|(p[off+1]<<16)|(p[off+2]<<8)|p[off+3]); float f; memcpy(&f, &u, 4); return xjs_f64((double)f); }
        case 7: { uint8_t b[8]; for (int i = 0; i < 8; i++) b[i] = le ? p[off+i] : p[off+7-i]; double d; memcpy(&d, b, 8); return xjs_f64(d); }
        default: return xjs_i32(0);
    }
}

static XjsVal fn_DataView_set(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int op = (int)(intptr_t)ud;
    size_t blen = 0; uint8_t *p = xjs_typed_data(vm, this_v, &blen);
    uint32_t off = argc > 0 ? (uint32_t)xjs_as_i32(argv[0]) : 0;
    XjsVal vv = argc > 1 ? argv[1] : xjs_i32(0);
    bool le = argc > 2 && xjs_as_bool(argv[2]);
    uint32_t acc_sz = (op <= 1) ? 1u : (op <= 3) ? 2u : (op <= 6) ? 4u : 8u;
    if (!p || off + acc_sz > blen) return xjs_undefined();
    switch (op) {
        case 0: case 1: p[off] = (uint8_t)xjs_as_i32(vv); break;
        case 2: case 3: { uint16_t u = (uint16_t)xjs_as_i32(vv); if (le) { p[off]=u&0xFF; p[off+1]=u>>8; } else { p[off]=u>>8; p[off+1]=u&0xFF; } break; }
        case 4: case 5: { uint32_t u = (uint32_t)xjs_as_f64(vv); if (le) { p[off]=u; p[off+1]=u>>8; p[off+2]=u>>16; p[off+3]=u>>24; } else { p[off]=u>>24; p[off+1]=u>>16; p[off+2]=u>>8; p[off+3]=u; } break; }
        case 6: { float f = (float)xjs_as_f64(vv); uint32_t u; memcpy(&u, &f, 4); if (le) { p[off]=u; p[off+1]=u>>8; p[off+2]=u>>16; p[off+3]=u>>24; } else { p[off]=u>>24; p[off+1]=u>>16; p[off+2]=u>>8; p[off+3]=u; } break; }
        case 7: { double d = xjs_as_f64(vv); uint8_t b[8]; memcpy(b, &d, 8); for (int i = 0; i < 8; i++) p[off+i] = le ? b[i] : b[7-i]; break; }
        default: break;
    }
    return xjs_undefined();
}

static XjsVal fn_TypedProto_slice(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    uint8_t kind = 0; uint32_t len = 0, blen = 0, boff = 0; XjsVal backing = xjs_undefined();
    uint8_t *sp = xjs_typed_info(vm, this_v, &kind, &len, &blen, &boff, &backing);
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
        else if (mode == 2 && !xjs_as_bool(r)) return xjs_bool(false);
        else if (mode == 3 && xjs_as_bool(r)) return xjs_bool(true);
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
    (void)ud;
    uint32_t len = 0;
    if (!xjs_typed_info(vm, this_v, NULL, &len, NULL, NULL, NULL)) return mk_str(vm, "");
    XjsVal arr = xjs_new_array(vm);
    for (uint32_t i = 0; i < len; i++) xjs_arr_push(vm, arr, xjs_obj_get_val(vm, this_v, xjs_i32((int32_t)i)));
    XjsVal jfn = xjs_obj_get(vm, arr, "join"), r = mk_str(vm, "");
    xjs_call(vm, jfn, arr, argc, argv, &r);
    return r;
}

void xjs_install_stdlib_extra(XjsVm *vm, XjsVal global_obj, XjsVal obj_proto) {
    (void)global_obj;

    XjsVal re_ctor = xjs_install_regexp_driver(vm, xjs_rx_default());
    xjs_set_proto(vm, xjs_class_get_proto(vm, re_ctor), obj_proto);
    xjs_set_global(vm, "RegExp", re_ctor);

    /* ArrayBuffer & SharedArrayBuffer */
    XjsVal ab_ctor = xjs_new_native_ctor(vm, fn_ArrayBuffer_ctor, NULL, "ArrayBuffer");
    XjsVal ab_proto = xjs_class_get_proto(vm, ab_ctor);
    xjs_set_proto(vm, ab_proto, obj_proto);
    def_fn(vm, ab_proto, "slice", fn_TypedProto_slice, NULL);
    def_fn(vm, ab_ctor, "isView", fn_ArrayBuffer_isView, NULL);
    xjs_set_global(vm, "ArrayBuffer", ab_ctor);
    xjs_set_global(vm, "SharedArrayBuffer", ab_ctor);

    /* Shared TypedArray + DataView prototype */
    XjsVal ta_proto = xjs_new_object_proto(vm, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_TYPED, ta_proto);
    def_fn(vm, ta_proto, "subarray", fn_TypedProto_subarray, NULL);
    def_fn(vm, ta_proto, "slice", fn_TypedProto_slice, NULL);
    def_fn(vm, ta_proto, "set", fn_TypedProto_set, NULL);
    def_fn(vm, ta_proto, "forEach", fn_TypedProto_forEach, (void *)0);
    def_fn(vm, ta_proto, "map", fn_TypedProto_forEach, (void *)1);
    def_fn(vm, ta_proto, "every", fn_TypedProto_forEach, (void *)2);
    def_fn(vm, ta_proto, "some", fn_TypedProto_forEach, (void *)3);
    def_fn(vm, ta_proto, "indexOf", fn_TypedProto_indexOf, (void *)0);
    def_fn(vm, ta_proto, "includes", fn_TypedProto_indexOf, (void *)1);
    def_fn(vm, ta_proto, "join", fn_TypedProto_join, NULL);
    xjs_obj_define_prop(vm, ta_proto, mk_str(vm, "values"), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_iterator_builtin(XJS_ITER_VALUES), xjs_undefined(), xjs_undefined());
    xjs_obj_define_prop(vm, ta_proto, mk_str(vm, "keys"), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_iterator_builtin(XJS_ITER_KEYS), xjs_undefined(), xjs_undefined());
    xjs_obj_define_prop(vm, ta_proto, mk_str(vm, "entries"), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_iterator_builtin(XJS_ITER_ENTRIES), xjs_undefined(), xjs_undefined());
    xjs_obj_define_prop(vm, ta_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_iterator_builtin(XJS_ITER_VALUES), xjs_undefined(), xjs_undefined());
    def_fn(vm, ta_proto, "getInt8", fn_DataView_get, (void *)0);
    def_fn(vm, ta_proto, "getUint8", fn_DataView_get, (void *)1);
    def_fn(vm, ta_proto, "getInt16", fn_DataView_get, (void *)2);
    def_fn(vm, ta_proto, "getUint16", fn_DataView_get, (void *)3);
    def_fn(vm, ta_proto, "getInt32", fn_DataView_get, (void *)4);
    def_fn(vm, ta_proto, "getUint32", fn_DataView_get, (void *)5);
    def_fn(vm, ta_proto, "getFloat32", fn_DataView_get, (void *)6);
    def_fn(vm, ta_proto, "getFloat64", fn_DataView_get, (void *)7);
    def_fn(vm, ta_proto, "setInt8", fn_DataView_set, (void *)0);
    def_fn(vm, ta_proto, "setUint8", fn_DataView_set, (void *)1);
    def_fn(vm, ta_proto, "setInt16", fn_DataView_set, (void *)2);
    def_fn(vm, ta_proto, "setUint16", fn_DataView_set, (void *)3);
    def_fn(vm, ta_proto, "setInt32", fn_DataView_set, (void *)4);
    def_fn(vm, ta_proto, "setUint32", fn_DataView_set, (void *)5);
    def_fn(vm, ta_proto, "setFloat32", fn_DataView_set, (void *)6);
    def_fn(vm, ta_proto, "setFloat64", fn_DataView_set, (void *)7);

    static const struct { const char *name; uint8_t kind; } ta_list[12] = {
        {"Uint8Array", 0}, {"Int32Array", 1}, {"Float32Array", 2}, {"Float64Array", 3},
        {"Uint32Array", 4}, {"Int8Array", 5}, {"Uint8ClampedArray", 6}, {"Int16Array", 7},
        {"Uint16Array", 8}, {"BigInt64Array", 9}, {"BigUint64Array", 10}, {"DataView", 11}
    };
    for (int i = 0; i < 12; i++) {
        XjsVal c = xjs_new_native_ctor(vm, fn_TypedArray_ctor, (void *)(uintptr_t)ta_list[i].kind, ta_list[i].name);
        xjs_class_set_proto(vm, c, ta_proto);
        xjs_obj_set(vm, c, "BYTES_PER_ELEMENT", xjs_i32((int32_t)kind_elem_size(ta_list[i].kind)));
        xjs_set_global(vm, ta_list[i].name, c);
    }
}
