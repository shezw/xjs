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
    XjsVal target = xjs_get_new_target(vm);
    if (!xjs_is_undefined(target) && !xjs_strict_eq(vm, target, xjs_get_global(vm, "Object"))) {
        XjsVal proto = constructor_prototype(vm, target, xjs_class_get_proto(vm, xjs_get_global(vm, "Object")));
        if (xjs_has_exception(vm)) return xjs_undefined();
        return xjs_new_object_proto(vm, proto);
    }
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
    if (argc > 1 && !xjs_is_undefined(argv[1])) return xjs_define_properties(vm, obj, argv[1]);
    return obj;
}

static XjsVal fn_Object_defineProperty(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 3) return throw_te(vm, "Object.defineProperty requires 3 arguments");
    return xjs_define_property(vm, argv[0], argv[1], argv[2], false);
}

static XjsVal fn_Object_defineProperties(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 2) return throw_te(vm, "Object.defineProperties requires 2 arguments");
    return xjs_define_properties(vm, argv[0], argv[1]);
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

static bool missing_object(int argc, const XjsVal *argv) {
    return !argc || xjs_is_null(argv[0]) || xjs_is_undefined(argv[0]);
}

static XjsVal fn_Object_getOwnPropertyDescriptors(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    if (missing_object(argc, argv)) return throw_te(vm, "Expected an object");
    XjsVal keys = xjs_obj_own_keys(vm, argv[0], 1, 1);
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal out = xjs_new_object(vm);
    xjs_pin(vm, out);
    xjs_pin(vm, keys);
    uint32_t n = xjs_arr_len(vm, keys);
    for (uint32_t i = 0; i < n && !xjs_has_exception(vm); i++) {
        XjsVal k = xjs_arr_get(vm, keys, i);
        XjsVal a[] = { argv[0], k };
        XjsVal d = fn_Object_getOwnPropertyDescriptor(vm, ud, this_v, 2, a);
        if (!xjs_is_undefined(d)) xjs_create_data(vm, out, k, d);
    }
    xjs_unpin(vm, keys);
    xjs_unpin(vm, out);
    return out;
}

static XjsVal fn_Object_keys(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    if (missing_object(argc, argv)) return throw_te(vm, "Expected an object");
    return xjs_obj_own_keys(vm, argv[0], ud != NULL, (uintptr_t)ud == 2 ? 2 : 0);
}

/* Snapshot the keys once. The getter for an earlier key can remove a later
 * key, change its enumerability or install it on the prototype instead. */
static bool enumerable_properties(XjsVm *vm, XjsVal out, XjsVal src, bool assign, bool pairs) {
    XjsVal keys = xjs_obj_own_keys(vm, src, 1, assign);
    if (xjs_has_exception(vm)) return false;
    xjs_pin(vm, keys);
    uint32_t n = xjs_arr_len(vm, keys);
    for (uint32_t i = 0; i < n && !xjs_has_exception(vm); i++) {
        XjsVal key = xjs_arr_get(vm, keys, i);
        uint8_t flags = 0;
        if (!xjs_obj_get_desc(vm, src, key, &flags, NULL, NULL, NULL) || !(flags & XJS_PROP_ENUMERABLE)) continue;
        XjsVal value = xjs_obj_get_val(vm, src, key);
        if (xjs_has_exception(vm)) break;
        if (assign) {
            xjs_pin(vm, value);
            bool ok = xjs_reflect_set(vm, out, key, value, out);
            xjs_unpin(vm, value);
            if (!ok && !xjs_has_exception(vm)) throw_te(vm, "Cannot assign property");
        } else if (pairs) {
            XjsVal pair = xjs_new_array(vm);
            xjs_arr_push(vm, pair, key);
            xjs_arr_push(vm, pair, value);
            xjs_arr_push(vm, out, pair);
        } else xjs_arr_push(vm, out, value);
    }
    xjs_unpin(vm, keys);
    return !xjs_has_exception(vm);
}

static XjsVal fn_Object_values(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    if (missing_object(argc, argv)) return throw_te(vm, "Expected an object");
    XjsVal out = xjs_new_array(vm);
    xjs_pin(vm, out);
    enumerable_properties(vm, out, argv[0], false, ud != NULL);
    xjs_unpin(vm, out);
    return out;
}

static XjsVal fn_Object_fromEntries(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (missing_object(argc, argv)) return throw_te(vm, "Expected an iterable");
    return xjs_collect_items(vm, xjs_new_object(vm), argv[0], xjs_undefined(), true, false);
}

static XjsVal fn_groupBy(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    if (argc < 2 || missing_object(argc, argv) || !is_callable(vm, argv[1]))
        return throw_te(vm, "Expected iterable and grouping callback");
    XjsVal result = ud ? xjs_new_map_obj(vm, XJS_OBJ_MAP, xjs_undefined())
                       : xjs_new_object_proto(vm, xjs_null());
    return xjs_collect_items(vm, result, argv[0], argv[1], false, true);
}

static XjsVal fn_Object_assign(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (missing_object(argc, argv)) return throw_te(vm, "Cannot convert undefined or null to object");
    XjsVal dst = is_object_value(argv[0]) ? argv[0] : box_primitive(vm, argv[0], xjs_undefined());
    xjs_pin(vm, dst);
    for (int s = 1; s < argc; s++) {
        if (xjs_is_null(argv[s]) || xjs_is_undefined(argv[s])) continue;
        if (!enumerable_properties(vm, dst, argv[s], true, false)) break;
    }
    xjs_unpin(vm, dst);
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
    (void)this_v;
    if (!argc) return xjs_undefined();
    if (ud) xjs_obj_seal(vm, argv[0]);
    else xjs_obj_freeze(vm, argv[0]);
    return argv[0];
}

static XjsVal fn_Object_isFrozen(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    return xjs_bool(argc == 0 || (ud ? xjs_obj_is_sealed(vm, argv[0]) : xjs_obj_is_frozen(vm, argv[0])));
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

static XjsVal fn_ObjProto_proto(XjsVm *vm, void *ud, XjsVal receiver, int argc, const XjsVal *argv) {
    if (xjs_is_null(receiver) || xjs_is_undefined(receiver)) return throw_te(vm, "Invalid receiver");
    if (!ud) return xjs_get_proto(vm, receiver);
    if (argc && (xjs_is_null(argv[0]) || is_object_value(argv[0])) && is_object_value(receiver) &&
        !xjs_set_proto(vm, receiver, argv[0]) && !xjs_has_exception(vm))
        return throw_te(vm, "Cannot set prototype");
    return xjs_undefined();
}

static XjsVal fn_ObjProto_define(XjsVm *vm, void *ud, XjsVal receiver, int argc, const XjsVal *argv) {
    if (xjs_is_null(receiver) || xjs_is_undefined(receiver)) return throw_te(vm, "Invalid receiver");
    if (argc < 2 || !is_callable(vm, argv[1])) return throw_te(vm, "Invalid accessor");
    XjsVal obj = is_object_value(receiver) ? receiver : box_primitive(vm, receiver, xjs_undefined());
    xjs_pin(vm, obj);
    XjsVal desc = xjs_new_object_proto(vm, xjs_null());
    def_val(vm, desc, ud ? "set" : "get", argv[1], XJS_PROP_DEFAULT);
    def_val(vm, desc, "enumerable", xjs_bool(true), XJS_PROP_DEFAULT);
    def_val(vm, desc, "configurable", xjs_bool(true), XJS_PROP_DEFAULT);
    xjs_pin(vm, desc);
    xjs_define_property(vm, obj, argv[0], desc, false);
    xjs_unpin(vm, desc);
    xjs_unpin(vm, obj);
    return xjs_undefined();
}

static XjsVal fn_ObjProto_lookup(XjsVm *vm, void *ud, XjsVal receiver, int argc, const XjsVal *argv) {
    if (xjs_is_null(receiver) || xjs_is_undefined(receiver)) return throw_te(vm, "Invalid receiver");
    XjsVal key = xjs_to_property_key(vm, argc ? argv[0] : xjs_undefined());
    if (xjs_has_exception(vm)) return xjs_undefined();
    xjs_pin(vm, key);
    XjsVal result = xjs_undefined(), obj = receiver;
    for (int depth = 0; depth < 256 && !xjs_is_null(obj) && !xjs_has_exception(vm); depth++) {
        uint8_t flags = 0;
        XjsVal get, set;
        xjs_pin(vm, obj);
        bool own = xjs_obj_get_desc(vm, obj, key, &flags, NULL, &get, &set);
        XjsVal proto = xjs_null();
        if (!own && !xjs_has_exception(vm)) proto = xjs_get_proto(vm, obj);
        xjs_unpin(vm, obj);
        if (own) {
            if (flags & XJS_PROP_ACCESSOR) result = ud ? set : get;
            break;
        }
        obj = proto;
    }
    xjs_unpin(vm, key);
    return result;
}

static XjsVal fn_ObjProto_hasOwnProperty(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal key = xjs_to_property_key(vm, argc ? argv[0] : xjs_undefined());
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (xjs_is_null(this_v) || xjs_is_undefined(this_v)) return throw_te(vm, "Invalid receiver");
    return xjs_bool(xjs_obj_has_own(vm, this_v, key));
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
    bool array = xjs_array_is_array(vm, this_v);
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal tag = xjs_obj_get_val(vm, this_v, xjs_well_known_symbol(2));
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (xjs_is_string(tag)) {
        XjsVal args[] = {tag, mk_str(vm, "]")};
        return xjs_string_concat(vm, mk_str(vm, "[object "), 2, args);
    }
    if (array) return mk_str(vm, "[object Array]");
    if (xjs_is_arguments(vm, this_v)) return mk_str(vm, "[object Arguments]");
    if (xjs_is_string(this_v)) return mk_str(vm, "[object String]");
    if (xjs_is_number(this_v)) return mk_str(vm, "[object Number]");
    if (xjs_is_bool(this_v)) return mk_str(vm, "[object Boolean]");
    if (xjs_is_function(this_v)) return mk_str(vm, "[object Function]");
    if (xjs_is_symbol(this_v)) return mk_str(vm, "[object Symbol]");
    if (xjs_is_bigint(this_v)) return mk_str(vm, "[object BigInt]");
    if (is_callable(vm, this_v)) return mk_str(vm, "[object Function]");
    if (xjs_is_object(this_v)) {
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
            if (sk == XJS_OBJ_ERROR) return mk_str(vm, "[object Error]");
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
    (void)ud; (void)argc; (void)argv;
    if (xjs_is_null(this_v) || xjs_is_undefined(this_v)) return throw_te(vm, "Invalid receiver");
    return is_object_value(this_v) ? this_v : box_primitive(vm, this_v, xjs_undefined());
}

static XjsVal fn_ObjProto_propertyIsEnumerable(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal key = xjs_to_property_key(vm, argc ? argv[0] : xjs_undefined());
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (xjs_is_null(this_v) || xjs_is_undefined(this_v)) return throw_te(vm, "Invalid receiver");
    uint8_t flags = 0;
    if (!xjs_obj_get_desc(vm, this_v, key, &flags, NULL, NULL, NULL)) return xjs_bool(false);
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

/* Generic Array methods and branded %TypedArray% methods share traversal.
   Length is snapped once. Presence, values and inherited accessors remain
   observable for each step, including after a callback mutates the receiver. */
#define MAX_INDEX_LENGTH INT64_C(9007199254740991)
typedef struct {
    XjsVal obj;
    int64_t len;
    int kind;  /* -1 for the generic Array algorithms */
} Indexed;

static XjsVal index_key(int64_t i) {
    return i >= INT32_MIN && i <= INT32_MAX ? xjs_i32((int32_t)i) : xjs_f64((double)i);
}

static int64_t integer(XjsVm *vm, XjsVal value) {
    double n = xjs_coerce_number(vm, value);
    if (isnan(n)) return 0;
    if (n >= MAX_INDEX_LENGTH) return MAX_INDEX_LENGTH;
    if (n <= -MAX_INDEX_LENGTH) return -MAX_INDEX_LENGTH;
    return (int64_t)n;
}

static int64_t array_like_length(XjsVm *vm, XjsVal obj) {
    if (xjs_is_array(obj)) return xjs_arr_len(vm, obj);
    XjsVal length = xjs_obj_get(vm, obj, "length");
    if (xjs_has_exception(vm)) return 0;
    int64_t n = integer(vm, length);
    return n < 0 ? 0 : n;
}

static bool indexed_open(XjsVm *vm, Indexed *a, XjsVal self, bool typed) {
    if (typed) {
        a->kind = xjs_typed_kind(vm, self);
        if (a->kind < 0 || a->kind >= 11) {
            throw_te(vm, "TypedArray receiver required");
            return false;
        }
        uint32_t length = 0;
        xjs_typed_info(vm, self, NULL, &length, NULL, NULL, NULL);
        a->len = length;
    } else {
        if (xjs_is_null(self) || xjs_is_undefined(self)) {
            throw_te(vm, "Expected a non-null receiver");
            return false;
        }
        a->kind = -1;
        if (!is_object_value(self)) self = box_primitive(vm, self, xjs_undefined());
    }
    a->obj = self;
    xjs_pin(vm, self);
    if (!typed) a->len = array_like_length(vm, self);
    if (!xjs_has_exception(vm)) return true;
    xjs_unpin(vm, self);
    return false;
}

static XjsVal get_species(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)argc; (void)argv;
    return self;
}

void xjs_install_species(XjsVm *vm, XjsVal ctor) {
    XjsVal getter = xjs_native_info(vm, xjs_new_native_function(vm, get_species, NULL), "get [Symbol.species]", 0);
    xjs_obj_define_prop(vm, ctor, xjs_well_known_symbol(5), XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                        xjs_undefined(), getter, xjs_undefined());
}

static XjsVal indexed_species(XjsVm *vm, const Indexed *a) {
    bool typed = a->kind >= 0;
    XjsVal ctor = xjs_undefined();
    bool derived = typed || xjs_array_is_array(vm, a->obj);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (derived) {
        ctor = xjs_obj_get(vm, a->obj, "constructor");
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (is_object_value(ctor)) {
            xjs_pin(vm, ctor);
            XjsVal species = xjs_obj_get_val(vm, ctor, xjs_well_known_symbol(5));
            xjs_unpin(vm, ctor);
            if (xjs_has_exception(vm)) return xjs_undefined();
            ctor = xjs_is_null(species) ? xjs_undefined() : species;
        }
    }
    if (!xjs_is_undefined(ctor) && !xjs_is_constructor(vm, ctor))
        return throw_te(vm, "Invalid array species");
    return ctor;
}

/* Only the one-argument construction form has a minimum length.
   A subarray species may return a shorter view. */
static XjsVal check_typed_result(XjsVm *vm, XjsVal out, int kind, int64_t n) {
    int actual = xjs_typed_kind(vm, out);
    uint32_t len = 0;
    if (actual < 0 || actual >= 11 || (kind >= 0 && (actual >= 9) != (kind >= 9)))
        return throw_te(vm, "Incompatible TypedArray result");
    xjs_typed_info(vm, out, NULL, &len, NULL, NULL, NULL);
    if (len < n) return throw_te(vm, "TypedArray result too short");
    return out;
}

static XjsVal indexed_result(XjsVm *vm, const Indexed *a, int64_t n) {
    bool typed = a->kind >= 0;
    XjsVal ctor = indexed_species(vm, a);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (xjs_is_undefined(ctor)) {
        if (n > UINT32_MAX) return throw_re(vm, "Invalid array length");
        if (typed) return xjs_new_typed_array(vm, (uint8_t)a->kind, (uint32_t)n);
        XjsVal out = xjs_new_array(vm);
        if (!xjs_arr_set_len(vm, out, (uint32_t)n)) return xjs_undefined();
        return out;
    }
    XjsVal arg = index_key(n), out;
    if (xjs_construct(vm, ctor, 1, &arg, &out) != XJS_OK) return xjs_undefined();
    return typed ? check_typed_result(vm, out, a->kind, n) : out;
}

enum {
    EACH, MAP, FILTER, SOME, EVERY, FIND, FIND_INDEX, FIND_LAST, FIND_LAST_INDEX,
    REDUCE, REDUCE_RIGHT, INDEX_OF, LAST_INDEX_OF, INCLUDES, AT, TYPED_METHOD = 128
};

static bool next_present(XjsVm *vm, const Indexed *a, int64_t *i, bool reverse) {
    if (a->kind >= 0) return true;
    if (xjs_is_array(a->obj) && *i < UINT32_MAX) {
        uint32_t j = xjs_next_index(vm, a->obj, (uint32_t)*i, reverse);
        if (j == UINT32_MAX || j >= a->len) {
            *i = reverse ? -1 : a->len;
            return false;
        }
        *i = j;
    }
    return xjs_obj_has(vm, a->obj, index_key(*i));
}

static XjsVal indexed_find(XjsVm *vm, const Indexed *a, int op, int argc, const XjsVal *argv) {
    bool reverse = op == LAST_INDEX_OF;
    XjsVal missing = op == INCLUDES ? xjs_bool(false) : xjs_i32(-1);
    XjsVal target = argc ? argv[0] : xjs_undefined();
    if (op == AT) {
        int64_t i = integer(vm, target);
        if (i < 0) i += a->len;
        if (xjs_has_exception(vm) || i < 0 || i >= a->len) return xjs_undefined();
        return xjs_obj_get_val(vm, a->obj, index_key(i));
    }
    if (!a->len) return missing;
    int64_t start = argc > 1 ? integer(vm, argv[1]) : (reverse ? a->len - 1 : 0);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (start < 0) start += a->len;
    if (!reverse && start < 0) start = 0;
    if (reverse && start >= a->len) start = a->len - 1;
    for (int64_t i = start; i >= 0 && i < a->len; i += reverse ? -1 : 1) {
        if (op != INCLUDES) {
            if (!next_present(vm, a, &i, reverse)) {
                if (xjs_has_exception(vm)) return xjs_undefined();
                continue;
            }
        } else if (xjs_is_array(a->obj)) {
            uint32_t j = xjs_next_index(vm, a->obj, (uint32_t)i, false);
            if (j > i && xjs_is_undefined(target)) return xjs_bool(true);
            if (j >= a->len) return missing;
            i = j;
        }
        XjsVal value = xjs_obj_get_val(vm, a->obj, index_key(i));
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (xjs_strict_eq(vm, value, target) ||
            (op == INCLUDES && xjs_is_number(target) && xjs_is_number(value) &&
             isnan(xjs_as_f64(target)) && isnan(xjs_as_f64(value))))
            return op == INCLUDES ? xjs_bool(true) : index_key(i);
    }
    return missing;
}

static XjsVal indexed_reduce(XjsVm *vm, const Indexed *a, bool reverse, int argc, const XjsVal *argv) {
    bool initialized = argc >= 2;
    XjsVal acc = initialized ? argv[1] : xjs_undefined();
    xjs_pin(vm, acc);
    for (int64_t i = reverse ? a->len - 1 : 0; i >= 0 && i < a->len; i += reverse ? -1 : 1) {
        if (!next_present(vm, a, &i, reverse)) {
            if (xjs_has_exception(vm)) break;
            continue;
        }
        XjsVal key = index_key(i);
        XjsVal item = xjs_obj_get_val(vm, a->obj, key);
        if (xjs_has_exception(vm)) break;
        XjsVal next = item;
        if (initialized) {
            XjsVal args[] = {acc, item, key, a->obj};
            if (xjs_call(vm, argv[0], xjs_undefined(), 4, args, &next) != XJS_OK) break;
        }
        xjs_unpin(vm, acc);
        acc = next;
        xjs_pin(vm, acc);
        initialized = true;
    }
    xjs_unpin(vm, acc);
    if (!initialized && !xjs_has_exception(vm)) return throw_te(vm, "Reduce of empty array with no initial value");
    return acc;
}

static XjsVal indexed_callback(XjsVm *vm, const Indexed *a, int op, int argc, const XjsVal *argv) {
    if (argc == 0 || !is_callable(vm, argv[0])) return throw_te(vm, "Expected a callback");
    if (op == REDUCE || op == REDUCE_RIGHT) return indexed_reduce(vm, a, op == REDUCE_RIGHT, argc, argv);
    XjsVal receiver = argc > 1 ? argv[1] : xjs_undefined();
    bool reverse = op == FIND_LAST || op == FIND_LAST_INDEX;
    bool find = op == FIND || op == FIND_INDEX || reverse;
    bool collect = op == FILTER && a->kind >= 0;
    XjsVal out = xjs_undefined();
    int64_t count = 0;
    if (op == MAP || op == FILTER) {
        /* TypedArray.filter creates its species after all predicate calls. */
        out = collect ? xjs_new_array(vm) : indexed_result(vm, a, op == MAP ? a->len : 0);
        if (xjs_has_exception(vm) || xjs_is_undefined(out)) return xjs_undefined();
    } else if (op == SOME || op == EVERY) out = xjs_bool(op == EVERY);
    else if (op == FIND_INDEX || op == FIND_LAST_INDEX) out = xjs_i32(-1);
    xjs_pin(vm, out);
    XjsVal result = out;
    for (int64_t i = reverse ? a->len - 1 : 0; i >= 0 && i < a->len; i += reverse ? -1 : 1) {
        if (!find && !next_present(vm, a, &i, reverse)) {
            if (xjs_has_exception(vm)) break;
            continue;
        }
        XjsVal key = index_key(i), value = xjs_obj_get_val(vm, a->obj, key);
        if (xjs_has_exception(vm)) break;
        XjsVal args[] = {value, key, a->obj}, answer;
        if (xjs_call(vm, argv[0], receiver, 3, args, &answer) != XJS_OK) break;
        if (op == MAP) {
            bool written = a->kind >= 0 ? xjs_obj_set_val(vm, out, key, answer)
                                        : xjs_create_data(vm, out, key, answer);
            if (!written || xjs_has_exception(vm)) break;
        } else if (op != EACH) {
            bool hit = xjs_to_boolean(vm, answer);
            if (op == FILTER) {
                if (hit && !xjs_create_data(vm, out, index_key(count++), value)) break;
            } else if (find && hit) {
                result = op == FIND || op == FIND_LAST ? value : key;
                break;
            } else if ((op == SOME && hit) || (op == EVERY && !hit)) {
                result = xjs_bool(hit);
                break;
            }
        }
    }
    if (collect && !xjs_has_exception(vm)) {
        result = indexed_result(vm, a, count);
        if (!xjs_has_exception(vm) && !xjs_is_undefined(result)) {
            xjs_pin(vm, result);
            for (int64_t k = 0; k < count; ++k)
                if (!xjs_obj_set_val(vm, result, index_key(k), xjs_arr_get(vm, out, (uint32_t)k))) break;
            xjs_unpin(vm, result);
        }
    }
    xjs_unpin(vm, out);
    return result;
}

static XjsVal fn_indexed(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    int op = (int)(uintptr_t)data;
    Indexed a;
    if (!indexed_open(vm, &a, self, (op & TYPED_METHOD) != 0)) return xjs_undefined();
    op &= ~TYPED_METHOD;
    XjsVal result = op >= INDEX_OF ? indexed_find(vm, &a, op, argc, argv)
                                   : indexed_callback(vm, &a, op, argc, argv);
    xjs_unpin(vm, a.obj);
    return xjs_has_exception(vm) ? xjs_undefined() : result;
}

static XjsVal fn_transform(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv);

void xjs_install_indexed_methods(XjsVm *vm, XjsVal proto, bool typed) {
    static const char *const names[] = {
        "forEach", "map", "filter", "some", "every", "find", "findIndex", "findLast",
        "findLastIndex", "reduce", "reduceRight", "indexOf", "lastIndexOf", "includes", "at"
    };
    for (uintptr_t op = 0; op < sizeof names / sizeof *names; op++)
        def_fn(vm, proto, names[op], 1, fn_indexed, (void *)(op | (typed ? TYPED_METHOD : 0)));
    static const char *const transforms[] = {"fill", "copyWithin", "reverse", "toReversed", "with", "sort", "toSorted"};
    static const uint8_t lengths[] = {1, 2, 0, 0, 2, 1, 1};
    for (uintptr_t op = 0; op < sizeof transforms / sizeof *transforms; op++)
        def_fn(vm, proto, transforms[op], lengths[op], fn_transform, (void *)(op | (typed ? TYPED_METHOD : 0)));
}

static int64_t relative_index(XjsVm *vm, XjsVal value, int64_t n) {
    int64_t k = integer(vm, value);
    if (k < 0) return k < -n ? 0 : n + k;
    return k > n ? n : k;
}

static XjsVal fn_TypedArray_of(XjsVm *vm, void *ud, XjsVal ctor, int argc, const XjsVal *argv) {
    (void)ud;
    if (!xjs_is_constructor(vm, ctor)) return throw_te(vm, "TypedArray.of requires a constructor");
    XjsVal size = xjs_i32(argc), out;
    if (xjs_construct(vm, ctor, 1, &size, &out) != XJS_OK) return xjs_undefined();
    out = check_typed_result(vm, out, -1, argc);
    if (xjs_has_exception(vm)) return xjs_undefined();
    xjs_pin(vm, out);
    for (int i = 0; i < argc; i++)
        if (!xjs_obj_set_val(vm, out, xjs_i32(i), argv[i])) break;
    xjs_unpin(vm, out);
    return out;
}

/* set snapshots overlapping input even when the element types differ.
   slice reads in ascending order, including when a species constructor
   returns a view that aliases the source. Neither case calls JS while
   holding raw backing-store pointers. */
static void typed_copy(XjsVm *vm, XjsVal out, uint32_t to, XjsVal src, uint32_t from,
                       uint32_t n, bool snapshot) {
    if (n == 0) return;
    uint8_t dk, sk;
    uint32_t dn, sn;
    uint8_t *dst = xjs_typed_info(vm, out, &dk, &dn, NULL, NULL, NULL);
    uint8_t *data = xjs_typed_info(vm, src, &sk, &sn, NULL, NULL, NULL);
    if (!dst || !data || to > dn || from > sn || n > dn - to || n > sn - from) {
        throw_te(vm, "Invalid typed array copy");
        return;
    }
    size_t dw = xjs_typed_width(dk), sw = xjs_typed_width(sk);
    dst += to * dw;
    data += from * sw;
    bool overlap = (uintptr_t)dst < (uintptr_t)data + n * sw &&
                   (uintptr_t)data < (uintptr_t)dst + n * dw;
    if (dk == sk) {
        if (snapshot || !overlap) memmove(dst, data, n * sw);
        else for (size_t i = 0; i < n * sw; ++i) dst[i] = data[i];
        return;
    }
    if (snapshot && overlap) {
        XjsVal tmp = xjs_new_typed_array(vm, sk, n);
        if (xjs_is_undefined(tmp)) return;
        memcpy(xjs_typed_data(vm, tmp, NULL), data, n * sw);
        src = tmp;
        from = 0;
    }
    xjs_pin(vm, src);
    for (uint32_t i = 0; i < n; ++i) {
        XjsVal value = xjs_obj_get_val(vm, src, index_key(from + i));
        if (xjs_has_exception(vm) || !xjs_obj_set_val(vm, out, index_key(to + i), value)) break;
    }
    xjs_unpin(vm, src);
}

static XjsVal fn_TypedProto_set(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    int kind = xjs_typed_kind(vm, self);
    if (kind < 0 || kind >= 11) return throw_te(vm, "TypedArray receiver required");
    int64_t off = argc > 1 ? integer(vm, argv[1]) : 0;
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (off < 0) return throw_re(vm, "Negative TypedArray offset");
    uint32_t length = 0;
    xjs_typed_info(vm, self, NULL, &length, NULL, NULL, NULL);
    XjsVal src = argc ? argv[0] : xjs_undefined();
    int sk = xjs_typed_kind(vm, src);
    Indexed a;
    if (!indexed_open(vm, &a, src, sk >= 0 && sk < 11)) return xjs_undefined();
    if (off > length || a.len > length - off) throw_re(vm, "TypedArray source too large");
    else if (a.kind >= 0) {
        if ((kind >= 9) != (sk >= 9)) throw_te(vm, "Incompatible typed array contents");
        else typed_copy(vm, self, (uint32_t)off, src, 0, (uint32_t)a.len, true);
    } else {
        for (int64_t i = 0; i < a.len; ++i) {
            XjsVal value = xjs_obj_get_val(vm, a.obj, index_key(i));
            if (xjs_has_exception(vm) || !xjs_obj_set_val(vm, self, index_key(off + i), value)) break;
        }
    }
    xjs_unpin(vm, a.obj);
    return xjs_undefined();
}

enum { TYPED_SLICE, TYPED_SUBARRAY, BUFFER_SLICE };

static XjsVal fn_binary_slice(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    uintptr_t op = (uintptr_t)ud;
    int kind = xjs_typed_kind(vm, self);
    if (op == BUFFER_SLICE ? kind != 12 : kind < 0 || kind >= 11)
        return throw_te(vm, "Invalid binary array receiver");
    uint32_t length, offset;
    XjsVal buffer = xjs_undefined();
    xjs_typed_info(vm, self, NULL, &length, NULL, &offset, op == TYPED_SUBARRAY ? &buffer : NULL);
    int64_t start = argc ? relative_index(vm, argv[0], length) : 0;
    if (xjs_has_exception(vm)) return xjs_undefined();
    int64_t end = argc > 1 && !xjs_is_undefined(argv[1]) ? relative_index(vm, argv[1], length) : length;
    if (xjs_has_exception(vm)) return xjs_undefined();
    uint32_t n = end > start ? (uint32_t)(end - start) : 0;
    Indexed a = { self, length, kind };
    XjsVal out;
    if (op == TYPED_SLICE) {
        out = indexed_result(vm, &a, n);
        if (xjs_has_exception(vm) || xjs_is_undefined(out)) return xjs_undefined();
        xjs_pin(vm, out);
        typed_copy(vm, out, 0, self, (uint32_t)start, n, false);
        xjs_unpin(vm, out);
        return out;
    }
    XjsVal ctor = indexed_species(vm, &a);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (op == TYPED_SUBARRAY) {
        offset += (uint32_t)start * xjs_typed_width((uint8_t)kind);
        if (xjs_is_undefined(ctor)) return xjs_new_typed_view(vm, (uint8_t)kind, buffer, offset, n);
        XjsVal args[] = {buffer, index_key(offset), index_key(n)};
        if (xjs_construct(vm, ctor, 3, args, &out) != XJS_OK) return xjs_undefined();
        return check_typed_result(vm, out, kind, 0);
    }
    XjsVal size = index_key(n);
    if (xjs_is_undefined(ctor)) out = xjs_new_typed_array(vm, 12, n);
    else if (xjs_construct(vm, ctor, 1, &size, &out) != XJS_OK) return xjs_undefined();
    if (xjs_typed_kind(vm, out) != 12 || xjs_strict_eq(vm, self, out))
        return throw_te(vm, "Invalid ArrayBuffer species result");
    size_t bytes = 0;
    uint8_t *dst = xjs_typed_data(vm, out, &bytes);
    if (bytes < n) return throw_te(vm, "ArrayBuffer result too short");
    if (n) memcpy(dst, xjs_typed_data(vm, self, NULL) + start, n);
    return out;
}

void xjs_install_binary_methods(XjsVm *vm, XjsVal ctor, XjsVal proto, XjsVal buffer_proto) {
    def_fn(vm, ctor, "of", 0, fn_TypedArray_of, NULL);
    def_fn(vm, proto, "set", 1, fn_TypedProto_set, NULL);
    def_fn(vm, proto, "slice", 2, fn_binary_slice, (void *)TYPED_SLICE);
    def_fn(vm, proto, "subarray", 2, fn_binary_slice, (void *)TYPED_SUBARRAY);
    def_fn(vm, buffer_proto, "slice", 2, fn_binary_slice, (void *)BUFFER_SLICE);
}

static bool put_property(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal value) {
    if (xjs_has_exception(vm)) return false;
    xjs_pin(vm, value);
    bool ok = xjs_reflect_set(vm, obj, key, value, obj);
    xjs_unpin(vm, value);
    if (!ok && !xjs_has_exception(vm)) throw_te(vm, "Cannot write property");
    return ok && !xjs_has_exception(vm);
}

static bool put_length(XjsVm *vm, XjsVal obj, int64_t n) {
    return put_property(vm, obj, mk_str(vm, "length"), index_key(n));
}

static bool remove_index(XjsVm *vm, XjsVal obj, int64_t i) {
    if (xjs_has_exception(vm)) return false;
    bool ok = xjs_obj_delete(vm, obj, index_key(i));
    if (!ok && !xjs_has_exception(vm)) throw_te(vm, "Cannot delete element");
    return ok && !xjs_has_exception(vm);
}

static bool move_index(XjsVm *vm, XjsVal obj, int64_t from, int64_t to) {
    XjsVal key = index_key(from);
    if (!xjs_obj_has(vm, obj, key)) return remove_index(vm, obj, to);
    return put_property(vm, obj, index_key(to), xjs_obj_get_val(vm, obj, key));
}

/* Slice and splice copy only existing properties. The result constructor
   may return an arbitrary object, so both creation and Set(length) matter. */
static XjsVal copy_range(XjsVm *vm, const Indexed *a, int64_t start, int64_t count) {
    XjsVal out = indexed_result(vm, a, count);
    if (xjs_has_exception(vm) || xjs_is_undefined(out)) return xjs_undefined();
    xjs_pin(vm, out);
    bool ok = true;
    for (int64_t i = start; i < start + count; i++) {
        if (!next_present(vm, a, &i, false)) {
            if (xjs_has_exception(vm)) { ok = false; break; }
            continue;
        }
        if (i >= start + count) break;
        XjsVal item = xjs_obj_get_val(vm, a->obj, index_key(i));
        if (xjs_has_exception(vm) || !xjs_create_data(vm, out, index_key(i - start), item)) {
            ok = false;
            break;
        }
    }
    if (ok) ok = put_length(vm, out, count);
    xjs_unpin(vm, out);
    return ok ? out : xjs_undefined();
}

/* Sort a snapshot so a comparator can mutate the receiver or run GC.
   Both work arrays use the isolate's allocator. Merge from the left on
   equal keys to preserve input order. */
static bool sorts_after(XjsVm *vm, XjsVal x, XjsVal y, XjsVal compare) {
    if (xjs_is_undefined(x)) return !xjs_is_undefined(y);
    if (xjs_is_undefined(y)) return false;
    if (!xjs_is_undefined(compare)) {
        XjsVal args[] = {x, y}, value;
        if (xjs_call(vm, compare, xjs_undefined(), 2, args, &value) != XJS_OK) return false;
        return xjs_coerce_number(vm, value) > 0;
    }
    XjsVal left = xjs_coerce_string(vm, x);
    if (xjs_has_exception(vm)) return false;
    xjs_pin(vm, left);
    XjsVal right = xjs_coerce_string(vm, y);
    bool after = !xjs_has_exception(vm) && xjs_compare_keys(vm, left, right) > 0;
    xjs_unpin(vm, left);
    return after;
}

/* Numeric order as unsigned keys, preserving all original bit patterns.
   Negative floats sort in reverse bit order, -0 precedes +0 and all NaNs
   share the last key. No user code runs on this path. */
static uint64_t typed_order_key(const uint8_t *data, unsigned width, int kind) {
    uint64_t bits;
    if (width == 1) bits = *data;
    else if (width == 2) { uint16_t word; memcpy(&word, data, 2); bits = word; }
    else if (width == 4) { uint32_t word; memcpy(&word, data, 4); bits = word; }
    else memcpy(&bits, data, 8);
    uint64_t sign = UINT64_C(1) << (width * 8 - 1);
    if (kind == 2 || kind == 3) {
        uint64_t inf = kind == 2 ? UINT64_C(0x7f800000) : UINT64_C(0x7ff0000000000000);
        if ((bits & (sign - 1)) > inf) return UINT64_MAX;
        return bits & sign ? (~bits & (sign - 1)) : bits | sign;
    }
    return kind == 1 || kind == 5 || kind == 7 || kind == 9 ? bits ^ sign : bits;
}

/* Stable byte-wise radix sort. A scratch buffer of the same element
   width avoids expanding large byte arrays into two lists of XjsVal. */
static XjsVal typed_sort(XjsVm *vm, const Indexed *a, bool copy) {
    uint32_t n = (uint32_t)a->len;
    uint8_t kind = (uint8_t)a->kind;
    unsigned w = xjs_typed_width(kind);
    XjsVal result = copy ? xjs_new_typed_array(vm, kind, n) : a->obj;
    if (!n || xjs_is_undefined(result)) return result;
    uint8_t *out = xjs_typed_data(vm, result, NULL);
    uint8_t *src = xjs_typed_data(vm, a->obj, NULL);
    if (copy) memcpy(out, src, n * w);
    if (n <= 32) {
        for (uint32_t i = 1; i < n; ++i) {
            uint8_t item[8];
            memcpy(item, out + i * w, w);
            uint64_t key = typed_order_key(item, w, kind);
            uint32_t j = i;
            while (j && typed_order_key(out + (j - 1) * w, w, kind) > key) {
                memcpy(out + j * w, out + (j - 1) * w, w);
                --j;
            }
            memcpy(out + j * w, item, w);
        }
        return result;
    }
    XjsVal scratch = xjs_new_typed_array(vm, kind, n);
    if (xjs_is_undefined(scratch)) return xjs_undefined();
    uint8_t *dst = xjs_typed_data(vm, scratch, NULL);
    src = out;
    for (unsigned shift = 0; shift < w * 8; shift += 8) {
        uint32_t pos[256] = {0};
        for (uint32_t i = 0; i < n; ++i)
            ++pos[(typed_order_key(src + i * w, w, kind) >> shift) & 255];
        uint32_t start = 0;
        for (unsigned j = 0; j < 256; ++j) {
            uint32_t size = pos[j];
            pos[j] = start;
            start += size;
        }
        for (uint32_t i = 0; i < n; ++i) {
            uint8_t *item = src + i * w;
            unsigned key = (unsigned)(typed_order_key(item, w, kind) >> shift) & 255;
            memcpy(dst + pos[key]++ * w, item, w);
        }
        uint8_t *swap = src; src = dst; dst = swap;
    }
    if (src != out) memcpy(out, src, n * w);
    return result;
}

static XjsVal indexed_sort(XjsVm *vm, const Indexed *a, XjsVal cmp, bool copy) {
    if (!copy && a->len <= 1) return a->obj;
    if (a->kind >= 0 && xjs_is_undefined(cmp)) return typed_sort(vm, a, copy);
    if (copy && a->len > UINT32_MAX) return throw_re(vm, "Invalid array length");
    bool typed = a->kind >= 0;
    XjsVal items = xjs_new_array(vm), temp = xjs_new_array(vm);
    XjsVal out = a->obj;
    xjs_pin(vm, items);
    xjs_pin(vm, temp);
    for (int64_t i = 0; i < a->len; ++i) {
        if (!copy && !next_present(vm, a, &i, false)) {
            if (xjs_has_exception(vm)) goto done;
            continue;
        }
        XjsVal item = xjs_obj_get_val(vm, a->obj, index_key(i));
        if (xjs_has_exception(vm) || !xjs_arr_push(vm, items, item)) goto done;
    }
    uint32_t n = xjs_arr_len(vm, items);
    for (uint64_t width = 1; width < n; width *= 2) {
        for (uint64_t lo = 0; lo < n; lo += width * 2) {
            uint32_t mid = lo + width < n ? (uint32_t)(lo + width) : n;
            uint32_t hi = lo + width * 2 < n ? (uint32_t)(lo + width * 2) : n;
            uint32_t l = (uint32_t)lo, r = mid;
            for (uint32_t j = l; j < hi; ++j) {
                bool right = l == mid || (r < hi &&
                    sorts_after(vm, xjs_arr_get(vm, items, l), xjs_arr_get(vm, items, r), cmp));
                if (xjs_has_exception(vm)) goto done;
                XjsVal item = xjs_arr_get(vm, items, right ? r++ : l++);
                if (!xjs_arr_set(vm, temp, j, item)) goto done;
            }
        }
        XjsVal swap = items; items = temp; temp = swap;
    }
    if (copy && !typed) {
        out = items;
        goto done;
    }
    if (copy) out = xjs_new_typed_array(vm, (uint8_t)a->kind, n);
    if (xjs_is_undefined(out)) goto done;
    for (uint32_t i = 0; i < n; ++i) {
        XjsVal value = xjs_arr_get(vm, items, i);
        if (typed ? !xjs_obj_set_val(vm, out, index_key(i), value) :
                    !put_property(vm, out, index_key(i), value)) goto done;
    }
    for (int64_t i = n; i < a->len; ++i) {
        if (xjs_is_array(a->obj)) {
            i = xjs_next_index(vm, a->obj, (uint32_t)i, false);
            if (i >= a->len) break;
        }
        if (!remove_index(vm, a->obj, i)) break;
    }
done:
    xjs_unpin(vm, items);
    xjs_unpin(vm, temp);
    return out;
}

enum { FILL, COPY_WITHIN, REVERSE, TO_REVERSED, WITH, SORT, TO_SORTED };

static bool reverse_pair(XjsVm *vm, XjsVal obj, int64_t lo, int64_t hi) {
    XjsVal left = index_key(lo), right = index_key(hi);
    bool lower = xjs_obj_has(vm, obj, left);
    if (xjs_has_exception(vm)) return false;
    XjsVal x = lower ? xjs_obj_get_val(vm, obj, left) : xjs_undefined();
    if (xjs_has_exception(vm)) return false;
    xjs_pin(vm, x);
    bool upper = xjs_obj_has(vm, obj, right);
    bool ok = !xjs_has_exception(vm);
    if (ok && upper) {
        XjsVal y = xjs_obj_get_val(vm, obj, right);
        ok = put_property(vm, obj, left, y);
    } else if (ok && lower) ok = remove_index(vm, obj, lo);
    if (ok && lower) ok = put_property(vm, obj, right, x);
    else if (ok && upper) ok = remove_index(vm, obj, hi);
    xjs_unpin(vm, x);
    return ok;
}

static XjsVal indexed_transform(XjsVm *vm, const Indexed *a, int op, int argc, const XjsVal *argv) {
    bool typed = a->kind >= 0;
    XjsVal obj = a->obj;
    int64_t n = a->len;
    if (op == REVERSE) {
        if (typed && n > 1) {
            size_t bytes = 0;
            uint8_t *p = xjs_typed_data(vm, obj, &bytes);
            size_t width = bytes / n;
            for (size_t i = 0; i < (size_t)n / 2; ++i) {
                uint8_t tmp[8];
                uint8_t *x = p + i * width, *y = p + (n - i - 1) * width;
                memcpy(tmp, x, width); memcpy(x, y, width); memcpy(y, tmp, width);
            }
        } else for (int64_t i = 0; i < n / 2; ++i)
            if (!reverse_pair(vm, obj, i, n - 1 - i)) break;
        return obj;
    }
    if (op == FILL) {
        XjsVal value = argc ? argv[0] : xjs_undefined();
        if (typed) value = xjs_typed_value(vm, (uint8_t)a->kind, value);
        if (xjs_has_exception(vm)) return xjs_undefined();
        xjs_pin(vm, value);
        int64_t start = argc > 1 ? relative_index(vm, argv[1], n) : 0;
        int64_t end = n;
        if (!xjs_has_exception(vm) && argc > 2 && !xjs_is_undefined(argv[2]))
            end = relative_index(vm, argv[2], n);
        if (!xjs_has_exception(vm)) {
            for (int64_t i = start; i < end; ++i) {
                bool ok = typed ? xjs_obj_set_val(vm, obj, index_key(i), value)
                                : put_property(vm, obj, index_key(i), value);
                if (!ok) break;
            }
        }
        xjs_unpin(vm, value);
        return obj;
    }
    if (op == COPY_WITHIN) {
        int64_t to = argc ? relative_index(vm, argv[0], n) : 0;
        if (xjs_has_exception(vm)) return xjs_undefined();
        int64_t from = argc > 1 ? relative_index(vm, argv[1], n) : 0;
        if (xjs_has_exception(vm)) return xjs_undefined();
        int64_t end = argc > 2 && !xjs_is_undefined(argv[2]) ? relative_index(vm, argv[2], n) : n;
        if (xjs_has_exception(vm) || end <= from || to == n) return obj;
        int64_t count = end - from < n - to ? end - from : n - to;
        if (typed) {
            size_t bytes = 0;
            uint8_t *p = xjs_typed_data(vm, obj, &bytes);
            size_t width = bytes / n;
            memmove(p + to * width, p + from * width, count * width);
        } else if (from < to && to < from + count) {
            for (int64_t i = count; i > 0; --i)
                if (!move_index(vm, obj, from + i - 1, to + i - 1)) break;
        } else {
            for (int64_t i = 0; i < count; ++i)
                if (!move_index(vm, obj, from + i, to + i)) break;
        }
        return obj;
    }

    /* The change-by-copy methods always create a built-in result. Holes
       become explicit undefined values and the replaced key is never read. */
    int64_t index = -1;
    XjsVal replacement = xjs_undefined();
    if (op == WITH) {
        index = argc ? integer(vm, argv[0]) : 0;
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (index < 0) index += n;
        if (argc > 1) replacement = argv[1];
        if (typed) replacement = xjs_typed_value(vm, (uint8_t)a->kind, replacement);
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (index < 0 || index >= n) return throw_re(vm, "Index out of bounds");
    }
    if (n > UINT32_MAX) return throw_re(vm, "Invalid array length");
    XjsVal result = typed ? xjs_new_typed_array(vm, (uint8_t)a->kind, (uint32_t)n) : xjs_new_array(vm);
    xjs_pin(vm, result);
    for (int64_t i = 0; i < n; ++i) {
        int64_t src = op == WITH ? i : n - 1 - i;
        XjsVal value = i == index ? replacement : xjs_obj_get_val(vm, obj, index_key(src));
        if (xjs_has_exception(vm)) break;
        if (typed ? !xjs_obj_set_val(vm, result, index_key(i), value) : !xjs_arr_push(vm, result, value)) break;
    }
    xjs_unpin(vm, result);
    return result;
}

static XjsVal fn_transform(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    int op = (int)(uintptr_t)data;
    bool sorting = (op & ~TYPED_METHOD) == SORT || (op & ~TYPED_METHOD) == TO_SORTED;
    XjsVal cmp = argc ? argv[0] : xjs_undefined();
    if (sorting && !xjs_is_undefined(cmp) && !is_callable(vm, cmp))
        return throw_te(vm, "Expected a comparator");
    Indexed a;
    if (!indexed_open(vm, &a, self, (op & TYPED_METHOD) != 0)) return xjs_undefined();
    XjsVal result = sorting ? indexed_sort(vm, &a, cmp, (op & ~TYPED_METHOD) == TO_SORTED)
                            : indexed_transform(vm, &a, op & ~TYPED_METHOD, argc, argv);
    xjs_unpin(vm, a.obj);
    return xjs_has_exception(vm) ? xjs_undefined() : result;
}

enum { PUSH, POP, SHIFT, UNSHIFT, SLICE, SPLICE, TO_SPLICED };

static XjsVal indexed_edit(XjsVm *vm, const Indexed *a, int op, int argc, const XjsVal *argv) {
    int64_t n = a->len, start = 0, drop = 0, add = 0;
    XjsVal result = xjs_undefined();
    if (op == PUSH || op == UNSHIFT) {
        start = op == PUSH ? n : 0;
        add = argc;
        result = index_key(n + add);
    } else if (op == POP || op == SHIFT) {
        if (n) {
            start = op == POP ? n - 1 : 0;
            drop = 1;
            result = xjs_obj_get_val(vm, a->obj, index_key(start));
            if (xjs_has_exception(vm)) return xjs_undefined();
        }
    } else {
        if (argc) start = relative_index(vm, argv[0], n);
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (op == SLICE) {
            int64_t end = argc < 2 || xjs_is_undefined(argv[1]) ? n : relative_index(vm, argv[1], n);
            if (xjs_has_exception(vm)) return xjs_undefined();
            return copy_range(vm, a, start, end > start ? end - start : 0);
        }
        if (argc == 1) drop = n - start;
        if (argc >= 2) {
            drop = integer(vm, argv[1]);
            if (xjs_has_exception(vm)) return xjs_undefined();
            if (drop < 0) drop = 0;
            if (drop > n - start) drop = n - start;
            add = argc - 2;
            argv += 2;
        }
    }
    int64_t size = n - drop + add;
    if (size > MAX_INDEX_LENGTH) return throw_te(vm, "Array-like length overflow");
    if (op == TO_SPLICED) {
        if (size > UINT32_MAX) return throw_re(vm, "Invalid array length");
        result = xjs_new_array(vm);
        xjs_pin(vm, result);
        for (int64_t i = 0; i < size; ++i) {
            XjsVal value = i >= start && i < start + add ? argv[i - start] :
                xjs_obj_get_val(vm, a->obj, index_key(i < start ? i : i - add + drop));
            if (xjs_has_exception(vm) || !xjs_arr_push(vm, result, value)) break;
        }
        xjs_unpin(vm, result);
        return result;
    }
    if (op == SPLICE) {
        result = copy_range(vm, a, start, drop);
        if (xjs_has_exception(vm) || xjs_is_undefined(result)) return xjs_undefined();
    }
    xjs_pin(vm, result);
    if (add > drop) {
        for (int64_t i = n; i > start + drop; --i)
            if (!move_index(vm, a->obj, i - 1, i - 1 + add - drop)) goto done;
    } else if (add < drop) {
        for (int64_t i = start + drop; i < n; ++i)
            if (!move_index(vm, a->obj, i, i + add - drop)) goto done;
        for (int64_t i = n; i > size; --i)
            if (!remove_index(vm, a->obj, i - 1)) goto done;
    }
    for (int64_t i = 0; i < add; ++i)
        if (!put_property(vm, a->obj, index_key(start + i), argv[i])) goto done;
    put_length(vm, a->obj, size);
done:
    xjs_unpin(vm, result);
    return result;
}

static XjsVal fn_edit(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    Indexed a;
    if (!indexed_open(vm, &a, self, false)) return xjs_undefined();
    XjsVal result = indexed_edit(vm, &a, (int)(uintptr_t)data, argc, argv);
    xjs_unpin(vm, a.obj);
    return xjs_has_exception(vm) ? xjs_undefined() : result;
}

static XjsVal fn_ArrProto_concat(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    if (xjs_is_null(self) || xjs_is_undefined(self)) return throw_te(vm, "Invalid receiver");
    if (!is_object_value(self)) self = box_primitive(vm, self, xjs_undefined());
    xjs_pin(vm, self);
    Indexed a = {self, 0, -1};
    XjsVal out = indexed_result(vm, &a, 0);
    xjs_pin(vm, out);
    if (xjs_has_exception(vm) || xjs_is_undefined(out)) goto done;
    int64_t size = 0;
    for (int k = -1; k < argc; k++) {
        XjsVal item = k < 0 ? self : argv[k];
        bool spread = false;
        if (is_object_value(item)) {
            XjsVal flag = xjs_obj_get_val(vm, item, xjs_well_known_symbol(10));
            if (xjs_has_exception(vm)) goto done;
            spread = xjs_is_undefined(flag) ? xjs_array_is_array(vm, item) : xjs_to_boolean(vm, flag);
            if (xjs_has_exception(vm)) goto done;
        }
        a.obj = item;
        a.len = spread ? array_like_length(vm, item) : 1;
        if (xjs_has_exception(vm)) goto done;
        if (a.len > MAX_INDEX_LENGTH - size) { throw_te(vm, "Array-like length overflow"); goto done; }
        if (!spread) {
            if (!xjs_create_data(vm, out, index_key(size), item)) goto done;
        } else {
            for (int64_t i = 0; i < a.len; i++) {
                if (!next_present(vm, &a, &i, false)) {
                    if (xjs_has_exception(vm)) goto done;
                    continue;
                }
                XjsVal value = xjs_obj_get_val(vm, item, index_key(i));
                if (xjs_has_exception(vm) || !xjs_create_data(vm, out, index_key(size + i), value)) goto done;
            }
        }
        size += a.len;
    }
    put_length(vm, out, size);
done:
    xjs_unpin(vm, out);
    xjs_unpin(vm, self);
    return out;
}

static XjsVal fn_ArrProto_flat(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    Indexed a;
    if (!indexed_open(vm, &a, self, false)) return xjs_undefined();
    XjsVal root = a.obj;
    int64_t depth = 1, index = 0, size = 0;
    XjsVal out = xjs_undefined(), stack = xjs_undefined();
    if (ud && (!argc || !is_callable(vm, argv[0]))) {
        xjs_unpin(vm, root);
        return throw_te(vm, "Expected a callback");
    }
    if (!ud && argc && !xjs_is_undefined(argv[0])) depth = integer(vm, argv[0]);
    if (xjs_has_exception(vm)) goto done;
    out = indexed_result(vm, &a, 0);
    if (xjs_has_exception(vm) || xjs_is_undefined(out)) goto done;
    xjs_pin(vm, out);
    /* Save traversal state in VM storage so deep nesting and callbacks
       cannot exhaust the C stack or lose an unreferenced inner array. */
    stack = xjs_new_array(vm);
    xjs_pin(vm, stack);
    uint32_t top = 0;
    for (;;) {
        if (index >= a.len) {
            if (!top) break;
            xjs_unpin(vm, a.obj);
            index = (int64_t)xjs_as_f64(xjs_arr_get(vm, stack, --top));
            a.len = (int64_t)xjs_as_f64(xjs_arr_get(vm, stack, --top));
            a.obj = xjs_arr_get(vm, stack, --top);
            if (top) xjs_pin(vm, a.obj);
            xjs_arr_set_len(vm, stack, top);
            depth++;
            continue;
        }
        if (!next_present(vm, &a, &index, false)) {
            if (xjs_has_exception(vm)) break;
            index++;
            continue;
        }
        XjsVal key = index_key(index++);
        XjsVal value = xjs_obj_get_val(vm, a.obj, key);
        if (xjs_has_exception(vm)) break;
        if (ud && !top) {
            XjsVal args[] = {value, key, root};
            XjsVal recv = argc > 1 ? argv[1] : xjs_undefined();
            if (xjs_call(vm, argv[0], recv, 3, args, &value) != XJS_OK) break;
        }
        if (depth > 0 && xjs_array_is_array(vm, value)) {
            if (!xjs_arr_push(vm, stack, a.obj) || !xjs_arr_push(vm, stack, index_key(a.len)) ||
                !xjs_arr_push(vm, stack, index_key(index))) break;
            if (top) xjs_unpin(vm, a.obj);
            top += 3;
            depth--;
            index = 0;
            a.obj = value;
            xjs_pin(vm, value);
            a.len = array_like_length(vm, value);
            if (xjs_has_exception(vm)) break;
        } else {
            if (xjs_has_exception(vm)) break;
            if (size >= MAX_INDEX_LENGTH) { throw_te(vm, "Array-like length overflow"); break; }
            if (!xjs_create_data(vm, out, index_key(size++), value)) break;
        }
    }
    if (top) xjs_unpin(vm, a.obj);
    xjs_unpin(vm, stack);
    xjs_unpin(vm, out);
done:
    xjs_unpin(vm, root);
    return out;
}

static XjsVal fn_Array_of(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    XjsVal out;
    if (xjs_is_constructor(vm, self)) {
        XjsVal len = xjs_i32(argc);
        if (xjs_construct(vm, self, 1, &len, &out) != XJS_OK) return xjs_undefined();
    } else out = xjs_new_array(vm);
    xjs_pin(vm, out);
    for (int i = 0; i < argc; ++i)
        if (!xjs_create_data(vm, out, xjs_i32(i), argv[i])) goto done;
    put_length(vm, out, argc);
done:
    xjs_unpin(vm, out);
    return out;
}

static XjsVal fn_ArrProto_join(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    return xjs_join_list(vm, this_v, argc && !ud ? argv[0] : xjs_undefined(), ud != NULL, false);
}

static XjsVal fn_ArrProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    if (xjs_is_null(this_v) || xjs_is_undefined(this_v)) return throw_te(vm, "Invalid receiver");
    XjsVal obj = is_object_value(this_v) ? this_v : box_primitive(vm, this_v, xjs_undefined());
    xjs_pin(vm, obj);
    XjsVal join = xjs_obj_get(vm, obj, "join"), result = xjs_undefined();
    if (!xjs_has_exception(vm)) {
        if (is_callable(vm, join)) xjs_call(vm, join, obj, 0, NULL, &result);
        else result = fn_ObjProto_toString(vm, NULL, obj, 0, NULL);
    }
    xjs_unpin(vm, obj);
    return result;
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
    XjsVal v = argc == 0 ? xjs_i32(0) : xjs_number_value(vm, argv[0]);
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
    return xjs_bool(argc == 0 || isnan(xjs_coerce_number(vm, argv[0])));
}
static XjsVal fn_global_isFinite(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    return xjs_bool(argc > 0 && isfinite(xjs_coerce_number(vm, argv[0])));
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
enum { NUM_FIXED, NUM_EXP, NUM_PRECISION };

/* Select the representation after rounding, so 9.99 at precision 2 is
   "10". The exact decimal expansion of a finite binary64 needs at most
   767 significant digits (53 bits times 5^1074). Keep its first discarded
   digit for ECMAScript's tie rule instead of libc's round-to-even. */
static XjsVal fn_NumProto_format(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    int mode = (int)(uintptr_t)ud;
    XjsVal number = primitive_receiver(vm, self, false);
    if (xjs_has_exception(vm)) return xjs_undefined();
    double value = xjs_as_f64(number);
    bool omit = !argc || xjs_is_undefined(argv[0]);
    if (mode == NUM_PRECISION && omit) return xjs_to_string(vm, number);
    double p = omit ? 0 : trunc(xjs_coerce_number(vm, argv[0]));
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (isnan(p)) p = 0;
    if (mode != NUM_FIXED && !isfinite(value)) return xjs_to_string(vm, number);
    if (p < (mode == NUM_PRECISION ? 1 : 0) || p > 100) return throw_re(vm, "Digits out of range");
    if (!isfinite(value) || (mode == NUM_FIXED && fabs(value) >= 1e21)) return xjs_to_string(vm, number);

    char digits[800], out[144];
    int exp, n, at = 0, precision = (int)p;
    if (value < 0) out[at++] = '-';
    double x = fabs(value);
    if (mode == NUM_EXP && omit) {
        // Find the shortest significand whose decimal value rounds back to x.
        for (n = 1; n <= 17; ++n) {
            snprintf(digits, sizeof digits, "%.*e", n - 1, x);
            if (strtod(digits, NULL) == x) break;
        }
        exp = atoi(strchr(digits, 'e') + 1);
        if (n > 1) memmove(digits + 1, digits + 2, (size_t)n - 1);
    } else {
        snprintf(digits, sizeof digits, "%.767e", x);
        exp = atoi(strchr(digits, 'e') + 1);
        n = mode == NUM_FIXED ? exp + 1 + precision : precision + (mode == NUM_EXP);
        memmove(digits + 1, digits + 2, 767);
        if (n < 0 || (n == 0 && digits[0] < '5')) {
            digits[0] = '0';
            n = 1;
            exp = 0;
        } else if (digits[n] >= '5') {
            int i = n;
            while (i && digits[i-1] == '9') digits[--i] = '0';
            if (i) ++digits[i-1];
            else {
                digits[0] = '1';
                ++exp;
                if (mode == NUM_FIXED) {
                    if (n) digits[n] = '0';
                    ++n;
                }
            }
        }
    }

    if (mode == NUM_EXP || (mode == NUM_PRECISION && (exp < -6 || exp >= precision))) {
        out[at++] = digits[0];
        if (n > 1) out[at++] = '.';
        for (int i = 1; i < n; ++i) out[at++] = digits[i];
        at += snprintf(out + at, sizeof out - (size_t)at, "e%+d", exp);
    } else {
        int end = mode == NUM_FIXED ? exp + 1 + precision : n;
        if (exp < 0) out[at++] = '0';
        for (int i = exp < 0 ? exp + 1 : 0; i < end; ++i) {
            if (i == exp + 1) out[at++] = '.';
            out[at++] = i >= 0 && i < n ? digits[i] : '0';
        }
    }
    return xjs_string(vm, out, (size_t)at);
}
/* Exact base conversion. In units of 2^-1088 even half the smallest
   subnormal is integral. For fractional output, stop when a neighboring
   radix numeral lies in the rounding interval of the input double. */
enum { RADIX_WORDS = 34 };

static unsigned radix_mul(uint32_t *v, unsigned base) {
    uint64_t carry = 0;
    for (unsigned i = 0; i < RADIX_WORDS; ++i) {
        carry += (uint64_t)v[i] * base;
        v[i] = (uint32_t)carry;
        carry >>= 32;
    }
    return (unsigned)carry;
}

static void radix_init(uint32_t *v, uint64_t sig, int shift) {
    unsigned pos = (unsigned)shift / 32;
    unsigned left = (unsigned)shift % 32;
    if (pos < RADIX_WORDS) v[pos] = (uint32_t)(sig << left);
    if (pos + 1 < RADIX_WORDS) v[pos+1] = (uint32_t)(sig >> (32 - left));
    if (left && pos + 2 < RADIX_WORDS) v[pos+2] = (uint32_t)(sig >> (64 - left));
}

static int radix_compare(const uint32_t *a, const uint32_t *b) {
    for (unsigned i = RADIX_WORDS; i-- > 0;) {
        if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1;
    }
    return 0;
}

static XjsVal number_radix(XjsVm *vm, double d, unsigned base) {
    if (d == 0) return mk_str(vm, "0");
    static const char alphabet[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    uint64_t bits;
    memcpy(&bits, &d, sizeof bits);
    int exp = (int)((bits >> 52) & 2047);
    uint64_t sig = bits & ((UINT64_C(1) << 52) - 1);
    bool binade = !sig && exp > 1;
    if (exp) sig |= UINT64_C(1) << 52;
    int shift = (exp ? exp : 1) - 1075;
    uint32_t whole[RADIX_WORDS] = {0};
    if (shift >= 0) radix_init(whole, sig, shift);
    else if (shift > -53) radix_init(whole, sig >> -shift, 0);
    bool odd = (whole[0] & 1) != 0;
    char buf[1100];
    int top = RADIX_WORDS, n = 0;
    do {
        uint64_t rem = 0;
        for (int i = top; i-- > 0;) {
            uint64_t v = (rem << 32) | whole[i];
            whole[i] = (uint32_t)(v / base);
            rem = v % base;
        }
        buf[n++] = (char)rem;
        while (top && whole[top-1] == 0) --top;
    } while (top);
    for (int i = 0; i < n / 2; ++i) {
        char tmp = buf[i];
        buf[i] = buf[n-i-1];
        buf[n-i-1] = tmp;
    }
    if (fabs(d) != trunc(fabs(d))) {
        // A fractional value has at most 52 binary integer digits. Digits
        // before and after the point together fit in 1076 bytes.
        uint32_t frac[RADIX_WORDS] = {0}, low[RADIX_WORDS] = {0}, high[RADIX_WORDS] = {0};
        int point = n;
        buf[n++] = '.';
        radix_init(frac, sig, 1088 + shift);
        radix_init(low, 1, 1087 + shift - binade);
        radix_init(high, 1, 1087 + shift);
        while (n < (int)sizeof buf - 2) {
            unsigned digit = radix_mul(frac, base);
            buf[n++] = (char)digit;
            odd = ((odd * base + digit) & 1u) != 0;
            // whole is zero after division. Reuse it for 1 - frac.
            uint64_t carry = 1;
            for (unsigned i = 0; i < RADIX_WORDS; ++i) {
                carry += (uint32_t)~frac[i];
                whole[i] = (uint32_t)carry;
                carry >>= 32;
            }
            if (carry) break;
            int down = radix_mul(low, base) ? 1 : radix_compare(low, frac);
            int up = radix_mul(high, base) ? 1 : radix_compare(high, whole);
            bool can_down = down > 0 || (down == 0 && !(sig & 1));
            bool can_up = up > 0 || (up == 0 && !(sig & 1));
            if (!can_down && !can_up) continue;
            int side = radix_compare(frac, whole);
            if (can_up && (!can_down || side > 0 || (side == 0 && odd))) {
                int i = n;
                while (i > 0) {
                    --i;
                    if (i == point) continue;
                    if (++buf[i] != (int)base) break;
                    buf[i] = 0;
                }
                while (n > point + 1 && !buf[n-1]) --n;
                if (n == point + 1) --n;
            }
            break;
        }
    }
    for (int i = 0; i < n; ++i)
        if (buf[i] != '.') buf[i] = alphabet[(unsigned char)buf[i]];
    if (d < 0) {
        memmove(buf + 1, buf, (size_t)n++);
        buf[0] = '-';
    }
    return xjs_string(vm, buf, (size_t)n);
}

static XjsVal fn_NumProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    this_v = primitive_receiver(vm, this_v, false);
    if (xjs_has_exception(vm)) return xjs_undefined();
    double base = argc && !xjs_is_undefined(argv[0]) ? trunc(xjs_coerce_number(vm, argv[0])) : 10;
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (base == 10) return xjs_to_string(vm, this_v);
    if (!(base >= 2 && base <= 36)) return throw_re(vm, "toString() radix out of range");
    double d = xjs_as_f64(this_v);
    return isfinite(d) ? number_radix(vm, d, (unsigned)base) : xjs_to_string(vm, this_v);
}

/* Math */
/* Half precision has 11 significant bits, with subnormals spaced 2^-24.
   Round from binary64 directly, including exact halfway cases. */
static double f16_round(double x) {
    double a = fabs(x);
    if (!isfinite(x) || a == 0) return x;
    if (a >= 65520) return copysign(INFINITY, x);
    int exp;
    frexp(a, &exp);
    int shift = exp < -13 ? -24 : exp - 11;
    double units = ldexp(a, -shift);
    int integer = (int)units;
    double frac = units - integer;
    if (frac > 0.5 || (frac == 0.5 && (integer & 1))) ++integer;
    return copysign(ldexp(integer, shift), x);
}

static XjsVal fn_Math_unary(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    double x = argc > 0 ? xjs_coerce_number(vm, argv[0]) : NAN;
    if (xjs_has_exception(vm)) return xjs_undefined();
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
        case 19: {
            if (x >= -0.5 && x < 0) return xjs_f64(-0.0);
            double integral = floor(x);
            return xjs_f64(x - integral >= 0.5 ? integral + 1 : integral);
        }
        case 20: return xjs_f64(isnan(x) ? NAN : (x > 0 ? 1.0 : (x < 0 ? -1.0 : x)));
        case 21: return xjs_f64(sin(x));
        case 22: return xjs_f64(sinh(x));
        case 23: return xjs_f64(sqrt(x));
        case 24: return xjs_f64(tan(x));
        case 25: return xjs_f64(tanh(x));
        case 26: return xjs_f64(trunc(x));
        case 27: { uint32_t u = (uint32_t)xjs_as_i32(xjs_f64(x)); return xjs_i32(u == 0 ? 32 : __builtin_clz(u)); }
        case 28: return xjs_f64(f16_round(x));
        default: return xjs_f64(NAN);
    }
}
static XjsVal fn_Math_binary(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    double a = argc > 0 ? xjs_coerce_number(vm, argv[0]) : NAN;
    if (xjs_has_exception(vm)) return xjs_undefined();
    double b = argc > 1 ? xjs_coerce_number(vm, argv[1]) : NAN;
    if (xjs_has_exception(vm)) return xjs_undefined();
    switch ((int)(intptr_t)ud) {
        case 0: return xjs_f64(atan2(a, b));
        case 1: return xjs_f64(isnan(b) || (fabs(a) == 1 && isinf(b)) ? NAN : pow(a, b));
        case 2: return xjs_i32((int32_t)((uint32_t)xjs_as_i32(xjs_f64(a)) * (uint32_t)xjs_as_i32(xjs_f64(b))));
        default: return xjs_f64(NAN);
    }
}
static XjsVal fn_Math_minmax(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    bool max = ud != NULL;
    double acc = max ? -INFINITY : INFINITY;
    for (int i = 0; i < argc; i++) {
        double v = xjs_coerce_number(vm, argv[i]);
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (isnan(v) || (max ? v > acc : v < acc) ||
            (acc == 0 && v == 0 && (max ? !signbit(v) : signbit(v)))) acc = v;
    }
    return xjs_f64(acc);
}
static XjsVal fn_Math_hypot(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    double acc = 0;
    for (int i = 0; i < argc; i++) {
        double v = xjs_coerce_number(vm, argv[i]);
        if (xjs_has_exception(vm)) return xjs_undefined();
        acc = hypot(acc, v);
    }
    return xjs_f64(acc);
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
        uint8_t kind;
        double saved;
        bool copy = xjs_obj_get_special(vm, argv[0], &kind, NULL, NULL, NULL, &saved) && kind == XJS_OBJ_DATE;
        XjsVal value = copy ? xjs_f64(saved) : xjs_default_primitive(vm, argv[0]);
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (xjs_is_string(value)) {
            size_t l = 0; const char *s = xjs_as_cstr(vm, value, &l);
            struct tm t; memset(&t, 0, sizeof(t));
            int yr = 0, mo = 1, da = 1, hr = 0, mi = 0, se = 0, msp = 0;
            if (s && l >= 7 && !memcmp(s, "-000000", 7)) {
                ms = NAN;
            } else if (s && sscanf(s, "%d-%d-%dT%d:%d:%d.%d", &yr, &mo, &da, &hr, &mi, &se, &msp) >= 3) {
                t.tm_year = yr - 1900; t.tm_mon = mo - 1; t.tm_mday = da;
                t.tm_hour = hr; t.tm_min = mi; t.tm_sec = se;
                ms = (double)timegm(&t) * 1000.0 + (double)msp;
            } else {
                ms = xjs_coerce_number(vm, value);
            }
        } else {
            ms = xjs_coerce_number(vm, value);
        }
        if (xjs_has_exception(vm)) return xjs_undefined();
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

static XjsVal fn_uri(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    return xjs_uri_transform(vm, argc ? argv[0] : xjs_undefined(), (uint8_t)(uintptr_t)ud);
}

/* ─── WeakMap, WeakSet, WeakRef, FinalizationRegistry, Map, Set ─────────── */

/* The list is private to the stack, even when the public object is frozen.
   The factory captures intrinsics once and uses the VM's await machinery. */
enum { STACK_SYNC = 22, STACK_ASYNC = 23 };

static XjsVal fn_stack_ctor(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self; (void)argc; (void)argv;
    XjsVal target = xjs_get_new_target(vm);
    if (xjs_is_undefined(target)) return throw_te(vm, "Disposable stack requires new");
    const char *name = ud ? "AsyncDisposableStack" : "DisposableStack";
    XjsVal fallback = xjs_class_get_proto(vm, xjs_get_global(vm, name));
    XjsVal proto = constructor_prototype(vm, target, fallback);
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal obj = xjs_new_object_proto(vm, proto);
    XjsVal state = xjs_new_object_proto(vm, xjs_null());
    xjs_obj_set(vm, state, "head", xjs_null());
    xjs_obj_set(vm, state, "disposed", xjs_bool(false));
    xjs_obj_set_special(vm, obj, ud ? STACK_ASYNC : STACK_SYNC, state, xjs_undefined(), xjs_undefined(), 0);
    return obj;
}

static XjsVal fn_stack_slots(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    XjsVal state;
    uint8_t kind;
    if (!argc || !xjs_obj_get_special(vm, argv[0], &kind, &state, NULL, NULL, NULL) ||
        kind != (ud ? STACK_ASYNC : STACK_SYNC)) return throw_te(vm, "Invalid disposable stack receiver");
    return state;
}

static void install_stacks(XjsVm *vm, XjsVal parent) {
    /* Record kinds distinguish use, adopt, defer, synchronous fallback and
       empty asynchronous resources. Remove the list before invoking user code. */
    static const char factory_src[] =
        "(function(C,slots,isAsync){\n"
        "'use strict';\n"
        "const def=Object.defineProperty, desc=Object.getOwnPropertyDescriptor, apply=Reflect.apply;\n"
        "const Type=TypeError, Ref=ReferenceError, Suppressed=SuppressedError;\n"
        "const dispose=Symbol.dispose, asyncDispose=Symbol.asyncDispose;\n"
        "const USE=0, ADOPT=1, DEFER=2, SYNC_FALLBACK=3, EMPTY=4;\n"
        "function pending(obj){\n"
            "const s=slots(obj);\n"
            "if(s.disposed)throw new Ref('Stack is disposed');\n"
            "return s;\n"
        "}\n"
        "function push(s,value,fn,kind){\n"
            "if(typeof fn!=='function')throw new Type('Expected a disposer');\n"
            "s.head={value,fn,kind,next:s.head};\n"
        "}\n"
        "function begin(obj){\n"
            "const s=slots(obj);\n"
            "if(s.disposed)return null;\n"
            "s.disposed=true;\n"
            "const head=s.head;\n"
            "s.head=null;\n"
            "return head;\n"
        "}\n"
        "function invoke(r){\n"
            "const f=r.fn;\n"
            "if(r.kind===ADOPT)return f(r.value);\n"
            "if(r.kind===DEFER)return f();\n"
            "return apply(f,r.value,[]);\n"
        "}\n"
        "async function cleanup(obj){\n"
            "let failed=false, error, needsAwait=false, awaited=false;\n"
            "for(let r=begin(obj);r!==null;r=r.next){\n"
                "if(r.kind===EMPTY){needsAwait=true;continue;}\n"
                "try{\n"
                    "if(r.kind===SYNC_FALLBACK){\n"
                        "awaited=true;\n"
                        "try{invoke(r);}catch(e){await undefined;throw e;}\n"
                        "await undefined;\n"
                    "}else{\n"
                        "const out=invoke(r);\n"
                        "awaited=true;await out;\n"
                    "}\n"
                "}catch(e){error=failed?new Suppressed(e,error):e;failed=true;}\n"
            "}\n"
            "if(needsAwait&&!awaited)await undefined;\n"
            "if(failed)throw error;\n"
        "}\n"
        "const methods={\n"
            "get disposed(){return slots(this).disposed;},\n"
            "use(value){\n"
                "const s=pending(this);\n"
                "if(value===null||value===undefined){\n"
                    "if(isAsync)s.head={kind:EMPTY,next:s.head};\n"
                    "return value;\n"
                "}\n"
                "if(typeof value!=='object'&&typeof value!=='function')throw new Type('Expected a resource');\n"
                "let fn=isAsync?value[asyncDispose]:undefined;\n"
                "if(fn===null||fn===undefined)push(s,value,value[dispose],isAsync?SYNC_FALLBACK:USE);\n"
                "else push(s,value,fn,USE);\n"
                "return value;\n"
            "},\n"
            "adopt(value,fn){push(pending(this),value,fn,ADOPT);return value;},\n"
            "defer(fn){push(pending(this),undefined,fn,DEFER);},\n"
            "move(){\n"
                "const s=pending(this), out=new C();\n"
                "slots(out).head=s.head;\n"
                "s.disposed=true;s.head=null;\n"
                "return out;\n"
            "},\n"
            "dispose(){\n"
                "let failed=false,error;\n"
                "for(let r=begin(this);r!==null;r=r.next){\n"
                    "try{invoke(r);}catch(e){error=failed?new Suppressed(e,error):e;failed=true;}\n"
                "}\n"
                "if(failed)throw error;\n"
            "},\n"
            "disposeAsync(){return cleanup(this);}\n"
        "};\n"
        "const key=isAsync?'disposeAsync':'dispose';\n"
        "const p=C.prototype;\n"
        "for(const k of ['disposed','use','adopt','defer','move',key]){\n"
            "const d=desc(methods,k);d.enumerable=false;def(p,k,d);\n"
        "}\n"
        "def(p,isAsync?asyncDispose:dispose,desc(p,key));\n"
        "def(p,Symbol.toStringTag,{value:isAsync?'AsyncDisposableStack':'DisposableStack',configurable:true});\n"
        "})\n";
    XjsVal factory;
    if (xjs_eval(vm, factory_src, sizeof factory_src - 1, &factory) != XJS_OK) return;
    xjs_pin(vm, factory);
    for (uintptr_t i = 0; i < 2; i++) {
        const char *name = i ? "AsyncDisposableStack" : "DisposableStack";
        XjsVal ctor = xjs_stdlib_ctor(vm, name, 0, fn_stack_ctor, (void *)i);
        xjs_set_proto(vm, xjs_class_get_proto(vm, ctor), parent);
        XjsVal args[] = {ctor, xjs_new_native_function(vm, fn_stack_slots, (void *)i), xjs_bool(i != 0)};
        if (xjs_call(vm, factory, xjs_undefined(), 3, args, NULL) != XJS_OK) break;
        xjs_set_builtin_global(vm, name, ctor);
    }
    xjs_unpin(vm, factory);
}

#include "xjs_iterator.inc"

/* Each finite binary64 is an integer multiple of 2^-1074. Two unsigned
   sums of 68 limbs cover both signs at 2^53 inputs, including cancellation
   after intermediate overflow. Round once after taking the difference. */
enum { SUM_LIMBS = 68 };

static void sum_add(uint32_t *limbs, uint64_t bits) {
    unsigned exp = (unsigned)(bits >> 52) & 2047;
    uint64_t sig = bits & ((UINT64_C(1) << 52) - 1);
    if (exp) sig |= UINT64_C(1) << 52;
    unsigned shift = exp ? exp - 1 : 0;
    unsigned pos = shift / 32, rem = shift % 32;
    uint64_t lo = sig << rem;
    uint64_t hi = rem ? sig >> (64 - rem) : 0;
    uint64_t carry = (uint64_t)limbs[pos] + (uint32_t)lo;
    limbs[pos++] = (uint32_t)carry;
    carry = (carry >> 32) + limbs[pos] + (lo >> 32);
    limbs[pos++] = (uint32_t)carry;
    carry = (carry >> 32) + hi;
    while (carry) {
        carry += limbs[pos];
        limbs[pos++] = (uint32_t)carry;
        carry >>= 32;
    }
}

static double sum_finish(uint32_t *pos, uint32_t *neg, bool minus_zero) {
    int top = SUM_LIMBS - 1;
    while (top >= 0 && pos[top] == neg[top]) --top;
    if (top < 0) return minus_zero ? -0.0 : 0.0;
    bool negative = neg[top] > pos[top];
    uint32_t *large = negative ? neg : pos, *small = negative ? pos : neg;
    uint64_t borrow = 0;
    for (int i = 0; i <= top; ++i) {
        uint64_t diff = (uint64_t)large[i] - small[i] - borrow;
        large[i] = (uint32_t)diff;
        borrow = diff >> 63;
    }
    while (!large[top]) --top;
    int bit = 32 * top + 31 - __builtin_clz(large[top]);
    uint64_t sig = 0;
    int shift = bit > 52 ? bit - 52 : 0;
    for (; bit >= shift; --bit)
        sig = (sig << 1) | ((large[bit / 32] >> (bit % 32)) & 1u);
    if (bit >= 0 && ((large[bit / 32] >> (bit % 32)) & 1u)) {
        uint32_t sticky = large[bit / 32] & ((1u << (bit % 32)) - 1u);
        for (int i = bit / 32 - 1; i >= 0; --i) sticky |= large[i];
        if (sticky || (sig & 1u)) ++sig;
    }
    double d = ldexp((double)sig, shift - 1074);
    return negative ? -d : d;
}

static XjsVal fn_Math_sumPrecise(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)self;
    if (!argc || it_absent(argv[0])) return throw_te(vm, "Expected an iterable");
    XjsVal method = xjs_obj_get_val(vm, argv[0], xjs_well_known_symbol(0));
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal iter = it_open(vm, argv[0], method);
    if (xjs_has_exception(vm)) return xjs_undefined();
    xjs_pin(vm, iter);
    XjsVal next = xjs_obj_get(vm, iter, "next"), value;
    xjs_pin(vm, next);
    uint32_t pos[SUM_LIMBS] = {0}, neg[SUM_LIMBS] = {0};
    bool minus_zero = true, inf = false, minus_inf = false, nan = false;
    uint64_t count = 0;
    while (!xjs_has_exception(vm) && it_step(vm, iter, next, &value)) {
        if (++count >= (UINT64_C(1) << 53) || !xjs_is_number(value)) {
            if (!xjs_is_number(value)) throw_te(vm, "Expected a number");
            else throw_re(vm, "Too many summands");
            it_close(vm, iter);
            break;
        }
        double d = xjs_as_f64(value);
        if (isnan(d)) nan = true;
        else if (isinf(d)) {
            if (d < 0) minus_inf = true;
            else inf = true;
        } else if (d != 0) {
            uint64_t bits;
            memcpy(&bits, &d, sizeof bits);
            sum_add(d < 0 ? neg : pos, bits);
            minus_zero = false;
        } else if (!signbit(d)) minus_zero = false;
    }
    xjs_unpin(vm, next);
    xjs_unpin(vm, iter);
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (nan || (inf && minus_inf)) return xjs_f64(NAN);
    if (inf || minus_inf) return xjs_f64(inf ? INFINITY : -INFINITY);
    return xjs_f64(sum_finish(pos, neg, minus_zero));
}


static XjsVal fn_collection_ctor(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    uint8_t kind = (uint8_t)(uintptr_t)ud;
    XjsVal target = xjs_get_new_target(vm);
    if (xjs_is_undefined(target)) return throw_te(vm, "Collection requires new");
    XjsVal proto = constructor_prototype(vm, target, xjs_undefined());
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal obj = xjs_new_map_obj(vm, kind, proto);
    if (!xjs_is_object(obj) || missing_object(argc, argv)) return obj;
    bool pairs = kind == XJS_OBJ_MAP || kind == XJS_OBJ_WEAKMAP;
    xjs_pin(vm, obj);
    XjsVal adder = xjs_obj_get(vm, obj, pairs ? "set" : "add");
    if (!xjs_has_exception(vm)) {
        if (!is_callable(vm, adder)) throw_te(vm, "Invalid collection adder");
        else xjs_collect_items(vm, obj, argv[0], adder, pairs, false);
    }
    xjs_unpin(vm, obj);
    return obj;
}

static void install_collection(XjsVm *vm, XjsVal parent, const char *name, uint8_t kind, int slot) {
    bool set = kind == XJS_OBJ_SET || kind == XJS_OBJ_WEAKSET;
    bool weak = kind == XJS_OBJ_WEAKMAP || kind == XJS_OBJ_WEAKSET;
    XjsVal ctor = xjs_stdlib_ctor(vm, name, 0, fn_collection_ctor, (void *)(uintptr_t)kind);
    XjsVal proto = xjs_class_get_proto(vm, ctor);
    xjs_set_proto(vm, proto, parent);
    xjs_set_builtin_proto(vm, slot, proto);
    xjs_install_collection_proto(vm, proto, kind);
    if (!weak) {
        xjs_install_species(vm, ctor);
        if (!set) def_fn(vm, ctor, "groupBy", 2, fn_groupBy, (void *)1);
    }
    xjs_set_builtin_global(vm, name, ctor);
}

static XjsVal fn_WeakRef_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (xjs_is_undefined(xjs_get_new_target(vm))) return throw_te(vm, "WeakRef requires new");
    if (argc < 1 || !xjs_can_hold_weakly(vm, argv[0])) return throw_te(vm, "Invalid WeakRef target");
    XjsVal proto = constructor_prototype(vm, xjs_get_new_target(vm), xjs_class_get_proto(vm, xjs_get_global(vm, "WeakRef")));
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal wr = xjs_new_object_proto(vm, proto);
    xjs_obj_set_special(vm, wr, XJS_OBJ_WEAKREF, argv[0], xjs_undefined(), xjs_undefined(), 0.0);
    xjs_keep_during_job(vm, argv[0]);
    return wr;
}
static XjsVal fn_WeakRef_deref(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal target = xjs_undefined();
    uint8_t kind;
    if (!xjs_obj_get_special(vm, this_v, &kind, &target, NULL, NULL, NULL) || kind != XJS_OBJ_WEAKREF)
        return throw_te(vm, "Invalid WeakRef receiver");
    xjs_keep_during_job(vm, target);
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
static XjsVal fn_JSON_raw(XjsVm *vm, void *ud, XjsVal receiver, int argc, const XjsVal *argv) {
    (void)receiver;
    return xjs_raw_json(vm, argc ? argv[0] : xjs_undefined(), ud != NULL);
}

static XjsVal fn_queueMicrotask(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc > 0) xjs_enqueue_callback(vm, argv[0], xjs_undefined());
    return xjs_undefined();
}

/* ─── Error Subclasses ──────────────────────────────────────────────────── */

static bool error_data(XjsVm *vm, XjsVal value, XjsVal *trace) {
    uint8_t kind = 0;
    xjs_obj_get_special(vm, value, &kind, trace, NULL, NULL, NULL);
    return kind == XJS_OBJ_ERROR;
}

static XjsVal fn_Error_isError(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)self;
    return xjs_bool(argc && error_data(vm, argv[0], NULL));
}

static XjsVal fn_Error_stack(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    if (!is_object_value(self)) return throw_te(vm, "Expected an object");
    XjsVal undef = xjs_undefined();
    if (!ud) {
        XjsVal trace = undef;
        return error_data(vm, self, &trace) ? trace : undef;
    }
    if (!argc || !xjs_is_string(argv[0])) return throw_te(vm, "Expected a stack string");
    XjsVal proto = xjs_class_get_proto(vm, xjs_error_constructor(vm, "Error"));
    if (xjs_strict_eq(vm, proto, self)) return throw_te(vm, "Cannot set Error.prototype.stack");
    XjsVal key = mk_str(vm, "stack");
    XjsVal value = argv[0];
    xjs_pin(vm, key);
    bool exists = xjs_obj_get_desc(vm, self, key, NULL, NULL, NULL, NULL);
    if (!xjs_has_exception(vm)) {
        bool ok = exists ? xjs_reflect_set(vm, self, key, value, self)
                         : xjs_obj_define_prop(vm, self, key, XJS_PROP_DEFAULT, value, undef, undef);
        if (!ok && !xjs_has_exception(vm)) throw_te(vm, "Cannot set stack");
    }
    xjs_unpin(vm, key);
    return undef;
}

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
    def_fn(vm, obj_proto, "__defineGetter__", 2, fn_ObjProto_define, NULL);
    def_fn(vm, obj_proto, "__defineSetter__", 2, fn_ObjProto_define, (void *)1);
    def_fn(vm, obj_proto, "__lookupGetter__", 1, fn_ObjProto_lookup, NULL);
    def_fn(vm, obj_proto, "__lookupSetter__", 1, fn_ObjProto_lookup, (void *)1);
    XjsVal get_proto = xjs_native_info(vm, xjs_new_native_function(vm, fn_ObjProto_proto, NULL), "get __proto__", 0);
    XjsVal proto_setter = xjs_native_info(vm, xjs_new_native_function(vm, fn_ObjProto_proto, (void *)1), "set __proto__", 1);
    xjs_obj_define_prop(vm, obj_proto, mk_str(vm, "__proto__"), XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                        xjs_undefined(), get_proto, proto_setter);

    def_fn(vm, obj_ctor, "create", 2, fn_Object_create, NULL);
    def_fn(vm, obj_ctor, "assign", 2, fn_Object_assign, NULL);
    def_fn(vm, obj_ctor, "defineProperty", 3, fn_Object_defineProperty, NULL);
    def_fn(vm, obj_ctor, "defineProperties", 2, fn_Object_defineProperties, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertyDescriptor", 2, fn_Object_getOwnPropertyDescriptor, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertyDescriptors", 1, fn_Object_getOwnPropertyDescriptors, NULL);
    def_fn(vm, obj_ctor, "getOwnPropertyNames", 1, fn_Object_keys, (void *)1);
    def_fn(vm, obj_ctor, "getOwnPropertySymbols", 1, fn_Object_keys, (void *)2);
    def_fn(vm, obj_ctor, "getPrototypeOf", 1, fn_Object_getPrototypeOf, NULL);
    def_fn(vm, obj_ctor, "setPrototypeOf", 2, fn_Object_setPrototypeOf, NULL);
    def_fn(vm, obj_ctor, "keys", 1, fn_Object_keys, NULL);
    def_fn(vm, obj_ctor, "values", 1, fn_Object_values, NULL);
    def_fn(vm, obj_ctor, "entries", 1, fn_Object_values, (void *)1);
    def_fn(vm, obj_ctor, "fromEntries", 1, fn_Object_fromEntries, NULL);
    def_fn(vm, obj_ctor, "groupBy", 2, fn_groupBy, NULL);
    def_fn(vm, obj_ctor, "is", 2, fn_Object_is, NULL);
    def_fn(vm, obj_ctor, "hasOwn", 2, fn_Object_hasOwn, NULL);
    def_fn(vm, obj_ctor, "freeze", 1, fn_Object_freeze, NULL);
    def_fn(vm, obj_ctor, "isFrozen", 1, fn_Object_isFrozen, NULL);
    def_fn(vm, obj_ctor, "seal", 1, fn_Object_freeze, (void *)1);
    def_fn(vm, obj_ctor, "isSealed", 1, fn_Object_isFrozen, (void *)1);
    def_fn(vm, obj_ctor, "preventExtensions", 1, fn_Object_preventExtensions, NULL);
    def_fn(vm, obj_ctor, "isExtensible", 1, fn_Object_isExtensible, NULL);
    xjs_set_builtin_global(vm, "Object", obj_ctor);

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
    xjs_set_builtin_global(vm, "Function", fn_ctor);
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
    xjs_set_builtin_global(vm, "eval", xjs_native_info(vm, xjs_register_eval(vm, fn_eval), "eval", 1));

    /* Symbol */
    xjs_set_builtin_global(vm, "Symbol", xjs_native_info(vm, xjs_symbol_builtin(), "Symbol", 0));

    /* Proxy & Reflect */
    XjsVal proxy_ctor = xjs_stdlib_ctor(vm, "Proxy", 2, fn_Proxy_ctor, NULL);
    xjs_class_set_proto(vm, proxy_ctor, xjs_undefined());
    def_fn(vm, proxy_ctor, "revocable", 2, fn_Proxy_ctor, (void *)(uintptr_t)1);
    xjs_set_builtin_global(vm, "Proxy", proxy_ctor);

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
    xjs_set_builtin_global(vm, "Reflect", reflect);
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
    def_fn(vm, arr_proto, "push", 1, fn_edit, (void *)PUSH);
    def_fn(vm, arr_proto, "pop", 0, fn_edit, (void *)POP);
    def_fn(vm, arr_proto, "shift", 0, fn_edit, (void *)SHIFT);
    def_fn(vm, arr_proto, "unshift", 1, fn_edit, (void *)UNSHIFT);
    def_fn(vm, arr_proto, "slice", 2, fn_edit, (void *)SLICE);
    def_fn(vm, arr_proto, "splice", 2, fn_edit, (void *)SPLICE);
    def_fn(vm, arr_proto, "toSpliced", 2, fn_edit, (void *)TO_SPLICED);
    def_fn(vm, arr_proto, "join", 1, fn_ArrProto_join, NULL);
    def_fn(vm, arr_proto, "toLocaleString", 0, fn_ArrProto_join, (void *)1);
    xjs_install_species(vm, arr_ctor);
    xjs_install_indexed_methods(vm, arr_proto, false);
    def_fn(vm, arr_proto, "concat", 1, fn_ArrProto_concat, NULL);
    def_fn(vm, arr_proto, "flat", 0, fn_ArrProto_flat, NULL);
    def_fn(vm, arr_proto, "flatMap", 1, fn_ArrProto_flat, (void *)1);
    def_fn(vm, arr_proto, "toString", 0, fn_ArrProto_toString, NULL);
    def_val(vm, arr_proto, "values", xjs_native_info(vm, xjs_iterator_builtin(XJS_ITER_VALUES), "values", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, arr_proto, "keys", xjs_native_info(vm, xjs_iterator_builtin(XJS_ITER_KEYS), "keys", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, arr_proto, "entries", xjs_native_info(vm, xjs_iterator_builtin(XJS_ITER_ENTRIES), "entries", 0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    xjs_obj_define_prop(vm, arr_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_iterator_builtin(XJS_ITER_VALUES), xjs_undefined(), xjs_undefined());
    xjs_set_builtin_global(vm, "Array", arr_ctor);
    XjsVal blocked = xjs_new_object_proto(vm, xjs_null());
    static const char *const unscopables[] = {
        "at", "copyWithin", "entries", "fill", "find", "findIndex", "findLast", "findLastIndex",
        "flat", "flatMap", "includes", "keys", "toReversed", "toSorted", "toSpliced", "values"
    };
    for (size_t i = 0; i < sizeof unscopables / sizeof *unscopables; ++i)
        xjs_obj_set(vm, blocked, unscopables[i], xjs_bool(true));
    xjs_obj_define_prop(vm, arr_proto, xjs_well_known_symbol(11), XJS_PROP_CONFIGURABLE,
                        blocked, xjs_undefined(), xjs_undefined());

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
    xjs_set_builtin_global(vm, "String", str_ctor);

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
    def_fn(vm, num_proto, "toFixed", 1, fn_NumProto_format, (void *)NUM_FIXED);
    def_fn(vm, num_proto, "toExponential", 1, fn_NumProto_format, (void *)NUM_EXP);
    def_fn(vm, num_proto, "toPrecision", 1, fn_NumProto_format, (void *)NUM_PRECISION);
    def_fn(vm, num_proto, "toString", 1, fn_NumProto_toString, NULL);
    def_fn(vm, num_proto, "toLocaleString", 0, fn_ObjProto_toLocaleString, NULL);
    xjs_set_builtin_global(vm, "Number", num_ctor);
    XjsVal bool_ctor = xjs_stdlib_ctor(vm, "Boolean", 1, fn_Boolean_ctor, NULL);
    XjsVal bool_proto = xjs_class_get_proto(vm, bool_ctor);
    xjs_set_proto(vm, bool_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_BOOLEAN, bool_proto);
    xjs_obj_set_special(vm, bool_proto, XJS_OBJ_BOXED_PRIMITIVE, xjs_bool(false), xjs_undefined(), xjs_undefined(), 0);
    def_fn(vm, bool_proto, "valueOf", 0, fn_Primitive_valueOf, (void *)1);
    def_fn(vm, bool_proto, "toString", 0, fn_Boolean_toString, NULL);
    xjs_set_builtin_global(vm, "Boolean", bool_ctor);
    xjs_set_builtin_global(vm, "BigInt", xjs_native_info(vm, xjs_bigint_builtin(), "BigInt", 1));
    xjs_set_builtin_global(vm, "parseInt", xjs_obj_get(vm, num_ctor, "parseInt"));
    xjs_set_builtin_global(vm, "parseFloat", xjs_obj_get(vm, num_ctor, "parseFloat"));
    xjs_set_builtin_global(vm, "isNaN", xjs_native_info(vm, xjs_new_native_function(vm, fn_global_isNaN, NULL), "isNaN", 1));
    xjs_set_builtin_global(vm, "isFinite", xjs_native_info(vm, xjs_new_native_function(vm, fn_global_isFinite, NULL), "isFinite", 1));
    xjs_set_builtin_global(vm, "NaN", xjs_f64(NAN));
    xjs_set_builtin_global(vm, "Infinity", xjs_f64(INFINITY));
    xjs_set_builtin_global(vm, "undefined", xjs_undefined());
    static const char *const uri_names[] = {
        "encodeURI", "encodeURIComponent", "decodeURI", "decodeURIComponent", "escape", "unescape"
    };
    for (uintptr_t i = 0; i < sizeof(uri_names) / sizeof(uri_names[0]); i++) {
        XjsVal fn = xjs_new_native_function(vm, fn_uri, (void *)i);
        xjs_set_builtin_global(vm, uri_names[i], xjs_native_info(vm, fn, uri_names[i], 1));
    }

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
    static const char *const math_u[] = {
        "abs","acos","acosh","asin","asinh","atan","atanh","cbrt","ceil","cos","cosh",
        "exp","expm1","floor","fround","log","log1p","log10","log2","round","sign",
        "sin","sinh","sqrt","tan","tanh","trunc","clz32","f16round"
    };
    for (size_t i = 0; i < sizeof math_u / sizeof math_u[0]; i++)
        def_fn(vm, math_obj, math_u[i], 1, fn_Math_unary, (void *)(uintptr_t)i);
    def_fn(vm, math_obj, "atan2", 2, fn_Math_binary, (void *)0);
    def_fn(vm, math_obj, "pow", 2, fn_Math_binary, (void *)1);
    def_fn(vm, math_obj, "imul", 2, fn_Math_binary, (void *)2);
    def_fn(vm, math_obj, "min", 2, fn_Math_minmax, (void *)0);
    def_fn(vm, math_obj, "max", 2, fn_Math_minmax, (void *)1);
    def_fn(vm, math_obj, "hypot", 2, fn_Math_hypot, NULL);
    def_fn(vm, math_obj, "sumPrecise", 1, fn_Math_sumPrecise, NULL);
    def_fn(vm, math_obj, "random", 0, fn_Math_random, NULL);
    xjs_set_builtin_global(vm, "Math", math_obj);
    xjs_obj_define_prop(vm, math_obj, xjs_well_known_symbol(2), XJS_PROP_CONFIGURABLE,
                        mk_str(vm, "Math"), xjs_undefined(), xjs_undefined());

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
    xjs_set_builtin_global(vm, "Date", date_ctor);

    /* Map, Set, WeakMap, WeakSet, WeakRef, FinalizationRegistry */
    install_iterators(vm);
    install_collection(vm, obj_proto, "Map", XJS_OBJ_MAP, XJS_PROTO_MAP);
    install_collection(vm, obj_proto, "Set", XJS_OBJ_SET, XJS_PROTO_SET);
    install_collection(vm, obj_proto, "WeakMap", XJS_OBJ_WEAKMAP, XJS_PROTO_WEAKMAP);
    install_collection(vm, obj_proto, "WeakSet", XJS_OBJ_WEAKSET, XJS_PROTO_WEAKSET);

    XjsVal wr_ctor = xjs_stdlib_ctor(vm, "WeakRef", 1, fn_WeakRef_ctor, NULL);
    XjsVal wr_proto = xjs_class_get_proto(vm, wr_ctor);
    xjs_set_proto(vm, wr_proto, obj_proto);
    def_fn(vm, wr_proto, "deref", 0, fn_WeakRef_deref, NULL);
    xjs_obj_define_prop(vm, wr_proto, xjs_well_known_symbol(2), XJS_PROP_CONFIGURABLE,
                        mk_str(vm, "WeakRef"), xjs_undefined(), xjs_undefined());
    xjs_set_builtin_global(vm, "WeakRef", wr_ctor);

    XjsVal fr_ctor = xjs_stdlib_ctor(vm, "FinalizationRegistry", 1, fn_FinReg_ctor, NULL);
    XjsVal fr_proto = xjs_class_get_proto(vm, fr_ctor);
    xjs_set_proto(vm, fr_proto, obj_proto);
    def_fn(vm, fr_proto, "register", 2, fn_FinReg_noop, NULL);
    def_fn(vm, fr_proto, "unregister", 1, fn_FinReg_noop, NULL);
    xjs_set_builtin_global(vm, "FinalizationRegistry", fr_ctor);

    /* Promise, JSON, queueMicrotask */
    XjsVal prom_ctor = xjs_stdlib_ctor(vm, "Promise", 1, fn_Promise_ctor, NULL);
    XjsVal prom_proto = xjs_class_get_proto(vm, prom_ctor);
    xjs_set_proto(vm, prom_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_PROMISE, prom_proto);
    xjs_set_builtin_global(vm, "Promise", prom_ctor);

    XjsVal json_obj = xjs_new_object_proto(vm, obj_proto);
    def_fn(vm, json_obj, "rawJSON", 1, fn_JSON_raw, NULL);
    def_fn(vm, json_obj, "isRawJSON", 1, fn_JSON_raw, (void *)1);
    def_val(vm, json_obj, "parse", xjs_native_info(vm, xjs_json_builtin(false), "parse", 2), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_val(vm, json_obj, "stringify", xjs_native_info(vm, xjs_json_builtin(true), "stringify", 3), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    xjs_set_builtin_global(vm, "JSON", json_obj);
    xjs_obj_define_prop(vm, json_obj, xjs_well_known_symbol(2), XJS_PROP_CONFIGURABLE,
                        mk_str(vm, "JSON"), xjs_undefined(), xjs_undefined());
    xjs_set_builtin_global(vm, "queueMicrotask", xjs_native_info(vm, xjs_new_native_function(vm, fn_queueMicrotask, NULL), "queueMicrotask", 1));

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
            xjs_native_info(vm, xjs_obj_get(vm, ep, "toString"), "toString", 0);
            def_fn(vm, ec, "isError", 1, fn_Error_isError, NULL);
            XjsVal get = xjs_native_info(vm, xjs_new_native_function(vm, fn_Error_stack, NULL), "get stack", 0);
            XjsVal set = xjs_native_info(vm, xjs_new_native_function(vm, fn_Error_stack, (void *)1), "set stack", 1);
            xjs_obj_define_prop(vm, ep, mk_str(vm, "stack"), XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE,
                                xjs_undefined(), get, set);
        }
        xjs_set_builtin_global(vm, err_names[i], ec);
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

    /* The wrapper forwards the cached method. A second @@iterator
       lookup on the original input could run an accessor twice. */
    static const char from_async_js[] =
        "(function(isCtor){\n"
        "'use strict';\n"
        "const A=Array, def=Object.defineProperty, apply=Reflect.apply, Type=TypeError;\n"
        "const ai=Symbol.asyncIterator, si=Symbol.iterator, floor=Math.floor;\n"
        "function write(out,i,v){\n"
          "def(out,i,{__proto__:null,value:v,writable:true,enumerable:true,configurable:true});\n"
        "}\n"
        "return async function fromAsync(items,...args){\n"
          "const map=args[0], that=args[1], mapping=map!==undefined;\n"
          "if(mapping&&typeof map!=='function')throw new Type('Invalid mapper');\n"
          "const asyncMethod=items[ai];\n"
          "const asyncInput=asyncMethod!=null;\n"
          "const method=asyncInput?asyncMethod:items[si];\n"
          "const C=isCtor(this)?this:A;\n"
          "let out, i=0;\n"
          "if(method!=null){\n"
            "if(typeof method!=='function')throw new Type('Invalid iterator');\n"
            "out=new C();\n"
            "const iterable={ [asyncInput?ai:si](){return apply(method,items,[]);} };\n"
            "for await(const value of iterable){\n"
              "if(i>=9007199254740991)throw new Type('Too many items');\n"
              "const next=mapping?await apply(map,that,[value,i]):value;\n"
              "write(out,i,next);\n"
              "i++;\n"
            "}\n"
          "}else{\n"
            "const size=+items.length;\n"
            "const n=!(size>0)?0:size>9007199254740991?9007199254740991:floor(size);\n"
            "out=new C(n);\n"
            "for(;i<n;i++){\n"
              "const value=await items[i];\n"
              "const next=mapping?await apply(map,that,[value,i]):value;\n"
              "write(out,i,next);\n"
            "}\n"
          "}\n"
          "out.length=i;\n"
          "return out;\n"
        "};\n"
        "})\n";
    if (xjs_eval(vm, from_async_js, sizeof from_async_js - 1, &factory) == XJS_OK) {
        XjsVal check = xjs_new_native_function(vm, fn_is_constructor, NULL), fn;
        if (xjs_call(vm, factory, xjs_undefined(), 1, &check, &fn) == XJS_OK) {
            xjs_set_proto(vm, fn, fn_proto);
            def_val(vm, arr_ctor, "fromAsync", fn, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
        }
    }

    install_stacks(vm, obj_proto);

    /* console */
    XjsVal con = xjs_new_object_proto(vm, obj_proto);
    def_fn(vm, con, "log", 1, fn_console_log, NULL);
    def_fn(vm, con, "warn", 1, fn_console_log, NULL);
    def_fn(vm, con, "error", 1, fn_console_log, NULL);
    def_fn(vm, con, "info", 1, fn_console_log, NULL);
    def_fn(vm, con, "debug", 1, fn_console_log, NULL);
    xjs_set_builtin_global(vm, "console", con);

    /* globalThis */
    xjs_set_builtin_global(vm, "globalThis", G);

    /* Install RegExp + ArrayBuffer + DataView + TypedArrays */
    xjs_install_stdlib_extra(vm, G, obj_proto);
}
