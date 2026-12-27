/*
 * XJS Engine — ES2022+ Core Standard Library (`xjs_stdlib.c`)
 * projects/xjs/src/xjs_stdlib.c
 *
 * Installs Web-Platform-grade ES2022+ builtins onto any `XjsVm` using only
 * the public C11 `xjs.h` API.
 */
#include "xjs_stdlib.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

static void def_fn(XjsVm *vm, XjsVal obj, const char *name, XjsNativeFn fn, void *ud) {
    XjsVal fv = xjs_new_native_function(vm, fn, ud);
    XjsVal k = xjs_string(vm, name, strlen(name));
    xjs_obj_define_prop(vm, obj, k, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE, fv, xjs_undefined(), xjs_undefined());
}

static void def_val(XjsVm *vm, XjsVal obj, const char *name, XjsVal v, uint8_t flags) {
    XjsVal k = xjs_string(vm, name, strlen(name));
    xjs_obj_define_prop(vm, obj, k, flags, v, xjs_undefined(), xjs_undefined());
}

static void def_get(XjsVm *vm, XjsVal obj, const char *name, XjsNativeFn getter, void *ud) {
    XjsVal gv = xjs_new_native_function(vm, getter, ud);
    XjsVal k = xjs_string(vm, name, strlen(name));
    xjs_obj_define_prop(vm, obj, k, XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE, xjs_undefined(), gv, xjs_undefined());
}

static XjsVal mk_str(XjsVm *vm, const char *s) {
    return xjs_string(vm, s, strlen(s));
}

static XjsVal throw_te(XjsVm *vm, const char *msg) {
    xjs_throw(vm, xjs_new_error(vm, 1, msg));
    return xjs_undefined();
}

static XjsVal throw_re(XjsVm *vm, const char *msg) {
    xjs_throw(vm, xjs_new_error(vm, 2, msg));
    return xjs_undefined();
}

static bool is_callable(XjsVm *vm, XjsVal v) {
    if (xjs_is_function(v)) return true;
    if (xjs_is_object(v)) {
        uint8_t k = 0;
        if (xjs_obj_get_special(vm, v, &k, NULL, NULL, NULL, NULL) && (k == XJS_OBJ_BOUND_FN || k == XJS_OBJ_PROXY))
            return true;
    }
    return false;
}

static bool same_value(XjsVm *vm, XjsVal a, XjsVal b) {
    if (xjs_is_number(a) && xjs_is_number(b)) {
        double da = xjs_as_f64(a), db = xjs_as_f64(b);
        if (isnan(da) && isnan(db)) return true;
        if (da == 0.0 && db == 0.0) return signbit(da) == signbit(db);
        return da == db;
    }
    return xjs_strict_eq(vm, a, b);
}

/* ─── Object & Object.prototype ─────────────────────────────────────────── */

static XjsVal fn_Object_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc == 0 || xjs_is_undefined(argv[0]) || xjs_is_null(argv[0]))
        return xjs_new_object(vm);
    return argv[0];
}

static XjsVal fn_Object_create(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal proto = argc > 0 ? argv[0] : xjs_null();
    XjsVal obj = xjs_new_object_proto(vm, proto);
    if (argc > 1 && xjs_is_object(argv[1])) {
        XjsVal keys = xjs_obj_own_keys(vm, argv[1], 0, 1);
        uint32_t n = xjs_arr_len(vm, keys);
        for (uint32_t i = 0; i < n; i++) {
            XjsVal k = xjs_arr_get(vm, keys, i);
            XjsVal d = xjs_obj_get_val(vm, argv[1], k);
            XjsVal args[3] = { obj, k, d };
            XjsVal obj_ctor = xjs_get_global(vm, "Object");
            XjsVal dp = xjs_obj_get_val(vm, obj_ctor, mk_str(vm, "defineProperty"));
            XjsVal dummy;
            xjs_call(vm, dp, obj_ctor, 3, args, &dummy);
        }
    }
    return obj;
}

static XjsVal fn_Object_defineProperty(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 3) return throw_te(vm, "Object.defineProperty requires 3 arguments");
    XjsVal target = argv[0], key = argv[1], desc = argv[2];
    if (!xjs_is_object(target) && !xjs_is_function(target) && !xjs_is_array(target))
        return throw_te(vm, "Object.defineProperty called on non-object");
    if (!xjs_is_object(desc))
        return throw_te(vm, "Property description must be an object");

    uint8_t cur_flags = 0;
    XjsVal cur_val = xjs_undefined(), cur_get = xjs_undefined(), cur_set = xjs_undefined();
    bool exists = xjs_obj_get_desc(vm, target, key, &cur_flags, &cur_val, &cur_get, &cur_set);

    uint8_t flags = exists ? cur_flags : 0;
    XjsVal val = exists ? cur_val : xjs_undefined();
    XjsVal getter = exists ? cur_get : xjs_undefined();
    XjsVal setter = exists ? cur_set : xjs_undefined();

    XjsVal k_get = mk_str(vm, "get"), k_set = mk_str(vm, "set"), k_val = mk_str(vm, "value");
    XjsVal k_w = mk_str(vm, "writable"), k_e = mk_str(vm, "enumerable"), k_c = mk_str(vm, "configurable");
    bool has_get = xjs_obj_has(vm, desc, k_get);
    bool has_set = xjs_obj_has(vm, desc, k_set);
    bool has_val = xjs_obj_has(vm, desc, k_val);
    bool has_w   = xjs_obj_has(vm, desc, k_w);

    if (has_get || has_set) {
        flags |= XJS_PROP_ACCESSOR;
        flags &= (uint8_t)~XJS_PROP_WRITABLE;
        if (has_get) getter = xjs_obj_get_val(vm, desc, k_get);
        if (has_set) setter = xjs_obj_get_val(vm, desc, k_set);
    } else if (has_val || has_w) {
        flags &= (uint8_t)~XJS_PROP_ACCESSOR;
        if (has_val) val = xjs_obj_get_val(vm, desc, k_val);
        if (has_w) {
            if (xjs_as_bool(xjs_obj_get_val(vm, desc, k_w))) flags |= XJS_PROP_WRITABLE;
            else flags &= (uint8_t)~XJS_PROP_WRITABLE;
        }
    }
    if (xjs_obj_has(vm, desc, k_e)) {
        if (xjs_as_bool(xjs_obj_get_val(vm, desc, k_e))) flags |= XJS_PROP_ENUMERABLE;
        else flags &= (uint8_t)~XJS_PROP_ENUMERABLE;
    }
    if (xjs_obj_has(vm, desc, k_c)) {
        if (xjs_as_bool(xjs_obj_get_val(vm, desc, k_c))) flags |= XJS_PROP_CONFIGURABLE;
        else flags &= (uint8_t)~XJS_PROP_CONFIGURABLE;
    }
    xjs_obj_define_prop(vm, target, key, flags, val, getter, setter);
    return target;
}

static XjsVal fn_Object_defineProperties(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    if (argc < 2) return throw_te(vm, "Object.defineProperties requires 2 arguments");
    XjsVal keys = xjs_obj_own_keys(vm, argv[1], 0, 1);
    uint32_t n = xjs_arr_len(vm, keys);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal k = xjs_arr_get(vm, keys, i);
        XjsVal d = xjs_obj_get_val(vm, argv[1], k);
        XjsVal args[3] = { argv[0], k, d };
        fn_Object_defineProperty(vm, ud, this_v, 3, args);
    }
    return argv[0];
}

static XjsVal fn_Object_getOwnPropertyDescriptor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 2) return xjs_undefined();
    uint8_t flags = 0;
    XjsVal val = xjs_undefined(), getter = xjs_undefined(), setter = xjs_undefined();
    if (!xjs_obj_get_desc(vm, argv[0], argv[1], &flags, &val, &getter, &setter))
        return xjs_undefined();
    XjsVal d = xjs_new_object(vm);
    if (flags & XJS_PROP_ACCESSOR) {
        xjs_obj_set(vm, d, "get", getter);
        xjs_obj_set(vm, d, "set", setter);
    } else {
        xjs_obj_set(vm, d, "value", val);
        xjs_obj_set(vm, d, "writable", xjs_bool((flags & XJS_PROP_WRITABLE) != 0));
    }
    xjs_obj_set(vm, d, "enumerable", xjs_bool((flags & XJS_PROP_ENUMERABLE) != 0));
    xjs_obj_set(vm, d, "configurable", xjs_bool((flags & XJS_PROP_CONFIGURABLE) != 0));
    return d;
}

static XjsVal fn_Object_getOwnPropertyDescriptors(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    if (argc < 1) return xjs_new_object(vm);
    XjsVal out = xjs_new_object(vm);
    XjsVal keys = xjs_obj_own_keys(vm, argv[0], 1, 1);
    uint32_t n = xjs_arr_len(vm, keys);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal k = xjs_arr_get(vm, keys, i);
        XjsVal a[2] = { argv[0], k };
        XjsVal d = fn_Object_getOwnPropertyDescriptor(vm, ud, this_v, 2, a);
        if (!xjs_is_undefined(d)) xjs_obj_set_val(vm, out, k, d);
    }
    return out;
}

static XjsVal fn_Object_keys(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc > 0 ? xjs_obj_own_keys(vm, argv[0], 0, 0) : xjs_new_array(vm);
}

static XjsVal fn_Object_getOwnPropertyNames(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc > 0 ? xjs_obj_own_keys(vm, argv[0], 1, 0) : xjs_new_array(vm);
}

static XjsVal fn_Object_getOwnPropertySymbols(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc > 0 ? xjs_obj_own_keys(vm, argv[0], 1, 2) : xjs_new_array(vm);
}

static XjsVal fn_Object_values(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal out = xjs_new_array(vm);
    if (argc < 1) return out;
    XjsVal keys = xjs_obj_own_keys(vm, argv[0], 0, 0);
    uint32_t n = xjs_arr_len(vm, keys);
    for (uint32_t i = 0; i < n; i++) {
        xjs_arr_push(vm, out, xjs_obj_get_val(vm, argv[0], xjs_arr_get(vm, keys, i)));
    }
    return out;
}

static XjsVal fn_Object_entries(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal out = xjs_new_array(vm);
    if (argc < 1) return out;
    XjsVal keys = xjs_obj_own_keys(vm, argv[0], 0, 0);
    uint32_t n = xjs_arr_len(vm, keys);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal k = xjs_arr_get(vm, keys, i);
        XjsVal pair = xjs_new_array(vm);
        xjs_arr_push(vm, pair, k);
        xjs_arr_push(vm, pair, xjs_obj_get_val(vm, argv[0], k));
        xjs_arr_push(vm, out, pair);
    }
    return out;
}

static XjsVal fn_Object_fromEntries(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal out = xjs_new_object(vm);
    if (argc < 1 || !xjs_is_array(argv[0])) return out;
    uint32_t n = xjs_arr_len(vm, argv[0]);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal entry = xjs_arr_get(vm, argv[0], i);
        if (xjs_is_array(entry)) {
            xjs_obj_set_val(vm, out, xjs_arr_get(vm, entry, 0), xjs_arr_get(vm, entry, 1));
        }
    }
    return out;
}

static XjsVal fn_Object_assign(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1 || xjs_is_null(argv[0]) || xjs_is_undefined(argv[0]))
        return throw_te(vm, "Cannot convert undefined or null to object");
    XjsVal dst = argv[0];
    for (int s = 1; s < argc; s++) {
        if (xjs_is_null(argv[s]) || xjs_is_undefined(argv[s])) continue;
        XjsVal keys = xjs_obj_own_keys(vm, argv[s], 0, 1);
        uint32_t n = xjs_arr_len(vm, keys);
        for (uint32_t i = 0; i < n; i++) {
            XjsVal k = xjs_arr_get(vm, keys, i);
            xjs_obj_set_val(vm, dst, k, xjs_obj_get_val(vm, argv[s], k));
        }
    }
    return dst;
}

static XjsVal fn_Object_getPrototypeOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc > 0 ? xjs_get_proto(vm, argv[0]) : xjs_null();
}

static XjsVal fn_Object_setPrototypeOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 2) return throw_te(vm, "Object.setPrototypeOf requires 2 arguments");
    xjs_set_proto(vm, argv[0], argv[1]);
    return argv[0];
}

static XjsVal fn_Object_is(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(same_value(vm, argc > 0 ? argv[0] : xjs_undefined(), argc > 1 ? argv[1] : xjs_undefined()));
}

static XjsVal fn_Object_hasOwn(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 2) return xjs_bool(false);
    return xjs_bool(xjs_obj_has_own(vm, argv[0], argv[1]));
}

static XjsVal fn_Object_freeze(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc > 0) { xjs_obj_freeze(vm, argv[0]); return argv[0]; }
    return xjs_undefined();
}

static XjsVal fn_Object_preventExtensions(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc > 0) { xjs_obj_prevent_extensions(vm, argv[0]); return argv[0]; }
    return xjs_undefined();
}

static XjsVal fn_Object_isExtensible(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(argc > 0 && xjs_obj_is_extensible(vm, argv[0]));
}

static XjsVal fn_ObjProto_hasOwnProperty(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc < 1) return xjs_bool(false);
    return xjs_bool(xjs_obj_has_own(vm, this_v, argv[0]));
}

static XjsVal fn_ObjProto_isPrototypeOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc < 1 || !xjs_is_object(argv[0])) return xjs_bool(false);
    XjsVal cur = xjs_get_proto(vm, argv[0]);
    for (int g = 0; g < 64 && !xjs_is_null(cur) && !xjs_is_undefined(cur); g++) {
        if (xjs_strict_eq(vm, cur, this_v)) return xjs_bool(true);
        cur = xjs_get_proto(vm, cur);
    }
    return xjs_bool(false);
}

static XjsVal fn_ObjProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    if (xjs_is_undefined(this_v)) return mk_str(vm, "[object Undefined]");
    if (xjs_is_null(this_v)) return mk_str(vm, "[object Null]");
    if (xjs_is_array(this_v)) return mk_str(vm, "[object Array]");
    if (xjs_is_string(this_v)) return mk_str(vm, "[object String]");
    if (xjs_is_number(this_v)) return mk_str(vm, "[object Number]");
    if (xjs_is_bool(this_v)) return mk_str(vm, "[object Boolean]");
    if (xjs_is_function(this_v)) return mk_str(vm, "[object Function]");
    if (xjs_is_symbol(this_v)) return mk_str(vm, "[object Symbol]");
    if (xjs_is_promise(this_v)) return mk_str(vm, "[object Promise]");
    if (xjs_is_object(this_v)) {
        XjsVal tag = xjs_obj_get_val(vm, this_v, xjs_well_known_symbol(2));
        if (xjs_is_string(tag)) {
            size_t tl = 0;
            const char *ts = xjs_as_cstr(vm, tag, &tl);
            char buf[128];
            int n = snprintf(buf, sizeof(buf), "[object %.*s]", (int)(tl < 100 ? tl : 100), ts);
            return xjs_string(vm, buf, (size_t)n);
        }
        uint8_t sk = 0;
        if (xjs_obj_get_special(vm, this_v, &sk, NULL, NULL, NULL, NULL)) {
            if (sk == XJS_OBJ_MAP) return mk_str(vm, "[object Map]");
            if (sk == XJS_OBJ_SET) return mk_str(vm, "[object Set]");
            if (sk == XJS_OBJ_REGEX) return mk_str(vm, "[object RegExp]");
            if (sk == XJS_OBJ_DATE) return mk_str(vm, "[object Date]");
            if (sk == XJS_OBJ_WEAKMAP) return mk_str(vm, "[object WeakMap]");
            if (sk == XJS_OBJ_WEAKSET) return mk_str(vm, "[object WeakSet]");
            if (sk == XJS_OBJ_BOUND_FN) return mk_str(vm, "[object Function]");
        }
    }
    return mk_str(vm, "[object Object]");
}

static XjsVal fn_ObjProto_valueOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)argc; (void)argv;
    return this_v;
}

static XjsVal fn_ObjProto_propertyIsEnumerable(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc < 1) return xjs_bool(false);
    uint8_t flags = 0;
    if (!xjs_obj_get_desc(vm, this_v, argv[0], &flags, NULL, NULL, NULL)) return xjs_bool(false);
    return xjs_bool((flags & XJS_PROP_ENUMERABLE) != 0);
}

/* ─── Function & Function.prototype.{call, apply, bind} ─────────────────── */

static XjsVal fn_FuncProto_call(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal this_arg = argc > 0 ? argv[0] : xjs_undefined();
    XjsVal res = xjs_undefined();
    xjs_call(vm, this_v, this_arg, argc > 1 ? argc - 1 : 0, argc > 1 ? &argv[1] : NULL, &res);
    return res;
}

static XjsVal fn_FuncProto_apply(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal this_arg = argc > 0 ? argv[0] : xjs_undefined();
    XjsVal args_buf[32];
    int n = 0;
    if (argc > 1 && xjs_is_array(argv[1])) {
        uint32_t len = xjs_arr_len(vm, argv[1]);
        if (len > 32) len = 32;
        for (uint32_t i = 0; i < len; i++) args_buf[n++] = xjs_arr_get(vm, argv[1], i);
    }
    XjsVal res = xjs_undefined();
    xjs_call(vm, this_v, this_arg, n, args_buf, &res);
    return res;
}

static XjsVal fn_FuncProto_bind(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal bound_this = argc > 0 ? argv[0] : xjs_undefined();
    XjsVal bound_args = xjs_new_array(vm);
    for (int i = 1; i < argc; i++) xjs_arr_push(vm, bound_args, argv[i]);
    XjsVal bf = xjs_new_object(vm);
    xjs_obj_set_special(vm, bf, XJS_OBJ_BOUND_FN, this_v, bound_this, bound_args, 0.0);
    return bf;
}

static XjsVal fn_Function_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    /* new Function(p1, p2, ..., body) -> compile "(function(p1, p2){ body })" */
    size_t cap = 128;
    for (int i = 0; i < argc; i++) {
        size_t l = 0; XjsVal sv = xjs_to_string(vm, argv[i]);
        xjs_as_cstr(vm, sv, &l); cap += l + 4;
    }
    char *buf = (char *)malloc(cap);
    if (!buf) return xjs_undefined();
    size_t pos = 0;
    memcpy(buf + pos, "(function(", 10); pos += 10;
    for (int i = 0; i < argc - 1; i++) {
        if (i > 0) buf[pos++] = ',';
        size_t l = 0; XjsVal sv = xjs_to_string(vm, argv[i]);
        const char *s = xjs_as_cstr(vm, sv, &l);
        if (s && l) { memcpy(buf + pos, s, l); pos += l; }
    }
    memcpy(buf + pos, "){\n", 3); pos += 3;
    if (argc > 0) {
        size_t l = 0; XjsVal sv = xjs_to_string(vm, argv[argc - 1]);
        const char *s = xjs_as_cstr(vm, sv, &l);
        if (s && l) { memcpy(buf + pos, s, l); pos += l; }
    }
    memcpy(buf + pos, "\n})", 3); pos += 3;
    buf[pos] = '\0';
    XjsVal out = xjs_undefined();
    XjsStatus st = xjs_eval(vm, buf, pos, &out);
    free(buf);
    if (st == XJS_ERR_SYNTAX) return throw_te(vm, xjs_last_error_msg(vm));
    return out;
}

static XjsVal fn_eval(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1) return xjs_undefined();
    if (!xjs_is_string(argv[0])) return argv[0];
    size_t len = 0;
    const char *s = xjs_as_cstr(vm, argv[0], &len);
    XjsVal out = xjs_undefined();
    XjsStatus st = xjs_eval(vm, s, len, &out);
    if (st == XJS_ERR_SYNTAX) return throw_te(vm, xjs_last_error_msg(vm));
    return out;
}

/* ─── Symbol ────────────────────────────────────────────────────────────── */

static XjsVal fn_Symbol_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal desc = (argc > 0 && !xjs_is_undefined(argv[0])) ? xjs_to_string(vm, argv[0]) : xjs_undefined();
    return xjs_new_symbol(vm, desc, false);
}

static XjsVal fn_Symbol_for(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal key = argc > 0 ? xjs_to_string(vm, argv[0]) : mk_str(vm, "undefined");
    return xjs_new_symbol(vm, key, true);
}

static XjsVal fn_Symbol_keyFor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1 || !xjs_is_symbol(argv[0])) return throw_te(vm, "Symbol.keyFor requires a symbol");
    return xjs_symbol_desc(vm, argv[0]);
}

/* ─── Proxy & Reflect ───────────────────────────────────────────────────── */

static XjsVal fn_Proxy_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 2 || (!xjs_is_object(argv[0]) && !xjs_is_function(argv[0]) && !xjs_is_array(argv[0])) || !xjs_is_object(argv[1]))
        return throw_te(vm, "Cannot create proxy with a non-object as target or handler");
    XjsVal p = xjs_new_object(vm);
    xjs_obj_set_special(vm, p, XJS_OBJ_PROXY, argv[0], argv[1], xjs_undefined(), 0.0);
    return p;
}

static XjsVal fn_Reflect_get(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc >= 2 ? xjs_obj_get_val(vm, argv[0], argv[1]) : xjs_undefined();
}
static XjsVal fn_Reflect_set(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 3) return xjs_bool(false);
    return xjs_bool(xjs_obj_set_val(vm, argv[0], argv[1], argv[2]));
}
static XjsVal fn_Reflect_has(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(argc >= 2 && xjs_obj_has(vm, argv[0], argv[1]));
}
static XjsVal fn_Reflect_deleteProperty(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(argc >= 2 && xjs_obj_delete(vm, argv[0], argv[1]));
}
static XjsVal fn_Reflect_ownKeys(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc >= 1 ? xjs_obj_own_keys(vm, argv[0], 1, 1) : xjs_new_array(vm);
}
static XjsVal fn_Reflect_apply(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 3) return throw_te(vm, "Reflect.apply requires 3 arguments");
    XjsVal a[2] = { argv[1], argv[2] };
    return fn_FuncProto_apply(vm, ud, argv[0], 2, a);
}
static XjsVal fn_Reflect_construct(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 2) return throw_te(vm, "Reflect.construct requires 2 arguments");
    XjsVal args_buf[32]; int n = 0;
    if (xjs_is_array(argv[1])) {
        uint32_t len = xjs_arr_len(vm, argv[1]);
        if (len > 32) len = 32;
        for (uint32_t i = 0; i < len; i++) args_buf[n++] = xjs_arr_get(vm, argv[1], i);
    }
    XjsVal res = xjs_undefined();
    xjs_construct(vm, argv[0], n, args_buf, &res);
    if (argc >= 3 && xjs_is_object(res)) {
        XjsVal np = xjs_obj_get_val(vm, argv[2], mk_str(vm, "prototype"));
        if (xjs_is_object(np)) xjs_set_proto(vm, res, np);
    }
    return res;
}
static XjsVal fn_Reflect_defineProperty(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    fn_Object_defineProperty(vm, ud, this_v, argc, argv);
    if (xjs_has_exception(vm)) { xjs_clear_exception(vm); return xjs_bool(false); }
    return xjs_bool(true);
}

/* ─── Array & Array.prototype ───────────────────────────────────────────── */

static XjsVal fn_Array_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal a = xjs_new_array(vm);
    if (argc == 1 && xjs_is_number(argv[0])) {
        int32_t n = xjs_as_i32(argv[0]);
        if (n < 0) return throw_re(vm, "Invalid array length");
        xjs_arr_set_len(vm, a, (uint32_t)n);
        return a;
    }
    for (int i = 0; i < argc; i++) xjs_arr_push(vm, a, argv[i]);
    return a;
}

static XjsVal fn_Array_isArray(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v;
    return xjs_bool(argc > 0 && xjs_is_array(argv[0]));
}

static XjsVal fn_Array_from(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal out = xjs_new_array(vm);
    if (argc < 1) return out;
    XjsVal src = argv[0];
    XjsVal map_fn = (argc > 1 && is_callable(vm, argv[1])) ? argv[1] : xjs_undefined();
    XjsVal map_this = argc > 2 ? argv[2] : xjs_undefined();
    if (xjs_is_array(src)) {
        uint32_t n = xjs_arr_len(vm, src);
        for (uint32_t i = 0; i < n; i++) {
            XjsVal v = xjs_arr_get(vm, src, i);
            if (!xjs_is_undefined(map_fn)) {
                XjsVal a[2] = { v, xjs_i32((int32_t)i) };
                xjs_call(vm, map_fn, map_this, 2, a, &v);
            }
            xjs_arr_push(vm, out, v);
        }
    } else if (xjs_is_string(src)) {
        size_t sl = 0; const char *s = xjs_as_cstr(vm, src, &sl);
        for (size_t i = 0; i < sl; i++) {
            XjsVal v = xjs_string(vm, s + i, 1);
            if (!xjs_is_undefined(map_fn)) {
                XjsVal a[2] = { v, xjs_i32((int32_t)i) };
                xjs_call(vm, map_fn, map_this, 2, a, &v);
            }
            xjs_arr_push(vm, out, v);
        }
    } else if (xjs_is_typed_array(src)) {
        uint32_t len = 0;
        xjs_typed_info(vm, src, NULL, &len, NULL, NULL, NULL);
        for (uint32_t i = 0; i < len; i++) {
            XjsVal v = xjs_obj_get_val(vm, src, xjs_i32((int32_t)i));
            if (!xjs_is_undefined(map_fn)) {
                XjsVal a[2] = { v, xjs_i32((int32_t)i) };
                xjs_call(vm, map_fn, map_this, 2, a, &v);
            }
            xjs_arr_push(vm, out, v);
        }
    } else if (xjs_is_object(src)) {
        uint8_t sk = 0;
        XjsVal iter_fn = xjs_obj_get_val(vm, src, xjs_well_known_symbol(0));
        if (xjs_obj_get_special(vm, src, &sk, NULL, NULL, NULL, NULL) && (sk == XJS_OBJ_MAP || sk == XJS_OBJ_SET)) {
            XjsVal ent = xjs_map_entries_arr(vm, src);
            uint32_t n = xjs_arr_len(vm, ent);
            for (uint32_t i = 0; i < n; i++) {
                XjsVal v = xjs_arr_get(vm, ent, i);
                if (!xjs_is_undefined(map_fn)) {
                    XjsVal a[2] = { v, xjs_i32((int32_t)i) };
                    xjs_call(vm, map_fn, map_this, 2, a, &v);
                }
                xjs_arr_push(vm, out, v);
            }
        } else if (is_callable(vm, iter_fn)) {
            XjsVal iter_obj = xjs_undefined();
            if (xjs_call(vm, iter_fn, src, 0, NULL, &iter_obj) == XJS_OK && xjs_is_object(iter_obj)) {
                XjsVal next_fn = xjs_obj_get(vm, iter_obj, "next");
                for (int32_t idx = 0; is_callable(vm, next_fn) && idx < 100000; idx++) {
                    XjsVal step = xjs_undefined();
                    if (xjs_call(vm, next_fn, iter_obj, 0, NULL, &step) != XJS_OK || !xjs_is_object(step)) break;
                    if (xjs_as_bool(xjs_obj_get(vm, step, "done"))) break;
                    XjsVal v = xjs_obj_get(vm, step, "value");
                    if (!xjs_is_undefined(map_fn)) {
                        XjsVal a[2] = { v, xjs_i32(idx) };
                        xjs_call(vm, map_fn, map_this, 2, a, &v);
                        if (xjs_has_exception(vm)) return out;
                    }
                    xjs_arr_push(vm, out, v);
                }
            }
        } else {
            XjsVal lv = xjs_obj_get_val(vm, src, mk_str(vm, "length"));
            int32_t n = xjs_is_number(lv) ? xjs_as_i32(lv) : 0;
            for (int32_t i = 0; i < n; i++) {
                XjsVal v = xjs_obj_get_val(vm, src, xjs_i32(i));
                if (!xjs_is_undefined(map_fn)) {
                    XjsVal a[2] = { v, xjs_i32(i) };
                    xjs_call(vm, map_fn, map_this, 2, a, &v);
                }
                xjs_arr_push(vm, out, v);
            }
        }
    }
    return out;
}

static XjsVal fn_Array_of(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal out = xjs_new_array(vm);
    for (int i = 0; i < argc; i++) xjs_arr_push(vm, out, argv[i]);
    return out;
}

static XjsVal fn_ArrProto_shift(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    if (!xjs_is_array(this_v)) return xjs_undefined();
    uint32_t n = xjs_arr_len(vm, this_v);
    if (n == 0) return xjs_undefined();
    XjsVal first = xjs_arr_get(vm, this_v, 0);
    for (uint32_t i = 1; i < n; i++) xjs_arr_set(vm, this_v, i - 1, xjs_arr_get(vm, this_v, i));
    xjs_arr_set_len(vm, this_v, n - 1);
    return first;
}

static XjsVal fn_ArrProto_unshift(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (!xjs_is_array(this_v)) return xjs_i32(0);
    uint32_t n = xjs_arr_len(vm, this_v);
    uint32_t add = (uint32_t)argc;
    xjs_arr_set_len(vm, this_v, n + add);
    for (uint32_t i = n; i > 0; i--) xjs_arr_set(vm, this_v, i - 1 + add, xjs_arr_get(vm, this_v, i - 1));
    for (int i = 0; i < argc; i++) xjs_arr_set(vm, this_v, (uint32_t)i, argv[i]);
    return xjs_i32((int32_t)(n + add));
}

static XjsVal fn_ArrProto_splice(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal removed = xjs_new_array(vm);
    if (!xjs_is_array(this_v) || argc == 0) return removed;
    int32_t n = (int32_t)xjs_arr_len(vm, this_v);
    int32_t start = xjs_as_i32(argv[0]);
    if (start < 0) { start = n + start; if (start < 0) start = 0; }
    if (start > n) start = n;
    int32_t del = argc >= 2 ? xjs_as_i32(argv[1]) : (n - start);
    if (del < 0) del = 0;
    if (del > n - start) del = n - start;
    int32_t ins = argc > 2 ? argc - 2 : 0;
    for (int32_t i = 0; i < del; i++) xjs_arr_push(vm, removed, xjs_arr_get(vm, this_v, (uint32_t)(start + i)));
    int32_t tail = n - start - del;
    int32_t new_n = n - del + ins;
    if (ins > del) {
        xjs_arr_set_len(vm, this_v, (uint32_t)new_n);
        for (int32_t i = tail - 1; i >= 0; i--)
            xjs_arr_set(vm, this_v, (uint32_t)(start + ins + i), xjs_arr_get(vm, this_v, (uint32_t)(start + del + i)));
    } else if (ins < del) {
        for (int32_t i = 0; i < tail; i++)
            xjs_arr_set(vm, this_v, (uint32_t)(start + ins + i), xjs_arr_get(vm, this_v, (uint32_t)(start + del + i)));
        xjs_arr_set_len(vm, this_v, (uint32_t)new_n);
    }
    for (int32_t i = 0; i < ins; i++) xjs_arr_set(vm, this_v, (uint32_t)(start + i), argv[2 + i]);
    return removed;
}

static XjsVal fn_ArrProto_concat(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal out = xjs_new_array(vm);
    if (xjs_is_array(this_v)) {
        uint32_t n = xjs_arr_len(vm, this_v);
        for (uint32_t i = 0; i < n; i++) xjs_arr_push(vm, out, xjs_arr_get(vm, this_v, i));
    } else { xjs_arr_push(vm, out, this_v); }
    for (int a = 0; a < argc; a++) {
        if (xjs_is_array(argv[a])) {
            uint32_t n = xjs_arr_len(vm, argv[a]);
            for (uint32_t i = 0; i < n; i++) xjs_arr_push(vm, out, xjs_arr_get(vm, argv[a], i));
        } else { xjs_arr_push(vm, out, argv[a]); }
    }
    return out;
}

static XjsVal fn_ArrProto_reverse(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    if (!xjs_is_array(this_v)) return this_v;
    uint32_t n = xjs_arr_len(vm, this_v);
    for (uint32_t i = 0; i < n / 2; i++) {
        XjsVal tmp = xjs_arr_get(vm, this_v, i);
        xjs_arr_set(vm, this_v, i, xjs_arr_get(vm, this_v, n - 1 - i));
        xjs_arr_set(vm, this_v, n - 1 - i, tmp);
    }
    return this_v;
}

static XjsVal fn_ArrProto_sort(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (!xjs_is_array(this_v)) return this_v;
    uint32_t n = xjs_arr_len(vm, this_v);
    XjsVal cmp = (argc > 0 && is_callable(vm, argv[0])) ? argv[0] : xjs_undefined();
    for (uint32_t i = 1; i < n; i++) {
        XjsVal key = xjs_arr_get(vm, this_v, i);
        int32_t j = (int32_t)i - 1;
        while (j >= 0) {
            XjsVal aj = xjs_arr_get(vm, this_v, (uint32_t)j);
            double c = 0.0;
            if (!xjs_is_undefined(cmp)) {
                XjsVal args[2] = { aj, key }, r = xjs_i32(0);
                xjs_call(vm, cmp, xjs_undefined(), 2, args, &r);
                c = xjs_as_f64(r);
            } else {
                XjsVal s1 = xjs_to_string(vm, aj), s2 = xjs_to_string(vm, key);
                size_t l1 = 0, l2 = 0;
                const char *p1 = xjs_as_cstr(vm, s1, &l1), *p2 = xjs_as_cstr(vm, s2, &l2);
                c = (double)strcmp(p1 ? p1 : "", p2 ? p2 : "");
            }
            if (c > 0.0) { xjs_arr_set(vm, this_v, (uint32_t)(j + 1), aj); j--; }
            else break;
        }
        xjs_arr_set(vm, this_v, (uint32_t)(j + 1), key);
    }
    return this_v;
}

static XjsVal fn_ArrProto_find_impl(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int mode = (int)(intptr_t)ud; /* 0=find, 1=findIndex, 2=some, 3=every */
    if (!xjs_is_array(this_v) || argc < 1)
        return mode == 1 ? xjs_i32(-1) : (mode == 2 ? xjs_bool(false) : (mode == 3 ? xjs_bool(true) : xjs_undefined()));
    XjsVal fn = argv[0], this_arg = argc > 1 ? argv[1] : xjs_undefined();
    uint32_t n = xjs_arr_len(vm, this_v);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal el = xjs_arr_get(vm, this_v, i);
        XjsVal a[3] = { el, xjs_i32((int32_t)i), this_v }, r = xjs_bool(false);
        xjs_call(vm, fn, this_arg, 3, a, &r);
        if (xjs_has_exception(vm)) return xjs_undefined();
        bool ok = xjs_as_bool(r);
        if (mode == 0 && ok) return el;
        if (mode == 1 && ok) return xjs_i32((int32_t)i);
        if (mode == 2 && ok) return xjs_bool(true);
        if (mode == 3 && !ok) return xjs_bool(false);
    }
    if (mode == 1) return xjs_i32(-1);
    if (mode == 2) return xjs_bool(false);
    if (mode == 3) return xjs_bool(true);
    return xjs_undefined();
}

static XjsVal fn_ArrProto_lastIndexOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (!xjs_is_array(this_v) || argc < 1) return xjs_i32(-1);
    int32_t n = (int32_t)xjs_arr_len(vm, this_v);
    if (n == 0) return xjs_i32(-1);
    int32_t from = argc > 1 ? xjs_as_i32(argv[1]) : n - 1;
    if (from < 0) from = n + from;
    if (from >= n) from = n - 1;
    for (int32_t i = from; i >= 0; i--) {
        if (xjs_strict_eq(vm, xjs_arr_get(vm, this_v, (uint32_t)i), argv[0])) return xjs_i32(i);
    }
    return xjs_i32(-1);
}

static XjsVal fn_ArrProto_at(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (!xjs_is_array(this_v) || argc < 1) return xjs_undefined();
    int32_t n = (int32_t)xjs_arr_len(vm, this_v);
    int32_t i = xjs_as_i32(argv[0]);
    if (i < 0) i += n;
    return (i >= 0 && i < n) ? xjs_arr_get(vm, this_v, (uint32_t)i) : xjs_undefined();
}

static void arr_flat_rec(XjsVm *vm, XjsVal dst, XjsVal src, int depth) {
    uint32_t n = xjs_arr_len(vm, src);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal el = xjs_arr_get(vm, src, i);
        if (depth > 0 && xjs_is_array(el)) arr_flat_rec(vm, dst, el, depth - 1);
        else xjs_arr_push(vm, dst, el);
    }
}

static XjsVal fn_ArrProto_flat(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal out = xjs_new_array(vm);
    if (!xjs_is_array(this_v)) return out;
    int depth = argc > 0 ? xjs_as_i32(argv[0]) : 1;
    arr_flat_rec(vm, out, this_v, depth);
    return out;
}

static XjsVal fn_ArrProto_flatMap(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal out = xjs_new_array(vm);
    if (!xjs_is_array(this_v) || argc < 1) return out;
    XjsVal fn = argv[0], this_arg = argc > 1 ? argv[1] : xjs_undefined();
    uint32_t n = xjs_arr_len(vm, this_v);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal a[3] = { xjs_arr_get(vm, this_v, i), xjs_i32((int32_t)i), this_v }, r = xjs_undefined();
        xjs_call(vm, fn, this_arg, 3, a, &r);
        if (xjs_is_array(r)) {
            uint32_t m = xjs_arr_len(vm, r);
            for (uint32_t j = 0; j < m; j++) xjs_arr_push(vm, out, xjs_arr_get(vm, r, j));
        } else { xjs_arr_push(vm, out, r); }
    }
    return out;
}

static XjsVal fn_ArrProto_reduceRight(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (!xjs_is_array(this_v) || argc < 1) return xjs_undefined();
    int32_t n = (int32_t)xjs_arr_len(vm, this_v);
    int32_t i = n - 1;
    XjsVal acc = argc >= 2 ? argv[1] : (n > 0 ? xjs_arr_get(vm, this_v, (uint32_t)(i--)) : xjs_undefined());
    for (; i >= 0; i--) {
        XjsVal a[4] = { acc, xjs_arr_get(vm, this_v, (uint32_t)i), xjs_i32(i), this_v };
        xjs_call(vm, argv[0], xjs_undefined(), 4, a, &acc);
    }
    return acc;
}

static XjsVal fn_ArrProto_push(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (xjs_is_array(this_v)) {
        for (int i = 0; i < argc; i++) xjs_arr_push(vm, this_v, argv[i]);
        return xjs_i32((int32_t)xjs_arr_len(vm, this_v));
    }
    int32_t n = xjs_as_i32(xjs_obj_get(vm, this_v, "length"));
    if (n < 0) n = 0;
    for (int i = 0; i < argc; i++) xjs_obj_set_val(vm, this_v, xjs_i32(n++), argv[i]);
    xjs_obj_set(vm, this_v, "length", xjs_i32(n));
    return xjs_i32(n);
}

static XjsVal fn_ArrProto_pop(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    if (!xjs_is_array(this_v)) return xjs_undefined();
    uint32_t n = xjs_arr_len(vm, this_v);
    if (n == 0) return xjs_undefined();
    XjsVal v = xjs_arr_get(vm, this_v, n - 1);
    xjs_arr_set_len(vm, this_v, n - 1);
    return v;
}

static XjsVal fn_ArrProto_slice(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal out = xjs_new_array(vm);
    int32_t n = xjs_is_array(this_v) ? (int32_t)xjs_arr_len(vm, this_v)
                                     : xjs_as_i32(xjs_obj_get(vm, this_v, "length"));
    if (n < 0) n = 0;
    int32_t s = argc > 0 && !xjs_is_undefined(argv[0]) ? xjs_as_i32(argv[0]) : 0;
    int32_t e = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : n;
    if (s < 0) { s += n; if (s < 0) s = 0; } if (s > n) s = n;
    if (e < 0) { e += n; if (e < 0) e = 0; } if (e > n) e = n;
    for (int32_t i = s; i < e; i++) {
        XjsVal v = xjs_is_array(this_v) ? xjs_arr_get(vm, this_v, (uint32_t)i)
                                        : xjs_obj_get_val(vm, this_v, xjs_i32(i));
        xjs_arr_push(vm, out, v);
    }
    return out;
}

static XjsVal fn_ArrProto_join(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sep_v = (argc > 0 && !xjs_is_undefined(argv[0])) ? xjs_to_string(vm, argv[0]) : mk_str(vm, ",");
    size_t sl = 0; const char *sep = xjs_as_cstr(vm, sep_v, &sl);
    uint32_t n = xjs_is_array(this_v) ? xjs_arr_len(vm, this_v)
                                      : (uint32_t)(xjs_as_i32(xjs_obj_get(vm, this_v, "length")) > 0 ? xjs_as_i32(xjs_obj_get(vm, this_v, "length")) : 0);
    size_t cap = 64, pos = 0;
    char *buf = (char *)malloc(cap);
    for (uint32_t i = 0; i < n; i++) {
        if (i > 0 && sl > 0) {
            while (pos + sl + 16 > cap) { cap *= 2; buf = (char *)realloc(buf, cap); }
            memcpy(buf + pos, sep, sl); pos += sl;
        }
        XjsVal el = xjs_is_array(this_v) ? xjs_arr_get(vm, this_v, i) : xjs_obj_get_val(vm, this_v, xjs_i32((int32_t)i));
        if (!xjs_is_null(el) && !xjs_is_undefined(el)) {
            XjsVal es = xjs_to_string(vm, el);
            size_t el_len = 0; const char *ep = xjs_as_cstr(vm, es, &el_len);
            while (pos + el_len + 16 > cap) { cap *= 2; buf = (char *)realloc(buf, cap); }
            if (ep && el_len) { memcpy(buf + pos, ep, el_len); pos += el_len; }
        }
    }
    XjsVal res = xjs_string(vm, buf, pos);
    free(buf);
    return res;
}

static XjsVal fn_ArrProto_indexOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int is_inc = (int)(intptr_t)ud;
    if (!xjs_is_array(this_v) || argc < 1) return is_inc ? xjs_bool(false) : xjs_i32(-1);
    int32_t n = (int32_t)xjs_arr_len(vm, this_v);
    int32_t from = argc > 1 ? xjs_as_i32(argv[1]) : 0;
    if (from < 0) { from += n; if (from < 0) from = 0; }
    for (int32_t i = from; i < n; i++) {
        XjsVal el = xjs_arr_get(vm, this_v, (uint32_t)i);
        bool eq = is_inc ? same_value(vm, el, argv[0]) || (xjs_is_number(el) && xjs_is_number(argv[0]) && xjs_as_f64(el) == 0.0 && xjs_as_f64(argv[0]) == 0.0)
                         : xjs_strict_eq(vm, el, argv[0]);
        if (eq) return is_inc ? xjs_bool(true) : xjs_i32(i);
    }
    return is_inc ? xjs_bool(false) : xjs_i32(-1);
}

static XjsVal fn_ArrProto_iter_cb(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int mode = (int)(intptr_t)ud; /* 0=forEach, 1=map, 2=filter */
    if (!xjs_is_array(this_v) || argc < 1) return mode == 0 ? xjs_undefined() : xjs_new_array(vm);
    XjsVal fn = argv[0], targ = argc > 1 ? argv[1] : xjs_undefined();
    uint32_t n = xjs_arr_len(vm, this_v);
    XjsVal out = mode == 0 ? xjs_undefined() : xjs_new_array(vm);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal el = xjs_arr_get(vm, this_v, i);
        XjsVal a[3] = { el, xjs_i32((int32_t)i), this_v }, r = xjs_undefined();
        xjs_call(vm, fn, targ, 3, a, &r);
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (mode == 1) xjs_arr_push(vm, out, r);
        else if (mode == 2 && xjs_as_bool(r)) xjs_arr_push(vm, out, el);
    }
    return out;
}

static XjsVal fn_ArrProto_reduce(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (!xjs_is_array(this_v) || argc < 1) return xjs_undefined();
    uint32_t n = xjs_arr_len(vm, this_v), i = 0;
    XjsVal acc = argc >= 2 ? argv[1] : (n > 0 ? xjs_arr_get(vm, this_v, i++) : xjs_undefined());
    for (; i < n; i++) {
        XjsVal a[4] = { acc, xjs_arr_get(vm, this_v, i), xjs_i32((int32_t)i), this_v };
        xjs_call(vm, argv[0], xjs_undefined(), 4, a, &acc);
        if (xjs_has_exception(vm)) return xjs_undefined();
    }
    return acc;
}

static XjsVal fn_ArrProto_fill(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (!xjs_is_array(this_v)) return this_v;
    int32_t n = (int32_t)xjs_arr_len(vm, this_v);
    XjsVal v = argc > 0 ? argv[0] : xjs_undefined();
    int32_t s = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : 0;
    int32_t e = argc > 2 && !xjs_is_undefined(argv[2]) ? xjs_as_i32(argv[2]) : n;
    if (s < 0) { s += n; if (s < 0) s = 0; } if (s > n) s = n;
    if (e < 0) { e += n; if (e < 0) e = 0; } if (e > n) e = n;
    for (int32_t i = s; i < e; i++) xjs_arr_set(vm, this_v, (uint32_t)i, v);
    return this_v;
}

static XjsVal fn_ArrProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    return fn_ArrProto_join(vm, NULL, this_v, 0, NULL);
}

/* Generic array iterator helper */
static XjsVal fn_iter_next(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal arr = xjs_obj_get(vm, this_v, "__a");
    int32_t idx = xjs_as_i32(xjs_obj_get(vm, this_v, "__i"));
    int32_t mode = xjs_as_i32(xjs_obj_get(vm, this_v, "__m"));
    uint32_t n = xjs_is_array(arr) ? xjs_arr_len(vm, arr) : 0;
    XjsVal r = xjs_new_object(vm);
    if ((uint32_t)idx >= n) {
        xjs_obj_set(vm, r, "value", xjs_undefined());
        xjs_obj_set(vm, r, "done", xjs_bool(true));
        return r;
    }
    xjs_obj_set(vm, this_v, "__i", xjs_i32(idx + 1));
    XjsVal v = xjs_arr_get(vm, arr, (uint32_t)idx);
    if (mode == 1) v = xjs_i32(idx);
    else if (mode == 2) {
        XjsVal pair = xjs_new_array(vm);
        xjs_arr_push(vm, pair, xjs_i32(idx));
        xjs_arr_push(vm, pair, v);
        v = pair;
    }
    xjs_obj_set(vm, r, "value", v);
    xjs_obj_set(vm, r, "done", xjs_bool(false));
    return r;
}

static XjsVal fn_iter_self(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)argc; (void)argv; return this_v;
}

static XjsVal make_array_iterator(XjsVm *vm, XjsVal arr, int mode) {
    XjsVal it = xjs_new_object(vm);
    xjs_obj_set(vm, it, "__a", arr);
    xjs_obj_set(vm, it, "__i", xjs_i32(0));
    xjs_obj_set(vm, it, "__m", xjs_i32(mode));
    def_fn(vm, it, "next", fn_iter_next, NULL);
    xjs_obj_define_prop(vm, it, xjs_well_known_symbol(0), XJS_PROP_DEFAULT,
                        xjs_new_native_function(vm, fn_iter_self, NULL), xjs_undefined(), xjs_undefined());
    return it;
}

static XjsVal fn_ArrProto_iter(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    return make_array_iterator(vm, this_v, (int)(intptr_t)ud);
}

/* ─── String & String.prototype ─────────────────────────────────────────── */

static XjsVal fn_BoxedPrim_valueOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal pv = xjs_obj_get(vm, this_v, "__prim");
    return xjs_is_undefined(pv) ? this_v : pv;
}

static XjsVal fn_String_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv;
    if (argc == 0) sv = mk_str(vm, "");
    else if (xjs_is_symbol(argv[0])) {
        XjsVal d = xjs_symbol_desc(vm, argv[0]);
        size_t dl = 0; const char *ds = xjs_is_string(d) ? xjs_as_cstr(vm, d, &dl) : "";
        char buf[128]; int n = snprintf(buf, sizeof(buf), "Symbol(%.*s)", (int)(dl < 100 ? dl : 100), ds ? ds : "");
        sv = xjs_string(vm, buf, (size_t)n);
    } else {
        sv = xjs_to_string(vm, argv[0]);
    }
    if (!xjs_is_undefined(xjs_get_new_target(vm)) && xjs_is_object(this_v)) {
        xjs_obj_set(vm, this_v, "__prim", sv);
        size_t sl = 0; xjs_as_cstr(vm, sv, &sl);
        xjs_obj_set(vm, this_v, "length", xjs_i32((int32_t)sl));
        def_fn(vm, this_v, "toString", fn_BoxedPrim_valueOf, NULL);
        def_fn(vm, this_v, "valueOf", fn_BoxedPrim_valueOf, NULL);
        return this_v;
    }
    return sv;
}

static XjsVal fn_String_fromCharCode(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    char *buf = (char *)malloc((size_t)argc * 4 + 4);
    size_t pos = 0;
    for (int i = 0; i < argc; i++) {
        uint32_t cp = (uint32_t)xjs_as_i32(argv[i]) & 0xFFFFu;
        if (cp < 0x80) buf[pos++] = (char)cp;
        else if (cp < 0x800) { buf[pos++] = (char)(0xC0 | (cp >> 6)); buf[pos++] = (char)(0x80 | (cp & 0x3F)); }
        else { buf[pos++] = (char)(0xE0 | (cp >> 12)); buf[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F)); buf[pos++] = (char)(0x80 | (cp & 0x3F)); }
    }
    XjsVal out = xjs_string(vm, buf, pos);
    free(buf);
    return out;
}

static XjsVal fn_String_fromCodePoint(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    char *buf = (char *)malloc((size_t)argc * 4 + 4);
    size_t pos = 0;
    for (int i = 0; i < argc; i++) {
        int32_t cp = xjs_as_i32(argv[i]);
        if (cp < 0 || cp > 0x10FFFF) { free(buf); return throw_re(vm, "Invalid code point"); }
        if (cp < 0x80) buf[pos++] = (char)cp;
        else if (cp < 0x800) { buf[pos++] = (char)(0xC0 | (cp >> 6)); buf[pos++] = (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { buf[pos++] = (char)(0xE0 | (cp >> 12)); buf[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F)); buf[pos++] = (char)(0x80 | (cp & 0x3F)); }
        else { buf[pos++] = (char)(0xF0 | (cp >> 18)); buf[pos++] = (char)(0x80 | ((cp >> 12) & 0x3F)); buf[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F)); buf[pos++] = (char)(0x80 | (cp & 0x3F)); }
    }
    XjsVal out = xjs_string(vm, buf, pos);
    free(buf);
    return out;
}

static XjsVal fn_StrProto_case(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    int upper = (int)(intptr_t)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    char *buf = (char *)malloc(len + 1);
    for (size_t i = 0; i < len; i++)
        buf[i] = (char)(upper ? toupper((unsigned char)s[i]) : tolower((unsigned char)s[i]));
    XjsVal out = xjs_string(vm, buf, len);
    free(buf);
    return out;
}

static XjsVal fn_StrProto_trim(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    int mode = (int)(intptr_t)ud; /* 0=both, 1=start, 2=end */
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    size_t a = 0, b = len;
    if (mode == 0 || mode == 1) while (a < b && isspace((unsigned char)s[a])) a++;
    if (mode == 0 || mode == 2) while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return xjs_string(vm, s + a, b - a);
}

static XjsVal fn_StrProto_substring(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int is_substr = (int)(intptr_t)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    int32_t ilen = (int32_t)len;
    int32_t a = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    if (is_substr) {
        if (a < 0) { a = ilen + a; if (a < 0) a = 0; }
        if (a > ilen) a = ilen;
        int32_t cnt = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : ilen - a;
        if (cnt < 0) cnt = 0;
        if (a + cnt > ilen) cnt = ilen - a;
        return xjs_string(vm, s + a, (size_t)cnt);
    }
    int32_t b = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : ilen;
    if (a < 0) a = 0; if (a > ilen) a = ilen;
    if (b < 0) b = 0; if (b > ilen) b = ilen;
    if (a > b) { int32_t t = a; a = b; b = t; }
    return xjs_string(vm, s + a, (size_t)(b - a));
}

static XjsVal fn_StrProto_charAt(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    int32_t i = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    if (i < 0 || (size_t)i >= len) return mk_str(vm, "");
    return xjs_string(vm, s + i, 1);
}

static XjsVal fn_StrProto_repeat(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    int32_t cnt = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    if (cnt < 0) return throw_re(vm, "Invalid count value");
    if (cnt == 0 || len == 0) return mk_str(vm, "");
    size_t total = len * (size_t)cnt;
    char *buf = (char *)malloc(total + 1);
    for (int32_t i = 0; i < cnt; i++) memcpy(buf + (size_t)i * len, s, len);
    XjsVal out = xjs_string(vm, buf, total);
    free(buf);
    return out;
}

static XjsVal fn_StrProto_pad(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int is_end = (int)(intptr_t)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    int32_t target = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    if ((int32_t)len >= target) return sv;
    XjsVal pv = (argc > 1 && !xjs_is_undefined(argv[1])) ? xjs_to_string(vm, argv[1]) : mk_str(vm, " ");
    size_t plen = 0; const char *ps = xjs_as_cstr(vm, pv, &plen);
    if (plen == 0) return sv;
    size_t fill = (size_t)target - len;
    char *buf = (char *)malloc((size_t)target + 1);
    if (is_end) {
        memcpy(buf, s, len);
        for (size_t i = 0; i < fill; i++) buf[len + i] = ps[i % plen];
    } else {
        for (size_t i = 0; i < fill; i++) buf[i] = ps[i % plen];
        memcpy(buf + fill, s, len);
    }
    XjsVal out = xjs_string(vm, buf, (size_t)target);
    free(buf);
    return out;
}

static XjsVal fn_StrProto_lastIndexOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    XjsVal nv = argc > 0 ? xjs_to_string(vm, argv[0]) : mk_str(vm, "undefined");
    size_t sl = 0, nl = 0;
    const char *s = xjs_as_cstr(vm, sv, &sl), *nd = xjs_as_cstr(vm, nv, &nl);
    int32_t max_pos = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : (int32_t)sl;
    if (max_pos > (int32_t)(sl - nl)) max_pos = (int32_t)sl - (int32_t)nl;
    for (int32_t i = max_pos; i >= 0; i--) {
        if (nl == 0 || memcmp(s + i, nd, nl) == 0) return xjs_i32(i);
    }
    return xjs_i32(-1);
}

static void rep_ensure(char **out, size_t *cap, size_t need) {
    while (need > *cap) {
        *cap *= 2;
        *out = (char *)realloc(*out, *cap);
    }
}

static void append_repl_subst(XjsVm *vm, char **out, size_t *out_len, size_t *cap,
                              const char *rs, size_t rl, const char *s, size_t sl,
                              size_t idx, size_t m0l, XjsVal m_arr) {
    uint32_t mn = xjs_is_array(m_arr) ? xjs_arr_len(vm, m_arr) : 0;
    size_t i = 0;
    while (i < rl) {
        if (rs[i] == '$' && i + 1 < rl) {
            char nxt = rs[i + 1];
            if (nxt == '$') {
                rep_ensure(out, cap, *out_len + 2);
                (*out)[(*out_len)++] = '$';
                i += 2;
                continue;
            }
            if (nxt == '&') {
                rep_ensure(out, cap, *out_len + m0l + 2);
                if (m0l) memcpy(*out + *out_len, s + idx, m0l);
                *out_len += m0l;
                i += 2;
                continue;
            }
            if (nxt == '`') {
                rep_ensure(out, cap, *out_len + idx + 2);
                if (idx) memcpy(*out + *out_len, s, idx);
                *out_len += idx;
                i += 2;
                continue;
            }
            if (nxt == '\'') {
                size_t tail_start = idx + m0l;
                size_t tail_len = tail_start < sl ? sl - tail_start : 0;
                rep_ensure(out, cap, *out_len + tail_len + 2);
                if (tail_len) memcpy(*out + *out_len, s + tail_start, tail_len);
                *out_len += tail_len;
                i += 2;
                continue;
            }
            if (mn > 1 && nxt >= '0' && nxt <= '9') {
                uint32_t n1 = (uint32_t)(nxt - '0');
                uint32_t n2 = 0;
                int digits = 1;
                if (i + 2 < rl && rs[i + 2] >= '0' && rs[i + 2] <= '9') {
                    n2 = n1 * 10u + (uint32_t)(rs[i + 2] - '0');
                    if (n2 >= 1 && n2 < mn) { n1 = n2; digits = 2; }
                }
                if (n1 >= 1 && n1 < mn) {
                    XjsVal cap_v = xjs_arr_get(vm, m_arr, n1);
                    if (!xjs_is_undefined(cap_v)) {
                        XjsVal cs = xjs_to_string(vm, cap_v);
                        size_t cl = 0; const char *cp = xjs_as_cstr(vm, cs, &cl);
                        if (cp && cl) {
                            rep_ensure(out, cap, *out_len + cl + 2);
                            memcpy(*out + *out_len, cp, cl);
                            *out_len += cl;
                        }
                    }
                    i += 1 + (size_t)digits;
                    continue;
                }
            }
        }
        rep_ensure(out, cap, *out_len + 2);
        (*out)[(*out_len)++] = rs[i++];
    }
}

static XjsVal fn_StrProto_replace(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int replace_all = (int)(intptr_t)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    if (argc < 2) return sv;
    size_t sl = 0; const char *s = xjs_as_cstr(vm, sv, &sl);
    XjsVal search = argv[0], repl = argv[1];
    bool repl_is_fn = is_callable(vm, repl);
    XjsVal repl_s = repl_is_fn ? xjs_undefined() : xjs_to_string(vm, repl);
    size_t rl = 0; const char *rs = repl_is_fn ? NULL : xjs_as_cstr(vm, repl_s, &rl);

    /* RegExp search */
    uint8_t sk = 0;
    XjsVal re_pat = xjs_undefined(), re_flg = xjs_undefined();
    if (xjs_is_object(search) && xjs_obj_get_special(vm, search, &sk, &re_pat, &re_flg, NULL, NULL) && sk == XJS_OBJ_REGEX) {
        if (!xjs_is_string(re_flg)) re_flg = xjs_obj_get(vm, search, "flags");
        size_t fl = 0; const char *fs = xjs_is_string(re_flg) ? xjs_as_cstr(vm, re_flg, &fl) : "";
        bool is_g = replace_all || (fs && memchr(fs, 'g', fl) != NULL);
        if (!repl_is_fn) {
            extern XjsVal xjs_regexp_replace_str_fast(XjsVm *vm, XjsVal re_obj, XjsVal pat_v, XjsVal flg_v,
                                                      const char *s, size_t sl,
                                                      const char *rs, size_t rl, bool is_g);
            return xjs_regexp_replace_str_fast(vm, search, re_pat, re_flg, s, sl, rs, rl, is_g);
        }
        if (is_g) xjs_obj_set(vm, search, "lastIndex", xjs_i32(0));

        typedef struct { int32_t idx; size_t m0l; XjsVal m; } RepMatch;
        size_t m_cap = 16, m_cnt = 0;
        RepMatch *matches = (RepMatch *)malloc(m_cap * sizeof(RepMatch));
        for (int iter = 0; iter < 100000; iter++) {
            XjsVal m = xjs_regexp_exec(vm, search, sv);
            if (!xjs_is_array(m)) break;
            int32_t idx = xjs_as_i32(xjs_obj_get(vm, m, "index"));
            XjsVal m0 = xjs_arr_get(vm, m, 0);
            size_t m0l = 0; xjs_as_cstr(vm, m0, &m0l);
            if (m_cnt >= m_cap) {
                m_cap *= 2;
                matches = (RepMatch *)realloc(matches, m_cap * sizeof(RepMatch));
            }
            xjs_pin(vm, m);
            matches[m_cnt].idx = idx;
            matches[m_cnt].m0l = m0l;
            matches[m_cnt].m = m;
            m_cnt++;
            if (!is_g) break;
            size_t end_pos = (size_t)idx + m0l;
            if (m0l == 0) {
                if (end_pos >= sl) break;
                xjs_obj_set(vm, search, "lastIndex", xjs_i32((int32_t)(end_pos + 1)));
            }
        }
        if (is_g) xjs_obj_set(vm, search, "lastIndex", xjs_i32(0));

        size_t cap = sl + 64, out_len = 0;
        char *out = (char *)malloc(cap);
        size_t last_end = 0;
        for (size_t k = 0; k < m_cnt; k++) {
            int32_t idx = matches[k].idx;
            size_t m0l = matches[k].m0l;
            XjsVal m = matches[k].m;
            if ((size_t)idx < last_end) continue;
            if ((size_t)idx > last_end) {
                size_t pre = (size_t)idx - last_end;
                rep_ensure(&out, &cap, out_len + pre + 16);
                memcpy(out + out_len, s + last_end, pre);
                out_len += pre;
            }
            if (repl_is_fn) {
                uint32_t mn = xjs_arr_len(vm, m);
                XjsVal args[16]; int ac = 0;
                for (uint32_t j = 0; j < mn && ac < 12; j++) args[ac++] = xjs_arr_get(vm, m, j);
                args[ac++] = xjs_i32(idx); args[ac++] = sv;
                XjsVal rv = xjs_undefined();
                xjs_call(vm, repl, xjs_undefined(), ac, args, &rv);
                if (xjs_has_exception(vm)) {
                    for (size_t u = 0; u < m_cnt; u++) xjs_unpin(vm, matches[u].m);
                    free(matches); free(out);
                    return xjs_undefined();
                }
                XjsVal dyn_rep = xjs_to_string(vm, rv);
                size_t rep_l = 0; const char *rep_p = xjs_as_cstr(vm, dyn_rep, &rep_l);
                if (rep_p && rep_l > 0) {
                    rep_ensure(&out, &cap, out_len + rep_l + 16);
                    memcpy(out + out_len, rep_p, rep_l);
                    out_len += rep_l;
                }
            } else if (rs && rl > 0) {
                append_repl_subst(vm, &out, &out_len, &cap, rs, rl, s, sl, (size_t)idx, m0l, m);
            }
            last_end = (size_t)idx + m0l;
        }
        for (size_t u = 0; u < m_cnt; u++) xjs_unpin(vm, matches[u].m);
        free(matches);
        if (last_end < sl) {
            size_t tail = sl - last_end;
            rep_ensure(&out, &cap, out_len + tail + 16);
            memcpy(out + out_len, s + last_end, tail);
            out_len += tail;
        }
        XjsVal res = xjs_string(vm, out, out_len);
        free(out);
        return res;
    }

    /* Plain string search */
    XjsVal ss = xjs_to_string(vm, search);
    size_t nl = 0; const char *nd = xjs_as_cstr(vm, ss, &nl);
    size_t cap = sl + rl + 32, out_len = 0;
    char *out = (char *)malloc(cap);
    size_t pos = 0;
    while (pos <= sl) {
        const char *hit = nl == 0 ? (s + pos) : strstr(s + pos, nd);
        if (!hit || (size_t)(hit - s) > sl) {
            size_t rem = sl - pos;
            rep_ensure(&out, &cap, out_len + rem + 16);
            memcpy(out + out_len, s + pos, rem); out_len += rem;
            break;
        }
        size_t hit_idx = (size_t)(hit - s);
        size_t pre = hit_idx - pos;
        rep_ensure(&out, &cap, out_len + pre + rl + 16);
        memcpy(out + out_len, s + pos, pre); out_len += pre;
        if (repl_is_fn) {
            XjsVal a[3] = { ss, xjs_i32((int32_t)hit_idx), sv }, rv = xjs_undefined();
            xjs_call(vm, repl, xjs_undefined(), 3, a, &rv);
            if (xjs_has_exception(vm)) { free(out); return xjs_undefined(); }
            XjsVal dyn_rep = xjs_to_string(vm, rv);
            size_t rep_l = 0; const char *rep_p = xjs_as_cstr(vm, dyn_rep, &rep_l);
            if (rep_p && rep_l) {
                rep_ensure(&out, &cap, out_len + rep_l + 16);
                memcpy(out + out_len, rep_p, rep_l); out_len += rep_l;
            }
        } else if (rs && rl) {
            append_repl_subst(vm, &out, &out_len, &cap, rs, rl, s, sl, hit_idx, nl, xjs_undefined());
        }
        pos = hit_idx + nl;
        if (!replace_all) {
            size_t rem = sl - pos;
            rep_ensure(&out, &cap, out_len + rem + 16);
            memcpy(out + out_len, s + pos, rem); out_len += rem;
            break;
        }
        if (nl == 0) {
            if (pos < sl) { rep_ensure(&out, &cap, out_len + 4); out[out_len++] = s[pos++]; }
            else break;
        }
    }
    XjsVal res = xjs_string(vm, out, out_len);
    free(out);
    return res;
}

static XjsVal fn_StrProto_match(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    XjsVal re = (argc > 0 && xjs_is_object(argv[0])) ? argv[0] : xjs_undefined();
    uint8_t sk = 0;
    if (!xjs_is_object(re) || !xjs_obj_get_special(vm, re, &sk, NULL, NULL, NULL, NULL) || sk != XJS_OBJ_REGEX) {
        XjsVal ps = argc > 0 && !xjs_is_undefined(argv[0]) ? xjs_to_string(vm, argv[0]) : mk_str(vm, "");
        size_t pl = 0; const char *p = xjs_as_cstr(vm, ps, &pl);
        re = xjs_regexp_create(vm, p, pl, "", 0);
    }
    XjsVal flg_v = xjs_obj_get(vm, re, "flags");
    size_t fl = 0; const char *fs = xjs_is_string(flg_v) ? xjs_as_cstr(vm, flg_v, &fl) : "";
    if (!fs || !memchr(fs, 'g', fl)) return xjs_regexp_exec(vm, re, sv);
    xjs_obj_set(vm, re, "lastIndex", xjs_i32(0));
    XjsVal out = xjs_new_array(vm);
    for (int i = 0; i < 100000; i++) {
        XjsVal m = xjs_regexp_exec(vm, re, sv);
        if (!xjs_is_array(m)) break;
        XjsVal m0 = xjs_arr_get(vm, m, 0);
        xjs_arr_push(vm, out, m0);
        size_t m0l = 0; xjs_as_cstr(vm, m0, &m0l);
        if (m0l == 0) {
            int32_t li = xjs_as_i32(xjs_obj_get(vm, re, "lastIndex"));
            xjs_obj_set(vm, re, "lastIndex", xjs_i32(li + 1));
        }
    }
    return xjs_arr_len(vm, out) > 0 ? out : xjs_null();
}

static XjsVal fn_StrProto_search(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    XjsVal re = (argc > 0 && xjs_is_object(argv[0])) ? argv[0] : xjs_undefined();
    uint8_t sk = 0;
    if (!xjs_is_object(re) || !xjs_obj_get_special(vm, re, &sk, NULL, NULL, NULL, NULL) || sk != XJS_OBJ_REGEX) {
        XjsVal ps = argc > 0 && !xjs_is_undefined(argv[0]) ? xjs_to_string(vm, argv[0]) : mk_str(vm, "");
        size_t pl = 0; const char *p = xjs_as_cstr(vm, ps, &pl);
        re = xjs_regexp_create(vm, p, pl, "", 0);
    }
    xjs_obj_set(vm, re, "lastIndex", xjs_i32(0));
    XjsVal m = xjs_regexp_exec(vm, re, sv);
    return xjs_is_array(m) ? xjs_obj_get(vm, m, "index") : xjs_i32(-1);
}

static XjsVal fn_StrProto_concat(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t total = 0; xjs_as_cstr(vm, sv, &total);
    XjsVal parts[32]; int n = argc < 32 ? argc : 32;
    for (int i = 0; i < n; i++) {
        parts[i] = xjs_to_string(vm, argv[i]);
        size_t l = 0; xjs_as_cstr(vm, parts[i], &l); total += l;
    }
    char *buf = (char *)malloc(total + 1);
    size_t sl = 0; const char *s = xjs_as_cstr(vm, sv, &sl);
    memcpy(buf, s, sl); size_t pos = sl;
    for (int i = 0; i < n; i++) {
        size_t l = 0; const char *p = xjs_as_cstr(vm, parts[i], &l);
        memcpy(buf + pos, p, l); pos += l;
    }
    XjsVal out = xjs_string(vm, buf, pos);
    free(buf);
    return out;
}

static XjsVal fn_StrProto_slice(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    int32_t n = (int32_t)len;
    int32_t a = argc > 0 && !xjs_is_undefined(argv[0]) ? xjs_as_i32(argv[0]) : 0;
    int32_t b = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : n;
    if (a < 0) { a += n; if (a < 0) a = 0; } if (a > n) a = n;
    if (b < 0) { b += n; if (b < 0) b = 0; } if (b > n) b = n;
    if (b <= a) return mk_str(vm, "");
    return xjs_string(vm, s + a, (size_t)(b - a));
}

static XjsVal fn_StrProto_charCodeAt(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    int32_t i = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    if (i < 0 || (size_t)i >= len) return xjs_f64(NAN);
    return xjs_i32((unsigned char)s[i]);
}

static XjsVal fn_StrProto_at(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    int32_t i = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    if (i < 0) i += (int32_t)len;
    if (i < 0 || (size_t)i >= len) return xjs_undefined();
    return xjs_string(vm, s + i, 1);
}

static XjsVal fn_StrProto_indexOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int mode = (int)(intptr_t)ud; /* 0=indexOf, 1=includes, 2=startsWith, 3=endsWith */
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t sl = 0; const char *s = xjs_as_cstr(vm, sv, &sl);
    if (argc < 1) return mode == 0 ? xjs_i32(-1) : xjs_bool(false);
    XjsVal nv = xjs_to_string(vm, argv[0]);
    size_t nl = 0; const char *nd = xjs_as_cstr(vm, nv, &nl);
    if (mode == 2) {
        int32_t from = argc > 1 ? xjs_as_i32(argv[1]) : 0;
        if (from < 0) from = 0;
        if ((size_t)from + nl > sl) return xjs_bool(false);
        return xjs_bool(nl == 0 || memcmp(s + from, nd, nl) == 0);
    }
    if (mode == 3) {
        int32_t ep = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : (int32_t)sl;
        if (ep < 0) ep = 0; if ((size_t)ep > sl) ep = (int32_t)sl;
        if (nl > (size_t)ep) return xjs_bool(false);
        return xjs_bool(nl == 0 || memcmp(s + ep - nl, nd, nl) == 0);
    }
    int32_t from = argc > 1 ? xjs_as_i32(argv[1]) : 0;
    if (from < 0) from = 0;
    if ((size_t)from > sl) return mode == 0 ? xjs_i32(-1) : xjs_bool(false);
    if (nl == 0) return mode == 0 ? xjs_i32(from) : xjs_bool(true);
    for (size_t i = (size_t)from; i + nl <= sl; i++) {
        if (memcmp(s + i, nd, nl) == 0) return mode == 0 ? xjs_i32((int32_t)i) : xjs_bool(true);
    }
    return mode == 0 ? xjs_i32(-1) : xjs_bool(false);
}

static XjsVal fn_StrProto_split(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t sl = 0; const char *s = xjs_as_cstr(vm, sv, &sl);
    XjsVal out = xjs_new_array(vm);
    uint32_t lim = (argc > 1 && !xjs_is_undefined(argv[1])) ? (uint32_t)xjs_as_i32(argv[1]) : 0xFFFFFFFFu;
    if (lim == 0) return out;
    if (argc < 1 || xjs_is_undefined(argv[0])) { xjs_arr_push(vm, out, sv); return out; }

    /* RegExp separator */
    uint8_t sk = 0;
    if (xjs_is_object(argv[0]) && xjs_obj_get_special(vm, argv[0], &sk, NULL, NULL, NULL, NULL) && sk == XJS_OBJ_REGEX) {
        XjsVal pv = xjs_obj_get(vm, argv[0], "source");
        XjsVal fv = xjs_obj_get(vm, argv[0], "flags");
        size_t pl = 0, fl = 0;
        const char *pat = xjs_is_string(pv) ? xjs_as_cstr(vm, pv, &pl) : "";
        const char *flg = xjs_is_string(fv) ? xjs_as_cstr(vm, fv, &fl) : "";
        char fbuf[16]; size_t fn = fl < 12 ? fl : 12;
        memcpy(fbuf, flg, fn);
        if (!memchr(fbuf, 'g', fn)) fbuf[fn++] = 'g';
        XjsVal gre = xjs_regexp_create(vm, pat, pl, fbuf, fn);
        size_t pos = 0;
        for (int iter = 0; iter < 100000 && xjs_arr_len(vm, out) < lim; iter++) {
            XjsVal m = xjs_regexp_exec(vm, gre, sv);
            if (!xjs_is_array(m)) break;
            int32_t idx = xjs_as_i32(xjs_obj_get(vm, m, "index"));
            XjsVal m0 = xjs_arr_get(vm, m, 0);
            size_t m0l = 0; xjs_as_cstr(vm, m0, &m0l);
            if (m0l == 0 && (size_t)idx == pos && pos < sl) {
                xjs_obj_set(vm, gre, "lastIndex", xjs_i32((int32_t)(pos + 1)));
                continue;
            }
            xjs_arr_push(vm, out, xjs_string(vm, s + pos, (size_t)idx >= pos ? (size_t)idx - pos : 0));
            uint32_t mn = xjs_arr_len(vm, m);
            for (uint32_t k = 1; k < mn && xjs_arr_len(vm, out) < lim; k++)
                xjs_arr_push(vm, out, xjs_arr_get(vm, m, k));
            pos = (size_t)idx + m0l;
            if (m0l == 0) {
                if (pos >= sl) break;
                xjs_obj_set(vm, gre, "lastIndex", xjs_i32((int32_t)(pos + 1)));
            }
        }
        if (xjs_arr_len(vm, out) < lim) xjs_arr_push(vm, out, xjs_string(vm, s + pos, sl - pos));
        return out;
    }

    /* Plain string separator */
    XjsVal sep_v = xjs_to_string(vm, argv[0]);
    size_t sepl = 0; const char *sep = xjs_as_cstr(vm, sep_v, &sepl);
    if (sepl == 0) {
        for (size_t i = 0; i < sl && i < lim; i++) xjs_arr_push(vm, out, xjs_string(vm, s + i, 1));
        return out;
    }
    size_t cur = 0;
    while (cur <= sl && xjs_arr_len(vm, out) < lim) {
        const char *hit = NULL;
        for (size_t i = cur; i + sepl <= sl; i++) {
            if (memcmp(s + i, sep, sepl) == 0) { hit = s + i; break; }
        }
        if (!hit) { xjs_arr_push(vm, out, xjs_string(vm, s + cur, sl - cur)); break; }
        xjs_arr_push(vm, out, xjs_string(vm, s + cur, (size_t)(hit - (s + cur))));
        cur = (size_t)(hit - s) + sepl;
    }
    return out;
}

static XjsVal fn_StrProto_matchAll(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal sv = xjs_to_string(vm, this_v);
    XjsVal out = xjs_new_array(vm);
    XjsVal re = (argc > 0 && xjs_is_object(argv[0])) ? argv[0] : xjs_undefined();
    uint8_t sk = 0;
    if (!xjs_is_object(re) || !xjs_obj_get_special(vm, re, &sk, NULL, NULL, NULL, NULL) || sk != XJS_OBJ_REGEX) {
        XjsVal ps = argc > 0 && !xjs_is_undefined(argv[0]) ? xjs_to_string(vm, argv[0]) : mk_str(vm, "");
        size_t pl = 0; const char *p = xjs_as_cstr(vm, ps, &pl);
        re = xjs_regexp_create(vm, p, pl, "g", 1);
    } else {
        XjsVal pv = xjs_obj_get(vm, re, "source"), fv = xjs_obj_get(vm, re, "flags");
        size_t pl = 0, fl = 0;
        const char *p = xjs_is_string(pv) ? xjs_as_cstr(vm, pv, &pl) : "";
        const char *f = xjs_is_string(fv) ? xjs_as_cstr(vm, fv, &fl) : "g";
        re = xjs_regexp_create(vm, p, pl, f, fl);
    }
    for (int i = 0; i < 100000; i++) {
        XjsVal m = xjs_regexp_exec(vm, re, sv);
        if (!xjs_is_array(m)) break;
        xjs_arr_push(vm, out, m);
        XjsVal m0 = xjs_arr_get(vm, m, 0);
        size_t m0l = 0; xjs_as_cstr(vm, m0, &m0l);
        if (m0l == 0) {
            int32_t li = xjs_as_i32(xjs_obj_get(vm, re, "lastIndex"));
            xjs_obj_set(vm, re, "lastIndex", xjs_i32(li + 1));
        }
    }
    return make_array_iterator(vm, out, 0);
}

static XjsVal fn_StrProto_iter(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal sv = xjs_to_string(vm, this_v);
    size_t sl = 0; const char *s = xjs_as_cstr(vm, sv, &sl);
    XjsVal arr = xjs_new_array(vm);
    for (size_t i = 0; i < sl; i++) xjs_arr_push(vm, arr, xjs_string(vm, s + i, 1));
    return make_array_iterator(vm, arr, 0);
}

static XjsVal fn_StrProto_toWellFormed(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    return xjs_to_string(vm, this_v);
}
static XjsVal fn_StrProto_isWellFormed(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v; (void)argc; (void)argv;
    return xjs_bool(true);
}

static XjsVal fn_StrProto_localeCompare(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal a = xjs_to_string(vm, this_v), b = argc > 0 ? xjs_to_string(vm, argv[0]) : mk_str(vm, "undefined");
    size_t la = 0, lb = 0;
    const char *pa = xjs_as_cstr(vm, a, &la), *pb = xjs_as_cstr(vm, b, &lb);
    int c = strcmp(pa ? pa : "", pb ? pb : "");
    return xjs_i32(c < 0 ? -1 : (c > 0 ? 1 : 0));
}

/* ─── Number, Boolean, BigInt, Math, Date, URI ──────────────────────────── */

static XjsVal fn_Number_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc > 0 ? xjs_to_number(vm, argv[0]) : xjs_i32(0);
}
static XjsVal fn_Boolean_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v;
    return xjs_bool(argc > 0 && xjs_as_bool(argv[0]));
}
static XjsVal fn_BigInt_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc > 0 ? xjs_to_number(vm, argv[0]) : xjs_i32(0);
}
static XjsVal fn_Number_isNaN(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v;
    return xjs_bool(argc > 0 && xjs_is_number(argv[0]) && isnan(xjs_as_f64(argv[0])));
}
static XjsVal fn_Number_isFinite(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v;
    return xjs_bool(argc > 0 && xjs_is_number(argv[0]) && isfinite(xjs_as_f64(argv[0])));
}
static XjsVal fn_Number_isInteger(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v;
    if (argc < 1 || !xjs_is_number(argv[0])) return xjs_bool(false);
    double d = xjs_as_f64(argv[0]);
    return xjs_bool(isfinite(d) && trunc(d) == d);
}
static XjsVal fn_Number_isSafeInteger(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v;
    if (argc < 1 || !xjs_is_number(argv[0])) return xjs_bool(false);
    double d = xjs_as_f64(argv[0]);
    return xjs_bool(isfinite(d) && trunc(d) == d && fabs(d) <= 9007199254740991.0);
}
static XjsVal fn_global_isNaN(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(argc == 0 || isnan(xjs_as_f64(xjs_to_number(vm, argv[0]))));
}
static XjsVal fn_global_isFinite(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(argc > 0 && isfinite(xjs_as_f64(xjs_to_number(vm, argv[0]))));
}
static XjsVal fn_parseInt(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1) return xjs_f64(NAN);
    XjsVal sv = xjs_to_string(vm, argv[0]);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    while (len > 0 && isspace((unsigned char)*s)) { s++; len--; }
    int radix = (argc > 1 && !xjs_is_undefined(argv[1])) ? xjs_as_i32(argv[1]) : 0;
    if (radix != 0 && (radix < 2 || radix > 36)) return xjs_f64(NAN);
    char *end = NULL;
    long long v = strtoll(s, &end, radix);
    if (end == s) return xjs_f64(NAN);
    if (v >= -2147483648LL && v <= 2147483647LL) return xjs_i32((int32_t)v);
    return xjs_f64((double)v);
}
static XjsVal fn_parseFloat(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1) return xjs_f64(NAN);
    XjsVal sv = xjs_to_string(vm, argv[0]);
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    char *end = NULL;
    double d = strtod(s, &end);
    return end == s ? xjs_f64(NAN) : xjs_f64(d);
}
static XjsVal fn_NumProto_toFixed(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    double d = xjs_as_f64(this_v);
    int digits = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    if (digits < 0 || digits > 100) return throw_re(vm, "toFixed() digits out of range");
    char buf[160]; int n = snprintf(buf, sizeof(buf), "%.*f", digits, d);
    return xjs_string(vm, buf, (size_t)n);
}
static XjsVal fn_NumProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    int radix = (argc > 0 && !xjs_is_undefined(argv[0])) ? xjs_as_i32(argv[0]) : 10;
    if (radix == 10) return xjs_to_string(vm, this_v);
    if (radix < 2 || radix > 36) return throw_re(vm, "toString() radix out of range");
    double d = xjs_as_f64(this_v);
    if (!isfinite(d)) return xjs_to_string(vm, this_v);
    bool neg = d < 0;
    unsigned long long u = (unsigned long long)(neg ? -d : d);
    static const char *digs = "0123456789abcdefghijklmnopqrstuvwxyz";
    char tmp[80]; int p = 79; tmp[p] = '\0';
    if (u == 0) tmp[--p] = '0';
    else while (u > 0 && p > 1) { tmp[--p] = digs[u % (unsigned)radix]; u /= (unsigned)radix; }
    if (neg) tmp[--p] = '-';
    return mk_str(vm, tmp + p);
}

/* Math */
static XjsVal fn_Math_unary(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)this_v;
    double x = argc > 0 ? xjs_as_f64(xjs_to_number(vm, argv[0])) : NAN;
    switch ((int)(intptr_t)ud) {
        case 0: return xjs_f64(fabs(x));
        case 1: return xjs_f64(acos(x));
        case 2: return xjs_f64(acosh(x));
        case 3: return xjs_f64(asin(x));
        case 4: return xjs_f64(asinh(x));
        case 5: return xjs_f64(atan(x));
        case 6: return xjs_f64(atanh(x));
        case 7: return xjs_f64(cbrt(x));
        case 8: return xjs_f64(ceil(x));
        case 9: return xjs_f64(cos(x));
        case 10: return xjs_f64(cosh(x));
        case 11: return xjs_f64(exp(x));
        case 12: return xjs_f64(expm1(x));
        case 13: return xjs_f64(floor(x));
        case 14: return xjs_f64((double)(float)x);
        case 15: return xjs_f64(log(x));
        case 16: return xjs_f64(log1p(x));
        case 17: return xjs_f64(log10(x));
        case 18: return xjs_f64(log2(x));
        case 19: return xjs_f64(floor(x + 0.5));
        case 20: return xjs_f64(isnan(x) ? NAN : (x > 0 ? 1.0 : (x < 0 ? -1.0 : x)));
        case 21: return xjs_f64(sin(x));
        case 22: return xjs_f64(sinh(x));
        case 23: return xjs_f64(sqrt(x));
        case 24: return xjs_f64(tan(x));
        case 25: return xjs_f64(tanh(x));
        case 26: return xjs_f64(trunc(x));
        case 27: { uint32_t u = (uint32_t)xjs_as_i32(argv[0]); return xjs_i32(u == 0 ? 32 : __builtin_clz(u)); }
        default: return xjs_f64(NAN);
    }
}
static XjsVal fn_Math_binary(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    double a = argc > 0 ? xjs_as_f64(xjs_to_number(vm, argv[0])) : NAN;
    double b = argc > 1 ? xjs_as_f64(xjs_to_number(vm, argv[1])) : NAN;
    switch ((int)(intptr_t)ud) {
        case 0: return xjs_f64(atan2(a, b));
        case 1: return xjs_f64(pow(a, b));
        case 2: return xjs_i32((int32_t)((uint32_t)xjs_as_i32(argv[0]) * (uint32_t)xjs_as_i32(argv[1])));
        default: return xjs_f64(NAN);
    }
}
static XjsVal fn_Math_minmax(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    int is_max = (int)(intptr_t)ud;
    if (argc == 0) return xjs_f64(is_max ? -INFINITY : INFINITY);
    double acc = xjs_as_f64(xjs_to_number(vm, argv[0]));
    for (int i = 1; i < argc; i++) {
        double v = xjs_as_f64(xjs_to_number(vm, argv[i]));
        if (isnan(acc) || isnan(v)) return xjs_f64(NAN);
        if (is_max ? (v > acc) : (v < acc)) acc = v;
    }
    return xjs_f64(acc);
}
static XjsVal fn_Math_hypot(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    double s = 0.0;
    for (int i = 0; i < argc; i++) { double v = xjs_as_f64(xjs_to_number(vm, argv[i])); s += v * v; }
    return xjs_f64(sqrt(s));
}
static XjsVal fn_Math_random(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v; (void)argc; (void)argv;
    return xjs_f64((double)rand() / ((double)RAND_MAX + 1.0));
}

/* Date */
static double now_epoch_ms(void) {
    struct timeval tv; gettimeofday(&tv, NULL);
    return (double)tv.tv_sec * 1000.0 + (double)tv.tv_usec / 1000.0;
}
static XjsVal fn_Date_now(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v; (void)argc; (void)argv;
    return xjs_f64(floor(now_epoch_ms()));
}
static XjsVal fn_Date_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    double ms = floor(now_epoch_ms());
    if (argc == 1) {
        if (xjs_is_string(argv[0])) {
            size_t l = 0; const char *s = xjs_as_cstr(vm, argv[0], &l);
            struct tm t; memset(&t, 0, sizeof(t));
            int yr = 0, mo = 1, da = 1, hr = 0, mi = 0, se = 0, msp = 0;
            if (s && sscanf(s, "%d-%d-%dT%d:%d:%d.%d", &yr, &mo, &da, &hr, &mi, &se, &msp) >= 3) {
                t.tm_year = yr - 1900; t.tm_mon = mo - 1; t.tm_mday = da;
                t.tm_hour = hr; t.tm_min = mi; t.tm_sec = se;
                ms = (double)timegm(&t) * 1000.0 + (double)msp;
            } else {
                ms = xjs_as_f64(xjs_to_number(vm, argv[0]));
            }
        } else {
            ms = xjs_as_f64(xjs_to_number(vm, argv[0]));
        }
    } else if (argc >= 2) {
        struct tm t; memset(&t, 0, sizeof(t));
        int yr = xjs_as_i32(argv[0]);
        t.tm_year = (yr >= 0 && yr <= 99) ? yr : (yr - 1900);
        t.tm_mon = xjs_as_i32(argv[1]);
        t.tm_mday = argc > 2 ? xjs_as_i32(argv[2]) : 1;
        t.tm_hour = argc > 3 ? xjs_as_i32(argv[3]) : 0;
        t.tm_min  = argc > 4 ? xjs_as_i32(argv[4]) : 0;
        t.tm_sec  = argc > 5 ? xjs_as_i32(argv[5]) : 0;
        int msp   = argc > 6 ? xjs_as_i32(argv[6]) : 0;
        ms = (double)mktime(&t) * 1000.0 + (double)msp;
    }
    XjsVal proto = xjs_class_get_proto(vm, xjs_get_global(vm, "Date"));
    XjsVal obj = xjs_new_object_proto(vm, proto);
    xjs_obj_set_special(vm, obj, XJS_OBJ_DATE, xjs_undefined(), xjs_undefined(), xjs_undefined(), ms);
    return obj;
}
static XjsVal fn_Date_UTC(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1) return xjs_f64(NAN);
    struct tm t; memset(&t, 0, sizeof(t));
    int yr = xjs_as_i32(argv[0]);
    t.tm_year = (yr >= 0 && yr <= 99) ? yr : (yr - 1900);
    t.tm_mon  = argc > 1 ? xjs_as_i32(argv[1]) : 0;
    t.tm_mday = argc > 2 ? xjs_as_i32(argv[2]) : 1;
    t.tm_hour = argc > 3 ? xjs_as_i32(argv[3]) : 0;
    t.tm_min  = argc > 4 ? xjs_as_i32(argv[4]) : 0;
    t.tm_sec  = argc > 5 ? xjs_as_i32(argv[5]) : 0;
    int msp   = argc > 6 ? xjs_as_i32(argv[6]) : 0;
    return xjs_f64((double)timegm(&t) * 1000.0 + (double)msp);
}
static XjsVal fn_Date_parse(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1) return xjs_f64(NAN);
    XjsVal d = fn_Date_ctor(vm, NULL, xjs_undefined(), 1, argv);
    double ms = NAN; xjs_obj_get_special(vm, d, NULL, NULL, NULL, NULL, &ms);
    return xjs_f64(ms);
}
static XjsVal fn_DateProto_part(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    int op = (int)(intptr_t)ud;
    double ms = NAN; xjs_obj_get_special(vm, this_v, NULL, NULL, NULL, NULL, &ms);
    if (!isfinite(ms)) return xjs_f64(NAN);
    time_t secs = (time_t)floor(ms / 1000.0);
    int rem_ms = (int)(ms - (double)secs * 1000.0);
    if (rem_ms < 0) rem_ms += 1000;
    struct tm t;
    if (op >= 10) gmtime_r(&secs, &t); else localtime_r(&secs, &t);
    switch (op % 10) {
        case 0: return xjs_i32(t.tm_year + 1900);
        case 1: return xjs_i32(t.tm_mon);
        case 2: return xjs_i32(t.tm_mday);
        case 3: return xjs_i32(t.tm_wday);
        case 4: return xjs_i32(t.tm_hour);
        case 5: return xjs_i32(t.tm_min);
        case 6: return xjs_i32(t.tm_sec);
        case 7: return xjs_i32(rem_ms);
        case 8: return xjs_i32((int32_t)(-t.tm_gmtoff / 60));
        default: return xjs_f64(NAN);
    }
}
static XjsVal fn_DateProto_getTime(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    double ms = NAN; xjs_obj_get_special(vm, this_v, NULL, NULL, NULL, NULL, &ms);
    return xjs_f64(ms);
}
static XjsVal fn_DateProto_toISOString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    double ms = NAN; xjs_obj_get_special(vm, this_v, NULL, NULL, NULL, NULL, &ms);
    if (!isfinite(ms)) return throw_re(vm, "Invalid time value");
    time_t secs = (time_t)floor(ms / 1000.0);
    int rem_ms = (int)(ms - (double)secs * 1000.0);
    if (rem_ms < 0) rem_ms += 1000;
    struct tm t; gmtime_r(&secs, &t);
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
                     t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, rem_ms);
    return xjs_string(vm, buf, (size_t)n);
}

/* URI encode/decode */
static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static XjsVal fn_encodeURI_impl(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    int is_comp = (int)(intptr_t)ud;
    XjsVal sv = argc > 0 ? xjs_to_string(vm, argv[0]) : mk_str(vm, "undefined");
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    char *out = (char *)malloc(len * 3 + 4);
    static const char *hx = "0123456789ABCDEF";
    size_t p = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        bool ok = isalnum(c) || strchr("-_.!~*'()", c) != NULL || (!is_comp && strchr(";/?:@&=+$,#", c) != NULL);
        if (ok) out[p++] = (char)c;
        else { out[p++] = '%'; out[p++] = hx[c >> 4]; out[p++] = hx[c & 15]; }
    }
    XjsVal res = xjs_string(vm, out, p);
    free(out);
    return res;
}
static XjsVal fn_decodeURI_impl(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal sv = argc > 0 ? xjs_to_string(vm, argv[0]) : mk_str(vm, "undefined");
    size_t len = 0; const char *s = xjs_as_cstr(vm, sv, &len);
    char *out = (char *)malloc(len + 1);
    size_t p = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '%' && i + 2 < len) {
            int h1 = hex_nibble(s[i + 1]), h2 = hex_nibble(s[i + 2]);
            if (h1 >= 0 && h2 >= 0) { out[p++] = (char)((h1 << 4) | h2); i += 2; continue; }
        }
        out[p++] = s[i];
    }
    XjsVal res = xjs_string(vm, out, p);
    free(out);
    return res;
}

/* ─── WeakMap, WeakSet, WeakRef, FinalizationRegistry, Map, Set ─────────── */

static XjsVal fn_MapProto_get(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; return argc > 0 ? xjs_map_get(vm, this_v, argv[0]) : xjs_undefined();
}
static XjsVal fn_MapProto_set(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc >= 1) xjs_map_set(vm, this_v, argv[0], argc >= 2 ? argv[1] : xjs_undefined());
    return this_v;
}
static XjsVal fn_MapProto_has(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; return xjs_bool(argc > 0 && xjs_map_has(vm, this_v, argv[0]));
}
static XjsVal fn_MapProto_delete(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; return xjs_bool(argc > 0 && xjs_map_delete(vm, this_v, argv[0]));
}
static XjsVal fn_MapProto_clear(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv; xjs_map_clear(vm, this_v); return xjs_undefined();
}
static XjsVal fn_MapProto_size(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv; return xjs_i32((int32_t)xjs_map_size(vm, this_v));
}
static XjsVal fn_SetProto_add(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc >= 1) xjs_map_set(vm, this_v, argv[0], xjs_bool(true));
    return this_v;
}
static XjsVal fn_MapProto_entries(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    int mode = (int)(intptr_t)ud; /* 0=entries, 1=keys, 2=values */
    XjsVal arr = xjs_map_entries_arr(vm, this_v);
    if (mode == 0) return make_array_iterator(vm, arr, 0);
    XjsVal out = xjs_new_array(vm);
    uint32_t n = xjs_arr_len(vm, arr);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal item = xjs_arr_get(vm, arr, i);
        if (xjs_is_array(item)) xjs_arr_push(vm, out, xjs_arr_get(vm, item, mode == 1 ? 0 : 1));
        else xjs_arr_push(vm, out, item);
    }
    return make_array_iterator(vm, out, 0);
}
static XjsVal fn_MapProto_forEach(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc < 1) return xjs_undefined();
    XjsVal fn = argv[0], this_arg = argc > 1 ? argv[1] : xjs_undefined();
    XjsVal arr = xjs_map_entries_arr(vm, this_v);
    uint32_t n = xjs_arr_len(vm, arr);
    for (uint32_t i = 0; i < n; i++) {
        XjsVal item = xjs_arr_get(vm, arr, i);
        XjsVal a[3], dummy;
        if (xjs_is_array(item)) { a[0] = xjs_arr_get(vm, item, 1); a[1] = xjs_arr_get(vm, item, 0); }
        else { a[0] = item; a[1] = item; }
        a[2] = this_v;
        xjs_call(vm, fn, this_arg, 3, a, &dummy);
    }
    return xjs_undefined();
}

static XjsVal fn_Map_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal proto = xjs_class_get_proto(vm, xjs_get_global(vm, "Map"));
    XjsVal m = xjs_new_map_obj(vm, XJS_OBJ_MAP, proto);
    if (argc > 0 && xjs_is_array(argv[0])) {
        uint32_t n = xjs_arr_len(vm, argv[0]);
        for (uint32_t i = 0; i < n; i++) {
            XjsVal pair = xjs_arr_get(vm, argv[0], i);
            if (xjs_is_array(pair)) xjs_map_set(vm, m, xjs_arr_get(vm, pair, 0), xjs_arr_get(vm, pair, 1));
        }
    }
    return m;
}
static XjsVal fn_Set_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal proto = xjs_class_get_proto(vm, xjs_get_global(vm, "Set"));
    XjsVal s = xjs_new_map_obj(vm, XJS_OBJ_SET, proto);
    if (argc > 0 && xjs_is_array(argv[0])) {
        uint32_t n = xjs_arr_len(vm, argv[0]);
        for (uint32_t i = 0; i < n; i++) xjs_map_set(vm, s, xjs_arr_get(vm, argv[0], i), xjs_bool(true));
    }
    return s;
}
static XjsVal fn_WeakMap_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal proto = xjs_class_get_proto(vm, xjs_get_global(vm, "WeakMap"));
    XjsVal m = xjs_new_map_obj(vm, XJS_OBJ_WEAKMAP, proto);
    if (argc > 0 && xjs_is_array(argv[0])) {
        uint32_t n = xjs_arr_len(vm, argv[0]);
        for (uint32_t i = 0; i < n; i++) {
            XjsVal pair = xjs_arr_get(vm, argv[0], i);
            if (xjs_is_array(pair)) xjs_map_set(vm, m, xjs_arr_get(vm, pair, 0), xjs_arr_get(vm, pair, 1));
        }
    }
    return m;
}
static XjsVal fn_WeakSet_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal proto = xjs_class_get_proto(vm, xjs_get_global(vm, "WeakSet"));
    XjsVal s = xjs_new_map_obj(vm, XJS_OBJ_WEAKSET, proto);
    if (argc > 0 && xjs_is_array(argv[0])) {
        uint32_t n = xjs_arr_len(vm, argv[0]);
        for (uint32_t i = 0; i < n; i++) xjs_map_set(vm, s, xjs_arr_get(vm, argv[0], i), xjs_bool(true));
    }
    return s;
}
static XjsVal fn_WeakRef_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1 || !xjs_is_object(argv[0])) return throw_te(vm, "WeakRef target must be an object");
    XjsVal proto = xjs_class_get_proto(vm, xjs_get_global(vm, "WeakRef"));
    XjsVal wr = xjs_new_object_proto(vm, proto);
    xjs_obj_set_special(vm, wr, XJS_OBJ_WEAKREF, argv[0], xjs_undefined(), xjs_undefined(), 0.0);
    return wr;
}
static XjsVal fn_WeakRef_deref(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal target = xjs_undefined();
    xjs_obj_get_special(vm, this_v, NULL, &target, NULL, NULL, NULL);
    return target;
}
static XjsVal fn_FinReg_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal proto = xjs_class_get_proto(vm, xjs_get_global(vm, "FinalizationRegistry"));
    XjsVal fr = xjs_new_object_proto(vm, proto);
    xjs_obj_set_special(vm, fr, XJS_OBJ_FINREG, argc > 0 ? argv[0] : xjs_undefined(), xjs_undefined(), xjs_undefined(), 0.0);
    return fr;
}
static XjsVal fn_FinReg_noop(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v; (void)argc; (void)argv;
    return xjs_undefined();
}

/* ─── Promise & JSON & queueMicrotask ───────────────────────────────────── */

static XjsVal fn_prom_resolve_cb(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal p = *(XjsVal *)&ud; /* unused: we use closure-object bound via Function.prototype.bind */
    (void)p;
    return xjs_undefined();
}

static XjsVal fn_prom_resolver_bound(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int is_reject = (int)(intptr_t)ud;
    XjsVal val = argc > 0 ? argv[0] : xjs_undefined();
    if (is_reject) xjs_promise_reject(vm, this_v, val);
    else xjs_promise_resolve(vm, this_v, val);
    return xjs_undefined();
}

static XjsVal make_bound_resolver(XjsVm *vm, XjsVal promise, int is_reject) {
    XjsVal raw = xjs_new_native_function(vm, fn_prom_resolver_bound, (void *)(intptr_t)is_reject);
    XjsVal bf = xjs_new_object(vm);
    xjs_obj_set_special(vm, bf, XJS_OBJ_BOUND_FN, raw, promise, xjs_new_array(vm), 0.0);
    return bf;
}

static XjsVal fn_Promise_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v; (void)fn_prom_resolve_cb;
    XjsVal p = xjs_new_promise(vm);
    if (argc >= 1 && is_callable(vm, argv[0])) {
        XjsVal res_fn = make_bound_resolver(vm, p, 0);
        XjsVal rej_fn = make_bound_resolver(vm, p, 1);
        XjsVal a[2] = { res_fn, rej_fn }, dummy;
        xjs_call(vm, argv[0], xjs_undefined(), 2, a, &dummy);
        if (xjs_has_exception(vm)) {
            XjsVal err = xjs_get_exception(vm);
            xjs_clear_exception(vm);
            xjs_promise_reject(vm, p, err);
        }
    }
    return p;
}
static XjsVal fn_Promise_resolve(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal v = argc > 0 ? argv[0] : xjs_undefined();
    if (xjs_is_promise(v)) return v;
    XjsVal p = xjs_new_promise(vm);
    xjs_promise_resolve(vm, p, v);
    return p;
}
static XjsVal fn_Promise_reject(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal p = xjs_new_promise(vm);
    xjs_promise_reject(vm, p, argc > 0 ? argv[0] : xjs_undefined());
    return p;
}
static XjsVal fn_Promise_withResolvers(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v; (void)argc; (void)argv;
    XjsVal p = xjs_new_promise(vm);
    XjsVal o = xjs_new_object(vm);
    xjs_obj_set(vm, o, "promise", p);
    xjs_obj_set(vm, o, "resolve", make_bound_resolver(vm, p, 0));
    xjs_obj_set(vm, o, "reject", make_bound_resolver(vm, p, 1));
    return o;
}
static XjsVal fn_PromiseProto_then(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    return xjs_promise_then(vm, this_v, argc > 0 ? argv[0] : xjs_undefined(), argc > 1 ? argv[1] : xjs_undefined());
}
static XjsVal fn_PromiseProto_catch(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    return xjs_promise_then(vm, this_v, xjs_undefined(), argc > 0 ? argv[0] : xjs_undefined());
}
static XjsVal fn_PromiseProto_finally(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    return xjs_promise_finally(vm, this_v, argc > 0 ? argv[0] : xjs_undefined());
}
static XjsVal fn_JSON_parse(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc > 0 ? xjs_json_parse_val(vm, argv[0]) : xjs_undefined();
}
static XjsVal fn_JSON_stringify(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc > 0 ? xjs_json_stringify_val(vm, argv[0]) : xjs_undefined();
}
static XjsVal fn_queueMicrotask(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc > 0) xjs_enqueue_callback(vm, argv[0], xjs_undefined());
    return xjs_undefined();
}

/* ─── Error Subclasses ──────────────────────────────────────────────────── */

static XjsVal fn_Error_sub_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    const char *ename = (const char *)ud;
    XjsVal nt = xjs_get_new_target(vm);
    XjsVal proto = xjs_class_get_proto(vm, nt);
    if (!xjs_is_object(proto)) proto = xjs_class_get_proto(vm, xjs_get_global(vm, ename));
    XjsVal err = xjs_new_object_proto(vm, proto);
    xjs_obj_set(vm, err, "name", mk_str(vm, ename));
    XjsVal mv = argc > 0 && !xjs_is_undefined(argv[0]) ? xjs_to_string(vm, argv[0]) : mk_str(vm, "");
    xjs_obj_set(vm, err, "message", mv);
    char hdr[160];
    size_t ml = 0; const char *ms = xjs_as_cstr(vm, mv, &ml);
    snprintf(hdr, sizeof(hdr), "%s: %.*s", ename, (int)(ml < 100 ? ml : 100), ms ? ms : "");
    xjs_obj_set(vm, err, "stack", xjs_format_stack(vm, hdr));
    return err;
}

static XjsVal fn_ErrorProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal nv = xjs_obj_get(vm, this_v, "name"), mv = xjs_obj_get(vm, this_v, "message");
    XjsVal ns = xjs_is_undefined(nv) ? mk_str(vm, "Error") : xjs_to_string(vm, nv);
    XjsVal ms = xjs_is_undefined(mv) ? mk_str(vm, "") : xjs_to_string(vm, mv);
    size_t nl = 0, ml = 0;
    const char *np = xjs_as_cstr(vm, ns, &nl), *mp = xjs_as_cstr(vm, ms, &ml);
    if (ml == 0) return ns;
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "%.*s: %.*s", (int)(nl < 120 ? nl : 120), np, (int)(ml < 380 ? ml : 380), mp);
    return xjs_string(vm, buf, (size_t)n);
}

/* ─── Console ───────────────────────────────────────────────────────────── */

static XjsVal fn_console_log(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    for (int i = 0; i < argc; i++) {
        if (i > 0) fputc(' ', stdout);
        XjsVal sv = xjs_to_string(vm, argv[i]);
        size_t l = 0; const char *s = xjs_as_cstr(vm, sv, &l);
        if (s) fwrite(s, 1, l, stdout);
    }
    fputc('\n', stdout);
    return xjs_undefined();
}

/* ─── Master Installer ──────────────────────────────────────────────────── */

void xjs_install_stdlib(XjsVm *vm) {
    XjsVal G = xjs_global_object(vm);

    /* Object.prototype & Object */
    XjsVal obj_ctor = xjs_new_native_ctor(vm, fn_Object_ctor, NULL, "Object");
    XjsVal obj_proto = xjs_class_get_proto(vm, obj_ctor);
    xjs_set_proto(vm, obj_proto, xjs_null());
    xjs_set_builtin_proto(vm, XJS_PROTO_OBJECT, obj_proto);
    def_fn(vm, obj_proto, "hasOwnProperty", fn_ObjProto_hasOwnProperty, NULL);
    def_fn(vm, obj_proto, "isPrototypeOf", fn_ObjProto_isPrototypeOf, NULL);
    def_fn(vm, obj_proto, "propertyIsEnumerable", fn_ObjProto_propertyIsEnumerable, NULL);
    def_fn(vm, obj_proto, "toString", fn_ObjProto_toString, NULL);
    def_fn(vm, obj_proto, "valueOf", fn_ObjProto_valueOf, NULL);
    def_val(vm, obj_proto, "constructor", obj_ctor, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);

    def_fn(vm, obj_ctor, "create", fn_Object_create, NULL);
    def_fn(vm, obj_ctor, "assign", fn_Object_assign, NULL);
    def_fn(vm, obj_ctor, "defineProperty", fn_Object_defineProperty, NULL);
    def_fn(vm, obj_ctor, "defineProperties", fn_Object_defineProperties, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertyDescriptor", fn_Object_getOwnPropertyDescriptor, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertyDescriptors", fn_Object_getOwnPropertyDescriptors, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertyNames", fn_Object_getOwnPropertyNames, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertySymbols", fn_Object_getOwnPropertySymbols, NULL);
    def_fn(vm, obj_ctor, "getPrototypeOf", fn_Object_getPrototypeOf, NULL);
    def_fn(vm, obj_ctor, "setPrototypeOf", fn_Object_setPrototypeOf, NULL);
    def_fn(vm, obj_ctor, "keys", fn_Object_keys, NULL);
    def_fn(vm, obj_ctor, "values", fn_Object_values, NULL);
    def_fn(vm, obj_ctor, "entries", fn_Object_entries, NULL);
    def_fn(vm, obj_ctor, "fromEntries", fn_Object_fromEntries, NULL);
    def_fn(vm, obj_ctor, "is", fn_Object_is, NULL);
    def_fn(vm, obj_ctor, "hasOwn", fn_Object_hasOwn, NULL);
    def_fn(vm, obj_ctor, "freeze", fn_Object_freeze, NULL);
    def_fn(vm, obj_ctor, "seal", fn_Object_preventExtensions, NULL);
    def_fn(vm, obj_ctor, "preventExtensions", fn_Object_preventExtensions, NULL);
    def_fn(vm, obj_ctor, "isExtensible", fn_Object_isExtensible, NULL);
    xjs_set_global(vm, "Object", obj_ctor);

    /* Function.prototype & Function */
    XjsVal fn_ctor = xjs_new_native_ctor(vm, fn_Function_ctor, NULL, "Function");
    XjsVal fn_proto = xjs_class_get_proto(vm, fn_ctor);
    xjs_set_proto(vm, fn_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_FUNCTION, fn_proto);
    def_fn(vm, fn_proto, "call", fn_FuncProto_call, NULL);
    def_fn(vm, fn_proto, "apply", fn_FuncProto_apply, NULL);
    def_fn(vm, fn_proto, "bind", fn_FuncProto_bind, NULL);
    def_val(vm, fn_proto, "constructor", fn_ctor, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    xjs_set_global(vm, "Function", fn_ctor);
    xjs_set_global(vm, "eval", xjs_new_native_function(vm, fn_eval, NULL));

    /* Symbol */
    XjsVal sym_ctor = xjs_new_native_ctor(vm, fn_Symbol_ctor, NULL, "Symbol");
    def_fn(vm, sym_ctor, "for", fn_Symbol_for, NULL);
    def_fn(vm, sym_ctor, "keyFor", fn_Symbol_keyFor, NULL);
    static const char *wk_names[12] = {
        "iterator", "asyncIterator", "toStringTag", "hasInstance", "toPrimitive", "species",
        "match", "replace", "search", "split", "isConcatSpreadable", "unscopables"
    };
    for (uint32_t i = 0; i < 12; i++) def_val(vm, sym_ctor, wk_names[i], xjs_well_known_symbol(i), 0);
    xjs_set_global(vm, "Symbol", sym_ctor);

    /* Proxy & Reflect */
    XjsVal proxy_ctor = xjs_new_native_ctor(vm, fn_Proxy_ctor, NULL, "Proxy");
    xjs_set_global(vm, "Proxy", proxy_ctor);

    XjsVal reflect = xjs_new_object_proto(vm, obj_proto);
    def_fn(vm, reflect, "get", fn_Reflect_get, NULL);
    def_fn(vm, reflect, "set", fn_Reflect_set, NULL);
    def_fn(vm, reflect, "has", fn_Reflect_has, NULL);
    def_fn(vm, reflect, "deleteProperty", fn_Reflect_deleteProperty, NULL);
    def_fn(vm, reflect, "ownKeys", fn_Reflect_ownKeys, NULL);
    def_fn(vm, reflect, "getOwnPropertyDescriptor", fn_Object_getOwnPropertyDescriptor, NULL);
    def_fn(vm, reflect, "defineProperty", fn_Reflect_defineProperty, NULL);
    def_fn(vm, reflect, "getPrototypeOf", fn_Object_getPrototypeOf, NULL);
    def_fn(vm, reflect, "setPrototypeOf", fn_Object_setPrototypeOf, NULL);
    def_fn(vm, reflect, "apply", fn_Reflect_apply, NULL);
    def_fn(vm, reflect, "construct", fn_Reflect_construct, NULL);
    def_fn(vm, reflect, "isExtensible", fn_Object_isExtensible, NULL);
    def_fn(vm, reflect, "preventExtensions", fn_Object_preventExtensions, NULL);
    xjs_set_global(vm, "Reflect", reflect);

    /* Array & Array.prototype */
    XjsVal arr_ctor = xjs_new_native_ctor(vm, fn_Array_ctor, NULL, "Array");
    XjsVal arr_proto = xjs_class_get_proto(vm, arr_ctor);
    xjs_set_proto(vm, arr_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_ARRAY, arr_proto);
    def_fn(vm, arr_ctor, "isArray", fn_Array_isArray, NULL);
    def_fn(vm, arr_ctor, "from", fn_Array_from, NULL);
    def_fn(vm, arr_ctor, "of", fn_Array_of, NULL);
    def_fn(vm, arr_proto, "push", fn_ArrProto_push, NULL);
    def_fn(vm, arr_proto, "pop", fn_ArrProto_pop, NULL);
    def_fn(vm, arr_proto, "slice", fn_ArrProto_slice, NULL);
    def_fn(vm, arr_proto, "join", fn_ArrProto_join, NULL);
    def_fn(vm, arr_proto, "indexOf", fn_ArrProto_indexOf, (void *)0);
    def_fn(vm, arr_proto, "includes", fn_ArrProto_indexOf, (void *)1);
    def_fn(vm, arr_proto, "forEach", fn_ArrProto_iter_cb, (void *)0);
    def_fn(vm, arr_proto, "map", fn_ArrProto_iter_cb, (void *)1);
    def_fn(vm, arr_proto, "filter", fn_ArrProto_iter_cb, (void *)2);
    def_fn(vm, arr_proto, "reduce", fn_ArrProto_reduce, NULL);
    def_fn(vm, arr_proto, "fill", fn_ArrProto_fill, NULL);
    def_fn(vm, arr_proto, "shift", fn_ArrProto_shift, NULL);
    def_fn(vm, arr_proto, "unshift", fn_ArrProto_unshift, NULL);
    def_fn(vm, arr_proto, "splice", fn_ArrProto_splice, NULL);
    def_fn(vm, arr_proto, "concat", fn_ArrProto_concat, NULL);
    def_fn(vm, arr_proto, "reverse", fn_ArrProto_reverse, NULL);
    def_fn(vm, arr_proto, "sort", fn_ArrProto_sort, NULL);
    def_fn(vm, arr_proto, "find", fn_ArrProto_find_impl, (void *)0);
    def_fn(vm, arr_proto, "findIndex", fn_ArrProto_find_impl, (void *)1);
    def_fn(vm, arr_proto, "some", fn_ArrProto_find_impl, (void *)2);
    def_fn(vm, arr_proto, "every", fn_ArrProto_find_impl, (void *)3);
    def_fn(vm, arr_proto, "lastIndexOf", fn_ArrProto_lastIndexOf, NULL);
    def_fn(vm, arr_proto, "at", fn_ArrProto_at, NULL);
    def_fn(vm, arr_proto, "flat", fn_ArrProto_flat, NULL);
    def_fn(vm, arr_proto, "flatMap", fn_ArrProto_flatMap, NULL);
    def_fn(vm, arr_proto, "reduceRight", fn_ArrProto_reduceRight, NULL);
    def_fn(vm, arr_proto, "toString", fn_ArrProto_toString, NULL);
    def_fn(vm, arr_proto, "values", fn_ArrProto_iter, (void *)0);
    def_fn(vm, arr_proto, "keys", fn_ArrProto_iter, (void *)1);
    def_fn(vm, arr_proto, "entries", fn_ArrProto_iter, (void *)2);
    xjs_obj_define_prop(vm, arr_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_new_native_function(vm, fn_ArrProto_iter, (void *)0), xjs_undefined(), xjs_undefined());
    xjs_set_global(vm, "Array", arr_ctor);

    /* String & String.prototype */
    XjsVal str_ctor = xjs_new_native_ctor(vm, fn_String_ctor, NULL, "String");
    XjsVal str_proto = xjs_class_get_proto(vm, str_ctor);
    xjs_set_proto(vm, str_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_STRING, str_proto);
    def_fn(vm, str_ctor, "fromCharCode", fn_String_fromCharCode, NULL);
    def_fn(vm, str_ctor, "fromCodePoint", fn_String_fromCodePoint, NULL);
    def_fn(vm, str_proto, "slice", fn_StrProto_slice, NULL);
    def_fn(vm, str_proto, "split", fn_StrProto_split, NULL);
    def_fn(vm, str_proto, "indexOf", fn_StrProto_indexOf, (void *)0);
    def_fn(vm, str_proto, "includes", fn_StrProto_indexOf, (void *)1);
    def_fn(vm, str_proto, "startsWith", fn_StrProto_indexOf, (void *)2);
    def_fn(vm, str_proto, "endsWith", fn_StrProto_indexOf, (void *)3);
    def_fn(vm, str_proto, "charCodeAt", fn_StrProto_charCodeAt, NULL);
    def_fn(vm, str_proto, "codePointAt", fn_StrProto_charCodeAt, NULL);
    def_fn(vm, str_proto, "at", fn_StrProto_at, NULL);
    def_fn(vm, str_proto, "matchAll", fn_StrProto_matchAll, NULL);
    def_fn(vm, str_proto, "toWellFormed", fn_StrProto_toWellFormed, NULL);
    def_fn(vm, str_proto, "isWellFormed", fn_StrProto_isWellFormed, NULL);
    xjs_obj_define_prop(vm, str_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_new_native_function(vm, fn_StrProto_iter, NULL), xjs_undefined(), xjs_undefined());
    def_fn(vm, str_proto, "toLowerCase", fn_StrProto_case, (void *)0);
    def_fn(vm, str_proto, "toUpperCase", fn_StrProto_case, (void *)1);
    def_fn(vm, str_proto, "trim", fn_StrProto_trim, (void *)0);
    def_fn(vm, str_proto, "trimStart", fn_StrProto_trim, (void *)1);
    def_fn(vm, str_proto, "trimLeft", fn_StrProto_trim, (void *)1);
    def_fn(vm, str_proto, "trimEnd", fn_StrProto_trim, (void *)2);
    def_fn(vm, str_proto, "trimRight", fn_StrProto_trim, (void *)2);
    def_fn(vm, str_proto, "substring", fn_StrProto_substring, (void *)0);
    def_fn(vm, str_proto, "substr", fn_StrProto_substring, (void *)1);
    def_fn(vm, str_proto, "charAt", fn_StrProto_charAt, NULL);
    def_fn(vm, str_proto, "repeat", fn_StrProto_repeat, NULL);
    def_fn(vm, str_proto, "padStart", fn_StrProto_pad, (void *)0);
    def_fn(vm, str_proto, "padEnd", fn_StrProto_pad, (void *)1);
    def_fn(vm, str_proto, "lastIndexOf", fn_StrProto_lastIndexOf, NULL);
    def_fn(vm, str_proto, "replace", fn_StrProto_replace, (void *)0);
    def_fn(vm, str_proto, "replaceAll", fn_StrProto_replace, (void *)1);
    def_fn(vm, str_proto, "match", fn_StrProto_match, NULL);
    def_fn(vm, str_proto, "search", fn_StrProto_search, NULL);
    def_fn(vm, str_proto, "concat", fn_StrProto_concat, NULL);
    def_fn(vm, str_proto, "localeCompare", fn_StrProto_localeCompare, NULL);
    xjs_set_global(vm, "String", str_ctor);

    /* Number, Boolean, BigInt */
    XjsVal num_ctor = xjs_new_native_ctor(vm, fn_Number_ctor, NULL, "Number");
    XjsVal num_proto = xjs_class_get_proto(vm, num_ctor);
    xjs_set_proto(vm, num_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_NUMBER, num_proto);
    def_fn(vm, num_ctor, "isNaN", fn_Number_isNaN, NULL);
    def_fn(vm, num_ctor, "isFinite", fn_Number_isFinite, NULL);
    def_fn(vm, num_ctor, "isInteger", fn_Number_isInteger, NULL);
    def_fn(vm, num_ctor, "isSafeInteger", fn_Number_isSafeInteger, NULL);
    def_fn(vm, num_ctor, "parseInt", fn_parseInt, NULL);
    def_fn(vm, num_ctor, "parseFloat", fn_parseFloat, NULL);
    def_val(vm, num_ctor, "MAX_SAFE_INTEGER", xjs_f64(9007199254740991.0), 0);
    def_val(vm, num_ctor, "MIN_SAFE_INTEGER", xjs_f64(-9007199254740991.0), 0);
    def_val(vm, num_ctor, "MAX_VALUE", xjs_f64(1.7976931348623157e308), 0);
    def_val(vm, num_ctor, "MIN_VALUE", xjs_f64(5e-324), 0);
    def_val(vm, num_ctor, "EPSILON", xjs_f64(2.220446049250313e-16), 0);
    def_val(vm, num_ctor, "NaN", xjs_f64(NAN), 0);
    def_val(vm, num_ctor, "POSITIVE_INFINITY", xjs_f64(INFINITY), 0);
    def_val(vm, num_ctor, "NEGATIVE_INFINITY", xjs_f64(-INFINITY), 0);
    def_fn(vm, num_proto, "toFixed", fn_NumProto_toFixed, NULL);
    def_fn(vm, num_proto, "toString", fn_NumProto_toString, NULL);
    xjs_set_global(vm, "Number", num_ctor);
    xjs_set_global(vm, "Boolean", xjs_new_native_ctor(vm, fn_Boolean_ctor, NULL, "Boolean"));
    xjs_set_global(vm, "BigInt", xjs_new_native_ctor(vm, fn_BigInt_ctor, NULL, "BigInt"));
    xjs_set_global(vm, "parseInt", xjs_new_native_function(vm, fn_parseInt, NULL));
    xjs_set_global(vm, "parseFloat", xjs_new_native_function(vm, fn_parseFloat, NULL));
    xjs_set_global(vm, "isNaN", xjs_new_native_function(vm, fn_global_isNaN, NULL));
    xjs_set_global(vm, "isFinite", xjs_new_native_function(vm, fn_global_isFinite, NULL));
    xjs_set_global(vm, "NaN", xjs_f64(NAN));
    xjs_set_global(vm, "Infinity", xjs_f64(INFINITY));
    xjs_set_global(vm, "undefined", xjs_undefined());
    xjs_set_global(vm, "encodeURI", xjs_new_native_function(vm, fn_encodeURI_impl, (void *)0));
    xjs_set_global(vm, "encodeURIComponent", xjs_new_native_function(vm, fn_encodeURI_impl, (void *)1));
    xjs_set_global(vm, "decodeURI", xjs_new_native_function(vm, fn_decodeURI_impl, (void *)0));
    xjs_set_global(vm, "decodeURIComponent", xjs_new_native_function(vm, fn_decodeURI_impl, (void *)1));

    /* Math */
    XjsVal math_obj = xjs_new_object_proto(vm, obj_proto);
    def_val(vm, math_obj, "PI", xjs_f64(3.14159265358979323846), 0);
    def_val(vm, math_obj, "E", xjs_f64(2.71828182845904523536), 0);
    def_val(vm, math_obj, "LN2", xjs_f64(0.69314718055994530942), 0);
    def_val(vm, math_obj, "LN10", xjs_f64(2.30258509299404568402), 0);
    def_val(vm, math_obj, "LOG2E", xjs_f64(1.44269504088896340736), 0);
    def_val(vm, math_obj, "LOG10E", xjs_f64(0.43429448190325182765), 0);
    def_val(vm, math_obj, "SQRT2", xjs_f64(1.41421356237309504880), 0);
    def_val(vm, math_obj, "SQRT1_2", xjs_f64(0.70710678118654752440), 0);
    static const char *math_u[28] = {
        "abs","acos","acosh","asin","asinh","atan","atanh","cbrt","ceil","cos","cosh",
        "exp","expm1","floor","fround","log","log1p","log10","log2","round","sign",
        "sin","sinh","sqrt","tan","tanh","trunc","clz32"
    };
    for (intptr_t i = 0; i < 28; i++) def_fn(vm, math_obj, math_u[i], fn_Math_unary, (void *)i);
    def_fn(vm, math_obj, "atan2", fn_Math_binary, (void *)0);
    def_fn(vm, math_obj, "pow", fn_Math_binary, (void *)1);
    def_fn(vm, math_obj, "imul", fn_Math_binary, (void *)2);
    def_fn(vm, math_obj, "min", fn_Math_minmax, (void *)0);
    def_fn(vm, math_obj, "max", fn_Math_minmax, (void *)1);
    def_fn(vm, math_obj, "hypot", fn_Math_hypot, NULL);
    def_fn(vm, math_obj, "random", fn_Math_random, NULL);
    xjs_set_global(vm, "Math", math_obj);

    /* Date */
    XjsVal date_ctor = xjs_new_native_ctor(vm, fn_Date_ctor, NULL, "Date");
    XjsVal date_proto = xjs_class_get_proto(vm, date_ctor);
    xjs_set_proto(vm, date_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_DATE, date_proto);
    def_fn(vm, date_ctor, "now", fn_Date_now, NULL);
    def_fn(vm, date_ctor, "UTC", fn_Date_UTC, NULL);
    def_fn(vm, date_ctor, "parse", fn_Date_parse, NULL);
    def_fn(vm, date_proto, "getTime", fn_DateProto_getTime, NULL);
    def_fn(vm, date_proto, "valueOf", fn_DateProto_getTime, NULL);
    def_fn(vm, date_proto, "toISOString", fn_DateProto_toISOString, NULL);
    def_fn(vm, date_proto, "toJSON", fn_DateProto_toISOString, NULL);
    def_fn(vm, date_proto, "toUTCString", fn_DateProto_toISOString, NULL);
    def_fn(vm, date_proto, "toString", fn_DateProto_toISOString, NULL);
    def_fn(vm, date_proto, "getFullYear", fn_DateProto_part, (void *)0);
    def_fn(vm, date_proto, "getMonth", fn_DateProto_part, (void *)1);
    def_fn(vm, date_proto, "getDate", fn_DateProto_part, (void *)2);
    def_fn(vm, date_proto, "getDay", fn_DateProto_part, (void *)3);
    def_fn(vm, date_proto, "getHours", fn_DateProto_part, (void *)4);
    def_fn(vm, date_proto, "getMinutes", fn_DateProto_part, (void *)5);
    def_fn(vm, date_proto, "getSeconds", fn_DateProto_part, (void *)6);
    def_fn(vm, date_proto, "getMilliseconds", fn_DateProto_part, (void *)7);
    def_fn(vm, date_proto, "getTimezoneOffset", fn_DateProto_part, (void *)8);
    def_fn(vm, date_proto, "getUTCFullYear", fn_DateProto_part, (void *)10);
    def_fn(vm, date_proto, "getUTCMonth", fn_DateProto_part, (void *)11);
    def_fn(vm, date_proto, "getUTCDate", fn_DateProto_part, (void *)12);
    def_fn(vm, date_proto, "getUTCDay", fn_DateProto_part, (void *)13);
    def_fn(vm, date_proto, "getUTCHours", fn_DateProto_part, (void *)14);
    def_fn(vm, date_proto, "getUTCMinutes", fn_DateProto_part, (void *)15);
    def_fn(vm, date_proto, "getUTCSeconds", fn_DateProto_part, (void *)16);
    def_fn(vm, date_proto, "getUTCMilliseconds", fn_DateProto_part, (void *)17);
    xjs_set_global(vm, "Date", date_ctor);

    /* Map, Set, WeakMap, WeakSet, WeakRef, FinalizationRegistry */
    XjsVal map_ctor = xjs_new_native_ctor(vm, fn_Map_ctor, NULL, "Map");
    XjsVal map_proto = xjs_class_get_proto(vm, map_ctor);
    xjs_set_proto(vm, map_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_MAP, map_proto);
    def_fn(vm, map_proto, "get", fn_MapProto_get, NULL);
    def_fn(vm, map_proto, "set", fn_MapProto_set, NULL);
    def_fn(vm, map_proto, "has", fn_MapProto_has, NULL);
    def_fn(vm, map_proto, "delete", fn_MapProto_delete, NULL);
    def_fn(vm, map_proto, "clear", fn_MapProto_clear, NULL);
    def_get(vm, map_proto, "size", fn_MapProto_size, NULL);
    def_fn(vm, map_proto, "entries", fn_MapProto_entries, (void *)0);
    def_fn(vm, map_proto, "keys", fn_MapProto_entries, (void *)1);
    def_fn(vm, map_proto, "values", fn_MapProto_entries, (void *)2);
    def_fn(vm, map_proto, "forEach", fn_MapProto_forEach, NULL);
    xjs_obj_define_prop(vm, map_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_new_native_function(vm, fn_MapProto_entries, (void *)0), xjs_undefined(), xjs_undefined());
    xjs_set_global(vm, "Map", map_ctor);

    XjsVal set_ctor = xjs_new_native_ctor(vm, fn_Set_ctor, NULL, "Set");
    XjsVal set_proto = xjs_class_get_proto(vm, set_ctor);
    xjs_set_proto(vm, set_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_SET, set_proto);
    def_fn(vm, set_proto, "add", fn_SetProto_add, NULL);
    def_fn(vm, set_proto, "has", fn_MapProto_has, NULL);
    def_fn(vm, set_proto, "delete", fn_MapProto_delete, NULL);
    def_fn(vm, set_proto, "clear", fn_MapProto_clear, NULL);
    def_get(vm, set_proto, "size", fn_MapProto_size, NULL);
    def_fn(vm, set_proto, "values", fn_MapProto_entries, (void *)0);
    def_fn(vm, set_proto, "keys", fn_MapProto_entries, (void *)0);
    def_fn(vm, set_proto, "entries", fn_MapProto_entries, (void *)0);
    def_fn(vm, set_proto, "forEach", fn_MapProto_forEach, NULL);
    xjs_obj_define_prop(vm, set_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_new_native_function(vm, fn_MapProto_entries, (void *)0), xjs_undefined(), xjs_undefined());
    xjs_set_global(vm, "Set", set_ctor);

    XjsVal wm_ctor = xjs_new_native_ctor(vm, fn_WeakMap_ctor, NULL, "WeakMap");
    XjsVal wm_proto = xjs_class_get_proto(vm, wm_ctor);
    xjs_set_proto(vm, wm_proto, obj_proto);
    def_fn(vm, wm_proto, "get", fn_MapProto_get, NULL);
    def_fn(vm, wm_proto, "set", fn_MapProto_set, NULL);
    def_fn(vm, wm_proto, "has", fn_MapProto_has, NULL);
    def_fn(vm, wm_proto, "delete", fn_MapProto_delete, NULL);
    xjs_set_global(vm, "WeakMap", wm_ctor);

    XjsVal ws_ctor = xjs_new_native_ctor(vm, fn_WeakSet_ctor, NULL, "WeakSet");
    XjsVal ws_proto = xjs_class_get_proto(vm, ws_ctor);
    xjs_set_proto(vm, ws_proto, obj_proto);
    def_fn(vm, ws_proto, "add", fn_SetProto_add, NULL);
    def_fn(vm, ws_proto, "has", fn_MapProto_has, NULL);
    def_fn(vm, ws_proto, "delete", fn_MapProto_delete, NULL);
    xjs_set_global(vm, "WeakSet", ws_ctor);

    XjsVal wr_ctor = xjs_new_native_ctor(vm, fn_WeakRef_ctor, NULL, "WeakRef");
    XjsVal wr_proto = xjs_class_get_proto(vm, wr_ctor);
    xjs_set_proto(vm, wr_proto, obj_proto);
    def_fn(vm, wr_proto, "deref", fn_WeakRef_deref, NULL);
    xjs_set_global(vm, "WeakRef", wr_ctor);

    XjsVal fr_ctor = xjs_new_native_ctor(vm, fn_FinReg_ctor, NULL, "FinalizationRegistry");
    XjsVal fr_proto = xjs_class_get_proto(vm, fr_ctor);
    xjs_set_proto(vm, fr_proto, obj_proto);
    def_fn(vm, fr_proto, "register", fn_FinReg_noop, NULL);
    def_fn(vm, fr_proto, "unregister", fn_FinReg_noop, NULL);
    xjs_set_global(vm, "FinalizationRegistry", fr_ctor);

    /* Promise, JSON, queueMicrotask */
    XjsVal prom_ctor = xjs_new_native_ctor(vm, fn_Promise_ctor, NULL, "Promise");
    XjsVal prom_proto = xjs_class_get_proto(vm, prom_ctor);
    xjs_set_proto(vm, prom_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_PROMISE, prom_proto);
    def_fn(vm, prom_ctor, "resolve", fn_Promise_resolve, NULL);
    def_fn(vm, prom_ctor, "reject", fn_Promise_reject, NULL);
    def_fn(vm, prom_ctor, "withResolvers", fn_Promise_withResolvers, NULL);
    def_fn(vm, prom_proto, "then", fn_PromiseProto_then, NULL);
    def_fn(vm, prom_proto, "catch", fn_PromiseProto_catch, NULL);
    def_fn(vm, prom_proto, "finally", fn_PromiseProto_finally, NULL);
    xjs_set_global(vm, "Promise", prom_ctor);

    XjsVal json_obj = xjs_new_object_proto(vm, obj_proto);
    def_fn(vm, json_obj, "parse", fn_JSON_parse, NULL);
    def_fn(vm, json_obj, "stringify", fn_JSON_stringify, NULL);
    xjs_set_global(vm, "JSON", json_obj);
    xjs_set_global(vm, "queueMicrotask", xjs_new_native_function(vm, fn_queueMicrotask, NULL));

    /* Error subclasses */
    static const char *err_names[8] = {
        "Error", "TypeError", "RangeError", "ReferenceError",
        "SyntaxError", "URIError", "EvalError", "AggregateError"
    };
    XjsVal base_err_proto = xjs_undefined();
    for (int i = 0; i < 8; i++) {
        XjsVal ec = xjs_new_native_ctor(vm, fn_Error_sub_ctor, (void *)err_names[i], err_names[i]);
        XjsVal ep = xjs_class_get_proto(vm, ec);
        xjs_set_proto(vm, ep, i == 0 ? obj_proto : base_err_proto);
        if (i == 0) {
            base_err_proto = ep;
            def_fn(vm, ep, "toString", fn_ErrorProto_toString, NULL);
        }
        xjs_obj_set(vm, ep, "name", mk_str(vm, err_names[i]));
        xjs_obj_set(vm, ep, "message", mk_str(vm, ""));
        xjs_set_global(vm, err_names[i], ec);
    }

    /* JS-implemented Promise.all / Promise.allSettled / Promise.race / Promise.any */
    static const char *prom_js =
        "Promise.all=function(it){return new Promise(function(res,rej){"
        "var arr=Array.from(it);if(arr.length===0){res([]);return;}"
        "var out=new Array(arr.length),rem=arr.length;"
        "arr.forEach(function(v,i){Promise.resolve(v).then(function(x){out[i]=x;if(--rem===0)res(out);},rej);});});};"
        "Promise.allSettled=function(it){return new Promise(function(res){"
        "var arr=Array.from(it);if(arr.length===0){res([]);return;}"
        "var out=new Array(arr.length),rem=arr.length;"
        "arr.forEach(function(v,i){Promise.resolve(v).then("
        "function(x){out[i]={status:'fulfilled',value:x};if(--rem===0)res(out);},"
        "function(e){out[i]={status:'rejected',reason:e};if(--rem===0)res(out);});});});};"
        "Promise.race=function(it){return new Promise(function(res,rej){"
        "Array.from(it).forEach(function(v){Promise.resolve(v).then(res,rej);});});};"
        "Promise.any=function(it){return new Promise(function(res,rej){"
        "var arr=Array.from(it);if(arr.length===0){rej(new AggregateError('All promises were rejected'));return;}"
        "var errs=new Array(arr.length),rem=arr.length;"
        "arr.forEach(function(v,i){Promise.resolve(v).then(res,function(e){errs[i]=e;if(--rem===0)rej(new AggregateError('All promises were rejected'));});});});};";
    XjsVal dummy_r;
    xjs_eval(vm, prom_js, strlen(prom_js), &dummy_r);

    /* console */
    XjsVal con = xjs_new_object_proto(vm, obj_proto);
    def_fn(vm, con, "log", fn_console_log, NULL);
    def_fn(vm, con, "warn", fn_console_log, NULL);
    def_fn(vm, con, "error", fn_console_log, NULL);
    def_fn(vm, con, "info", fn_console_log, NULL);
    def_fn(vm, con, "debug", fn_console_log, NULL);
    xjs_set_global(vm, "console", con);

    /* globalThis */
    xjs_set_global(vm, "globalThis", G);

    /* Install RegExp + ArrayBuffer + DataView + TypedArrays */
    xjs_install_stdlib_extra(vm, G, obj_proto);
}
