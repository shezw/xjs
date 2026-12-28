/*
 * XJS Engine — Public C11 Embedding API (Aster-Aligned)
 * projects/xjs/include/xjs.h
 *
 * Pure C11 header with zero internal CX dependencies.
 * Supports:
 *   - Custom host memory allocator + hard memory budget (e.g. Aster 8 MiB) with clean OOM
 *   - Opaque external host objects (DOM/Canvas/Device wrappers) with GC trace & finalizer hooks
 *   - Bidirectional JS <-> C native function registration & re-entrant callback invocation
 *   - Zero-copy TypedArray raw byte buffer access
 *   - AOT `.xjb` bytecode compilation & execution
 */
#ifndef XJS_H
#define XJS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct XjsVm XjsVm;
typedef uint64_t     XjsVal;

typedef enum XjsStatus {
    XJS_OK            = 0,
    XJS_ERR_SYNTAX    = 1,
    XJS_ERR_EXCEPTION = 2,
    XJS_ERR_OOM       = 3,
    XJS_ERR_IO        = 4,
    XJS_ERR_INVALID   = 5
} XjsStatus;

/* Optional custom host allocator (if alloc == NULL, uses standard libc heap). */
typedef struct XjsAllocOps {
    void *opaque;
    void *(*alloc)(void *opaque, size_t size);
    void *(*realloc)(void *opaque, void *ptr, size_t old_size, size_t new_size);
    void  (*free)(void *opaque, void *ptr, size_t old_size);
} XjsAllocOps;

typedef struct XjsConfig {
    XjsAllocOps allocator;     /* Zero-initialized => libc malloc/realloc/free */
    size_t      memory_limit;  /* 0 => unlimited; e.g. 8*1024*1024 for Aster embedded */
    bool        quiet_print;   /* Suppress console.log stdout output */
} XjsConfig;

typedef struct XjsStats {
    size_t   live_bytes;
    size_t   peak_bytes;
    size_t   memory_limit;
    uint32_t gc_runs;
    uint32_t live_objects;
    bool     oom_triggered;
} XjsStats;

/* GC mark callback passed into XjsTraceFn so C wrappers can retain owned JS values (e.g. listeners). */
typedef void (*XjsMarkFn)(void *mark_ctx, XjsVal val);
typedef void (*XjsTraceFn)(void *opaque, void *native_ptr, XjsMarkFn mark, void *mark_ctx);
typedef void (*XjsFinalizerFn)(void *opaque, void *native_ptr);

/* Host native function signature callable from JS (as global function or object method). */
typedef XjsVal (*XjsNativeFn)(XjsVm *vm, void *user_data, XjsVal this_val, int argc, const XjsVal *argv);

/* ─── Lifecycle & Stats ─────────────────────────────────────────────────── */
XjsVm    *xjs_vm_create(const XjsConfig *cfg);
void      xjs_vm_destroy(XjsVm *vm);
void      xjs_gc_collect(XjsVm *vm);
void      xjs_stats(const XjsVm *vm, XjsStats *out_stats);

/* ─── Evaluation, Bytecode & Calls ──────────────────────────────────────── */
XjsStatus xjs_eval(XjsVm *vm, const char *src, size_t len, XjsVal *out_result);
/* xjs_call and xjs_construct take 0..XJS_MAX_ARGS values. A nonzero
 * argc requires a non-null argv. Out-of-range calls return XJS_ERR_INVALID. */
#define XJS_MAX_ARGS 255
XjsStatus xjs_call(XjsVm *vm, XjsVal fn, XjsVal this_val, int argc, const XjsVal *argv, XjsVal *out_result);
bool      xjs_has_exception(const XjsVm *vm);
XjsVal    xjs_get_exception(const XjsVm *vm);
void      xjs_clear_exception(XjsVm *vm);
void      xjs_throw(XjsVm *vm, XjsVal err_val);

/* ─── Value Constructors & Inspectors ───────────────────────────────────── */
XjsVal    xjs_undefined(void);
XjsVal    xjs_null(void);
XjsVal    xjs_bool(bool b);
XjsVal    xjs_i32(int32_t n);
XjsVal    xjs_f64(double d);
/* Lengths here and in xjs_as_cstr are bytes. Lone UTF-16 surrogates
   round-trip as WTF-8, normal scalar values use UTF-8. xjs_as_cstr may
   materialize UTF-8 on first access. It returns NULL if allocation fails. */
XjsVal    xjs_string(XjsVm *vm, const char *utf8, size_t len);
/* Core String methods and unit/code-point iteration for the optional library. */
XjsVal    xjs_json_builtin(bool stringify);
XjsVal    xjs_bigint_builtin(void);
XjsVal    xjs_string_builtin(const char *name);
XjsVal    xjs_string_chars(XjsVm *vm, XjsVal text, bool by_point, uint32_t limit);

bool      xjs_is_undefined(XjsVal v);
bool      xjs_is_null(XjsVal v);
bool      xjs_is_bool(XjsVal v);
bool      xjs_is_i32(XjsVal v);
bool      xjs_is_number(XjsVal v);
bool      xjs_is_bigint(XjsVal v);
bool      xjs_is_string(XjsVal v);
bool      xjs_is_object(XjsVal v);
bool      xjs_is_array(XjsVal v);
bool      xjs_is_typed_array(XjsVal v);
bool      xjs_is_function(XjsVal v);
bool      xjs_is_promise(XjsVal v);

bool        xjs_as_bool(XjsVal v);
int32_t     xjs_as_i32(XjsVal v);
double      xjs_as_f64(XjsVal v);
const char *xjs_as_cstr(XjsVm *vm, XjsVal v, size_t *out_len);

/* Borrowed storage. Pin the value across collection. Reacquire the pointer
   after any operation that can resize, transfer or detach the backing buffer.
   The embedder must not modify an immutable view's data. */
uint8_t  *xjs_typed_data(XjsVm *vm, XjsVal v, size_t *out_byte_len);
/* 0=u8, 1=i32, 2=f32, 3=f64, 4=u32, 5=i8, 6=u8clamped, 7=i16, 8=u16,
   9=i64, 10=u64, 11=DataView, 12=ArrayBuffer, 13=f16, 14=SharedArrayBuffer, -1=invalid. */
int       xjs_typed_kind(const XjsVm *vm, XjsVal v);
/* Distinguish an empty view from detached or out-of-bounds storage.
   The optional maximum is the maximum byte length of the backing buffer. */
enum {
    XJS_DETACHED = 1, XJS_RESIZABLE = 2, XJS_IMMUTABLE = 4,
    XJS_VIEW_OOB = 8, XJS_TRACKING = 16, XJS_INVALID_VIEW = XJS_DETACHED | XJS_VIEW_OOB
};
uint32_t xjs_typed_state(XjsVm *vm, XjsVal v, uint32_t *maximum);

/* Arrays */
XjsVal    xjs_new_array(XjsVm *vm);
uint32_t  xjs_arr_len(const XjsVm *vm, XjsVal arr);
XjsVal    xjs_arr_get(const XjsVm *vm, XjsVal arr, uint32_t idx);
bool      xjs_arr_push(XjsVm *vm, XjsVal arr, XjsVal val);

/* Optional opt-in JIT attachment (linked only when host includes jit_arm32 / jit_arm64) */
void      xjs_arm32_enable_jit(XjsVm *vm);

/* ─── Objects, Globals, External Host Classes & Native Functions ────────── */
XjsVal    xjs_new_object(XjsVm *vm);
bool      xjs_obj_set(XjsVm *vm, XjsVal obj, const char *key, XjsVal val);
XjsVal    xjs_obj_get(XjsVm *vm, XjsVal obj, const char *key);

bool      xjs_set_global(XjsVm *vm, const char *name, XjsVal val);
XjsVal    xjs_get_global(XjsVm *vm, const char *name);

/* Register an external native class (returns class_id >= 1, or 0 on failure). */
typedef bool   (*XjsExoticGetFn)(XjsVm *vm, void *opaque, XjsVal obj, XjsVal key, XjsVal *out_val);
typedef bool   (*XjsExoticSetFn)(XjsVm *vm, void *opaque, XjsVal obj, XjsVal key, XjsVal val);
typedef int    (*XjsExoticHasFn)(XjsVm *vm, void *opaque, XjsVal obj, XjsVal key);
typedef int    (*XjsExoticDelFn)(XjsVm *vm, void *opaque, XjsVal obj, XjsVal key);
typedef XjsVal (*XjsExoticKeysFn)(XjsVm *vm, void *opaque, XjsVal obj);

uint16_t  xjs_register_host_class(XjsVm *vm, void *opaque, XjsTraceFn trace_fn, XjsFinalizerFn finalizer_fn);
void      xjs_set_host_class_exotic(XjsVm *vm, uint16_t host_class_id,
                                    XjsExoticGetFn get_fn, XjsExoticSetFn set_fn,
                                    XjsExoticHasFn has_fn, XjsExoticDelFn del_fn,
                                    XjsExoticKeysFn keys_fn);
XjsVal    xjs_new_host_object(XjsVm *vm, uint16_t host_class_id, void *native_ptr);
void     *xjs_get_native_ptr(XjsVm *vm, XjsVal obj, uint16_t expected_class_id);

/* Create a JS-callable function value wrapping a C callback. */
XjsVal    xjs_new_native_function(XjsVm *vm, XjsNativeFn fn, void *user_data);
/* Set the initial non-enumerable name and length before publishing a native
 * function or constructor. Returns the same value for inline registration. */
XjsVal    xjs_native_info(XjsVm *vm, XjsVal fn, const char *name, uint8_t length);

/* ─── Promises & Host-Driven Microtask Queue (Phase 3A) ─────────────────── */
/* Host creates a pending Promise (e.g. Aster fetch/timer), resolves or rejects
   it asynchronously, then pumps `xjs_drain_microtasks` in the event loop. */
XjsVal    xjs_new_promise(XjsVm *vm);
bool      xjs_promise_resolve(XjsVm *vm, XjsVal promise, XjsVal value);
bool      xjs_promise_reject(XjsVm *vm, XjsVal promise, XjsVal reason);
int       xjs_promise_state(const XjsVm *vm, XjsVal promise); /* 0=pending, 1=fulfilled, 2=rejected, -1=invalid */
XjsVal    xjs_promise_result(const XjsVm *vm, XjsVal promise);
/* Time until a finite Atomics.waitAsync timeout, or -1 if none.
   Drain or step microtasks when due. Neither operation blocks the host. */
double    xjs_next_wait_ms(const XjsVm *vm);
bool      xjs_has_pending_jobs(const XjsVm *vm);
int       xjs_step_microtask(XjsVm *vm);
XjsStatus xjs_drain_microtasks(XjsVm *vm);
typedef int (*XjsInterruptFn)(void *opaque);
void      xjs_set_interrupt_handler(XjsVm *vm, XjsInterruptFn cb, void *opaque);

/* ─── Phase 5: Full ES2022+ Web Platform & Host-Adapter Primitives ──────── */
/* Property descriptor flags */
#define XJS_PROP_WRITABLE     1u
#define XJS_PROP_ENUMERABLE   2u
#define XJS_PROP_CONFIGURABLE 4u
#define XJS_PROP_ACCESSOR     8u
#define XJS_PROP_DELETED      16u
#define XJS_PROP_DEFAULT      7u

/* Special object kinds */
#define XJS_OBJ_NORMAL   0u
#define XJS_OBJ_MAP      1u
#define XJS_OBJ_SET      2u
#define XJS_OBJ_PROXY    3u
#define XJS_OBJ_REGEX    4u
#define XJS_OBJ_DATE     5u
#define XJS_OBJ_WEAKMAP  6u
#define XJS_OBJ_WEAKSET  7u
#define XJS_OBJ_WEAKREF  8u
#define XJS_OBJ_FINREG   9u
#define XJS_OBJ_BOUND_FN 10u
#define XJS_OBJ_GEN      11u
#define XJS_OBJ_EXOTIC   12u
#define XJS_OBJ_BOXED_STRING 15u
#define XJS_OBJ_BOXED_PRIMITIVE 16u
#define XJS_OBJ_ERROR    24u

/* Builtin prototype slot IDs for xjs_set_builtin_proto */
#define XJS_PROTO_OBJECT   0
#define XJS_PROTO_ARRAY    1
#define XJS_PROTO_STRING   2
#define XJS_PROTO_NUMBER   3
#define XJS_PROTO_FUNCTION 4
#define XJS_PROTO_TYPED    5
#define XJS_PROTO_REGEXP   6
#define XJS_PROTO_DATE     7
#define XJS_PROTO_PROMISE  8
#define XJS_PROTO_MAP      9
#define XJS_PROTO_SET      10
/* Keep existing prototype slots stable when adding new view kinds. */
#define XJS_PROTO_TYPED_KIND(kind) ((kind) < 13 ? 11 + (kind) : 30 + ((kind) - 13))
#define XJS_PROTO_ASYNC_FUNCTION 24
#define XJS_PROTO_GENERATOR_FUNCTION 25
#define XJS_PROTO_ASYNC_GENERATOR_FUNCTION 26
#define XJS_PROTO_BOOLEAN 27
#define XJS_PROTO_WEAKMAP 28
#define XJS_PROTO_WEAKSET 29

/* External GC root pinning (for C ref-counted handles such as QuickJS JS_DupValue/JS_FreeValue) */
void      xjs_pin(XjsVm *vm, XjsVal val);
void      xjs_unpin(XjsVm *vm, XjsVal val);

/* Global object (`globalThis`) synchronized with VM global slots */
XjsVal    xjs_global_object(XjsVm *vm);

/* Prototypes, descriptors, dynamic/symbol keys, deletion, enumeration */
XjsVal    xjs_new_object_proto(XjsVm *vm, XjsVal proto);
XjsVal    xjs_get_proto(XjsVm *vm, XjsVal obj);
bool      xjs_set_proto(XjsVm *vm, XjsVal obj, XjsVal proto);
XjsVal    xjs_obj_get_val(XjsVm *vm, XjsVal obj, XjsVal key);
bool      xjs_obj_set_val(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal val);
bool      xjs_obj_has_own(XjsVm *vm, XjsVal obj, XjsVal key);
bool      xjs_obj_has(XjsVm *vm, XjsVal obj, XjsVal key);
bool      xjs_obj_delete(XjsVm *vm, XjsVal obj, XjsVal key);
bool      xjs_obj_define_prop(XjsVm *vm, XjsVal obj, XjsVal key, uint8_t flags, XjsVal val, XjsVal getter, XjsVal setter);
bool      xjs_obj_get_desc(XjsVm *vm, XjsVal obj, XjsVal key, uint8_t *out_flags, XjsVal *out_val, XjsVal *out_get, XjsVal *out_set);
XjsVal    xjs_obj_own_keys(XjsVm *vm, XjsVal obj, uint8_t include_non_enum, uint8_t include_symbols);
void      xjs_obj_seal(XjsVm *vm, XjsVal obj);
bool      xjs_obj_is_sealed(XjsVm *vm, XjsVal obj);
void      xjs_obj_freeze(XjsVm *vm, XjsVal obj);
bool      xjs_obj_is_frozen(XjsVm *vm, XjsVal obj);
void      xjs_obj_prevent_extensions(XjsVm *vm, XjsVal obj);
bool      xjs_obj_is_extensible(XjsVm *vm, XjsVal obj);
void      xjs_obj_set_special(XjsVm *vm, XjsVal obj, uint8_t kind, XjsVal a0, XjsVal a1, XjsVal a2, double f0);
bool      xjs_obj_get_special(XjsVm *vm, XjsVal obj, uint8_t *kind, XjsVal *a0, XjsVal *a1, XjsVal *a2, double *f0);
void      xjs_obj_set_native(XjsVm *vm, XjsVal obj, uint16_t class_id, void *native_ptr);
uint16_t  xjs_obj_get_class_id(XjsVm *vm, XjsVal obj);

/* Constructors, Classes & Builtin Prototypes */
XjsVal    xjs_new_native_ctor(XjsVm *vm, XjsNativeFn fn, void *user_data, const char *name);
/* Passing undefined before publication omits the public prototype property. */
void      xjs_class_set_proto(XjsVm *vm, XjsVal cls_val, XjsVal proto_obj);
XjsVal    xjs_class_get_proto(XjsVm *vm, XjsVal cls_val);
void      xjs_set_builtin_proto(XjsVm *vm, int which, XjsVal proto_obj);
XjsStatus xjs_construct(XjsVm *vm, XjsVal ctor, int argc, const XjsVal *argv, XjsVal *out_result);
bool      xjs_instanceof(XjsVm *vm, XjsVal obj, XjsVal ctor);

/* Symbols */
XjsVal    xjs_new_symbol(XjsVm *vm, XjsVal desc, bool is_global);
XjsVal    xjs_well_known_symbol(uint32_t sym_id);
bool      xjs_is_symbol(XjsVal v);
uint32_t  xjs_symbol_id(XjsVal v);
XjsVal    xjs_symbol_desc(XjsVm *vm, XjsVal sym);

/* Arrays, TypedArrays & ArrayBuffers */
bool      xjs_arr_set(XjsVm *vm, XjsVal arr, uint32_t idx, XjsVal val);
bool      xjs_arr_set_len(XjsVm *vm, XjsVal arr, uint32_t new_len);
/* Detaches an ordinary ArrayBuffer and invalidates all views. Returns false
   with a pending TypeError for shared or immutable buffers and non-buffers. */
bool      xjs_detach_array_buffer(XjsVm *vm, XjsVal v);
XjsVal    xjs_new_typed_array(XjsVm *vm, uint8_t kind, uint32_t len);
XjsVal    xjs_new_typed_view(XjsVm *vm, uint8_t kind, XjsVal backing, uint32_t byte_off, uint32_t elem_len);
/* Offset retains its original value while a fixed view is out of bounds.
   Lengths become zero. Query xjs_typed_state before using the storage. */
uint8_t  *xjs_typed_info(XjsVm *vm, XjsVal v, uint8_t *out_kind, uint32_t *out_len, uint32_t *out_byte_len, uint32_t *out_byte_off, XjsVal *out_backing);

/* Map / Set low-level access (for WeakMap/WeakSet/Map/Set builtins) */
XjsVal    xjs_new_map_obj(XjsVm *vm, uint8_t special_kind, XjsVal proto_obj);
XjsVal    xjs_map_get(XjsVm *vm, XjsVal map_obj, XjsVal key);
void      xjs_map_set(XjsVm *vm, XjsVal map_obj, XjsVal key, XjsVal val);
bool      xjs_map_has(XjsVm *vm, XjsVal map_obj, XjsVal key);
bool      xjs_map_delete(XjsVm *vm, XjsVal map_obj, XjsVal key);
void      xjs_map_clear(XjsVm *vm, XjsVal map_obj);
uint32_t  xjs_map_size(XjsVm *vm, XjsVal map_obj);
XjsVal    xjs_map_entries_arr(XjsVm *vm, XjsVal map_obj);

/* Equality, Coercion, Errors, Compile-Only & Microtasks */
bool      xjs_strict_eq(XjsVm *vm, XjsVal a, XjsVal b);
XjsVal    xjs_to_string(XjsVm *vm, XjsVal v);
XjsVal    xjs_to_number(XjsVm *vm, XjsVal v);
XjsVal    xjs_to_bigint(XjsVm *vm, XjsVal v);
/* Shared Error constructors for the standard library and script execution. */
XjsVal    xjs_error_constructor(XjsVm *vm, const char *name);
XjsVal    xjs_new_error(XjsVm *vm, int err_class_id, const char *msg);
const char *xjs_last_error_msg(const XjsVm *vm);
XjsVal    xjs_format_stack(XjsVm *vm, const char *header);
XjsStatus xjs_compile_script(XjsVm *vm, const char *src, size_t len, XjsVal *out_fn);
bool      xjs_enqueue_callback(XjsVm *vm, XjsVal fn_val, XjsVal arg_val);
bool      xjs_promise_is_handled(const XjsVm *vm, XjsVal promise);
XjsVal    xjs_promise_then(XjsVm *vm, XjsVal promise, XjsVal on_fulfilled, XjsVal on_rejected);
XjsVal    xjs_promise_finally(XjsVm *vm, XjsVal promise, XjsVal on_finally);
XjsVal    xjs_json_parse_val(XjsVm *vm, XjsVal str_val);
XjsVal    xjs_json_stringify_val(XjsVm *vm, XjsVal val);
XjsVal    xjs_get_new_target(const XjsVm *vm);

#ifdef __cplusplus
}
#endif

#endif /* XJS_H */
