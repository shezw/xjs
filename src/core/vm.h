/*
 * XJS Engine
 * src/core/vm.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_VM_H
#define XJS_CORE_VM_H

#define VM_REG_STACK_SIZE 16384u
#define VM_MAX_REENTRIES  256u
#define VM_MAX_TRY        64u
#define NO_CLOSURE        0xFFFFFFFFu
// These methods are looked up by name. No new bytecode operands are
// needed in modules that use them.
#define STR_METHOD_BASE         256u
#define NATIVE_AT               160u
#define NATIVE_BIGINT           161u
#define NATIVE_BIGINT_STR       162u
#define NATIVE_STRING           163u
#define NATIVE_NUMBER           164u
#define NATIVE_BOOLEAN          165u
#define NATIVE_OBJECT           166u
#define NATIVE_OBJECT_CREATE    167u
#define NATIVE_OBJECT_HAS_OWN   168u
#define NATIVE_OBJECT_IS        169u
#define NATIVE_BIG_SIGNED       170u
#define NATIVE_BIG_UNSIGNED     171u
#define NATIVE_BIGINT64_ARRAY   172u
#define NATIVE_BIGUINT64_ARRAY  173u
#define NATIVE_FROM_CHAR_CODE   174u
#define NATIVE_FROM_CODE_POINT  175u
#define NATIVE_ARRAY            176u
#define NATIVE_ARRAY_FROM       177u
#define NATIVE_CALL             178u
#define NATIVE_ERROR_STRING     179u
#define NATIVE_REGEXP           180u
#define NATIVE_RE_EXEC          181u
#define NATIVE_RE_TEST          182u
#define NATIVE_RE_STR           183u
#define NATIVE_RE_SOURCE        184u
#define NATIVE_RE_FLAGS         185u
#define NATIVE_RE_FLAG_BASE     186u
#define NATIVE_STR_REPLACE      194u
#define NATIVE_STR_REPLACE_ALL  195u
#define NATIVE_STR_MATCH        196u
#define NATIVE_STR_SEARCH       197u
#define NATIVE_STR_MATCH_ALL    198u
#define NATIVE_RE_ITER_NEXT     199u
#define NATIVE_ITER_SELF        200u
#define NATIVE_SYMBOL           201u
#define NATIVE_SYMBOL_FOR       202u
#define NATIVE_SYMBOL_KEY       203u
#define NATIVE_SYMBOL_STR       204u
#define NATIVE_SYMBOL_VALUE     205u
#define NATIVE_OWN_KEYS         206u
#define NATIVE_OBJECT_DEFINE    207u
#define NATIVE_REFLECT_DEFINE   208u
#define NATIVE_OBJECT_DESC      209u
#define NATIVE_OBJECT_NAMES     210u
#define NATIVE_OBJECT_SYMBOLS   211u
#define NATIVE_GEN_NEXT         212u // throw and return follow next
#define NATIVE_ASYNC_GEN_NEXT   215u
#define NATIVE_OBJ_IS_FROZEN    218u
#define NATIVE_OBJ_PREVENT      219u
#define NATIVE_OBJ_EXTENSIBLE   220u
#define NATIVE_ITER_VALUES      221u
#define NATIVE_ITER_KEYS        222u
#define NATIVE_ITER_ENTRIES     223u
#define NATIVE_ITER_STRING      224u
#define NATIVE_INDEX_NEXT       225u
#define NATIVE_PROMISE_METHOD   226u // then, catch, finally
#define NATIVE_RE_SYMBOL        229u // offset by the well-known symbol id
#define NATIVE_BIGINT_VALUE     242u
#define NATIVE_BIGINT_LOCALE    243u
#define NATIVE_SYMBOL_DESC      244u
#define NATIVE_SYMBOL_PRIMITIVE 245u
// values, keys, entries. These have distinct receiver brand checks.
#define NATIVE_MAP_ITER        246u
#define NATIVE_SET_ITER        249u
#define NATIVE_TYPED_ITER      252u
#define NATIVE_ASYNC_ITER_SELF 325u
#define NATIVE_APPLY           326u
#define NATIVE_RE_COMPILE      327u
#define NATIVE_RE_ESCAPE       328u
#define NATIVE_ARRAY_IS_ARRAY  329u
#define NATIVE_MAP_NEXT        322u
#define NATIVE_SET_NEXT        323u
#define NATIVE_STRING_NEXT     324u
#define SET_UNION              9u
#define SET_INTERSECTION       10u
#define SET_DIFFERENCE         11u
#define SET_SYMMETRIC          12u
#define SET_SUBSET             13u
#define SET_SUPERSET           14u
#define SET_DISJOINT           15u
#define NATIVE_COLLECTION      336u // base + (brand << 4) + operation
#define NATIVE_OBJ_SEAL        320u
#define NATIVE_OBJ_IS_SEALED   321u

enum {
    BM_AT = 24,
    BM_CHAR_AT = 25,
    BM_CODE_POINT = 26,
    BM_SUBSTRING = 27,
    BM_SUBSTR = 28,
    BM_LAST_INDEX = 29,
    BM_PAD_START = 30,
    BM_PAD_END = 31,
    BM_REPEAT = 32,
};

typedef int32_t (*JitDispatchFn)(void *, VmIsolate *, uint32_t, uint32_t, uint64_t *, uint32_t, uint64_t,
                                 uint64_t *, uint32_t, uint32_t *);
typedef void (*JitDestroyFn)(void *);

enum {
    CALL_FLAG_CONSTRUCT = 1u,
    CALL_FLAG_SUPER = 2u,
    CALL_FLAG_HAS_ARGS = 4u,
    CALL_FLAG_NEW_TARGET = 8u,
};

struct CallFrame {
    uint32_t proto_idx;
    uint32_t closure_id;
    uint32_t pc;
    uint32_t base;
    uint32_t ret_slot;
    uint8_t argc;
    uint8_t call_flags;
    JsVal this_val;
    JsVal constructed_obj;
    // The callee owns these roots. A return or throw restores the caller
    // simply by moving frame_depth, including exits from native JIT code.
    JsVal new_target;
    JsVal args_val;
};

struct TryHandler {
    uint32_t frame_depth;
    uint32_t base;
    uint32_t proto_idx;
    uint32_t closure_id;
    JsVal this_val;
    uint32_t catch_pc;
    uint8_t err_reg;
    uint8_t cleanup;
};

typedef struct {
    uint16_t slot;
    uint16_t desc_idx;
    JsVal val;
} StdlibPropGuard;

struct VmIsolate {
    const SharedModule *mod;
    SharedModule *mut_mod;
    IsolateHeap heap;
    IcEntry *ic_cache;
    uint32_t ic_count;
    JsVal *regs;
    uint32_t reg_sp;
    uint32_t reg_cap;
    JsVal *globals;
    uint32_t globals_len;
    uint8_t *global_flags;
    uint32_t descriptor_keys[6];
    uint32_t descriptor_proto_shape;
    CallFrame *frames;
    uint32_t frame_limit;
    uint32_t exec_depth;
    uint32_t frame_depth;
    uint32_t active_proto;
    uint32_t active_pc;
    uint32_t proxy_depth;
    TryHandler try_stack[64];
    uint32_t try_depth;
    uint32_t open_upval_head;
    uint32_t active_async_head;
    TransferBin *active_bin;
    XjsVm *host_vm;
    void *jit_ctx;
    JitDispatchFn jit_dispatch;
    bool jit_disabled;
    uint32_t jit_entries;
    uint32_t jit_loops;
    uint32_t jit_bailouts;
    uint32_t jit_poll_exits;
    JitDestroyFn jit_destroy;
    // Permanent JIT rejections in this isolate. Loop PCs are absolute.
    uint32_t skipped_loop;
    uint32_t skipped_loop_proto;
    uint32_t skipped_entry;
    XjsRejectionFn rejection_fn;
    void *rejection_opaque;
    XjsInterruptFn interrupt_fn;
    void *interrupt_opaque;
    uint32_t interrupt_tick;
    uint32_t map_proto_obj;
    uint32_t set_proto_obj;
    uint32_t weakmap_proto_obj;
    uint32_t weakset_proto_obj;
    uint32_t kept_objects;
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
    uint32_t function_kinds[3]; // async, generator, async generator
    uint32_t
        iterator_protos[11]; // generators, matchAll, array, sync/async bases, Map, Set, String, wrapper, helper
    uint32_t regexp_class;
    void *regexp_driver;
    RegexHistory *regexp_history;
    uint32_t date_proto_obj;
    uint32_t promise_proto_obj;
    uint32_t global_obj;
    JsVal with_stack[16];
    uint32_t with_depth;
    JsVal eval_builtin;
    JsVal strict_eval_builtin;
    JsVal cur_new_target; // Native callback visible through xjs_get_new_target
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
    uint32_t stdlib_obj_proto_shape;
    uint32_t stdlib_iter_base_shape;
    StdlibPropGuard stdlib_arr_iter_sym;
    uint32_t stdlib_map_proto_shape;
    uint32_t stdlib_map_proto_descs_len;
    StdlibPropGuard stdlib_map_iter_sym;
    uint32_t stdlib_set_proto_shape;
    uint32_t stdlib_set_proto_descs_len;
    StdlibPropGuard stdlib_set_iter_sym;
    JsVal stdlib_func_call_val;
    JsVal stdlib_func_apply_val;
    uint32_t stdlib_atom_length;
    uint32_t stdlib_atom_prototype;
    uint32_t stdlib_atom_arguments;
    uint32_t stdlib_atom_caller;
    uint32_t stdlib_atom_get;
    uint32_t stdlib_atom_set;
    uint32_t stdlib_atom_get_own_desc;
    uint32_t stdlib_atom_define_prop;
    uint32_t stdlib_atom_symbol;
    uint32_t stdlib_atom_bigint;
    bool has_error;
    bool has_exception;
    bool has_fallback_muted;
    bool fallback_muted;
    uint32_t muted_boundary_exec;
    uint32_t muted_boundary_depth;
    bool uncaught_captured;
    bool uncaught_muted;
    uint32_t uncaught_file_atom;
    uint32_t uncaught_line;
    uint32_t uncaught_col;
    uint8_t conversion_depth;
    bool module_pending;
    JsVal exception_val;
    bool track_ic;
    uint64_t ic_hits;
    uint64_t ic_misses;
    bool quiet_print;
    uint32_t templates;
    uint32_t globals_cap;
};

XJS_LOCAL JsVal string_builtin(const uint8_t *name, uint32_t n);
XJS_LOCAL JitDispatchFn vm_active_jit(const VmIsolate *self);
XJS_LOCAL void vm_init_with_mem(VmIsolate *self, const SharedModule *m, XjsMem *mem_cfg, XjsVm *host_vm_ptr,
                                uint32_t frame_limit);
XJS_LOCAL void vm_sync_module(VmIsolate *self, const SharedModule *m);
XJS_LOCAL bool vm_jit_return(VmIsolate *self, uint32_t rel_pc, int32_t rc, uint32_t remaining);
XJS_LOCAL void vm_attach_jit(VmIsolate *self, void *ctx, JitDispatchFn disp, JitDestroyFn dtor);
XJS_LOCAL void vm_destroy(VmIsolate *self);
XJS_LOCAL void vm_attach_bin(VmIsolate *self, TransferBin *tb);
XJS_LOCAL size_t vm_byte_footprint(const VmIsolate *self);
XJS_LOCAL void vm_run_gc(VmIsolate *self, uint32_t reg_top, uint32_t cur_closure_id, JsVal cur_this);
XJS_LOCAL void vm_get_str_slice(VmIsolate *self, JsVal v, const uint8_t **out_ptr, uint32_t *out_len);
XJS_LOCAL JsVal vm_type_of(VmIsolate *self, JsVal v);
XJS_LOCAL bool vm_truthy(VmIsolate *self, JsVal v);
XJS_LOCAL int32_t vm_str_compare(VmIsolate *self, JsVal a, JsVal b);
XJS_LOCAL JsVal vm_to_bigint(VmIsolate *self, JsVal v, bool literal);
XJS_LOCAL JsVal vm_typed_value(VmIsolate *self, uint8_t kind, JsVal v);
XJS_LOCAL bool vm_typed_write(VmIsolate *self, uint32_t tid, uint32_t idx, JsVal v);
XJS_LOCAL int32_t vm_big_compare(VmIsolate *self, JsVal a, JsVal b);
XJS_LOCAL JsVal vm_string_value(VmIsolate *self, JsVal v);
XJS_LOCAL bool vm_val_equals(VmIsolate *self, JsVal a, JsVal b);
XJS_LOCAL void vm_print_val(VmIsolate *self, JsVal v);
XJS_LOCAL WideText *vm_wide_text(VmIsolate *self, JsVal v);
XJS_LOCAL uint32_t vm_text_units(VmIsolate *self, JsVal v);
XJS_LOCAL JsVal vm_concat_strings(VmIsolate *self, JsVal a, JsVal b);
XJS_LOCAL JsVal vm_error_constructor(VmIsolate *self, uint32_t atom);
XJS_LOCAL bool vm_has_property(VmIsolate *self, JsVal obj, uint32_t atom);
XJS_LOCAL JsVal vm_to_primitive(VmIsolate *self, JsVal v, bool string_hint, bool default_hint);
XJS_LOCAL JsVal vm_coerce_string(VmIsolate *self, JsVal value);
XJS_LOCAL double vm_coerce_number(VmIsolate *self, JsVal value);
XJS_LOCAL JsVal vm_make_builtin_error(VmIsolate *self, uint32_t class_id, const JsVal *args, uint8_t argc);
XJS_LOCAL JsVal vm_ensure_regexp(VmIsolate *self);
XJS_LOCAL JsVal vm_regex_create(VmIsolate *self, JsVal pat, JsVal flags);
XJS_LOCAL JsVal vm_regex_exec(VmIsolate *self, JsVal recv, JsVal value, bool test);
XJS_LOCAL JsVal vm_iterator_result(VmIsolate *self, JsVal value, bool done);
XJS_LOCAL void vm_install_primitive_proto(VmIsolate *self, JsVal ctor);
XJS_LOCAL JsVal vm_to_object(VmIsolate *self, JsVal v);
XJS_LOCAL uint32_t vm_property_object(VmIsolate *self, JsVal obj, bool create);
XJS_LOCAL void vm_restrict_object(VmIsolate *self, JsVal obj, bool freeze, bool seal);
XJS_LOCAL bool vm_is_extensible(VmIsolate *self, JsVal obj);
XJS_LOCAL bool vm_is_frozen(VmIsolate *self, JsVal obj, bool seal_only);
XJS_LOCAL JsVal vm_new_with_parent(VmIsolate *self, JsVal proto);
XJS_LOCAL bool vm_set_prototype(VmIsolate *self, JsVal obj, JsVal proto);
XJS_LOCAL JsVal vm_prototype_of(VmIsolate *self, JsVal obj);
XJS_LOCAL bool vm_reflect_set(VmIsolate *self, JsVal target, uint32_t atom, JsVal value, JsVal receiver);
XJS_LOCAL bool vm_is_proxy(VmIsolate *self, JsVal obj);
XJS_LOCAL bool vm_is_array(VmIsolate *self, JsVal obj);
XJS_LOCAL bool vm_prevent_extensions(VmIsolate *self, JsVal obj);
XJS_LOCAL bool vm_delete_property(VmIsolate *self, JsVal obj, uint32_t atom);
XJS_LOCAL JsVal vm_filtered_proxy_keys(VmIsolate *self, JsVal obj, bool all, uint8_t symbols);
XJS_LOCAL bool vm_indexed_parent(VmIsolate *self, uint32_t aid);
XJS_LOCAL bool vm_array_has_element(VmIsolate *self, uint32_t aid, uint32_t i);
XJS_LOCAL JsVal vm_array_element(VmIsolate *self, uint32_t aid, uint32_t idx, uint32_t atom);
XJS_LOCAL bool vm_set_array_length(VmIsolate *self, uint32_t aid, JsVal value);
XJS_LOCAL bool vm_read_own_descriptor(VmIsolate *self, JsVal obj, uint32_t oid, uint32_t atom, JsPropDesc *attr,
                                      JsVal *value);
XJS_LOCAL uint32_t vm_descriptor_fields(VmIsolate *self, JsVal desc);
XJS_LOCAL JsVal vm_define_property(VmIsolate *self, JsVal obj, JsVal key, JsVal desc, bool reflect);
XJS_LOCAL JsVal vm_define_fields(VmIsolate *self, JsVal obj, uint32_t atom, uint32_t present, JsVal *v,
                                 bool reflect);
XJS_LOCAL void vm_install_collection_proto(VmIsolate *self, uint32_t p, uint8_t kind);
XJS_LOCAL bool vm_iteration_poll(VmIsolate *self);
XJS_LOCAL JsVal vm_collect_items(VmIsolate *self, JsVal target, JsVal src, JsVal callback, bool pairs,
                                 bool group);
XJS_LOCAL void vm_restore_reg_sp(VmIsolate *self, uint32_t top);
XJS_LOCAL JsVal vm_apply_list(VmIsolate *self, JsVal fn_v, JsVal recv, JsVal src, bool construct);
XJS_LOCAL JsVal vm_call_native(VmIsolate *self, uint32_t native_id, JsVal this_v, const JsVal *args,
                               uint8_t argc, JsVal new_target);
XJS_LOCAL void vm_promise_resolve_val(VmIsolate *self, uint32_t pid, JsVal v);
XJS_LOCAL void vm_promise_reject_val(VmIsolate *self, uint32_t pid, JsVal reason);
XJS_LOCAL bool vm_callable(VmIsolate *self, JsVal v);
XJS_LOCAL JsVal vm_promise_then(VmIsolate *self, uint32_t pid, JsVal on_ful, JsVal on_rej);
XJS_LOCAL JsVal vm_promise_finally(VmIsolate *self, uint32_t pid, JsVal on_fin);
XJS_LOCAL int32_t vm_step_microtask(VmIsolate *self);
XJS_LOCAL void vm_finish_job(VmIsolate *self);
XJS_LOCAL bool vm_drain_microtasks(VmIsolate *self);
XJS_LOCAL int32_t vm_finish_script(VmIsolate *self);
XJS_LOCAL JsVal vm_call_value_at(VmIsolate *self, JsVal fn_v, JsVal this_v, const JsVal *args, uint8_t argc,
                                 uint32_t call_base, JsVal new_target);
XJS_LOCAL bool vm_is_constructor(VmIsolate *self, JsVal value);
XJS_LOCAL JsVal vm_construct_value_at(VmIsolate *self, JsVal cv, const JsVal *args, uint8_t argc,
                                      uint32_t call_base, JsVal target);
XJS_LOCAL bool vm_object_like(JsVal value);
XJS_LOCAL JsVal vm_typed_from_items(VmIsolate *self, uint8_t kind, JsVal src, JsVal ctor, JsVal mapper,
                                    JsVal recv);
XJS_LOCAL JsVal vm_unit_string(VmIsolate *self, uint32_t unit);
XJS_LOCAL JsVal vm_str_slice(VmIsolate *self, const uint8_t *p, uint32_t n, uint32_t start, uint32_t end);
XJS_LOCAL JsVal vm_join_list(VmIsolate *self, JsVal recv, JsVal separator, bool locale, bool typed_only);
XJS_LOCAL uint32_t vm_intern_key_bytes(VmIsolate *self, const uint8_t *p, uint32_t l);
XJS_LOCAL uint32_t vm_property_key(VmIsolate *self, JsVal key, JsVal *cached);
XJS_LOCAL uint32_t vm_val_to_key_atom(VmIsolate *self, JsVal key);
XJS_LOCAL JsVal vm_number_value(VmIsolate *self, JsVal v);
XJS_LOCAL JsVal vm_val_to_num(VmIsolate *self, JsVal v);
XJS_LOCAL JsVal vm_named_error(VmIsolate *self, StrView name, StrView msg);
XJS_LOCAL bool vm_resolve_proto_location(const SharedModule *m, uint32_t pidx, uint32_t cur_pc,
                                         uint32_t *out_file, uint32_t *out_line);
XJS_LOCAL JsVal vm_json_parse(VmIsolate *self, JsVal input, JsVal reviver);
XJS_LOCAL JsVal vm_json_stringify(VmIsolate *self, JsVal input, JsVal replacer, JsVal gap);
XJS_LOCAL void vm_throw_type_error(VmIsolate *self, StrView msg);
XJS_LOCAL JsVal vm_key_atom_to_val(VmIsolate *self, uint32_t atom_id);
XJS_LOCAL uint32_t vm_iterator_proto(VmIsolate *self, uint32_t kind);
XJS_LOCAL void vm_builtin_slot(VmIsolate *self, uint32_t oid, uint32_t atom, JsVal value, uint8_t flags);
XJS_LOCAL uint32_t vm_function_props(VmIsolate *self, JsVal fn_v, uint32_t atom, bool create);
XJS_LOCAL void vm_call_setter(VmIsolate *self, JsVal setter, JsVal receiver, JsVal value, uint32_t scratch_base,
                              bool strict);
XJS_LOCAL bool vm_can_read_slot(VmIsolate *self, uint32_t oid, uint32_t atom, IcEntry *own);
XJS_LOCAL bool vm_cached_holder(VmIsolate *self, const IcEntry *ic, uint32_t atom);
XJS_LOCAL JsVal vm_read_inherited_or_miss(VmIsolate *self, uint32_t oid, JsVal vo, uint32_t atom, IcEntry *ic,
                                          uint32_t scratch);
XJS_LOCAL bool vm_indexed_host_setter(VmIsolate *self, JsObject *o, JsVal vo, uint32_t atom, JsVal value,
                                      IcEntry *ic, uint32_t scratch, bool strict);
XJS_LOCAL void vm_set_prop_obj_ic(VmIsolate *self, uint32_t oid, JsVal vo, uint32_t atom_id, JsVal vv,
                                  IcEntry *ic, uint32_t scratch_base, bool strict);
XJS_LOCAL JsVal vm_get_prop_full(VmIsolate *self, JsVal obj_v, uint32_t atom_id, uint32_t scratch_base);
XJS_LOCAL JsVal vm_get_prop_with_recv(VmIsolate *self, JsVal obj_v, JsVal recv_v, uint32_t atom_id,
                                      uint32_t scratch_base);
XJS_LOCAL void vm_sync_global_property(VmIsolate *self, uint32_t oid, uint32_t atom, JsVal value);
XJS_LOCAL void vm_set_prop_full(VmIsolate *self, JsVal obj_v, uint32_t atom_id, JsVal vv, uint32_t scratch_base,
                                bool strict);
XJS_LOCAL void vm_append_own_keys(VmIsolate *self, uint32_t out_id, uint32_t oid, bool non_enum,
                                  uint8_t symbols);
XJS_LOCAL bool vm_has_own(VmIsolate *self, JsVal obj, JsVal key);
XJS_LOCAL void vm_index_keys(VmIsolate *self, uint32_t out_id, JsVal obj_v, bool non_enum);
XJS_LOCAL JsVal vm_run(VmIsolate *self);
XJS_LOCAL VmIsolate *standalone_isolate(const SharedModule *m);
XJS_LOCAL void destroy_standalone(VmIsolate *iso);

#endif
