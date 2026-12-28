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

static void def_fn(XjsVm *vm, XjsVal obj, const char *name, uint8_t length, XjsNativeFn fn, void *ud) {
    XjsVal fv = xjs_native_info(vm, xjs_new_native_function(vm, fn, ud), name, length);
    XjsVal k = xjs_string(vm, name, strlen(name));
    xjs_obj_define_prop(vm, obj, k, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE, fv, xjs_undefined(), xjs_undefined());
}

static void def_val(XjsVm *vm, XjsVal obj, const char *name, XjsVal v, uint8_t flags) {
    XjsVal k = xjs_string(vm, name, strlen(name));
    xjs_obj_define_prop(vm, obj, k, flags, v, xjs_undefined(), xjs_undefined());
}

static void def_get(XjsVm *vm, XjsVal obj, const char *name, XjsNativeFn getter, void *ud) {
    char label[64];
    snprintf(label, sizeof(label), "get %s", name);
    XjsVal gv = xjs_native_info(vm, xjs_new_native_function(vm, getter, ud), label, 0);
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

static bool is_object_value(XjsVal value) {
    return xjs_is_object(value) || xjs_is_array(value) || xjs_is_function(value) ||
           xjs_is_typed_array(value) || xjs_is_promise(value);
}

static bool is_callable(XjsVm *vm, XjsVal v) {
    return xjs_is_callable(vm, v);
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

static void init_boxed_string(XjsVm *vm, XjsVal obj, XjsVal value);

static XjsVal constructor_prototype(XjsVm *vm, XjsVal target, XjsVal fallback) {
    if (xjs_is_undefined(target)) return fallback;
    XjsVal proto = xjs_obj_get(vm, target, "prototype");
    return is_object_value(proto) ? proto : fallback;
}

static XjsVal box_primitive(XjsVm *vm, XjsVal value, XjsVal target) {
    XjsVal proto = constructor_prototype(vm, target, xjs_get_proto(vm, value));
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal box = xjs_new_object_proto(vm, proto);
    if (xjs_is_string(value)) init_boxed_string(vm, box, value);
    else xjs_obj_set_special(vm, box, XJS_OBJ_BOXED_PRIMITIVE, value, xjs_undefined(), xjs_undefined(), 0);
    return box;
}

static XjsVal fn_Object_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc == 0 || xjs_is_undefined(argv[0]) || xjs_is_null(argv[0]))
        return xjs_new_object(vm);
    if (xjs_is_symbol(argv[0]) || xjs_is_bigint(argv[0]) || xjs_is_number(argv[0]) ||
        xjs_is_bool(argv[0]) || xjs_is_string(argv[0])) return box_primitive(vm, argv[0], xjs_undefined());
    return argv[0];
}

static XjsVal fn_Object_create(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (!argc || (!xjs_is_null(argv[0]) && !is_object_value(argv[0])))
        return throw_te(vm, "Invalid object prototype");
    XjsVal obj = xjs_new_object_proto(vm, argv[0]);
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
    return xjs_define_property(vm, argv[0], argv[1], argv[2], false);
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
    if (!argc || xjs_is_null(argv[0]) || xjs_is_undefined(argv[0]) || (ud && !is_object_value(argv[0])))
        return throw_te(vm, "Expected an object");
    uint8_t flags = 0;
    XjsVal val = xjs_undefined(), getter = xjs_undefined(), setter = xjs_undefined();
    XjsVal key = argc > 1 ? argv[1] : xjs_undefined();
    if (!xjs_obj_get_desc(vm, argv[0], key, &flags, &val, &getter, &setter))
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
    if (!argc || xjs_is_null(argv[0]) || xjs_is_undefined(argv[0]) || (ud && !is_object_value(argv[0])))
        return throw_te(vm, "Expected an object");
    return xjs_get_proto(vm, argv[0]);
}

static XjsVal fn_Object_setPrototypeOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 2 || xjs_is_null(argv[0]) || xjs_is_undefined(argv[0]) ||
        (!xjs_is_null(argv[1]) && !is_object_value(argv[1])) || (ud && !is_object_value(argv[0])))
        return throw_te(vm, "Invalid prototype or receiver");
    if (!is_object_value(argv[0])) return argv[0];
    bool ok = xjs_set_proto(vm, argv[0], argv[1]);
    if (ud) return xjs_bool(ok);
    if (!ok && !xjs_has_exception(vm)) return throw_te(vm, "Cannot set prototype");
    return argv[0];
}

static XjsVal fn_Object_is(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(same_value(vm, argc > 0 ? argv[0] : xjs_undefined(), argc > 1 ? argv[1] : xjs_undefined()));
}

static XjsVal fn_Object_hasOwn(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc == 0 || xjs_is_null(argv[0]) || xjs_is_undefined(argv[0]))
        return throw_te(vm, "Cannot convert null or undefined to object");
    return xjs_bool(xjs_obj_has_own(vm, argv[0], argc > 1 ? argv[1] : xjs_undefined()));
}

static XjsVal fn_Object_freeze(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc > 0) { xjs_obj_freeze(vm, argv[0]); return argv[0]; }
    return xjs_undefined();
}

static XjsVal fn_Object_isFrozen(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(argc == 0 || xjs_obj_is_frozen(vm, argv[0]));
}

static XjsVal fn_Object_preventExtensions(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (ud) {
        if (!argc || !is_object_value(argv[0])) return throw_te(vm, "Expected an object");
        return xjs_bool(xjs_reflect_prevent(vm, argv[0]));
    }
    if (argc > 0) { xjs_obj_prevent_extensions(vm, argv[0]); return argv[0]; }
    return xjs_undefined();
}

static XjsVal fn_Object_isExtensible(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (ud && (!argc || !is_object_value(argv[0]))) return throw_te(vm, "Expected an object");
    return xjs_bool(argc > 0 && xjs_obj_is_extensible(vm, argv[0]));
}

static XjsVal fn_ObjProto_hasOwnProperty(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc < 1) return xjs_bool(false);
    return xjs_bool(xjs_obj_has_own(vm, this_v, argv[0]));
}

static XjsVal fn_ObjProto_isPrototypeOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc < 1 || !is_object_value(argv[0])) return xjs_bool(false);
    if (xjs_is_null(this_v) || xjs_is_undefined(this_v)) return throw_te(vm, "Invalid receiver");
    XjsVal cur = xjs_get_proto(vm, argv[0]);
    for (int g = 0; g < 64 && !xjs_is_null(cur) && !xjs_is_undefined(cur); g++) {
        if (xjs_has_exception(vm)) return xjs_bool(false);
        if (xjs_strict_eq(vm, cur, this_v)) return xjs_bool(true);
        cur = xjs_get_proto(vm, cur);
    }
    return xjs_bool(false);
}

static XjsVal fn_ObjProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    if (xjs_is_undefined(this_v)) return mk_str(vm, "[object Undefined]");
    if (xjs_is_null(this_v)) return mk_str(vm, "[object Null]");
    if (xjs_is_array(this_v)) return mk_str(vm, xjs_is_arguments(vm, this_v) ? "[object Arguments]" : "[object Array]");
    if (xjs_is_string(this_v)) return mk_str(vm, "[object String]");
    if (xjs_is_number(this_v)) return mk_str(vm, "[object Number]");
    if (xjs_is_bool(this_v)) return mk_str(vm, "[object Boolean]");
    if (xjs_is_function(this_v)) return mk_str(vm, "[object Function]");
    if (xjs_is_symbol(this_v)) return mk_str(vm, "[object Symbol]");
    if (xjs_is_bigint(this_v)) return mk_str(vm, "[object BigInt]");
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
        XjsVal primitive;
        if (xjs_obj_get_special(vm, this_v, &sk, &primitive, NULL, NULL, NULL)) {
            if (sk == XJS_OBJ_BOXED_STRING) return mk_str(vm, "[object String]");
            if (sk == XJS_OBJ_BOXED_PRIMITIVE) {
                if (xjs_is_number(primitive)) return mk_str(vm, "[object Number]");
                if (xjs_is_bool(primitive)) return mk_str(vm, "[object Boolean]");
            }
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

static XjsVal fn_ObjProto_toLocaleString(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal f = xjs_obj_get(vm, self, "toString"), out = xjs_undefined();
    if (!xjs_has_exception(vm)) xjs_call(vm, f, self, 0, NULL, &out);
    return out;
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

static XjsVal fn_restricted_property(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v; (void)argc; (void)argv;
    return throw_te(vm, "Restricted function property");
}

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
    if (argc > 1 && !xjs_is_null(argv[1]) && !xjs_is_undefined(argv[1]))
        return xjs_apply_list(vm, this_v, this_arg, argv[1], false);
    XjsVal res = xjs_undefined();
    xjs_call(vm, this_v, this_arg, 0, NULL, &res);
    return res;
}

static XjsVal fn_FuncProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    if (!is_callable(vm, this_v)) return throw_te(vm, "Expected a callable receiver");
    XjsVal label = xjs_builtin_name(vm, this_v);
    size_t len = 0;
    const char *name = xjs_is_string(label) ? xjs_as_cstr(vm, label, &len) : NULL;
    if (!name || len > 96) len = 0;
    size_t start = 0, end = len;
    if (len > 4 && (!memcmp(name, "get ", 4) || !memcmp(name, "set ", 4))) start = 4;
    if (end - start > 9 && !memcmp(name + start, "[Symbol.", 8) && name[end - 1] == ']') {
        start += 8;
        end--;
    }
    for (size_t i = start; i < end; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '$' || c == '_' ||
              (i != start && c >= '0' && c <= '9'))) {
            len = 0;
            break;
        }
    }
    char buf[128];
    int n = snprintf(buf, sizeof buf, "function %.*s() { [native code] }", (int)len, name ? name : "");
    return xjs_string(vm, buf, (size_t)n);
}

static XjsVal fn_FuncProto_bind(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (!is_callable(vm, this_v)) return throw_te(vm, "Expected a callable receiver");
    XjsVal parent = xjs_get_proto(vm, this_v);
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal bf = xjs_new_object_proto(vm, parent);
    XjsVal bound_this = argc > 0 ? argv[0] : xjs_undefined();
    XjsVal bound_args = xjs_new_array(vm);
    for (int i = 1; i < argc; i++) xjs_arr_push(vm, bound_args, argv[i]);
    xjs_obj_set_special(vm, bf, XJS_OBJ_BOUND_FN, this_v, bound_this, bound_args, 0.0);
    xjs_pin(vm, bf);
    double length = 0;
    if (xjs_obj_has_own(vm, this_v, mk_str(vm, "length")) && !xjs_has_exception(vm)) {
        XjsVal size = xjs_obj_get(vm, this_v, "length");
        if (xjs_is_number(size))
            length = fmax(0, trunc(xjs_as_f64(size)) - (argc > 1 ? argc - 1 : 0));
    }
    if (!xjs_has_exception(vm)) {
        def_val(vm, bf, "length", xjs_f64(length), XJS_PROP_CONFIGURABLE);
        XjsVal name = xjs_obj_get(vm, this_v, "name");
        if (!xjs_has_exception(vm)) {
            XjsVal prefix = mk_str(vm, "bound ");
            if (xjs_is_string(name)) prefix = xjs_string_concat(vm, prefix, 1, &name);
            def_val(vm, bf, "name", prefix, XJS_PROP_CONFIGURABLE);
        }
    }
    xjs_unpin(vm, bf);
    return bf;
}

static XjsVal eval_source(XjsVm *vm, const char *source, size_t len, bool strict) {
    XjsVal out = xjs_undefined();
    if (xjs_eval_source(vm, source, len, &out, strict) == XJS_ERR_SYNTAX) {
        XjsVal message = mk_str(vm, xjs_last_error_msg(vm));
        XjsVal syntax = xjs_error_constructor(vm, "SyntaxError");
        XjsVal error;
        if (xjs_construct(vm, syntax, 1, &message, &error) == XJS_OK) xjs_throw(vm, error);
        return xjs_undefined();
    }
    return out;
}

static XjsVal fn_Function_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    static const char *const heads[] = {
        "(function(", "(async function(",
        "(function*(", "(async function*("
    };
    const char *head = heads[(uintptr_t)ud];
    XjsVal parts[XJS_MAX_ARGS], result = xjs_undefined();
    int count = 0;
    size_t cap = strlen(head) + 12;
    /* ToString has observable side effects. Convert once in argument order,
       retaining each temporary while subsequent conversions can run JS. */
    for (int i = 0; i < argc; i++) {
        size_t len = 0;
        XjsVal part = xjs_coerce_string(vm, argv[i]);
        if (xjs_has_exception(vm) || !xjs_is_string(part)) goto done;
        xjs_pin(vm, part);
        parts[count++] = part;
        xjs_as_cstr(vm, part, &len);
        if (len >= SIZE_MAX - cap) { throw_re(vm, "Function source too large"); goto done; }
        cap += len + 1;
    }
    char *buf = malloc(cap);
    if (!buf) { throw_re(vm, "Function source too large"); goto done; }
    size_t pos = strlen(head);
    memcpy(buf, head, pos);
    for (int i = 0; i < argc - 1; i++) {
        if (i) buf[pos++] = ',';
        size_t len = 0;
        const char *s = xjs_as_cstr(vm, parts[i], &len);
        if (len) { memcpy(buf + pos, s, len); pos += len; }
    }
    memcpy(buf + pos, "\n){\n", 4); pos += 4;
    if (argc) {
        size_t len = 0;
        const char *s = xjs_as_cstr(vm, parts[argc - 1], &len);
        if (len) { memcpy(buf + pos, s, len); pos += len; }
    }
    memcpy(buf + pos, "\n})", 4); pos += 3;
    result = eval_source(vm, buf, pos, false);
    free(buf);
    if (xjs_is_function(result) && !xjs_has_exception(vm)) {
        xjs_pin(vm, result);
        XjsVal proto = constructor_prototype(vm, xjs_get_new_target(vm), xjs_undefined());
        if (is_object_value(proto) && !xjs_has_exception(vm)) xjs_set_proto(vm, result, proto);
        xjs_unpin(vm, result);
        if (xjs_has_exception(vm)) goto done;
        /* SetFunctionName does not introduce a lexical binding. */
        def_val(vm, result, "name", mk_str(vm, "anonymous"), XJS_PROP_CONFIGURABLE);
    }
done:
    while (count) xjs_unpin(vm, parts[--count]);
    return result;
}

static XjsVal fn_eval(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1) return xjs_undefined();
    if (!xjs_is_string(argv[0])) return argv[0];
    size_t len = 0;
    const char *s = xjs_as_cstr(vm, argv[0], &len);
    /* Compiling the string can grow the module's own atom storage. */
    if (!len) return xjs_undefined();
    char *copy = malloc(len);
    if (!copy) return throw_re(vm, "Cannot allocate eval source");
    memcpy(copy, s, len);
    XjsVal out = eval_source(vm, copy, len, ud != NULL);
    free(copy);
    return out;
}

/* ─── Proxy & Reflect ───────────────────────────────────────────────────── */

static XjsVal fn_Proxy_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    bool revocable = ud != NULL;
    if (!revocable && xjs_is_undefined(xjs_get_new_target(vm)))
        return throw_te(vm, "Proxy requires new");
    if (argc < 2) return throw_te(vm, "Proxy requires a target and a handler");
    return xjs_proxy_create(vm, argv[0], argv[1], revocable);
}

static XjsVal fn_Reflect_get(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (!argc) return throw_te(vm, "Expected an object");
    return xjs_reflect_get(vm, argv[0], argc > 1 ? argv[1] : xjs_undefined(), argc > 2 ? argv[2] : argv[0]);
}
static XjsVal fn_Reflect_set(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (!argc) return throw_te(vm, "Expected an object");
    return xjs_bool(xjs_reflect_set(vm, argv[0], argc > 1 ? argv[1] : xjs_undefined(),
                                    argc > 2 ? argv[2] : xjs_undefined(), argc > 3 ? argv[3] : argv[0]));
}
static XjsVal fn_Reflect_has(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (!argc || !is_object_value(argv[0])) return throw_te(vm, "Expected an object");
    return xjs_bool(xjs_obj_has(vm, argv[0], argc > 1 ? argv[1] : xjs_undefined()));
}
static XjsVal fn_Reflect_deleteProperty(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (!argc || !is_object_value(argv[0])) return throw_te(vm, "Expected an object");
    return xjs_bool(xjs_obj_delete(vm, argv[0], argc > 1 ? argv[1] : xjs_undefined()));
}
static XjsVal fn_Reflect_ownKeys(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (!argc || !is_object_value(argv[0]))
        return throw_te(vm, "Reflect.ownKeys requires an object");
    return xjs_obj_own_keys(vm, argv[0], 1, 1);
}
static XjsVal fn_Reflect_apply(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 3) return throw_te(vm, "Reflect.apply requires 3 arguments");
    return xjs_apply_list(vm, argv[0], argv[1], argv[2], false);
}
static XjsVal fn_Reflect_construct(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 2) return throw_te(vm, "Reflect.construct requires 2 arguments");
    return xjs_apply_list(vm, argv[0], argc > 2 ? argv[2] : argv[0], argv[1], true);
}
static XjsVal fn_Reflect_defineProperty(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (!argc) return throw_te(vm, "Reflect.defineProperty requires an object");
    return xjs_define_property(vm, argv[0], argc > 1 ? argv[1] : xjs_undefined(),
                               argc > 2 ? argv[2] : xjs_undefined(), true);
}

/* ─── Array & Array.prototype ───────────────────────────────────────────── */

static XjsVal fn_Array_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal target = xjs_get_new_target(vm);
    XjsVal proto = xjs_is_undefined(target) ? xjs_undefined() : xjs_obj_get(vm, target, "prototype");
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal a = xjs_new_array(vm);
    if (is_object_value(proto) && !xjs_set_proto(vm, a, proto)) return xjs_undefined();
    if (argc == 1 && xjs_is_number(argv[0])) {
        double n = xjs_as_f64(argv[0]);
        if (!(n >= 0 && n <= UINT32_MAX && floor(n) == n)) return throw_re(vm, "Invalid array length");
        xjs_arr_set_len(vm, a, (uint32_t)n);
        return a;
    }
    for (int i = 0; i < argc; i++) xjs_arr_push(vm, a, argv[i]);
    return a;
}

static XjsVal fn_Array_isArray(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v;
    return xjs_bool(argc > 0 && xjs_array_is_array(vm, argv[0]));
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
        bool ok = xjs_to_boolean(vm, r);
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
    if (xjs_is_null(this_v) || xjs_is_undefined(this_v)) return throw_te(vm, "Invalid receiver");
    XjsVal length = xjs_is_array(this_v) ? xjs_f64(xjs_arr_len(vm, this_v)) : xjs_obj_get(vm, this_v, "length");
    if (xjs_is_bigint(length) || xjs_is_symbol(length) ||
        (argc && (xjs_is_bigint(argv[0]) || xjs_is_symbol(argv[0]))))
        return throw_te(vm, "Invalid index or length");
    double len = xjs_as_f64(xjs_to_number(vm, length));
    if (!(len > 0)) return xjs_undefined();
    len = trunc(fmin(len, 9007199254740991.0));
    double index = argc ? xjs_as_f64(xjs_to_number(vm, argv[0])) : 0;
    index = isnan(index) ? 0 : trunc(index);
    if (index < 0) index += len;
    if (index < 0 || index >= len) return xjs_undefined();
    if (xjs_is_array(this_v)) return xjs_obj_get_val(vm, this_v, xjs_i32((int32_t)index));
    return xjs_obj_get_val(vm, this_v, xjs_f64(index));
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
    return xjs_join_list(vm, this_v, argc && !ud ? argv[0] : xjs_undefined(), ud != NULL, false);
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
    if (xjs_is_undefined(this_v) || xjs_is_null(this_v))
        return throw_te(vm, "Expected a non-null receiver");
    XjsVal length = xjs_obj_get(vm, this_v, "length");
    if (xjs_has_exception(vm)) return xjs_undefined();
    double count = xjs_coerce_number(vm, length);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (argc < 1 || !is_callable(vm, argv[0]))
        return throw_te(vm, "Expected a callback");
    if (count > UINT32_MAX) return throw_re(vm, "Array length out of range");
    uint32_t n = count > 0 ? (uint32_t)count : 0;
    XjsVal fn = argv[0], targ = argc > 1 ? argv[1] : xjs_undefined();
    XjsVal out = mode == 0 ? xjs_undefined() : xjs_new_array(vm);
    if (mode != 0) xjs_pin(vm, out);
    if (mode == 1 && !xjs_arr_set_len(vm, out, n)) goto done;
    for (uint32_t i = 0; i < n; i++) {
        XjsVal key = i <= INT32_MAX ? xjs_i32((int32_t)i) : xjs_f64((double)i);
        if (!xjs_is_string(this_v) && !xjs_is_typed_array(this_v) && !xjs_obj_has(vm, this_v, key)) {
            if (xjs_has_exception(vm)) break;
            continue;
        }
        XjsVal el = xjs_obj_get_val(vm, this_v, key);
        if (xjs_has_exception(vm)) break;
        XjsVal a[3] = { el, key, this_v }, r = xjs_undefined();
        if (xjs_call(vm, fn, targ, 3, a, &r) != XJS_OK) break;
        if (mode == 1) {
            if (!xjs_arr_set(vm, out, i, r)) break;
        } else if (mode == 2 && xjs_to_boolean(vm, r)) xjs_arr_push(vm, out, el);
    }
done:
    if (mode != 0) xjs_unpin(vm, out);
    return xjs_has_exception(vm) ? xjs_undefined() : out;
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

/* ─── String & String.prototype ─────────────────────────────────────────── */

static XjsVal fn_BoxedPrim_valueOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    if (xjs_is_string(this_v)) return this_v;
    XjsVal primitive;
    uint8_t kind;
    if (xjs_obj_get_special(vm, this_v, &kind, &primitive, NULL, NULL, NULL) &&
        kind == XJS_OBJ_BOXED_STRING)
        return primitive;
    return throw_te(vm, "String receiver required");
}

static void init_boxed_string(XjsVm *vm, XjsVal obj, XjsVal value) {
    xjs_obj_set_special(vm, obj, XJS_OBJ_BOXED_STRING, value, xjs_undefined(), xjs_undefined(), 0);
    def_val(vm, obj, "length", xjs_obj_get(vm, value, "length"), 0);
}

static XjsVal fn_String_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal target = xjs_get_new_target(vm);
    XjsVal sv;
    if (argc == 0) sv = mk_str(vm, "");
    else if (xjs_is_symbol(argv[0]) && xjs_is_undefined(target)) sv = xjs_to_string(vm, argv[0]);
    else sv = xjs_coerce_string(vm, argv[0]);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (!xjs_is_undefined(target)) {
        xjs_pin(vm, sv);
        XjsVal box = box_primitive(vm, sv, target);
        xjs_unpin(vm, sv);
        return box;
    }
    return sv;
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
    if (xjs_is_null(this_v) || xjs_is_undefined(this_v)) return throw_te(vm, "String receiver required");
    int mode = (int)(intptr_t)ud; /* 0=both, 1=start, 2=end */
    return xjs_string_trim(vm, xjs_coerce_string(vm, this_v), mode != 2, mode != 1);
}

static XjsVal fn_StrProto_concat(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (xjs_is_null(this_v) || xjs_is_undefined(this_v)) return throw_te(vm, "String receiver required");
    return xjs_string_concat(vm, this_v, argc, argv);
}

static XjsVal fn_StrProto_wellFormed(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    if (xjs_is_null(this_v) || xjs_is_undefined(this_v)) return throw_te(vm, "String receiver required");
    return xjs_string_well_formed(vm, xjs_coerce_string(vm, this_v), ud != NULL);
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
    XjsVal v = argc == 0 ? xjs_i32(0) : xjs_is_bigint(argv[0]) ? xjs_to_number(vm, argv[0])
                                                          : xjs_f64(xjs_coerce_number(vm, argv[0]));
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal target = xjs_get_new_target(vm);
    return xjs_is_undefined(target) ? v : box_primitive(vm, v, target);
}
static XjsVal fn_Boolean_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal v = xjs_bool(argc > 0 && xjs_to_boolean(vm, argv[0]));
    XjsVal target = xjs_get_new_target(vm);
    return xjs_is_undefined(target) ? v : box_primitive(vm, v, target);
}

static XjsVal primitive_receiver(XjsVm *vm, XjsVal self, bool boolean) {
    XjsVal v = self;
    uint8_t kind;
    XjsVal data;
    if (xjs_is_object(self) && xjs_obj_get_special(vm, self, &kind, &data, NULL, NULL, NULL)
        && kind == XJS_OBJ_BOXED_PRIMITIVE) v = data;
    if (boolean ? xjs_is_bool(v) : xjs_is_number(v)) return v;
    return throw_te(vm, "Incompatible receiver");
}

static XjsVal fn_Primitive_valueOf(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    return primitive_receiver(vm, self, ud != NULL);
}

static XjsVal fn_Boolean_toString(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv; (void)ud;
    XjsVal v = primitive_receiver(vm, self, true);
    return xjs_has_exception(vm) ? xjs_undefined() : xjs_to_string(vm, v);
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
    XjsVal sv = xjs_string_trim(vm, xjs_coerce_string(vm, argv[0]), true, false);
    if (!xjs_is_string(sv)) return xjs_undefined();
    xjs_pin(vm, sv);
    int radix = argc > 1 ? xjs_as_i32(xjs_f64(xjs_coerce_number(vm, argv[1]))) : 0;
    xjs_unpin(vm, sv);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (radix != 0 && (radix < 2 || radix > 36)) return xjs_f64(NAN);
    size_t len = 0;
    const char *s = xjs_as_cstr(vm, sv, &len);
    bool neg = len && s[0] == '-';
    size_t i = neg || (len && s[0] == '+') ? 1 : 0;
    if ((!radix || radix == 16) && len - i >= 2 && s[i] == '0' && (s[i+1] == 'x' || s[i+1] == 'X')) {
        i += 2;
        radix = 16;
    }
    if (!radix) radix = 10;
    size_t first = i;
    double magnitude = 0;
    for (; i < len; ++i) {
        unsigned c = (unsigned char)s[i];
        unsigned digit = c >= '0' && c <= '9' ? c - '0' :
                         c >= 'a' && c <= 'z' ? c - 'a' + 10 :
                         c >= 'A' && c <= 'Z' ? c - 'A' + 10 : 36;
        if (digit >= (unsigned)radix) break;
        magnitude = magnitude * radix + digit;
    }
    if (first == i) return xjs_f64(NAN);
    return xjs_f64(neg ? -magnitude : magnitude);
}
static XjsVal fn_parseFloat(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1) return xjs_f64(NAN);
    XjsVal sv = xjs_string_trim(vm, xjs_coerce_string(vm, argv[0]), true, false);
    if (!xjs_is_string(sv)) return xjs_undefined();
    size_t len = 0;
    const char *s = xjs_as_cstr(vm, sv, &len);
    bool neg = len && s[0] == '-';
    size_t i = neg || (len && s[0] == '+') ? 1 : 0;
    if (len - i >= 8 && !memcmp(s + i, "Infinity", 8)) return xjs_f64(neg ? -INFINITY : INFINITY);
    if (i == len || (s[i] != '.' && (s[i] < '0' || s[i] > '9'))) return xjs_f64(NAN);
    if (len - i >= 2 && s[i] == '0' && (s[i+1] == 'x' || s[i+1] == 'X')) return xjs_f64(neg ? -0.0 : 0.0);
    char *end = NULL;
    double d = strtod(s, &end);
    return end == s ? xjs_f64(NAN) : xjs_f64(d);
}
static XjsVal fn_NumProto_toFixed(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    this_v = primitive_receiver(vm, this_v, false);
    if (xjs_has_exception(vm)) return xjs_undefined();
    double d = xjs_as_f64(this_v);
    double precision = argc > 0 ? trunc(xjs_coerce_number(vm, argv[0])) : 0;
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (precision < 0 || precision > 100) return throw_re(vm, "toFixed() digits out of range");
    if (!isfinite(d) || fabs(d) >= 1e21) return xjs_to_string(vm, this_v);
    if (d == 0) d = 0;
    int digits = isnan(precision) ? 0 : (int)precision;
    char buf[160]; int n = snprintf(buf, sizeof(buf), "%.*f", digits, d);
    return xjs_string(vm, buf, (size_t)n);
}
static XjsVal fn_NumProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    this_v = primitive_receiver(vm, this_v, false);
    if (xjs_has_exception(vm)) return xjs_undefined();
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
    for (int i = 0; i < argc && i < 1; ++i)
        if (xjs_is_bigint(argv[i])) return throw_te(vm, "Cannot convert BigInt to Number");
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
    for (int i = 0; i < argc && i < 2; ++i)
        if (xjs_is_bigint(argv[i])) return throw_te(vm, "Cannot convert BigInt to Number");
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
    for (int i = 0; i < argc; ++i)
        if (xjs_is_bigint(argv[i])) return throw_te(vm, "Cannot convert BigInt to Number");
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
    for (int i = 0; i < argc; ++i)
        if (xjs_is_bigint(argv[i])) return throw_te(vm, "Cannot convert BigInt to Number");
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
    if (xjs_is_undefined(xjs_get_new_target(vm)) && ud == NULL) {
        time_t now = time(NULL);
        struct tm local;
        char buf[96];
        if (!localtime_r(&now, &local)) return mk_str(vm, "Invalid Date");
        size_t n = strftime(buf, sizeof buf, "%a %b %d %Y %H:%M:%S GMT%z (%Z)", &local);
        return xjs_string(vm, buf, n);
    }
    double ms = floor(now_epoch_ms());
    if (argc == 1) {
        if (xjs_is_string(argv[0])) {
            size_t l = 0; const char *s = xjs_as_cstr(vm, argv[0], &l);
            struct tm t; memset(&t, 0, sizeof(t));
            int yr = 0, mo = 1, da = 1, hr = 0, mi = 0, se = 0, msp = 0;
            if (s && l >= 7 && !memcmp(s, "-000000", 7)) {
                ms = NAN;
            } else if (s && sscanf(s, "%d-%d-%dT%d:%d:%d.%d", &yr, &mo, &da, &hr, &mi, &se, &msp) >= 3) {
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
    XjsVal proto = constructor_prototype(vm, xjs_get_new_target(vm), xjs_class_get_proto(vm, xjs_get_global(vm, "Date")));
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal obj = xjs_new_object_proto(vm, proto);
    xjs_obj_set_special(vm, obj, XJS_OBJ_DATE, xjs_undefined(), xjs_undefined(), xjs_undefined(), ms);
    return obj;
}
static XjsVal fn_Date_UTC(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v;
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
    XjsVal d = fn_Date_ctor(vm, (void *)1, xjs_undefined(), 1, argv);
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
    if (argc > 0 && (xjs_is_array(argv[0]) || xjs_is_string(argv[0]))) {
        XjsVal items = xjs_is_string(argv[0]) ? xjs_string_chars(vm, argv[0], true, UINT32_MAX) : argv[0];
        uint32_t n = xjs_arr_len(vm, items);
        for (uint32_t i = 0; i < n; i++) xjs_map_set(vm, s, xjs_arr_get(vm, items, i), xjs_bool(true));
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
    if (xjs_is_undefined(xjs_get_new_target(vm))) return throw_te(vm, "WeakRef requires new");
    if (argc < 1 || !is_object_value(argv[0])) return throw_te(vm, "WeakRef target must be an object");
    XjsVal proto = constructor_prototype(vm, xjs_get_new_target(vm), xjs_class_get_proto(vm, xjs_get_global(vm, "WeakRef")));
    if (xjs_has_exception(vm)) return xjs_undefined();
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
    if (xjs_is_undefined(xjs_get_new_target(vm))) return throw_te(vm, "FinalizationRegistry requires new");
    if (argc == 0 || !is_callable(vm, argv[0])) return throw_te(vm, "Expected a cleanup callback");
    XjsVal proto = constructor_prototype(vm, xjs_get_new_target(vm), xjs_class_get_proto(vm, xjs_get_global(vm, "FinalizationRegistry")));
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal fr = xjs_new_object_proto(vm, proto);
    xjs_obj_set_special(vm, fr, XJS_OBJ_FINREG, argc > 0 ? argv[0] : xjs_undefined(), xjs_undefined(), xjs_undefined(), 0.0);
    return fr;
}
static XjsVal fn_FinReg_noop(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v; (void)argc; (void)argv;
    return xjs_undefined();
}

/* ─── Promise & JSON & queueMicrotask ───────────────────────────────────── */

static XjsVal fn_Promise_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    XjsVal target = xjs_get_new_target(vm);
    if (xjs_is_undefined(target)) return throw_te(vm, "Promise requires new");
    if (!argc || !is_callable(vm, argv[0])) return throw_te(vm, "Expected promise executor");
    XjsVal proto = constructor_prototype(vm, target, xjs_undefined());
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal p = xjs_new_promise(vm);
    if (!xjs_is_promise(p)) return xjs_undefined();
    xjs_pin(vm, p);
    if (is_object_value(proto) && xjs_get_proto(vm, p) != proto) xjs_set_proto(vm, p, proto);
    XjsVal a[] = { xjs_promise_resolver(p, false), xjs_promise_resolver(p, true) }, dummy;
    xjs_call(vm, argv[0], xjs_undefined(), 2, a, &dummy);
    if (xjs_has_exception(vm)) {
        XjsVal err = xjs_get_exception(vm);
        xjs_clear_exception(vm);
        xjs_promise_reject(vm, p, err);
    }
    xjs_unpin(vm, p);
    return p;
}
static XjsVal fn_is_promise(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)this_v;
    return xjs_bool(argc && xjs_is_promise(argv[0]));
}
static XjsVal fn_is_constructor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(argc && xjs_is_constructor(vm, argv[0]));
}
static XjsVal fn_then_raw(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return argc == 3 ? xjs_promise_then(vm, argv[0], argv[1], argv[2]) : xjs_undefined();
}
static XjsVal fn_queueMicrotask(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc > 0) xjs_enqueue_callback(vm, argv[0], xjs_undefined());
    return xjs_undefined();
}

/* ─── Error Subclasses ──────────────────────────────────────────────────── */

/* ─── Console ───────────────────────────────────────────────────────────── */

static XjsVal fn_console_log(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    for (int i = 0; i < argc; i++) {
        if (i > 0) fputc(' ', stdout);
        XjsVal sv = xjs_to_string(vm, argv[i]);
        size_t l = 0; const char *s = xjs_as_cstr(vm, sv, &l);
        if (s) fwrite(s, 1, l, stdout);
        if (xjs_is_bigint(argv[i])) fputc('n', stdout);
    }
    fputc('\n', stdout);
    return xjs_undefined();
}

/* ─── Master Installer ──────────────────────────────────────────────────── */

void xjs_install_stdlib(XjsVm *vm) {
    XjsVal G = xjs_global_object(vm);

    /* Object.prototype & Object */
    XjsVal obj_ctor = xjs_stdlib_ctor(vm, "Object", 1, fn_Object_ctor, NULL);
    XjsVal obj_proto = xjs_class_get_proto(vm, obj_ctor);
    xjs_set_proto(vm, obj_proto, xjs_null());
    xjs_set_builtin_proto(vm, XJS_PROTO_OBJECT, obj_proto);
    def_fn(vm, obj_proto, "hasOwnProperty", 1, fn_ObjProto_hasOwnProperty, NULL);
    def_fn(vm, obj_proto, "isPrototypeOf", 1, fn_ObjProto_isPrototypeOf, NULL);
    def_fn(vm, obj_proto, "propertyIsEnumerable", 1, fn_ObjProto_propertyIsEnumerable, NULL);
    def_fn(vm, obj_proto, "toString", 0, fn_ObjProto_toString, NULL);
    def_fn(vm, obj_proto, "toLocaleString", 0, fn_ObjProto_toLocaleString, NULL);
    def_fn(vm, obj_proto, "valueOf", 0, fn_ObjProto_valueOf, NULL);

    def_fn(vm, obj_ctor, "create", 1, fn_Object_create, NULL);
    def_fn(vm, obj_ctor, "assign", 2, fn_Object_assign, NULL);
    def_fn(vm, obj_ctor, "defineProperty", 3, fn_Object_defineProperty, NULL);
    def_fn(vm, obj_ctor, "defineProperties", 2, fn_Object_defineProperties, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertyDescriptor", 2, fn_Object_getOwnPropertyDescriptor, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertyDescriptors", 1, fn_Object_getOwnPropertyDescriptors, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertyNames", 1, fn_Object_getOwnPropertyNames, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertySymbols", 1, fn_Object_getOwnPropertySymbols, NULL);
    def_fn(vm, obj_ctor, "getPrototypeOf", 1, fn_Object_getPrototypeOf, NULL);
    def_fn(vm, obj_ctor, "setPrototypeOf", 2, fn_Object_setPrototypeOf, NULL);
    def_fn(vm, obj_ctor, "keys", 1, fn_Object_keys, NULL);
    def_fn(vm, obj_ctor, "values", 1, fn_Object_values, NULL);
    def_fn(vm, obj_ctor, "entries", 1, fn_Object_entries, NULL);
    def_fn(vm, obj_ctor, "fromEntries", 1, fn_Object_fromEntries, NULL);
    def_fn(vm, obj_ctor, "is", 2, fn_Object_is, NULL);
    def_fn(vm, obj_ctor, "hasOwn", 2, fn_Object_hasOwn, NULL);
    def_fn(vm, obj_ctor, "freeze", 1, fn_Object_freeze, NULL);
    def_fn(vm, obj_ctor, "isFrozen", 1, fn_Object_isFrozen, NULL);
    def_fn(vm, obj_ctor, "seal", 1, fn_Object_preventExtensions, NULL);
    def_fn(vm, obj_ctor, "preventExtensions", 1, fn_Object_preventExtensions, NULL);
    def_fn(vm, obj_ctor, "isExtensible", 1, fn_Object_isExtensible, NULL);
    xjs_set_global(vm, "Object", obj_ctor);

    /* Function.prototype & Function */
    XjsVal fn_ctor = xjs_stdlib_ctor(vm, "Function", 1, fn_Function_ctor, NULL);
    XjsVal fn_proto = xjs_class_get_proto(vm, fn_ctor);
    xjs_set_proto(vm, fn_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_FUNCTION, fn_proto);
    def_fn(vm, fn_proto, "call", 1, fn_FuncProto_call, NULL);
    def_fn(vm, fn_proto, "apply", 2, fn_FuncProto_apply, NULL);
    def_fn(vm, fn_proto, "bind", 1, fn_FuncProto_bind, NULL);
    def_fn(vm, fn_proto, "toString", 0, fn_FuncProto_toString, NULL);
    def_val(vm, fn_proto, "name", mk_str(vm, ""), XJS_PROP_CONFIGURABLE);
    def_val(vm, fn_proto, "length", xjs_i32(0), XJS_PROP_CONFIGURABLE);
    XjsVal restricted = xjs_new_native_function(vm, fn_restricted_property, NULL);
    def_val(vm, restricted, "length", xjs_i32(0), 0);
    def_val(vm, restricted, "name", mk_str(vm, ""), 0);
    xjs_obj_prevent_extensions(vm, restricted);
    xjs_obj_define_prop(vm, fn_proto, mk_str(vm, "caller"), XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                        xjs_undefined(), restricted, restricted);
    xjs_obj_define_prop(vm, fn_proto, mk_str(vm, "arguments"), XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                        xjs_undefined(), restricted, restricted);
    xjs_set_global(vm, "Function", fn_ctor);
    static const char *const types[] = { "AsyncFunction", "GeneratorFunction", "AsyncGeneratorFunction" };
    for (int i = 0; i < 3; ++i) {
        XjsVal ctor = xjs_stdlib_ctor(vm, types[i], 1, fn_Function_ctor, (void *)(uintptr_t)(i + 1));
        XjsVal proto = xjs_class_get_proto(vm, ctor);
        xjs_set_proto(vm, ctor, fn_ctor);
        xjs_set_proto(vm, proto, fn_proto);
        def_val(vm, proto, "constructor", ctor, XJS_PROP_CONFIGURABLE);
        xjs_obj_define_prop(vm, proto, xjs_well_known_symbol(2), XJS_PROP_CONFIGURABLE,
                            mk_str(vm, types[i]), xjs_undefined(), xjs_undefined());
        xjs_set_builtin_proto(vm, XJS_PROTO_ASYNC_FUNCTION + i, proto);
    }
    xjs_set_global(vm, "eval", xjs_native_info(vm, xjs_register_eval(vm, fn_eval), "eval", 1));

    /* Symbol */
    xjs_set_global(vm, "Symbol", xjs_native_info(vm, xjs_symbol_builtin(), "Symbol", 0));

    /* Proxy & Reflect */
    XjsVal proxy_ctor = xjs_stdlib_ctor(vm, "Proxy", 2, fn_Proxy_ctor, NULL);
    xjs_class_set_proto(vm, proxy_ctor, xjs_undefined());
    def_fn(vm, proxy_ctor, "revocable", 2, fn_Proxy_ctor, (void *)(uintptr_t)1);
    xjs_set_global(vm, "Proxy", proxy_ctor);
    def_val(vm, G, "Proxy", proxy_ctor, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);

    XjsVal reflect = xjs_new_object_proto(vm, obj_proto);
    def_fn(vm, reflect, "get", 2, fn_Reflect_get, NULL);
    def_fn(vm, reflect, "set", 3, fn_Reflect_set, NULL);
    def_fn(vm, reflect, "has", 2, fn_Reflect_has, NULL);
    def_fn(vm, reflect, "deleteProperty", 2, fn_Reflect_deleteProperty, NULL);
    def_fn(vm, reflect, "ownKeys", 1, fn_Reflect_ownKeys, NULL);
    def_fn(vm, reflect, "getOwnPropertyDescriptor", 2, fn_Object_getOwnPropertyDescriptor, (void *)(uintptr_t)1);
    def_fn(vm, reflect, "defineProperty", 3, fn_Reflect_defineProperty, NULL);
    def_fn(vm, reflect, "getPrototypeOf", 1, fn_Object_getPrototypeOf, (void *)(uintptr_t)1);
    def_fn(vm, reflect, "setPrototypeOf", 2, fn_Object_setPrototypeOf, (void *)(uintptr_t)1);
    def_fn(vm, reflect, "apply", 3, fn_Reflect_apply, NULL);
    def_fn(vm, reflect, "construct", 2, fn_Reflect_construct, NULL);
    def_fn(vm, reflect, "isExtensible", 1, fn_Object_isExtensible, (void *)(uintptr_t)1);
    def_fn(vm, reflect, "preventExtensions", 1, fn_Object_preventExtensions, (void *)(uintptr_t)1);
    xjs_set_global(vm, "Reflect", reflect);
    def_val(vm, G, "Reflect", reflect, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    xjs_obj_define_prop(vm, reflect, xjs_well_known_symbol(2), XJS_PROP_CONFIGURABLE,
                        mk_str(vm, "Reflect"), xjs_undefined(), xjs_undefined());

    /* Array & Array.prototype */
    XjsVal arr_ctor = xjs_stdlib_ctor(vm, "Array", 1, fn_Array_ctor, NULL);
    XjsVal arr_proto = xjs_class_get_proto(vm, arr_ctor);
    xjs_set_proto(vm, arr_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_ARRAY, arr_proto);
    def_val(vm, arr_proto, "length", xjs_i32(0), XJS_PROP_WRITABLE);
    def_fn(vm, arr_ctor, "isArray", 1, fn_Array_isArray, NULL);
    def_val(vm, arr_ctor, "from", xjs_native_info(vm, xjs_array_from_builtin(), "from", 1), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_fn(vm, arr_ctor, "of", 0, fn_Array_of, NULL);
    def_fn(vm, arr_proto, "push", 1, fn_ArrProto_push, NULL);
    def_fn(vm, arr_proto, "pop", 0, fn_ArrProto_pop, NULL);
    def_fn(vm, arr_proto, "slice", 2, fn_ArrProto_slice, NULL);
    def_fn(vm, arr_proto, "join", 1, fn_ArrProto_join, NULL);
    def_fn(vm, arr_proto, "toLocaleString", 0, fn_ArrProto_join, (void *)1);
    def_fn(vm, arr_proto, "indexOf", 1, fn_ArrProto_indexOf, (void *)0);
    def_fn(vm, arr_proto, "includes", 1, fn_ArrProto_indexOf, (void *)1);
    def_fn(vm, arr_proto, "forEach", 1, fn_ArrProto_iter_cb, (void *)0);
    def_fn(vm, arr_proto, "map", 1, fn_ArrProto_iter_cb, (void *)1);
    def_fn(vm, arr_proto, "filter", 1, fn_ArrProto_iter_cb, (void *)2);
    def_fn(vm, arr_proto, "reduce", 1, fn_ArrProto_reduce, NULL);
    def_fn(vm, arr_proto, "fill", 1, fn_ArrProto_fill, NULL);
    def_fn(vm, arr_proto, "shift", 0, fn_ArrProto_shift, NULL);
    def_fn(vm, arr_proto, "unshift", 1, fn_ArrProto_unshift, NULL);
    def_fn(vm, arr_proto, "splice", 2, fn_ArrProto_splice, NULL);
    def_fn(vm, arr_proto, "concat", 1, fn_ArrProto_concat, NULL);
    def_fn(vm, arr_proto, "reverse", 0, fn_ArrProto_reverse, NULL);
    def_fn(vm, arr_proto, "sort", 1, fn_ArrProto_sort, NULL);
    def_fn(vm, arr_proto, "find", 1, fn_ArrProto_find_impl, (void *)0);
    def_fn(vm, arr_proto, "findIndex", 1, fn_ArrProto_find_impl, (void *)1);
    def_fn(vm, arr_proto, "some", 1, fn_ArrProto_find_impl, (void *)2);
    def_fn(vm, arr_proto, "every", 1, fn_ArrProto_find_impl, (void *)3);
    def_fn(vm, arr_proto, "lastIndexOf", 1, fn_ArrProto_lastIndexOf, NULL);
    def_fn(vm, arr_proto, "at", 1, fn_ArrProto_at, NULL);
    def_fn(vm, arr_proto, "flat", 0, fn_ArrProto_flat, NULL);
    def_fn(vm, arr_proto, "flatMap", 1, fn_ArrProto_flatMap, NULL);
    def_fn(vm, arr_proto, "reduceRight", 1, fn_ArrProto_reduceRight, NULL);
    def_fn(vm, arr_proto, "toString", 0, fn_ArrProto_toString, NULL);
    def_val(vm, arr_proto, "values", xjs_native_info(vm, xjs_iterator_builtin(XJS_ITER_VALUES), "values", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, arr_proto, "keys", xjs_native_info(vm, xjs_iterator_builtin(XJS_ITER_KEYS), "keys", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, arr_proto, "entries", xjs_native_info(vm, xjs_iterator_builtin(XJS_ITER_ENTRIES), "entries", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    xjs_obj_define_prop(vm, arr_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_iterator_builtin(XJS_ITER_VALUES), xjs_undefined(), xjs_undefined());
    xjs_set_global(vm, "Array", arr_ctor);

    /* String & String.prototype */
    XjsVal str_ctor = xjs_stdlib_ctor(vm, "String", 1, fn_String_ctor, NULL);
    XjsVal str_proto = xjs_class_get_proto(vm, str_ctor);
    xjs_set_proto(vm, str_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_STRING, str_proto);
    init_boxed_string(vm, str_proto, mk_str(vm, ""));
    def_fn(vm, str_proto, "toString", 0, fn_BoxedPrim_valueOf, NULL);
    def_fn(vm, str_proto, "valueOf", 0, fn_BoxedPrim_valueOf, NULL);
    def_val(vm, str_ctor, "fromCharCode", xjs_native_info(vm, xjs_string_builtin("fromCharCode"), "fromCharCode", 1), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, str_ctor, "fromCodePoint", xjs_native_info(vm, xjs_string_builtin("fromCodePoint"), "fromCodePoint", 1), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    static const struct { const char *name; uint8_t length; } text_methods[] = {
        {"slice", 2}, {"substring", 2}, {"substr", 2}, {"indexOf", 1},
        {"lastIndexOf", 1}, {"includes", 1}, {"startsWith", 1}, {"endsWith", 1},
        {"charAt", 1}, {"charCodeAt", 1}, {"codePointAt", 1}, {"at", 1},
        {"repeat", 1}, {"padStart", 1}, {"padEnd", 1}, {"split", 2},
        {"replace", 2}, {"replaceAll", 2}, {"match", 1}, {"search", 1},
        {"matchAll", 1},
    };
    for (size_t i = 0; i < sizeof(text_methods) / sizeof(text_methods[0]); ++i) {
        const char *name = text_methods[i].name;
        XjsVal method = xjs_native_info(vm, xjs_string_builtin(name), name, text_methods[i].length);
        def_val(vm, str_proto, name, method, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    }
    def_fn(vm, str_proto, "toWellFormed", 0, fn_StrProto_wellFormed, (void *)1);
    def_fn(vm, str_proto, "isWellFormed", 0, fn_StrProto_wellFormed, NULL);
    xjs_obj_define_prop(vm, str_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_native_info(vm, xjs_iterator_builtin(XJS_ITER_STRING), "[Symbol.iterator]", 0), xjs_undefined(), xjs_undefined());
    def_fn(vm, str_proto, "toLowerCase", 0, fn_StrProto_case, (void *)0);
    def_fn(vm, str_proto, "toUpperCase", 0, fn_StrProto_case, (void *)1);
    def_fn(vm, str_proto, "trim", 0, fn_StrProto_trim, (void *)0);
    def_fn(vm, str_proto, "trimStart", 0, fn_StrProto_trim, (void *)1);
    def_fn(vm, str_proto, "trimLeft", 0, fn_StrProto_trim, (void *)1);
    def_fn(vm, str_proto, "trimEnd", 0, fn_StrProto_trim, (void *)2);
    def_fn(vm, str_proto, "trimRight", 0, fn_StrProto_trim, (void *)2);
    def_fn(vm, str_proto, "concat", 1, fn_StrProto_concat, NULL);
    def_fn(vm, str_proto, "localeCompare", 1, fn_StrProto_localeCompare, NULL);
    xjs_set_global(vm, "String", str_ctor);

    /* Number, Boolean, BigInt */
    XjsVal num_ctor = xjs_stdlib_ctor(vm, "Number", 1, fn_Number_ctor, NULL);
    XjsVal num_proto = xjs_class_get_proto(vm, num_ctor);
    xjs_set_proto(vm, num_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_NUMBER, num_proto);
    xjs_obj_set_special(vm, num_proto, XJS_OBJ_BOXED_PRIMITIVE, xjs_i32(0), xjs_undefined(), xjs_undefined(), 0);
    def_fn(vm, num_proto, "valueOf", 0, fn_Primitive_valueOf, NULL);
    def_fn(vm, num_ctor, "isNaN", 1, fn_Number_isNaN, NULL);
    def_fn(vm, num_ctor, "isFinite", 1, fn_Number_isFinite, NULL);
    def_fn(vm, num_ctor, "isInteger", 1, fn_Number_isInteger, NULL);
    def_fn(vm, num_ctor, "isSafeInteger", 1, fn_Number_isSafeInteger, NULL);
    def_fn(vm, num_ctor, "parseInt", 2, fn_parseInt, NULL);
    def_fn(vm, num_ctor, "parseFloat", 1, fn_parseFloat, NULL);
    def_val(vm, num_ctor, "MAX_SAFE_INTEGER", xjs_f64(9007199254740991.0), 0);
    def_val(vm, num_ctor, "MIN_SAFE_INTEGER", xjs_f64(-9007199254740991.0), 0);
    def_val(vm, num_ctor, "MAX_VALUE", xjs_f64(1.7976931348623157e308), 0);
    def_val(vm, num_ctor, "MIN_VALUE", xjs_f64(5e-324), 0);
    def_val(vm, num_ctor, "EPSILON", xjs_f64(2.220446049250313e-16), 0);
    def_val(vm, num_ctor, "NaN", xjs_f64(NAN), 0);
    def_val(vm, num_ctor, "POSITIVE_INFINITY", xjs_f64(INFINITY), 0);
    def_val(vm, num_ctor, "NEGATIVE_INFINITY", xjs_f64(-INFINITY), 0);
    def_fn(vm, num_proto, "toFixed", 1, fn_NumProto_toFixed, NULL);
    def_fn(vm, num_proto, "toString", 1, fn_NumProto_toString, NULL);
    def_fn(vm, num_proto, "toLocaleString", 0, fn_ObjProto_toLocaleString, NULL);
    xjs_set_global(vm, "Number", num_ctor);
    XjsVal bool_ctor = xjs_stdlib_ctor(vm, "Boolean", 1, fn_Boolean_ctor, NULL);
    XjsVal bool_proto = xjs_class_get_proto(vm, bool_ctor);
    xjs_set_proto(vm, bool_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_BOOLEAN, bool_proto);
    xjs_obj_set_special(vm, bool_proto, XJS_OBJ_BOXED_PRIMITIVE, xjs_bool(false), xjs_undefined(), xjs_undefined(), 0);
    def_fn(vm, bool_proto, "valueOf", 0, fn_Primitive_valueOf, (void *)1);
    def_fn(vm, bool_proto, "toString", 0, fn_Boolean_toString, NULL);
    xjs_set_global(vm, "Boolean", bool_ctor);
    xjs_set_global(vm, "BigInt", xjs_native_info(vm, xjs_bigint_builtin(), "BigInt", 1));
    xjs_set_global(vm, "parseInt", xjs_native_info(vm, xjs_new_native_function(vm, fn_parseInt, NULL), "parseInt", 2));
    xjs_set_global(vm, "parseFloat", xjs_native_info(vm, xjs_new_native_function(vm, fn_parseFloat, NULL), "parseFloat", 1));
    xjs_set_global(vm, "isNaN", xjs_native_info(vm, xjs_new_native_function(vm, fn_global_isNaN, NULL), "isNaN", 1));
    xjs_set_global(vm, "isFinite", xjs_native_info(vm, xjs_new_native_function(vm, fn_global_isFinite, NULL), "isFinite", 1));
    xjs_set_global(vm, "NaN", xjs_f64(NAN));
    xjs_set_global(vm, "Infinity", xjs_f64(INFINITY));
    xjs_set_global(vm, "undefined", xjs_undefined());
    xjs_set_global(vm, "encodeURI", xjs_native_info(vm, xjs_new_native_function(vm, fn_encodeURI_impl, (void *)0), "encodeURI", 1));
    xjs_set_global(vm, "encodeURIComponent", xjs_native_info(vm, xjs_new_native_function(vm, fn_encodeURI_impl, (void *)1), "encodeURIComponent", 1));
    xjs_set_global(vm, "decodeURI", xjs_native_info(vm, xjs_new_native_function(vm, fn_decodeURI_impl, (void *)0), "decodeURI", 1));
    xjs_set_global(vm, "decodeURIComponent", xjs_native_info(vm, xjs_new_native_function(vm, fn_decodeURI_impl, (void *)1), "decodeURIComponent", 1));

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
    for (intptr_t i = 0; i < 28; i++) def_fn(vm, math_obj, math_u[i], 1, fn_Math_unary, (void *)i);
    def_fn(vm, math_obj, "atan2", 2, fn_Math_binary, (void *)0);
    def_fn(vm, math_obj, "pow", 2, fn_Math_binary, (void *)1);
    def_fn(vm, math_obj, "imul", 2, fn_Math_binary, (void *)2);
    def_fn(vm, math_obj, "min", 2, fn_Math_minmax, (void *)0);
    def_fn(vm, math_obj, "max", 2, fn_Math_minmax, (void *)1);
    def_fn(vm, math_obj, "hypot", 2, fn_Math_hypot, NULL);
    def_fn(vm, math_obj, "random", 0, fn_Math_random, NULL);
    xjs_set_global(vm, "Math", math_obj);

    /* Date */
    XjsVal date_ctor = xjs_stdlib_ctor(vm, "Date", 7, fn_Date_ctor, NULL);
    XjsVal date_proto = xjs_class_get_proto(vm, date_ctor);
    xjs_set_proto(vm, date_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_DATE, date_proto);
    def_fn(vm, date_ctor, "now", 0, fn_Date_now, NULL);
    def_fn(vm, date_ctor, "UTC", 7, fn_Date_UTC, NULL);
    def_fn(vm, date_ctor, "parse", 1, fn_Date_parse, NULL);
    def_fn(vm, date_proto, "getTime", 0, fn_DateProto_getTime, NULL);
    def_fn(vm, date_proto, "valueOf", 0, fn_DateProto_getTime, NULL);
    def_fn(vm, date_proto, "toISOString", 0, fn_DateProto_toISOString, NULL);
    def_fn(vm, date_proto, "toJSON", 1, fn_DateProto_toISOString, NULL);
    def_fn(vm, date_proto, "toUTCString", 0, fn_DateProto_toISOString, NULL);
    def_fn(vm, date_proto, "toString", 0, fn_DateProto_toISOString, NULL);
    def_fn(vm, date_proto, "getFullYear", 0, fn_DateProto_part, (void *)0);
    def_fn(vm, date_proto, "getMonth", 0, fn_DateProto_part, (void *)1);
    def_fn(vm, date_proto, "getDate", 0, fn_DateProto_part, (void *)2);
    def_fn(vm, date_proto, "getDay", 0, fn_DateProto_part, (void *)3);
    def_fn(vm, date_proto, "getHours", 0, fn_DateProto_part, (void *)4);
    def_fn(vm, date_proto, "getMinutes", 0, fn_DateProto_part, (void *)5);
    def_fn(vm, date_proto, "getSeconds", 0, fn_DateProto_part, (void *)6);
    def_fn(vm, date_proto, "getMilliseconds", 0, fn_DateProto_part, (void *)7);
    def_fn(vm, date_proto, "getTimezoneOffset", 0, fn_DateProto_part, (void *)8);
    def_fn(vm, date_proto, "getUTCFullYear", 0, fn_DateProto_part, (void *)10);
    def_fn(vm, date_proto, "getUTCMonth", 0, fn_DateProto_part, (void *)11);
    def_fn(vm, date_proto, "getUTCDate", 0, fn_DateProto_part, (void *)12);
    def_fn(vm, date_proto, "getUTCDay", 0, fn_DateProto_part, (void *)13);
    def_fn(vm, date_proto, "getUTCHours", 0, fn_DateProto_part, (void *)14);
    def_fn(vm, date_proto, "getUTCMinutes", 0, fn_DateProto_part, (void *)15);
    def_fn(vm, date_proto, "getUTCSeconds", 0, fn_DateProto_part, (void *)16);
    def_fn(vm, date_proto, "getUTCMilliseconds", 0, fn_DateProto_part, (void *)17);
    xjs_set_global(vm, "Date", date_ctor);

    /* Map, Set, WeakMap, WeakSet, WeakRef, FinalizationRegistry */
    XjsVal map_ctor = xjs_stdlib_ctor(vm, "Map", 0, fn_Map_ctor, NULL);
    XjsVal map_proto = xjs_class_get_proto(vm, map_ctor);
    xjs_set_proto(vm, map_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_MAP, map_proto);
    def_fn(vm, map_proto, "get", 1, fn_MapProto_get, NULL);
    def_fn(vm, map_proto, "set", 2, fn_MapProto_set, NULL);
    def_fn(vm, map_proto, "has", 1, fn_MapProto_has, NULL);
    def_fn(vm, map_proto, "delete", 1, fn_MapProto_delete, NULL);
    def_fn(vm, map_proto, "clear", 0, fn_MapProto_clear, NULL);
    def_get(vm, map_proto, "size", fn_MapProto_size, NULL);
    def_val(vm, map_proto, "values", xjs_native_info(vm, xjs_iterator_builtin(XJS_MAP_VALUES), "values", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, map_proto, "keys", xjs_native_info(vm, xjs_iterator_builtin(XJS_MAP_KEYS), "keys", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, map_proto, "entries", xjs_native_info(vm, xjs_iterator_builtin(XJS_MAP_ENTRIES), "entries", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    xjs_obj_define_prop(vm, map_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_native_info(vm, xjs_iterator_builtin(XJS_MAP_ENTRIES), "entries", 0), xjs_undefined(), xjs_undefined());
    def_fn(vm, map_proto, "forEach", 1, fn_MapProto_forEach, NULL);
    xjs_set_global(vm, "Map", map_ctor);

    XjsVal set_ctor = xjs_stdlib_ctor(vm, "Set", 0, fn_Set_ctor, NULL);
    XjsVal set_proto = xjs_class_get_proto(vm, set_ctor);
    xjs_set_proto(vm, set_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_SET, set_proto);
    def_fn(vm, set_proto, "add", 1, fn_SetProto_add, NULL);
    def_fn(vm, set_proto, "has", 1, fn_MapProto_has, NULL);
    def_fn(vm, set_proto, "delete", 1, fn_MapProto_delete, NULL);
    def_fn(vm, set_proto, "clear", 0, fn_MapProto_clear, NULL);
    def_get(vm, set_proto, "size", fn_MapProto_size, NULL);
    def_val(vm, set_proto, "values", xjs_native_info(vm, xjs_iterator_builtin(XJS_SET_VALUES), "values", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, set_proto, "keys", xjs_native_info(vm, xjs_iterator_builtin(XJS_SET_VALUES), "values", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, set_proto, "entries", xjs_native_info(vm, xjs_iterator_builtin(XJS_SET_ENTRIES), "entries", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    xjs_obj_define_prop(vm, set_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_native_info(vm, xjs_iterator_builtin(XJS_SET_VALUES), "values", 0), xjs_undefined(), xjs_undefined());
    def_fn(vm, set_proto, "forEach", 1, fn_MapProto_forEach, NULL);
    xjs_set_global(vm, "Set", set_ctor);

    XjsVal wm_ctor = xjs_stdlib_ctor(vm, "WeakMap", 0, fn_WeakMap_ctor, NULL);
    XjsVal wm_proto = xjs_class_get_proto(vm, wm_ctor);
    xjs_set_proto(vm, wm_proto, obj_proto);
    def_fn(vm, wm_proto, "get", 1, fn_MapProto_get, NULL);
    def_fn(vm, wm_proto, "set", 2, fn_MapProto_set, NULL);
    def_fn(vm, wm_proto, "has", 1, fn_MapProto_has, NULL);
    def_fn(vm, wm_proto, "delete", 1, fn_MapProto_delete, NULL);
    xjs_set_global(vm, "WeakMap", wm_ctor);

    XjsVal ws_ctor = xjs_stdlib_ctor(vm, "WeakSet", 0, fn_WeakSet_ctor, NULL);
    XjsVal ws_proto = xjs_class_get_proto(vm, ws_ctor);
    xjs_set_proto(vm, ws_proto, obj_proto);
    def_fn(vm, ws_proto, "add", 1, fn_SetProto_add, NULL);
    def_fn(vm, ws_proto, "has", 1, fn_MapProto_has, NULL);
    def_fn(vm, ws_proto, "delete", 1, fn_MapProto_delete, NULL);
    xjs_set_global(vm, "WeakSet", ws_ctor);

    XjsVal wr_ctor = xjs_stdlib_ctor(vm, "WeakRef", 1, fn_WeakRef_ctor, NULL);
    XjsVal wr_proto = xjs_class_get_proto(vm, wr_ctor);
    xjs_set_proto(vm, wr_proto, obj_proto);
    def_fn(vm, wr_proto, "deref", 0, fn_WeakRef_deref, NULL);
    xjs_set_global(vm, "WeakRef", wr_ctor);

    XjsVal fr_ctor = xjs_stdlib_ctor(vm, "FinalizationRegistry", 1, fn_FinReg_ctor, NULL);
    XjsVal fr_proto = xjs_class_get_proto(vm, fr_ctor);
    xjs_set_proto(vm, fr_proto, obj_proto);
    def_fn(vm, fr_proto, "register", 2, fn_FinReg_noop, NULL);
    def_fn(vm, fr_proto, "unregister", 1, fn_FinReg_noop, NULL);
    xjs_set_global(vm, "FinalizationRegistry", fr_ctor);

    /* Promise, JSON, queueMicrotask */
    XjsVal prom_ctor = xjs_stdlib_ctor(vm, "Promise", 1, fn_Promise_ctor, NULL);
    XjsVal prom_proto = xjs_class_get_proto(vm, prom_ctor);
    xjs_set_proto(vm, prom_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_PROMISE, prom_proto);
    xjs_set_global(vm, "Promise", prom_ctor);
    def_val(vm, G, "Promise", prom_ctor, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);

    XjsVal json_obj = xjs_new_object_proto(vm, obj_proto);
    def_val(vm, json_obj, "parse", xjs_native_info(vm, xjs_json_builtin(false), "parse", 2), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, json_obj, "stringify", xjs_native_info(vm, xjs_json_builtin(true), "stringify", 3), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    xjs_set_global(vm, "JSON", json_obj);
    xjs_set_global(vm, "queueMicrotask", xjs_native_info(vm, xjs_new_native_function(vm, fn_queueMicrotask, NULL), "queueMicrotask", 1));

    /* Error subclasses */
    static const char *const err_names[] = {
        "Error", "TypeError", "RangeError", "ReferenceError",
        "SyntaxError", "URIError", "EvalError", "AggregateError", "SuppressedError"
    };
    XjsVal base_err_proto = xjs_undefined();
    for (size_t i = 0; i < sizeof err_names / sizeof err_names[0]; i++) {
        XjsVal ec = xjs_error_constructor(vm, err_names[i]);
        XjsVal ep = xjs_class_get_proto(vm, ec);
        xjs_set_proto(vm, ep, i == 0 ? obj_proto : base_err_proto);
        if (i == 0) {
            base_err_proto = ep;
        }
        xjs_set_global(vm, err_names[i], ec);
        def_val(vm, G, err_names[i], ec, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    }

    /* Promise operations share the VM reaction queue. Capture the intrinsics
       once, but look up species, resolve and then at their observable steps. */
    static const char prom_js[] =
        "(function(isPromise,isCtor,rawThen){\n"
        "'use strict';\n"
        "const P=Promise, def=Object.defineProperty, apply=Reflect.apply;\n"
        "const keys=Reflect.ownKeys, desc=Object.getOwnPropertyDescriptor, create=Object.create;\n"
        "const Type=TypeError, Aggregate=AggregateError, species=Symbol.species;\n"
        "function object(x){return (typeof x==='object' && x!==null)||typeof x==='function';}\n"
        "function check(x){if(typeof x!=='function')throw new Type('Expected function');}\n"
        "function capability(C){\n"
          "let resolve,reject;\n"
          "const promise=new C((a,b)=>{\n"
            "if(resolve!==undefined||reject!==undefined)throw new Type('Duplicate executor call');\n"
            "resolve=a;reject=b;\n"
          "});\n"
          "check(resolve);check(reject);\n"
          "return {promise,resolve,reject};\n"
        "}\n"
        "function resolveValue(C,v){\n"
          "if(!object(C))throw new Type('Expected constructor');\n"
          "if(isPromise(v)&&v.constructor===C)return v;\n"
          "const {promise,resolve}=capability(C);\n"
          "resolve(v);\n"
          "return promise;\n"
        "}\n"
        "function derived(o){\n"
          "const C=o.constructor;\n"
          "if(C===undefined)return P;\n"
          "if(!object(C))throw new Type('Invalid constructor');\n"
          "const S=C[species];\n"
          "if(S==null)return P;\n"
          "if(!isCtor(S))throw new Type('Invalid species');\n"
          "return S;\n"
        "}\n"
        "function combine(C,items,kind,keyed){\n"
          "const {promise,resolve,reject}=capability(C);\n"
          "const out=keyed?create(null):[];\n"
          "let remaining=1, count=0;\n"
          "function finish(){\n"
            "if(--remaining===0){\n"
              "if(kind==='any')reject(new Aggregate(out,'All promises were rejected'));\n"
              "else resolve(out);\n"
            "}\n"
          "}\n"
          "function watch(p,i){\n"
            "let called=false;\n"
            "function store(v){\n"
              "if(called)return;\n"
              "called=true;\n"
              "def(out,i,{value:v,writable:true,enumerable:true,configurable:true});\n"
              "finish();\n"
            "}\n"
            "if(kind==='all')p.then(v=>store(v),reject);\n"
            "else if(kind==='any')p.then(resolve,e=>store(e));\n"
            "else p.then(v=>store({status:'fulfilled',value:v}),e=>store({status:'rejected',reason:e}));\n"
          "}\n"
          "try{\n"
            "const next=C.resolve;\n"
            "check(next);\n"
            "if(keyed){\n"
              "const names=keys(items);\n"
              "for(let j=0;j<names.length;j++){\n"
                "const k=names[j];\n"
                "const d=desc(items,k);\n"
                "if(d&&d.enumerable){\n"
                  "const p=apply(next,C,[items[k]]);\n"
                  "def(out,k,{value:undefined,writable:true,enumerable:true,configurable:true});\n"
                  "remaining++;watch(p,k);\n"
                "}\n"
              "}\n"
            "}else for(const item of items){\n"
              "const p=apply(next,C,[item]);\n"
              "if(kind==='race')p.then(resolve,reject);\n"
              "else{remaining++;watch(p,count++);}\n"
            "}\n"
            "if(kind!=='race')finish();\n"
          "}catch(e){reject(e);}\n"
          "return promise;\n"
        "}\n"
        "function install(target,methods){\n"
          "for(const k in methods)def(target,k,{value:methods[k],writable:true,configurable:true});\n"
        "}\n"
        "install(P,{\n"
          "resolve(x){return resolveValue(this,x);},\n"
          "reject(e){const {promise,reject}=capability(this);reject(e);return promise;},\n"
          "withResolvers(){return capability(this);},\n"
          "try(f,...args){\n"
            "if(!object(this))throw new Type('Expected constructor');\n"
            "let v;\n"
            "try{v=apply(f,undefined,args);}catch(e){\n"
              "const {promise,reject}=capability(this);reject(e);return promise;\n"
            "}\n"
            "return resolveValue(this,v);\n"
          "},\n"
          "allKeyed(o){return combine(this,o,'all',true);},\n"
          "allSettledKeyed(o){return combine(this,o,'settled',true);},\n"
          "all(it){return combine(this,it,'all');},\n"
          "allSettled(it){return combine(this,it,'settled');},\n"
          "race(it){return combine(this,it,'race');},\n"
          "any(it){return combine(this,it,'any');}\n"
        "});\n"
        "install(P.prototype,{\n"
          "then(f,r){\n"
            "if(!isPromise(this))throw new Type('Expected Promise');\n"
            "const C=derived(this);\n"
            "if(C===P)return rawThen(this,f,r);\n"
            "const {promise,resolve,reject}=capability(C);\n"
            "function react(fn,v,failed){\n"
              "if(typeof fn!=='function'){if(failed)reject(v);else resolve(v);return;}\n"
              "let result;\n"
              "try{result=fn(v);}catch(e){reject(e);return;}\n"
              "resolve(result);\n"
            "}\n"
            "rawThen(this,v=>react(f,v,false),e=>react(r,e,true));\n"
            "return promise;\n"
          "},\n"
          "catch(f){return this.then(undefined,f);},\n"
          "finally(f){\n"
            "if(!object(this))throw new Type('Expected object');\n"
            "const C=derived(this);\n"
            "if(typeof f!=='function')return this.then(f,f);\n"
            "return this.then(v=>resolveValue(C,f()).then(()=>v),e=>resolveValue(C,f()).then(()=>{throw e;}));\n"
          "}\n"
        "});\n"
        "const get={get(){return this;}}.get;\n"
        "def(get,'name',{value:'get [Symbol.species]',configurable:true});\n"
        "def(P,species,{get:get,configurable:true});\n"
        "def(P.prototype,Symbol.toStringTag,{value:'Promise',configurable:true});\n"
        "})\n";
    XjsVal factory;
    if (xjs_eval(vm, prom_js, sizeof prom_js - 1, &factory) == XJS_OK) {
        XjsVal helpers[] = { xjs_new_native_function(vm, fn_is_promise, NULL),
                              xjs_new_native_function(vm, fn_is_constructor, NULL),
                              xjs_new_native_function(vm, fn_then_raw, NULL) };
        XjsVal result;
        xjs_call(vm, factory, xjs_undefined(), 3, helpers, &result);
    }

    /* console */
    XjsVal con = xjs_new_object_proto(vm, obj_proto);
    def_fn(vm, con, "log", 1, fn_console_log, NULL);
    def_fn(vm, con, "warn", 1, fn_console_log, NULL);
    def_fn(vm, con, "error", 1, fn_console_log, NULL);
    def_fn(vm, con, "info", 1, fn_console_log, NULL);
    def_fn(vm, con, "debug", 1, fn_console_log, NULL);
    xjs_set_global(vm, "console", con);

    /* globalThis */
    xjs_set_global(vm, "globalThis", G);

    /* Install RegExp + ArrayBuffer + DataView + TypedArrays */
    xjs_install_stdlib_extra(vm, G, obj_proto);
}
