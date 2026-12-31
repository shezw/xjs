/*
 * XJS Engine
 * src/core/api.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_CAPI_H
#define XJS_CORE_CAPI_H

struct BufferWaiter {
    BufferWaiter *next;
    JsVal buffer;
    JsVal promise;
    uint32_t pos;
    double deadline;
};

struct EvalCheckpoint {
    uint32_t entry;
    uint32_t protos;
    uint32_t code;
    uint32_t consts;
    uint32_t ics;
    uint32_t upvals;
    uint32_t iso_ic_count;
};

struct XjsRealm {
    XjsRealm *next;
    JsVal *globals;
    uint8_t *global_flags;
    uint32_t globals_len;
    uint32_t globals_cap;
    uint32_t descriptor_keys[6];
    uint32_t descriptor_proto_shape;
    uint32_t map_proto_obj;
    uint32_t set_proto_obj;
    uint32_t weakmap_proto_obj;
    uint32_t weakset_proto_obj;
    uint32_t object_proto_obj;
    uint32_t array_proto_obj;
    uint32_t plain_array_shape;
    uint32_t plain_object_shape;
    uint32_t string_proto_obj;
    uint32_t number_proto_obj;
    uint32_t boolean_proto_obj;
    uint32_t bigint_proto_obj;
    uint32_t symbol_proto_obj;
    uint32_t function_proto_obj;
    uint32_t typed_proto_obj;
    uint32_t typed_kind_protos[15];
    uint32_t regexp_proto_obj;
    uint32_t reflect_obj;
    uint32_t function_kinds[3];
    uint32_t iterator_protos[11];
    uint32_t regexp_class;
    uint32_t date_proto_obj;
    uint32_t promise_proto_obj;
    uint32_t global_obj;
    JsVal eval_builtin;
    JsVal strict_eval_builtin;
    bool stdlib_fast_ready;
    JsVal stdlib_arr_ctor_val;
    uint32_t stdlib_arr_static_obj;
    uint32_t stdlib_arr_proto_shape;
    uint32_t stdlib_arr_proto_descs_len;
    uint32_t stdlib_arr_static_shape;
    uint16_t stdlib_arr_species_di;
    JsVal stdlib_arr_species_getter;
    StdlibPropGuard stdlib_arr_ctor_prop;
    StdlibPropGuard stdlib_arr_bm[24];
    JsVal stdlib_prom_ctor_val;
    uint32_t stdlib_prom_static_obj;
    uint32_t stdlib_prom_proto_shape;
    uint32_t stdlib_prom_proto_descs_len;
    uint32_t stdlib_prom_static_shape;
    uint16_t stdlib_prom_species_di;
    JsVal stdlib_prom_species_getter;
    StdlibPropGuard stdlib_prom_ctor_prop;
    StdlibPropGuard stdlib_prom_then;
    StdlibPropGuard stdlib_prom_catch;
    JsVal stdlib_prom_slow_resolve;
    JsClass error_classes[9];
    bool has_error_classes;
};

struct XjsVm {
    SharedModule mod;
    VmIsolate iso;
    XjsMem host_mem;
    void *date_cache;
    size_t date_cache_size;
    BufferWaiter *wait_head;
    BufferWaiter *wait_tail;
    double earliest_wait;
    bool debug_lines;
    bool debug_source;
    bool compile_muted;
    bool compile_host_classic;
    bool installing_stdlib;
    uint32_t compile_col_offset;
    XjsRealm primary_realm;
    XjsRealm *active_realm;
    XjsRealm *realms_head;
    XjsRootsTraceFn roots_trace_fn;
    void *roots_trace_opaque;
    EvalCheckpoint eval_cps[32];
    uint32_t eval_cps_len;
    char last_err[256];
};

XJS_LOCAL void xjs_gc_mark_realms(XjsVm *vm);

XjsVal xjs_register_eval(XjsVm *vm, XjsNativeFn fn_ptr);
XjsStatus xjs_eval_source(XjsVm *vm, const char *src_opt, size_t len, XjsVal *out_opt, bool strict);
void xjs_set_builtin_global(XjsVm *vm, const char *name, XjsVal val);
void xjs_host_exotic_indices_only(XjsVm *vm, uint16_t class_id);
XjsVal xjs_new_math_function(XjsVm *vm, XjsNativeFn fn_ptr, void *user_data);
XjsVal xjs_promise_resolver(XjsVal promise, bool reject);
XjsVal xjs_wait_async(XjsVm *vm, XjsVal buffer, uint32_t pos, double delay);
uint32_t xjs_notify_waiters(XjsVm *vm, XjsVal buffer, uint32_t pos, uint32_t count);
bool xjs_is_arguments(XjsVm *vm, XjsVal obj);
XjsVal xjs_reflect_get(XjsVm *vm, XjsVal target, XjsVal key, XjsVal receiver);
bool xjs_reflect_set(XjsVm *vm, XjsVal target, XjsVal key, XjsVal value, XjsVal receiver);
XjsVal xjs_typed_value(XjsVm *vm, uint8_t kind, XjsVal value);
int32_t xjs_compare_keys(XjsVm *vm, XjsVal a, XjsVal b);
uint32_t xjs_next_index(XjsVm *vm, XjsVal obj, uint32_t index, bool reverse);
bool xjs_create_data(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal value);
bool xjs_reflect_prevent(XjsVm *vm, XjsVal obj);
XjsVal xjs_apply_list(XjsVm *vm, XjsVal fn_v, XjsVal receiver, XjsVal src, bool construct);
XjsVal xjs_proxy_create(XjsVm *vm, XjsVal target, XjsVal handler, bool revocable);
bool xjs_array_is_array(XjsVm *vm, XjsVal value);
bool xjs_is_callable(XjsVm *vm, XjsVal value);
XjsVal xjs_builtin_name(XjsVm *vm, XjsVal fn_v);
bool xjs_is_constructor(XjsVm *vm, XjsVal value);
XjsVal xjs_array_from_builtin(void);
XjsVal xjs_array_is_array_builtin(void);
XjsVal xjs_math_sqrt_builtin(void);
bool xjs_iteration_poll(XjsVm *vm);
XjsVal xjs_iterator_result(XjsVm *vm, XjsVal value, bool done);
XjsVal xjs_iterator_prototype(XjsVm *vm, uint8_t kind);
XjsVal xjs_iterator_builtin(uint8_t mode);
XjsVal xjs_symbol_builtin(void);
XjsVal xjs_to_property_key(XjsVm *vm, XjsVal key);
XjsVal xjs_define_properties(XjsVm *vm, XjsVal obj, XjsVal props);
XjsVal xjs_define_property(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal desc, bool reflect);
XjsVal xjs_typed_from_items(XjsVm *vm, uint8_t kind, XjsVal src);
XjsVal xjs_typed_from(XjsVm *vm, XjsVal ctor, XjsVal src, XjsVal mapper, XjsVal recv);
XjsVal xjs_buffer_create(XjsVm *vm, uint8_t kind, uint32_t length, uint32_t maximum, uint32_t flags);
XjsVal xjs_view_tracking(XjsVm *vm, XjsVal view);
bool xjs_buffer_resize(XjsVm *vm, XjsVal buffer, uint32_t len);
XjsVal xjs_buffer_transfer(XjsVm *vm, XjsVal v, uint32_t length, uint32_t maximum, uint32_t flags);
XjsVal xjs_collect_items(XjsVm *vm, XjsVal target, XjsVal src, XjsVal callback, bool pairs, bool group);
void xjs_install_collection_proto(XjsVm *vm, XjsVal proto, uint8_t kind);
void xjs_keep_during_job(XjsVm *vm, XjsVal target);
bool xjs_can_hold_weakly(XjsVm *vm, XjsVal key);
XjsVal xjs_coerce_string(XjsVm *vm, XjsVal v);
bool xjs_to_boolean(XjsVm *vm, XjsVal value);
void *xjs_date_cache(XjsVm *vm, size_t size);
XjsVal xjs_date_prototype(XjsVm *vm);
XjsVal xjs_to_primitive(XjsVm *vm, XjsVal value, bool default_hint);
XjsVal xjs_number_value(XjsVm *vm, XjsVal value);
double xjs_coerce_number(XjsVm *vm, XjsVal value);
XjsVal xjs_string_trim(XjsVm *vm, XjsVal text, bool start, bool end);
XjsVal xjs_uri_transform(XjsVm *vm, XjsVal input, uint8_t mode);
XjsVal xjs_string_well_formed(XjsVm *vm, XjsVal text, bool replace);
XjsVal xjs_adopt_ascii(XjsVm *vm, uint8_t *bytes, uint32_t len);
void *xjs_stdlib_resize(void *opaque, void *ptr, size_t old_size, size_t size);
XjsVal xjs_string_raw(XjsVm *vm, int32_t argc, const XjsVal *args);
XjsVal xjs_string_concat(XjsVm *vm, XjsVal recv, int32_t argc, const XjsVal *args);
XjsVal xjs_join_list(XjsVm *vm, XjsVal recv, XjsVal separator, bool locale, bool typed_only);
XjsVal xjs_array_join(XjsVm *vm, XjsVal arr, XjsVal separator);
XjsVal xjs_bigint_from_bits(XjsVm *vm, uint64_t bits, bool signed_value);
uint64_t xjs_bigint_bits(XjsVm *vm, XjsVal value);
XjsVal xjs_install_regexp_driver(XjsVm *vm, void *driver);
XjsVal xjs_regexp_static(XjsVm *vm, XjsVal receiver, uint32_t slot, XjsVal value);
XjsVal xjs_regexp_create(XjsVm *vm, const char *pat, size_t plen, const char *flags, size_t flen);
XjsVal xjs_regexp_exec(XjsVm *vm, XjsVal re, XjsVal input);
bool xjs_regexp_test(XjsVm *vm, XjsVal re, XjsVal input);
XjsVal xjs_raw_json(XjsVm *vm, XjsVal value, bool check_only);

#endif
