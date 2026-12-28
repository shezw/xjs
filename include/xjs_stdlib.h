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

/* Share ECMAScript conversions and descriptor checks with the standalone VM. */
bool xjs_is_constructor(XjsVm *vm, XjsVal value);
XjsVal xjs_array_from_builtin(void);
enum { XJS_ITER_VALUES, XJS_ITER_KEYS, XJS_ITER_ENTRIES, XJS_ITER_STRING };
XjsVal xjs_iterator_builtin(uint8_t mode);
XjsVal xjs_array_join(XjsVm *vm, XjsVal arr, XjsVal separator);
XjsVal xjs_coerce_string(XjsVm *vm, XjsVal value);
double xjs_coerce_number(XjsVm *vm, XjsVal value);
bool xjs_to_boolean(XjsVm *vm, XjsVal value);
XjsVal xjs_symbol_builtin(void);
XjsVal xjs_define_property(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal desc, bool reflect);

/* RegExp helpers used by String.prototype.{match, matchAll, replace, replaceAll, search, split}. */
XjsVal xjs_install_regexp_driver(XjsVm *vm, void *driver);
XjsVal xjs_regexp_create(XjsVm *vm, const char *pat, size_t pat_len, const char *flags, size_t flags_len);
XjsVal xjs_regexp_exec(XjsVm *vm, XjsVal re_obj, XjsVal str_val);
bool   xjs_regexp_test(XjsVm *vm, XjsVal re_obj, XjsVal str_val);

#ifdef __cplusplus
}
#endif

#endif /* XJS_STDLIB_H */
