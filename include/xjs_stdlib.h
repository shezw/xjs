/*
 * XJS Engine — ES2022+ Standard Library Header
 * projects/xjs/include/xjs_stdlib.h
 */
#ifndef XJS_STDLIB_H
#define XJS_STDLIB_H

#include "xjs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Install full ES2022+ standard builtins onto `vm` (Object, Function, Array,
 * String, Number, Boolean, BigInt, Symbol, Math, Date, RegExp, Proxy, Reflect,
 * Map, Set, WeakMap, WeakSet, WeakRef, FinalizationRegistry, Error subclasses,
 * ArrayBuffer, DataView, all TypedArrays, Promise, JSON, URI, eval, console). */
void xjs_install_stdlib(XjsVm *vm);

/* Internal hook installed by xjs_stdlib_extra.c (RegExp + ArrayBuffer/TypedArrays/DataView). */
void xjs_install_stdlib_extra(XjsVm *vm, XjsVal global_obj, XjsVal obj_proto);

static inline XjsVal xjs_stdlib_ctor(XjsVm *vm, const char *name, uint8_t length, XjsNativeFn fn, void *ud) {
    return xjs_native_info(vm, xjs_new_native_ctor(vm, fn, ud, name), name, length);
}

/* Share ECMAScript conversions and descriptor checks with the standalone VM. */
bool xjs_is_arguments(XjsVm *vm, XjsVal value);
XjsVal xjs_apply_list(XjsVm *vm, XjsVal fn, XjsVal receiver, XjsVal arguments, bool construct);
bool xjs_reflect_prevent(XjsVm *vm, XjsVal target);
XjsVal xjs_proxy_create(XjsVm *vm, XjsVal target, XjsVal handler, bool revocable);
bool xjs_array_is_array(XjsVm *vm, XjsVal value);
bool xjs_is_callable(XjsVm *vm, XjsVal value);
XjsVal xjs_builtin_name(XjsVm *vm, XjsVal callable);
bool xjs_is_constructor(XjsVm *vm, XjsVal value);
XjsVal xjs_typed_from_items(XjsVm *vm, uint8_t kind, XjsVal src);
XjsVal xjs_typed_from(XjsVm *vm, XjsVal ctor, XjsVal src, XjsVal mapper, XjsVal recv);
XjsVal xjs_typed_value(XjsVm *vm, uint8_t kind, XjsVal value);
int32_t xjs_compare_keys(XjsVm *vm, XjsVal a, XjsVal b);
uint32_t xjs_next_index(XjsVm *vm, XjsVal obj, uint32_t index, bool reverse);
bool xjs_create_data(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal value);
uint16_t xjs_float_to_half(double value);
double xjs_half_to_float(uint16_t word);
XjsVal xjs_bigint_from_bits(XjsVm *vm, uint64_t bits, bool signed_value);
uint64_t xjs_bigint_bits(XjsVm *vm, XjsVal value);
XjsVal xjs_buffer_create(XjsVm *vm, uint8_t kind, uint32_t length, uint32_t maximum, uint32_t flags);
XjsVal xjs_wait_async(XjsVm *vm, XjsVal buffer, uint32_t pos, double delay);
uint32_t xjs_notify_waiters(XjsVm *vm, XjsVal buffer, uint32_t pos, uint32_t count);
XjsVal xjs_view_tracking(XjsVm *vm, XjsVal view);
bool xjs_buffer_resize(XjsVm *vm, XjsVal buffer, uint32_t length);
XjsVal xjs_buffer_transfer(XjsVm *vm, XjsVal v, uint32_t length, uint32_t maximum, uint32_t flags);
static inline bool xjs_is_buffer_kind(int k) { return k == 12 || k == 14; }
static inline bool xjs_typed_elements(int k) { return (k >= 0 && k < 11) || k == 13; }
static inline bool xjs_typed_bigint(int k) { return k == 9 || k == 10; }
static inline uint32_t xjs_typed_width(uint8_t k) {
    if (k == 7 || k == 8 || k == 13) return 2;
    if (k == 1 || k == 2 || k == 4) return 4;
    if (k == 3 || k == 9 || k == 10) return 8;
    return 1;
}
void xjs_install_binary_methods(XjsVm *vm, XjsVal ctor, XjsVal proto, XjsVal buffer_proto, XjsVal shared_proto);
void xjs_install_indexed_methods(XjsVm *vm, XjsVal proto, bool typed);
void xjs_install_species(XjsVm *vm, XjsVal ctor);
XjsVal xjs_array_from_builtin(void);
XjsVal xjs_array_is_array_builtin(void);
XjsVal xjs_math_sqrt_builtin(void);
/* Internal. For numeric arguments these must not allocate, throw, or run JS. */
XjsVal xjs_new_math_function(XjsVm *vm, XjsNativeFn fn, void *user_data);
enum {
    XJS_ITER_VALUES, XJS_ITER_KEYS, XJS_ITER_ENTRIES, XJS_ITER_STRING,
    XJS_MAP_VALUES, XJS_MAP_KEYS, XJS_MAP_ENTRIES,
    XJS_SET_VALUES, XJS_SET_KEYS, XJS_SET_ENTRIES,
    XJS_TYPED_VALUES, XJS_TYPED_KEYS, XJS_TYPED_ENTRIES
};
void xjs_install_collection_proto(XjsVm *vm, XjsVal proto, uint8_t kind);
bool xjs_can_hold_weakly(XjsVm *vm, XjsVal key);
void xjs_keep_during_job(XjsVm *vm, XjsVal target);
enum { XJS_ITER_BASE = 4, XJS_ASYNC_BASE = 5, XJS_ITER_WRAP = 9, XJS_ITER_HELPER = 10 };
bool xjs_iteration_poll(XjsVm *vm);
XjsVal xjs_iterator_result(XjsVm *vm, XjsVal value, bool done);
XjsVal xjs_iterator_prototype(XjsVm *vm, uint8_t kind);
XjsVal xjs_iterator_builtin(uint8_t mode);
XjsVal xjs_register_eval(XjsVm *vm, XjsNativeFn fn);
XjsVal xjs_promise_resolver(XjsVal promise, bool reject);
XjsStatus xjs_eval_source(XjsVm *vm, const char *source, size_t len, XjsVal *result, bool strict);
XjsVal xjs_join_list(XjsVm *vm, XjsVal recv, XjsVal separator, bool locale, bool typed_only);
XjsVal xjs_array_join(XjsVm *vm, XjsVal arr, XjsVal separator);
bool   xjs_arr_fast_push(XjsVm *vm, XjsVal arr, int argc, const XjsVal *argv, XjsVal *out_len);
XjsVal xjs_string_trim(XjsVm *vm, XjsVal text, bool start, bool end);
void *xjs_stdlib_resize(void *vm, void *ptr, size_t old_size, size_t size);
XjsVal xjs_adopt_ascii(XjsVm *vm, uint8_t *bytes, uint32_t len);
XjsVal xjs_string_raw(XjsVm *vm, int argc, const XjsVal *argv);
XjsVal xjs_unicode_transform(XjsVm *vm, XjsVal text, int op);
XjsVal xjs_string_concat(XjsVm *vm, XjsVal recv, int argc, const XjsVal *argv);
XjsVal xjs_uri_transform(XjsVm *vm, XjsVal value, uint8_t mode);
XjsVal xjs_string_well_formed(XjsVm *vm, XjsVal text, bool replace);
XjsVal xjs_coerce_string(XjsVm *vm, XjsVal value);
void *xjs_date_cache(XjsVm *vm, size_t size);
XjsVal xjs_date_prototype(XjsVm *vm);
XjsVal xjs_to_primitive(XjsVm *vm, XjsVal value, bool default_hint);
XjsVal xjs_number_value(XjsVm *vm, XjsVal value);
double xjs_coerce_number(XjsVm *vm, XjsVal value);
bool xjs_to_boolean(XjsVm *vm, XjsVal value);
XjsVal xjs_symbol_builtin(void);
XjsVal xjs_reflect_get(XjsVm *vm, XjsVal target, XjsVal key, XjsVal receiver);
bool xjs_reflect_set(XjsVm *vm, XjsVal target, XjsVal key, XjsVal value, XjsVal receiver);
void xjs_set_builtin_global(XjsVm *vm, const char *name, XjsVal value);
XjsVal xjs_raw_json(XjsVm *vm, XjsVal value, bool check_only);
XjsVal xjs_to_property_key(XjsVm *vm, XjsVal key);
XjsVal xjs_define_properties(XjsVm *vm, XjsVal obj, XjsVal props);
XjsVal xjs_collect_items(XjsVm *vm, XjsVal target, XjsVal src, XjsVal callback, bool pairs, bool group);
XjsVal xjs_define_property(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal desc, bool reflect);
void xjs_seal_stdlib_fastpaths(XjsVm *vm, XjsVal arr_ctor, XjsVal prom_ctor, XjsVal prom_slow_resolve);
bool xjs_promise_fast_resolve(XjsVm *vm, XjsVal ctor, XjsVal val, XjsVal *out);

/* RegExp helpers used by String.prototype.{match, matchAll, replace, replaceAll, search, split}. */
XjsVal xjs_install_regexp_driver(XjsVm *vm, void *driver);
XjsVal xjs_regexp_static(XjsVm *vm, XjsVal receiver, uint32_t slot, XjsVal value);
XjsVal xjs_regexp_create(XjsVm *vm, const char *pat, size_t pat_len, const char *flags, size_t flags_len);
XjsVal xjs_regexp_exec(XjsVm *vm, XjsVal re_obj, XjsVal str_val);
bool   xjs_regexp_test(XjsVm *vm, XjsVal re_obj, XjsVal str_val);

#ifdef __cplusplus
}
#endif

#endif /* XJS_STDLIB_H */
