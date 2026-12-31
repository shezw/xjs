/*
 * XJS Engine
 * src/core/vm.c    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#include "internal.h"

static void vm_val_to_str_buf(VmIsolate *self, JsVal v, char *scratch, const uint8_t **out_p,
                              uint32_t *out_len);
static void vm_init_error_proto(VmIsolate *self, uint32_t id);
static JsVal vm_init_error(VmIsolate *self, uint32_t class_id, uint32_t oid, const JsVal *args, uint8_t argc);
static JsVal vm_exec_method(VmIsolate *self, JsVal re, JsVal input, bool test);
static JsVal vm_regex_result(VmIsolate *self, RegexInput *subject, void *code, uint32_t bits, JsVal input);
static bool vm_is_regex(VmIsolate *self, JsVal v);
static bool vm_prepare_input(VmIsolate *self, RegexInput *text, void *code, JsVal input);
static bool vm_pattern_marker(VmIsolate *self, JsVal pat);
static JsVal vm_string_pattern(VmIsolate *self, uint32_t id, JsVal recv, const JsVal *args, uint8_t argc,
                               bool direct);
static JsVal vm_native_method(VmIsolate *self, uint32_t id, StrView name, uint8_t length);
static void vm_primitive_method(VmIsolate *self, uint32_t oid, uint32_t id, StrView name, uint8_t length);
static JsVal vm_symbol_call(VmIsolate *self, uint32_t id, JsVal recv, JsVal value, JsVal target);
static bool vm_module_namespace(VmIsolate *self, JsVal obj);
static bool vm_stores_parent(uint8_t kind);
static JsVal vm_proxy_enter(VmIsolate *self, JsVal obj);
static void vm_proxy_leave(VmIsolate *self, JsVal target);
static JsVal vm_proxy_call(VmIsolate *self, JsVal obj, StrView name, JsVal *args, uint8_t argc);
static bool vm_proxy_test(VmIsolate *self, JsVal obj, uint32_t atom, bool remove);
static bool vm_proxy_extensible(VmIsolate *self, JsVal obj, bool prevent);
static bool vm_proxy_set(VmIsolate *self, JsVal obj, uint32_t atom, JsVal value, JsVal receiver);
static bool vm_proxy_define(VmIsolate *self, JsVal obj, uint32_t atom, uint32_t present, JsVal *v);
static bool vm_proxy_descriptor(VmIsolate *self, JsVal obj, uint32_t atom, JsPropDesc *attr, JsVal *value);
static JsVal vm_own_property_names(VmIsolate *self, JsVal obj, uint32_t id);
static bool vm_same_value(VmIsolate *self, JsVal x, JsVal y);
static uint32_t vm_string_index(VmIsolate *self, JsVal obj, uint32_t atom);
static uint32_t vm_index_atom(VmIsolate *self, uint32_t atom);
static bool vm_invalid_typed_index(VmIsolate *self, uint32_t atom);
static JsVal vm_call_builtin_native(VmIsolate *self, uint32_t native_id, JsVal this_v, const JsVal *args,
                                    uint8_t argc, JsVal new_target);
static void vm_resolve_pending(VmIsolate *self, uint32_t pid, JsVal v);
static void vm_settle_promise(VmIsolate *self, uint32_t pid, uint8_t rejected, JsVal v);
static JsVal vm_promise_join(VmIsolate *self, JsVal arr_v, bool all);
static JsVal vm_generator_request(VmIsolate *self, uint32_t id, JsVal recv, JsVal val);
static void vm_pack_rest_args(VmIsolate *self, JsVal *frame_R, uint8_t arity, uint8_t argc);
static void vm_open_iterator(VmIsolate *self, JsVal *it, JsVal src, bool async_iter, bool array_like,
                             JsVal cached);
static bool vm_plain_index_iterator(VmIsolate *self, uint32_t method);
static JsVal vm_default_iteration(VmIsolate *self, JsVal src);
static JsVal vm_initial_cursor(VmIsolate *self, JsVal src);
static JsVal vm_index_iterator(VmIsolate *self, JsVal src, uint32_t method);
static JsVal vm_indexed_next(VmIsolate *self, JsVal recv, uint32_t method);
static void vm_indexed_step(VmIsolate *self, JsVal *it, JsVal *out, uint32_t method, JsObjectAux *owner);
static void vm_iterator_step(VmIsolate *self, JsVal *it, JsVal *out, bool delegated);
static void vm_iterator_read(VmIsolate *self, JsVal *it, JsVal *out, bool delegated, bool elision);
static void vm_iterator_close(VmIsolate *self, JsVal *it, bool throwing, bool async_iter);
static JsVal vm_spread_into_array(VmIsolate *self, uint32_t dst_aid, JsVal src, bool array_like, JsVal mapper,
                                  JsVal recv, JsVal ctor);
static int32_t vm_str_index(VmIsolate *self, JsVal v);
static JsVal vm_split_string(VmIsolate *self, JsVal receiver, const JsVal *args, uint8_t argc);
static JsVal vm_call_builtin_method(VmIsolate *self, JsVal recv, uint8_t bm_id, const JsVal *args, uint8_t argc,
                                    uint32_t scratch_base);
static uint32_t vm_function_parent(VmIsolate *self, JsVal fn_v);
static JsVal vm_function_instance(VmIsolate *self, JsVal fn_v);
static uint32_t vm_ensure_func_prototype(VmIsolate *self, JsVal fn_v);
static uint32_t vm_typed_prototype(VmIsolate *self, uint8_t kind);
static JsVal vm_get_prop_obj_ic(VmIsolate *self, uint32_t oid, JsVal vo, uint32_t atom_id, IcEntry *ic,
                                uint32_t scratch_base);
static void vm_set_prop_with_recv(VmIsolate *self, JsVal obj_v, JsVal recv_v, uint32_t atom_id, JsVal vv,
                                  uint32_t scratch_base, bool strict);
static void vm_define_class_field(VmIsolate *self, JsVal recv, uint32_t atom, JsVal value);
static bool vm_delete_array_prop(VmIsolate *self, uint32_t aid, uint32_t atom);
static JsVal vm_collect_keys(VmIsolate *self, JsVal obj_v, bool inherited);
static JsVal vm_exec_loop(VmIsolate *self, uint32_t init_proto, uint32_t init_closure, JsVal init_this,
                          uint32_t init_base, uint32_t stop_depth, uint32_t stop_try_depth, uint32_t init_pc,
                          uint32_t cur_async_frame);
static JsVal vm_exec_loop_inner(VmIsolate *self, uint32_t init_proto, uint32_t init_closure, JsVal init_this,
                                uint32_t init_base, uint32_t stop_depth, uint32_t stop_try_depth,
                                uint32_t init_pc, uint32_t cur_async_frame);

XJS_LOCAL JsVal string_builtin(const uint8_t *name, uint32_t n) {
    if (n == 7 && memcmp(name, "replace", 7) == 0) {
        return val_native_func(NATIVE_STR_REPLACE);
    }
    if (n == 10 && memcmp(name, "replaceAll", 10) == 0) {
        return val_native_func(NATIVE_STR_REPLACE_ALL);
    }
    if (n == 5 && memcmp(name, "match", 5) == 0) {
        return val_native_func(NATIVE_STR_MATCH);
    }
    if (n == 6 && memcmp(name, "search", 6) == 0) {
        return val_native_func(NATIVE_STR_SEARCH);
    }
    if (n == 8 && memcmp(name, "matchAll", 8) == 0) {
        return val_native_func(NATIVE_STR_MATCH_ALL);
    }
    uint32_t id = 0;
    if (n == 2 && memcmp(name, "at", 2) == 0) {
        id = BM_AT;
    } else if (n == 6 && memcmp(name, "charAt", 6) == 0) {
        id = BM_CHAR_AT;
    } else if (n == 10 && memcmp(name, "charCodeAt", 10) == 0) {
        id = BM_CHAR_CODE;
    } else if (n == 11 && memcmp(name, "codePointAt", 11) == 0) {
        id = BM_CODE_POINT;
    } else if (n == 5 && memcmp(name, "slice", 5) == 0) {
        id = BM_SLICE;
    } else if (n == 9 && memcmp(name, "substring", 9) == 0) {
        id = BM_SUBSTRING;
    } else if (n == 6 && memcmp(name, "substr", 6) == 0) {
        id = BM_SUBSTR;
    } else if (n == 7 && memcmp(name, "indexOf", 7) == 0) {
        id = BM_INDEX_OF;
    } else if (n == 11 && memcmp(name, "lastIndexOf", 11) == 0) {
        id = BM_LAST_INDEX;
    } else if (n == 8 && memcmp(name, "includes", 8) == 0) {
        id = BM_INCLUDES;
    } else if (n == 10 && memcmp(name, "startsWith", 10) == 0) {
        id = BM_STARTS_WITH;
    } else if (n == 8 && memcmp(name, "endsWith", 8) == 0) {
        id = BM_ENDS_WITH;
    } else if (n == 8 && memcmp(name, "padStart", 8) == 0) {
        id = BM_PAD_START;
    } else if (n == 6 && memcmp(name, "padEnd", 6) == 0) {
        id = BM_PAD_END;
    } else if (n == 6 && memcmp(name, "repeat", 6) == 0) {
        id = BM_REPEAT;
    } else if (n == 5 && memcmp(name, "split", 5) == 0) {
        id = BM_SPLIT;
    } else if (n == 12 && memcmp(name, "fromCharCode", 12) == 0) {
        return val_native_func(NATIVE_FROM_CHAR_CODE);
    } else if (n == 13 && memcmp(name, "fromCodePoint", 13) == 0) {
        return val_native_func(NATIVE_FROM_CODE_POINT);
    } else {
        return JS_UNDEFINED;
    }
    return val_native_func(STR_METHOD_BASE + id);
}

XJS_LOCAL JitDispatchFn vm_active_jit(const VmIsolate *self) {
    if (xjs_interpreter_only() != 0 || self->jit_disabled) {
        return NULL;
    }
    return self->jit_dispatch;
}

// The register file and the call frames never move during callbacks.
_Static_assert((VM_REG_STACK_SIZE * sizeof(JsVal)) % _Alignof(CallFrame) == 0, "frame alignment");
static inline uint32_t vm_reg_stack_cap(uint32_t frame_limit) {
    if (frame_limit >= 256u) {
        return VM_REG_STACK_SIZE;
    }
    uint32_t cap = frame_limit * 32u + 1024u;
    if (cap < 4096u) {
        cap = 4096u;
    }
    return (cap + 1u) & ~1u;
}
static size_t vm_stack_bytes(uint32_t frame_limit) {
    return (size_t)vm_reg_stack_cap(frame_limit) * sizeof(JsVal) + (size_t)frame_limit * sizeof(CallFrame);
}

XJS_LOCAL void vm_init_with_mem(VmIsolate *self, const SharedModule *m, XjsMem *mem_cfg, XjsVm *host_vm_ptr,
                                uint32_t frame_limit) {
    self->mod = m;
    self->descriptor_keys[0] = FREE_NONE;
    self->descriptor_proto_shape = NO_PROTO;
    self->jit_disabled = false;
    self->jit_entries = 0;
    self->jit_loops = 0;
    self->jit_bailouts = 0;
    self->jit_poll_exits = 0;
    self->host_vm = host_vm_ptr;
    heap_init_with_mem(&self->heap, mem_cfg);
    self->regexp_driver = xjs_rx_default();
    self->regexp_history = NULL;
    self->regexp_class = NO_CLASS;
    self->templates = NO_PROTO;
    for (uint32_t i = 0; i < 11; i++) {
        self->iterator_protos[checked_index(i, 11)] = NO_PROTO;
    }
    for (uint32_t i = 0; i < 3; i++) {
        self->function_kinds[checked_index(i, 3)] = NO_PROTO;
    }
    self->mut_mod = NULL;
    for (uint32_t i = 0; i < self->heap.classes_len; i++) {
        vm_init_error_proto(self, i);
    }
    self->active_bin = NULL;
    self->jit_ctx = NULL;
    self->jit_dispatch = NULL;
    self->jit_destroy = NULL;
    self->rejection_fn = NULL;
    self->rejection_opaque = NULL;
    self->interrupt_fn = NULL;
    self->interrupt_opaque = NULL;
    self->interrupt_tick = 0;
    self->map_proto_obj = NO_PROTO;
    self->set_proto_obj = NO_PROTO;
    self->weakmap_proto_obj = NO_PROTO;
    self->weakset_proto_obj = NO_PROTO;
    self->object_proto_obj = NO_PROTO;
    self->array_proto_obj = NO_PROTO;
    self->plain_array_shape = NO_PROTO;
    self->plain_object_shape = NO_PROTO;
    self->string_proto_obj = NO_PROTO;
    self->number_proto_obj = NO_PROTO;
    self->bigint_proto_obj = NO_PROTO;
    self->boolean_proto_obj = NO_PROTO;
    self->symbol_proto_obj = NO_PROTO;
    self->function_proto_obj = NO_PROTO;
    self->typed_proto_obj = NO_PROTO;
    for (uint32_t i = 0; i < 15; i++) {
        self->typed_kind_protos[checked_index(i, 15)] = NO_PROTO;
    }
    self->regexp_proto_obj = NO_PROTO;
    self->reflect_obj = NO_PROTO;
    self->date_proto_obj = NO_PROTO;
    self->promise_proto_obj = NO_PROTO;
    self->global_obj = NO_PROTO;
    self->kept_objects = NO_PROTO;
    self->with_depth = 0;
    self->proxy_depth = 0;
    self->conversion_depth = 0;
    self->module_pending = false;
    self->cur_new_target = JS_UNDEFINED;
    self->stdlib_fast_ready = false;
    self->stdlib_prom_slow_resolve = JS_UNDEFINED;
    self->stdlib_func_call_val = JS_UNDEFINED;
    self->stdlib_func_apply_val = JS_UNDEFINED;
    self->stdlib_atom_length = FREE_NONE;
    self->stdlib_atom_prototype = FREE_NONE;
    self->stdlib_atom_arguments = FREE_NONE;
    self->stdlib_atom_caller = FREE_NONE;
    self->stdlib_atom_get = FREE_NONE;
    self->stdlib_atom_set = FREE_NONE;
    self->stdlib_atom_get_own_desc = FREE_NONE;
    self->stdlib_atom_define_prop = FREE_NONE;
    self->stdlib_atom_symbol = FREE_NONE;
    self->stdlib_atom_bigint = FREE_NONE;
    self->has_error = false;
    self->has_exception = false;
    self->has_fallback_muted = false;
    self->fallback_muted = false;
    self->muted_boundary_exec = 0;
    self->muted_boundary_depth = 0;
    self->uncaught_captured = false;
    self->uncaught_muted = false;
    self->uncaught_file_atom = FREE_NONE;
    self->uncaught_line = 0;
    self->uncaught_col = 0;
    self->exception_val = JS_UNDEFINED;
    self->track_ic = false;
    self->frame_limit = frame_limit;
    self->exec_depth = 0;
    self->frames = NULL;
    self->frame_depth = 0;
    self->active_proto = FREE_NONE;
    self->active_pc = 0;
    self->reg_sp = 0;
    self->reg_cap = vm_reg_stack_cap(frame_limit);
    self->try_depth = 0;
    self->open_upval_head = FREE_NONE;
    self->active_async_head = FREE_NONE;
    self->ic_hits = 0;
    self->ic_misses = 0;
    self->quiet_print = false;
    {
        void *rp = mem_alloc(&self->heap.mem, vm_stack_bytes(frame_limit));
        if (rp) {
            self->regs = rp;
            self->frames = (CallFrame *)(self->regs + self->reg_cap);
            for (uint32_t i = 0; i < 64; i++) {
                self->regs[i] = JS_UNDEFINED;
            }
        } else {
            self->regs = NULL;
        }
    }
    self->ic_count = 0;
    self->ic_cache = NULL;
    self->globals_len = 0;
    self->globals_cap = 0;
    self->globals = NULL;
    self->global_flags = NULL;
    vm_sync_module(self, m);
}

// Grow per-isolate IC cache & global slots after incremental `xjs_eval` appends to SharedModule
XJS_LOCAL void vm_sync_module(VmIsolate *self, const SharedModule *m) {
    self->mod = m;
    if (m->ic_total > self->ic_count) {
        void *np = mem_realloc_sized(&self->heap.mem, self->ic_cache, (size_t)self->ic_count * sizeof(IcEntry),
                                     (size_t)m->ic_total * sizeof(IcEntry));
        if (np) {
            self->ic_cache = (IcEntry *)np;
            IcEntry empty = {.shape_id = 0xFFFFFFFFu,
                             .proto_guard = 0xFFFFFFFFu,
                             .holder_obj = 0xFFFFFFFFu,
                             .trans_from = 0xFFFFFFFFu};
            for (uint32_t i = self->ic_count; i < m->ic_total; i++) {
                self->ic_cache[i] = empty;
            }
            self->ic_count = m->ic_total;
        }
    }
    if (m->globals_len > self->globals_len) {
        // Keep the value vector contiguous for the JIT, followed by one
        // byte of binding state per slot. Grow both in one allocation.
        if (m->globals_len > self->globals_cap) {
            size_t stride = sizeof(uint64_t) + 1;
            uint32_t old_cap = self->globals_cap;
            uint32_t ncap = old_cap == 0 ? 64u : old_cap;
            while (ncap < m->globals_len) {
                ncap *= 2u;
            }
            void *np = mem_realloc_sized(&self->heap.mem, self->globals, (size_t)old_cap * stride,
                                         (size_t)ncap * stride);
            if (!np) {
                return;
            }
            self->globals = (uint64_t *)np;
            self->global_flags = (uint8_t *)&self->globals[ncap];
            if (self->globals_len != 0) {
                memmove(self->global_flags, &self->globals[old_cap], (size_t)self->globals_len);
            }
            self->globals_cap = ncap;
        }
        for (uint32_t i = self->globals_len; i < m->globals_len; i++) {
            self->globals[i] = JS_UNDEFINED;
            self->global_flags[i] = 0;
            // Standalone builds have no host object to supply the
            // three immutable global properties and their attributes.
            if (self->host_vm == NULL && m->global_atoms[i] < m->atoms_len) {
                uint32_t atom = m->global_atoms[i];
                uint32_t n = module_atom_len((SharedModule *)m, atom);
                if (atom == ATOM_TY_UNDEFINED) {
                    self->global_flags[i] = BIND_READONLY;
                } else if (n == 3 && memcmp(module_atom_ptr((SharedModule *)m, atom), "NaN", 3) == 0) {
                    self->globals[i] = VAL_CANON_NAN;
                    self->global_flags[i] = BIND_READONLY;
                } else if (n == 8 &&
                           memcmp(module_atom_ptr((SharedModule *)m, atom), "Infinity", 8) == 0) {
                    self->globals[i] = val_f64(1.0 / 0.0);
                    self->global_flags[i] = BIND_READONLY;
                }
            }
        }
        self->globals_len = m->globals_len;
    }
}

// Only the interpreter invokes the interrupt handler. By the time a native poll
// exits, any writes are committed and the live frames are restored.
// The callback can therefore compile another script or collect garbage.
static bool vm_poll_interrupt(VmIsolate *self, bool step) {
    if (!self->interrupt_fn) return true;
    if (step) ++self->interrupt_tick;
    if (self->interrupt_tick < 4096) return true;
    self->interrupt_tick = 0;
    if (!self->interrupt_fn(self->interrupt_opaque)) return true;
    self->has_error = true;
    vm_throw_type_error(self, STR("interrupted"));
    return false;
}

XJS_LOCAL bool vm_jit_return(VmIsolate *self, uint32_t rel_pc, int32_t rc, uint32_t remaining) {
    if (rel_pc == 0) {
        self->jit_entries += 1;
    } else {
        self->jit_loops += 1;
    }
    if (self->interrupt_fn != NULL) {
        self->interrupt_tick = 4096 - remaining;
        if (remaining == 0) {
            self->jit_poll_exits += 1;
            return true;
        }
    }
    if (rc > 0) {
        self->jit_bailouts += 1;
    }
    return false;
}

#ifndef XJS_NO_JIT
// Native calls advance by at most 256 slots. The interpreter also
// reserves one full VM window and a PC per possible native child.
static uint32_t vm_jit_budget(VmIsolate *self, uint32_t base) {
    if (base + 265 >= self->reg_cap || self->frame_depth + 2 > self->frame_limit) {
        return 0;
    }
    uint32_t windows = (self->reg_cap - base - 265) / 256;
    if (windows > 64) {
        windows = 64;
    }
    uint32_t frames = self->frame_limit - self->frame_depth - 1;
    return windows < frames ? windows : frames;
}
#endif

XJS_LOCAL void vm_attach_jit(VmIsolate *self, void *ctx, JitDispatchFn disp, JitDestroyFn dtor) {
    if (ctx == NULL || ctx == self->jit_ctx) {
        return;
    }
    {
        void (*old)(void *) = self->jit_destroy;
        if (old) {
            old(self->jit_ctx);
        }
    }
    self->skipped_loop = 0xFFFFFFFFu;
    self->skipped_loop_proto = 0xFFFFFFFFu;
    self->skipped_entry = 0xFFFFFFFFu;
    self->jit_ctx = ctx;
    self->jit_dispatch = disp;
    self->jit_destroy = dtor;
}

XJS_LOCAL void vm_destroy(VmIsolate *self) {
    {
        RegexHistory *hist = self->regexp_history;
        if (hist) {
            mem_free_sized(&self->heap.mem, hist, sizeof(RegexHistory));
            self->regexp_history = NULL;
        }
    }
    {
        void (*dtor)(void *) = self->jit_destroy;
        if (dtor) {
            dtor(self->jit_ctx);
        }
    }
    self->jit_ctx = NULL;
    self->jit_dispatch = NULL;
    self->jit_destroy = NULL;
    self->rejection_fn = NULL;
    self->rejection_opaque = NULL;
    self->interrupt_fn = NULL;
    self->interrupt_opaque = NULL;
    self->interrupt_tick = 0;
    self->map_proto_obj = NO_PROTO;
    self->set_proto_obj = NO_PROTO;
    self->weakmap_proto_obj = NO_PROTO;
    self->weakset_proto_obj = NO_PROTO;
    self->object_proto_obj = NO_PROTO;
    self->array_proto_obj = NO_PROTO;
    self->plain_array_shape = NO_PROTO;
    self->plain_object_shape = NO_PROTO;
    self->string_proto_obj = NO_PROTO;
    self->number_proto_obj = NO_PROTO;
    self->bigint_proto_obj = NO_PROTO;
    self->boolean_proto_obj = NO_PROTO;
    self->symbol_proto_obj = NO_PROTO;
    self->function_proto_obj = NO_PROTO;
    self->typed_proto_obj = NO_PROTO;
    self->regexp_proto_obj = NO_PROTO;
    self->reflect_obj = NO_PROTO;
    self->date_proto_obj = NO_PROTO;
    self->promise_proto_obj = NO_PROTO;
    self->global_obj = NO_PROTO;
    self->kept_objects = NO_PROTO;
    self->with_depth = 0;
    self->proxy_depth = 0;
    self->conversion_depth = 0;
    self->module_pending = false;
    self->cur_new_target = JS_UNDEFINED;
    self->stdlib_fast_ready = false;
    self->stdlib_prom_slow_resolve = JS_UNDEFINED;
    {
        uint64_t *p = self->regs;
        if (p) {
            mem_free_sized(&self->heap.mem, p, vm_stack_bytes(self->frame_limit));
            self->frames = NULL;
            self->regs = NULL;
        }
    }
    {
        IcEntry *p = self->ic_cache;
        if (p) {
            mem_free_sized(&self->heap.mem, p, (size_t)self->ic_count * sizeof(IcEntry));
            self->ic_cache = NULL;
        }
    }
    {
        uint64_t *p = self->globals;
        if (p) {
            mem_free_sized(&self->heap.mem, p, (size_t)self->globals_cap * (sizeof(uint64_t) + 1));
            self->globals = NULL;
            self->global_flags = NULL;
        }
    }
    self->ic_count = 0;
    self->globals_len = 0;
    self->globals_cap = 0;
    self->open_upval_head = FREE_NONE;
    self->try_depth = 0;
    self->active_bin = NULL;
    heap_destroy(&self->heap);
}

XJS_LOCAL void vm_attach_bin(VmIsolate *self, TransferBin *tb) {
    self->active_bin = tb;
}

XJS_LOCAL size_t vm_byte_footprint(const VmIsolate *self) {
    // The isolate, register stack, global slots and caches are all
    // charged through the same allocator.
    return heap_byte_footprint((IsolateHeap *)&self->heap);
}

// Keep open captures in descending register order. Returning from a
// function only visits its own captures, even with many outer closures.
static uint32_t vm_capture_upval(VmIsolate *self, uint32_t stack_slot) {
    uint32_t prev = FREE_NONE;
    uint32_t cur = self->open_upval_head;
    while (cur != FREE_NONE) {
        JsUpval *u = &self->heap.upvals[cur];
        if (u->stack_slot == stack_slot) {
            return cur;
        }
        if (u->stack_slot < stack_slot) {
            break;
        }
        prev = cur;
        cur = u->next_id;
    }
    // new_upval can relocate the pool. Only indices survive the call.
    uint32_t uid = heap_new_upval(&self->heap, stack_slot);
    if (self->heap.mem.oom) {
        return FREE_NONE;
    }
    self->heap.upvals[uid].next_id = cur;
    if (prev == FREE_NONE) {
        self->open_upval_head = uid;
    } else {
        self->heap.upvals[prev].next_id = uid;
    }
    return uid;
}

#ifndef XJS_NO_JIT
static bool vm_has_open_upval_ge(VmIsolate *self, uint32_t from_slot) {
    return self->open_upval_head != FREE_NONE &&
           self->heap.upvals[self->open_upval_head].stack_slot >= from_slot;
}
#endif

static void vm_close_upvals(VmIsolate *self, uint32_t from_slot) {
    while (self->open_upval_head != FREE_NONE) {
        JsUpval *u = &self->heap.upvals[self->open_upval_head];
        if (u->stack_slot < from_slot) {
            break;
        }
        self->open_upval_head = u->next_id;
        u->next_id = FREE_NONE;
        u->closed_val = self->regs[u->stack_slot];
        u->is_open = false;
    }
}

// Captured registers must remain a single binding while an async
// function sleeps. Temporarily make the closures' cells authoritative,
// then reattach those same cells to the resumed register window.
static void vm_suspend_upvals(VmIsolate *self, uint32_t base, JsAsyncFrame *af) {
    uint32_t tail = FREE_NONE;
    while (self->open_upval_head != FREE_NONE) {
        uint32_t id = self->open_upval_head;
        JsUpval *u = &self->heap.upvals[id];
        if (u->stack_slot < base) {
            break;
        }
        if (tail == FREE_NONE) {
            af->suspended_upvals = id;
        }
        u->closed_val = self->regs[u->stack_slot];
        u->stack_slot -= base;
        u->is_open = false;
        tail = id;
        self->open_upval_head = u->next_id;
    }
    if (tail != FREE_NONE) {
        self->heap.upvals[tail].next_id = FREE_NONE;
    }
}

static void vm_resume_upvals(VmIsolate *self, uint32_t base, JsAsyncFrame *af) {
    uint32_t id = af->suspended_upvals;
    if (id == FREE_NONE) {
        return;
    }
    uint32_t rest = self->open_upval_head;
    self->open_upval_head = id;
    af->suspended_upvals = FREE_NONE;
    while (id != FREE_NONE) {
        JsUpval *u = &self->heap.upvals[id];
        u->stack_slot += base;
        self->regs[u->stack_slot] = u->closed_val;
        u->is_open = true;
        id = u->next_id;
        if (id == FREE_NONE) {
            u->next_id = rest;
        }
    }
}

XJS_LOCAL void vm_run_gc(VmIsolate *self, uint32_t reg_top, uint32_t cur_closure_id, JsVal cur_this) {
    if (self->heap.mem.oom) {
        return;
    }
    self->heap.max_live_proto = 0;
    if (self->active_proto != FREE_NONE && (self->frame_depth > 0 || reg_top > 0) &&
        self->active_proto > self->heap.max_live_proto) {
        self->heap.max_live_proto = self->active_proto;
    }
    JsVal *regs = self->regs;
    uint32_t top = reg_top > self->reg_sp ? reg_top : self->reg_sp;
    uint32_t limit = top < self->reg_cap ? top : self->reg_cap;
    heap_gc_mark_slots(&self->heap, regs, limit);
    for (uint32_t ti = 0; ti < self->try_depth; ti++) {
        heap_gc_mark_val(&self->heap, self->try_stack[checked_index(ti, 64)].this_val);
        if (self->try_stack[checked_index(ti, 64)].closure_id != NO_CLOSURE) {
            heap_gc_mark_val(&self->heap, val_closure(self->try_stack[checked_index(ti, 64)].closure_id));
        }
    }
    {
        uint64_t *globs = self->globals;
        if (globs) {
            heap_gc_mark_slots(&self->heap, globs, self->globals_len);
        }
    }
    heap_gc_mark_val(&self->heap, cur_this);
    heap_gc_mark_val(&self->heap, self->stdlib_prom_slow_resolve);
    if (self->templates != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->templates));
    }
    if (self->has_exception) {
        heap_gc_mark_val(&self->heap, self->exception_val);
    }
    if (self->map_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->map_proto_obj));
    }
    if (self->set_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->set_proto_obj));
    }
    if (self->weakmap_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->weakmap_proto_obj));
    }
    if (self->weakset_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->weakset_proto_obj));
    }
    if (self->object_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->object_proto_obj));
    }
    if (self->array_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->array_proto_obj));
    }
    if (self->string_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->string_proto_obj));
    }
    for (uint32_t i = 0; i < 3; i++) {
        if (self->function_kinds[checked_index(i, 3)] != NO_PROTO) {
            heap_gc_mark_val(&self->heap, val_obj(self->function_kinds[checked_index(i, 3)]));
        }
    }
    if (self->number_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->number_proto_obj));
    }
    if (self->boolean_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->boolean_proto_obj));
    }
    if (self->bigint_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->bigint_proto_obj));
    }
    if (self->symbol_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->symbol_proto_obj));
    }
    if (self->function_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->function_proto_obj));
    }
    if (self->typed_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->typed_proto_obj));
    }
    for (uint32_t i = 0; i < 15; i++) {
        if (self->typed_kind_protos[checked_index(i, 15)] != NO_PROTO) {
            heap_gc_mark_val(&self->heap, val_obj(self->typed_kind_protos[checked_index(i, 15)]));
        }
    }
    if (self->regexp_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->regexp_proto_obj));
    }
    {
        RegexHistory *hist = self->regexp_history;
        if (hist) {
            heap_gc_mark_val(&self->heap, hist->input);
            heap_gc_mark_val(&self->heap, hist->subject);
        }
    }
    if (self->reflect_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->reflect_obj));
    }
    for (uint32_t i = 0; i < 11; i++) {
        if (self->iterator_protos[checked_index(i, 11)] != NO_PROTO) {
            heap_gc_mark_val(&self->heap, val_obj(self->iterator_protos[checked_index(i, 11)]));
        }
    }
    if (self->date_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->date_proto_obj));
    }
    if (self->promise_proto_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->promise_proto_obj));
    }
    if (self->kept_objects != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->kept_objects));
    }
    if (self->global_obj != NO_PROTO) {
        heap_gc_mark_val(&self->heap, val_obj(self->global_obj));
    }
#if defined(XJS_EMBED)
    if (self->host_vm != NULL) {
        xjs_gc_mark_realms(self->host_vm);
    }
#endif
    heap_gc_mark_val(&self->heap, self->cur_new_target);
    for (uint32_t wi = 0; wi < self->with_depth; wi++) {
        heap_gc_mark_val(&self->heap, self->with_stack[checked_index(wi, 16)]);
    }
    if (cur_closure_id != NO_CLOSURE) {
        heap_gc_mark_val(&self->heap, val_closure(cur_closure_id));
    }
    for (uint32_t i = 0; i < self->frame_depth; i++) {
        const CallFrame *cf = &self->frames[checked_index(i, self->frame_limit)];
        if (cf->proto_idx > self->heap.max_live_proto) {
            self->heap.max_live_proto = cf->proto_idx;
        }
        heap_gc_mark_val(&self->heap, cf->this_val);
        if (cf->call_flags != 0) {
            if ((cf->call_flags & (CALL_FLAG_CONSTRUCT | CALL_FLAG_SUPER)) != 0) {
                heap_gc_mark_val(&self->heap, cf->constructed_obj);
            }
            if ((cf->call_flags & (CALL_FLAG_CONSTRUCT | CALL_FLAG_SUPER | CALL_FLAG_NEW_TARGET)) != 0) {
                heap_gc_mark_val(&self->heap, cf->new_target);
            }
            if ((cf->call_flags & CALL_FLAG_HAS_ARGS) != 0) {
                heap_gc_mark_val(&self->heap, cf->args_val);
            }
        }
        if (cf->closure_id != NO_CLOSURE) {
            heap_gc_mark_val(&self->heap, val_closure(cf->closure_id));
        }
    }
    uint32_t running = self->active_async_head;
    while (running != FREE_NONE) {
        heap_gc_mark_async_frame(&self->heap, running);
        running = self->heap.async_frames[running].next_free;
    }
    heap_gc_drain_mark_stack(&self->heap);
    // A failed mark-stack allocation leaves a partial trace. OOM is
    // terminal for this isolate, so keep all objects until teardown.
    if (!self->heap.mem.oom) {
        heap_gc_sweep(&self->heap);
    }
}

XJS_LOCAL void vm_get_str_slice(VmIsolate *self, JsVal v, const uint8_t **out_ptr, uint32_t *out_len) {
    uint32_t raw = val_as_u32(v);
    if ((raw & STR_SHARED_BIT) != 0) {
        uint32_t aid = raw & ~STR_SHARED_BIT;
        const SharedModule *m = self->mod;
        *out_ptr = module_atom_ptr((SharedModule *)m, aid);
        *out_len = module_atom_len((SharedModule *)m, aid);
    } else {
        LocalStr *ls = &self->heap.strs[raw];
        if (ls->wide != 0 && !local_str_flatten(ls, &self->heap.mem)) {
            *out_ptr = STR("").ptr;
            *out_len = 0;
            return;
        }
        *out_ptr = (const uint8_t *)ls->data;
        *out_len = ls->len;
    }
}

XJS_LOCAL JsVal vm_type_of(VmIsolate *self, JsVal v) {
    if (val_is_num(v)) {
        return val_shared_str(ATOM_TY_NUMBER);
    }
    if (val_is_str(v)) {
        return val_shared_str(ATOM_TY_STRING);
    }
    if (v == JS_TRUE || v == JS_FALSE) {
        return val_shared_str(ATOM_TY_BOOLEAN);
    }
    if (v == JS_UNDEFINED) {
        return val_shared_str(ATOM_TY_UNDEFINED);
    }
    if (val_is_symbol(v)) {
        return XJS_LIKELY(self->stdlib_atom_symbol != FREE_NONE)
                   ? val_shared_str(self->stdlib_atom_symbol)
                   : val_local_str(heap_new_local_str(&self->heap, STR("symbol").ptr, 6));
    }
    if (val_is_bigint(v)) {
        return XJS_LIKELY(self->stdlib_atom_bigint != FREE_NONE)
                   ? val_shared_str(self->stdlib_atom_bigint)
                   : val_local_str(heap_new_local_str(&self->heap, STR("bigint").ptr, 6));
    }
    return val_shared_str(vm_callable(self, v) ? ATOM_TY_FUNCTION : ATOM_TY_OBJECT);
}

XJS_HOT_INLINE bool vm_truthy_inline(const VmIsolate *self, const SharedModule *m, JsVal v) {
    if ((uint64_t)(v - JS_UNDEFINED) <= 2ull) {
        return false;
    }
    if (v >= VAL_TAG_OBJ) {
        if (!val_is_str(v)) {
            return true;
        }
        uint32_t raw = val_as_u32(v);
        return (raw & STR_SHARED_BIT) != 0 ? m->atoms[raw & ~STR_SHARED_BIT].len != 0
                                           : self->heap.strs[raw].len != 0;
    }
    if (val_is_i32(v)) {
        return (uint32_t)v != 0u;
    }
    if (v < VAL_TAG_INT32) {
        return ((v << 1) - 1ull) < UINT64_C(0xFFE0000000000000);
    }
    return v != JS_BIGINT_ZERO;
}

XJS_LOCAL bool vm_truthy(VmIsolate *self, JsVal v) {
    if (!val_is_str(v)) {
        return val_truthy(v);
    }
    uint32_t raw = val_as_u32(v);
    if ((raw & STR_SHARED_BIT) != 0 && self->mod != NULL) {
        return self->mod->atoms[raw & ~STR_SHARED_BIT].len != 0;
    }
    return self->heap.strs[raw].len != 0;
}

static bool vm_str_equals(VmIsolate *self, JsVal a, JsVal b) {
    if (a == b) {
        return true;
    }
    uint32_t ra = val_as_u32(a);
    uint32_t rb = val_as_u32(b);
    if ((ra & STR_SHARED_BIT) != 0 && (rb & STR_SHARED_BIT) != 0) {
        return false;
    }
    const uint8_t *ap = NULL;
    uint32_t alen = 0;
    const uint8_t *bp = NULL;
    uint32_t blen = 0;
    vm_get_str_slice(self, a, &ap, &alen);
    vm_get_str_slice(self, b, &bp, &blen);
    if (alen != blen) {
        return false;
    }
    if (alen == 0) {
        return true;
    }
    return memcmp(ap, bp, (size_t)alen) == 0;
}

XJS_LOCAL int32_t vm_str_compare(VmIsolate *self, JsVal a, JsVal b) {
    if (a == b) {
        return 0;
    }
    const uint8_t *ap = NULL;
    uint32_t alen = 0;
    const uint8_t *bp = NULL;
    uint32_t blen = 0;
    vm_get_str_slice(self, a, &ap, &alen);
    vm_get_str_slice(self, b, &bp, &blen);
    return utf16_compare(ap, alen, bp, blen);
}

XJS_LOCAL JsVal vm_to_bigint(VmIsolate *self, JsVal v, bool literal) {
    if (val_is_bigint(v)) {
        return v;
    }
    if (v == JS_TRUE || v == JS_FALSE) {
        return val_bigint(v == JS_TRUE ? 1 : 0);
    }
    BigDigits big = {0};
    if (val_is_str(v)) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        vm_get_str_slice(self, v, &p, &n);
        if (!big_parse(&big, &self->heap.mem, p, n, literal)) {
            if (!self->heap.mem.oom) {
                self->exception_val = vm_named_error(self, STR("SyntaxError"), STR("Invalid BigInt"));
                self->has_exception = true;
            }
            big_release(&big, &self->heap.mem);
            return JS_UNDEFINED;
        }
    } else if (val_is_num(v)) {
        if (!big_from_number(&big, &self->heap.mem, val_as_f64(v))) {
            if (!self->heap.mem.oom) {
                self->exception_val = vm_named_error(self, STR("RangeError"), STR("Expected a finite integer"));
                self->has_exception = true;
            }
            big_release(&big, &self->heap.mem);
            return JS_UNDEFINED;
        }
    } else {
        vm_throw_type_error(self, STR("Cannot convert value to BigInt"));
        big_release(&big, &self->heap.mem);
        return JS_UNDEFINED;
    }
    uint64_t result = heap_big_adopt(&self->heap, &big);
    big_release(&big, &self->heap.mem);
    return result;
}

static JsVal vm_require_bigint(VmIsolate *self, JsVal v) {
    if (vm_object_like(v)) {
        v = vm_to_primitive(self, v, false, false);
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
    }
    if (val_is_num(v)) {
        vm_throw_type_error(self, STR("Expected a BigInt"));
        return JS_UNDEFINED;
    }
    return vm_to_bigint(self, v, false);
}

XJS_LOCAL JsVal vm_typed_value(VmIsolate *self, uint8_t kind, JsVal v) {
    if (kind == TYPED_BIGINT64 || kind == TYPED_BIGUINT64) {
        return vm_require_bigint(self, v);
    } else if (!val_is_num(v)) {
        v = val_num(vm_coerce_number(self, v));
    }
    return v;
}

XJS_LOCAL bool vm_typed_write(VmIsolate *self, uint32_t tid, uint32_t idx, JsVal v) {
    if ((self->heap.typeds[tid].flags & BUF_IMMUTABLE) != 0) {
        return false;
    }
    v = vm_typed_value(self, self->heap.typeds[tid].kind, v);
    if (self->has_exception || self->heap.mem.oom) {
        return false;
    }
    heap_typed_set(&self->heap, tid, idx, v);
    return true;
}

// Both operands are evaluated before either conversion. Protect the
// first result while a user-supplied hook converts the second operand.
XJS_NOINLINE static bool vm_primitive_pair(VmIsolate *self, uint8_t op, JsVal *left, JsVal *right) {
    bool add = op == OP_ADD;
    if (vm_object_like(*left)) {
        *left = vm_to_primitive(self, *left, false, add);
        if (self->has_exception || self->heap.mem.oom) {
            return false;
        }
    }
    // In arithmetic other than +, ToNumeric(left) must finish before
    // starting ToNumeric(right). Relational comparison and + finish both
    // primitive conversions before checking for Symbols.
    if (!add && op != OP_LT && op != OP_LE && val_is_symbol(*left)) {
        vm_throw_type_error(self, STR("Cannot convert a Symbol"));
        return false;
    }
    if (vm_object_like(*right)) {
        heap_pin_val(&self->heap, *left);
        *right = vm_to_primitive(self, *right, false, add);
        heap_unpin_val(&self->heap, *left);
        if (self->has_exception || self->heap.mem.oom) {
            return false;
        }
    }
    if (val_is_symbol(*left) || val_is_symbol(*right)) {
        vm_throw_type_error(self, STR("Cannot convert a Symbol"));
        return false;
    }
    if (add || op == OP_LT || op == OP_LE) {
        return true;
    }
    if (val_is_str(*left)) {
        *left = vm_val_to_num(self, *left);
    }
    if (val_is_str(*right)) {
        *right = vm_val_to_num(self, *right);
    }
    return !self->has_exception && !self->heap.mem.oom;
}

// > and >= reuse the < and <= encodings with B and C reversed.
// The compiler keeps the original left operand in the destination.
XJS_NOINLINE static bool vm_relational_pair(VmIsolate *self, uint32_t ins, JsVal *b, JsVal *c) {
    if (ins >> 24 == (ins >> 8 & 0xFFu)) {
        return vm_primitive_pair(self, dec_op(ins), c, b);
    }
    return vm_primitive_pair(self, dec_op(ins), b, c);
}

static JsVal vm_numeric_primitive(VmIsolate *self, JsVal v, bool default_hint) {
    if (vm_object_like(v)) {
        v = vm_to_primitive(self, v, false, default_hint);
    }
    if (val_is_symbol(v)) {
        vm_throw_type_error(self, STR("Cannot convert a Symbol to a number"));
        return JS_UNDEFINED;
    }
    if (!default_hint && val_is_str(v)) {
        return vm_val_to_num(self, v);
    }
    return v;
}

XJS_NOINLINE static JsVal vm_big_binary(VmIsolate *self, uint8_t op, JsVal a, JsVal b) {
    if (!val_is_bigint(a) || !val_is_bigint(b) || op == OP_USHR) {
        vm_throw_type_error(self, STR("Invalid BigInt operands"));
        return JS_UNDEFINED;
    }
    BigDigits x = {0};
    BigDigits y = {0};
    BigDigits result = {0};
    heap_big_view(&self->heap, a, &x);
    heap_big_view(&self->heap, b, &y);
    XjsMem *mem = &self->heap.mem;
    bool ok = false;
    {
        if (op == OP_ADD || op == OP_SUB) {
            ok = big_add(&result, mem, &x, &y, op == OP_SUB);
        } else if (op == OP_MUL) {
            ok = big_multiply(&result, mem, &x, &y);
        } else if (op == OP_DIV || op == OP_MOD) {
            ok = big_divide(&result, mem, &x, &y, op == OP_MOD);
        } else if (op == OP_POW) {
            ok = big_power(&result, mem, &x, &y);
        } else if (op == OP_SHL || op == OP_SHR) {
            ok = big_shift(&result, mem, &x, &y, op == OP_SHL);
        } else if (op == OP_BIT_AND || op == OP_BIT_OR || op == OP_BIT_XOR) {
            ok = big_bitwise(&result, mem, &x, &y, op);
        } else {
        }
    }
    if (ok) {
        uint64_t result2 = heap_big_adopt(&self->heap, &result);
        big_release(&result, mem);
        return result2;
    }
    if (!mem->oom) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid BigInt operation"));
        self->has_exception = true;
    }
    big_release(&result, mem);
    return JS_UNDEFINED;
}

// 2 denotes unordered, so comparisons never pass for NaN or an invalid
// numeric string. Convert only the integral part of a Number to BigInt.
XJS_LOCAL int32_t vm_big_compare(VmIsolate *self, JsVal a, JsVal b) {
    bool flip = !val_is_bigint(a);
    JsVal other = flip ? a : b;
    BigDigits x = {0};
    BigDigits y = {0};
    heap_big_view(&self->heap, flip ? b : a, &x);
    int32_t cmp = 0;
    if (val_is_bigint(other)) {
        heap_big_view(&self->heap, other, &y);
        cmp = big_compare(&x, &y);
    } else if (val_is_str(other)) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        vm_get_str_slice(self, other, &p, &n);
        if (!big_parse(&y, &self->heap.mem, p, n, false)) {
            big_release(&y, &self->heap.mem);
            return 2;
        }
        cmp = big_compare(&x, &y);
    } else {
        double d = val_as_f64(vm_val_to_num(self, other));
        if (d != d) {
            big_release(&y, &self->heap.mem);
            return 2;
        }
        if (d > 1.7976931348623157e308) {
            cmp = -1;
        } else if (d < -1.7976931348623157e308) {
            cmp = 1;
        } else {
            double integer = trunc(d);
            if (!big_from_number(&y, &self->heap.mem, integer)) {
                big_release(&y, &self->heap.mem);
                return 2;
            }
            cmp = big_compare(&x, &y);
            if (cmp == 0 && integer != d) {
                cmp = d < 0.0 ? 1 : -1;
            }
        }
    }
    int32_t result = flip ? -cmp : cmp;
    big_release(&y, &self->heap.mem);
    return result;
}

XJS_LOCAL JsVal vm_string_value(VmIsolate *self, JsVal v) {
    if (val_is_str(v)) {
        return v;
    }
    if (val_is_bigint(v)) {
        return heap_big_string(&self->heap, v, 10);
    }
    if (val_is_symbol(v)) {
        return vm_symbol_call(self, NATIVE_SYMBOL_STR, v, JS_UNDEFINED, JS_UNDEFINED);
    }
    char buf[64] = {0};
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_val_to_str_buf(self, v, buf, &p, &n);
    return val_local_str(heap_new_local_str(&self->heap, p, n));
}

static double vm_val_to_f64(VmIsolate *self, JsVal v) {
    if (val_is_str(v)) {
        return val_as_f64(vm_val_to_num(self, v));
    }
    return val_as_f64(v);
}

XJS_LOCAL bool vm_val_equals(VmIsolate *self, JsVal a, JsVal b) {
    if (a == b) {
        return !val_is_f64(a) || val_raw_f64(a) == val_raw_f64(b);
    }
    if (val_is_str(a) && val_is_str(b)) {
        return vm_str_equals(self, a, b);
    }
    if (val_is_heap_bigint(a)) {
        return heap_big_equal(&self->heap, a, b);
    }
    if (val_is_num(a) && val_is_num(b)) {
        return val_as_f64(a) == val_as_f64(b);
    }
    return false;
}

static void vm_print_val_inline(VmIsolate *self, JsVal v) {
    if (val_is_i32(v)) {
        printf("%d", (int)val_as_i32(v));
    } else if (val_is_f64(v)) {
        char buf[32] = {0};
        js_number_text(buf, val_raw_f64(v));
        if (v == 0x8000000000000000ull) {
            printf("-");
        }
        printf("%s", buf);
    } else if (val_is_bigint(v)) {
        JsVal s = heap_big_string(&self->heap, v, 10);
        if (val_is_str(s)) {
            vm_print_val_inline(self, s);
            printf("n");
        }
    } else if (v == JS_TRUE) {
        printf("true");
    } else if (v == JS_FALSE) {
        printf("false");
    } else if (v == JS_NULL) {
        printf("null");
    } else if (v == JS_UNDEFINED) {
        printf("undefined");
    } else if (val_is_str(v)) {
        const uint8_t *p = NULL;
        uint32_t len = 0;
        vm_get_str_slice(self, v, &p, &len);
        fwrite(p, 1, (size_t)len, stdout);
    } else if (val_is_arr(v)) {
        printf("[Array len=%u]", (unsigned)self->heap.arrs[val_as_u32(v)].len);
    } else if (val_is_typed(v)) {
        printf("[TypedArray len=%u]", (unsigned)self->heap.typeds[val_as_u32(v)].len);
    } else if (val_is_obj(v)) {
        printf("[Object shape=%u]", (unsigned)self->heap.objs[val_as_u32(v)].shape_id);
    } else if (val_is_promise(v)) {
        printf("[Promise state=%u]", (unsigned)self->heap.promises[val_as_u32(v)].state);
    } else {
        printf("[Function]");
    }
}

XJS_LOCAL void vm_print_val(VmIsolate *self, JsVal v) {
    if (self->quiet_print) {
        return;
    }
    vm_print_val_inline(self, v);
    printf("\n");
}

static void vm_val_to_str_buf(VmIsolate *self, JsVal v, char *scratch, const uint8_t **out_p,
                              uint32_t *out_len) {
    if (val_is_str(v)) {
        vm_get_str_slice(self, v, out_p, out_len);
    } else if (val_is_bigint(v)) {
        JsVal s = heap_big_string(&self->heap, v, 10);
        if (val_is_str(s)) {
            vm_get_str_slice(self, s, out_p, out_len);
        } else {
            *out_p = (const uint8_t *)"";
            *out_len = 0;
        }
    } else if (val_is_i32(v)) {
        // Write the digits backwards in the caller's buffer. Unsigned
        // magnitude also covers INT32_MIN without signed negation.
        bool neg = val_as_i32(v) < 0;
        uint32_t n = neg ? 0u - val_as_u32(v) : val_as_u32(v);
        uint32_t i = 11;
        scratch[i] = (char)0;
        while (true) {
            i -= 1;
            scratch[i] = (char)(48u + n % 10u);
            n /= 10;
            if (n == 0) {
                break;
            }
        }
        if (neg) {
            i -= 1;
            scratch[i] = (char)'-';
        }
        *out_len = 11 - i;
        *out_p = (const uint8_t *)&scratch[i];
    } else if (val_is_f64(v)) {
        *out_len = js_number_text(scratch, val_raw_f64(v));
        *out_p = (const uint8_t *)scratch;
    } else if (v == JS_TRUE) {
        *out_p = (const uint8_t *)"true";
        *out_len = 4;
    } else if (v == JS_FALSE) {
        *out_p = (const uint8_t *)"false";
        *out_len = 5;
    } else if (v == JS_NULL) {
        *out_p = (const uint8_t *)"null";
        *out_len = 4;
    } else if (v == JS_UNDEFINED) {
        *out_p = (const uint8_t *)"undefined";
        *out_len = 9;
    } else {
        *out_p = (const uint8_t *)"[object Object]";
        *out_len = 15;
    }
}

XJS_LOCAL WideText *vm_wide_text(VmIsolate *self, JsVal v) {
    if (!val_is_str(v)) {
        return NULL;
    }
    uint32_t id = val_as_u32(v);
    if ((id & STR_SHARED_BIT) != 0 || self->heap.strs[id].wide == 0) {
        return NULL;
    }
    return (WideText *)self->heap.strs[id].data;
}

XJS_LOCAL uint32_t vm_text_units(VmIsolate *self, JsVal v) {
    if (vm_wide_text(self, v) != NULL) {
        return self->heap.strs[val_as_u32(v)].len;
    }
    const uint8_t *p = NULL;
    uint32_t len = 0;
    vm_get_str_slice(self, v, &p, &len);
    return utf16_length(p, len);
}

static uint32_t vm_text_at(VmIsolate *self, JsVal v, uint32_t index, bool point) {
    {
        WideText *w = vm_wide_text(self, v);
        if (w) {
            uint32_t len = self->heap.strs[val_as_u32(v)].len;
            if (index >= len) {
                return UTF_END;
            }
            uint32_t first = (uint32_t)w->units[index];
            if (point && first >= 0xD800u && first <= 0xDBFFu && index + 1 < len) {
                uint32_t low = (uint32_t)w->units[index + 1];
                if (low >= 0xDC00u && low <= 0xDFFFu) {
                    return 65536u + ((first - 0xD800u) << 10) + low - 0xDC00u;
                }
            }
            return first;
        }
    }
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_get_str_slice(self, v, &p, &n);
    return utf16_at(p, n, index, point);
}

static void vm_copy_units(VmIsolate *self, uint16_t *dst, JsVal v, uint32_t n) {
    {
        WideText *w = vm_wide_text(self, v);
        if (w) {
            memcpy(dst, w->units, (size_t)n * 2);
            return;
        }
    }
    const uint8_t *p = NULL;
    uint32_t len = 0;
    vm_get_str_slice(self, v, &p, &len);
    Utf16Cursor cursor = {0};
    utf16_init(&cursor, p, len);
    for (uint32_t i = 0; i < n; i++) {
        dst[i] = (uint16_t)utf16_next(&cursor);
    }
}

static WideText *vm_new_text(VmIsolate *self, uint32_t count) {
    {
        void *p = mem_zalloc(&self->heap.mem, sizeof(WideText));
        if (p) {
            WideText *w = (WideText *)p;
            if (wide_text_grow(w, &self->heap.mem, count)) {
                return w;
            }
            wide_text_release(w, &self->heap.mem);
        }
    }
    return NULL;
}

// Extend only the end of the current backing store. Appending to an
// earlier prefix creates a new branch. Existing strings keep their length.
static JsVal vm_append_text(VmIsolate *self, JsVal a, JsVal b) {
    uint32_t na = vm_text_units(self, a);
    uint32_t nb = vm_text_units(self, b);
    if (na == 0) {
        return b;
    }
    if (nb == 0) {
        return a;
    }
    if (na > 0x3FFFFFFFu || nb > 0x3FFFFFFFu - na) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid string length"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    {
        WideText *w = vm_wide_text(self, a);
        if (w) {
            if (w->used == na) {
                if (!wide_text_grow(w, &self->heap.mem, na + nb)) {
                    return JS_UNDEFINED;
                }
                vm_copy_units(self, &w->units[na], b, nb);
                return heap_wide_prefix(&self->heap, w, na + nb, nb);
            }
        }
    }
    {
        WideText *w = vm_new_text(self, na + nb);
        if (w) {
            vm_copy_units(self, w->units, a, na);
            vm_copy_units(self, &w->units[na], b, nb);
            return heap_wide_prefix(&self->heap, w, na + nb, na + nb);
        }
    }
    return JS_UNDEFINED;
}

XJS_LOCAL JsVal vm_concat_strings(VmIsolate *self, JsVal a, JsVal b) {
    if (val_is_str(a) && val_is_str(b) && (vm_wide_text(self, a) != NULL || vm_wide_text(self, b) != NULL)) {
        return vm_append_text(self, a, b);
    }
    char abuf[64];
    char bbuf[64];
    const uint8_t *ap = NULL;
    uint32_t alen = 0;
    const uint8_t *bp = NULL;
    uint32_t blen = 0;
    if (val_is_str(a)) {
        vm_get_str_slice(self, a, &ap, &alen);
    } else {
        vm_val_to_str_buf(self, a, abuf, &ap, &alen);
    }
    if (val_is_str(b)) {
        vm_get_str_slice(self, b, &bp, &blen);
    } else {
        vm_val_to_str_buf(self, b, bbuf, &bp, &blen);
    }
    if (blen >= 0xFFFFFFFFu - alen) {
        self->heap.mem.oom = true;
        return JS_UNDEFINED;
    }
    uint32_t total = alen + blen;
    if (xjs_runtime_only() == 0 && total < 32) {
        return val_local_str(heap_new_short_str(&self->heap, ap, alen, bp, blen));
    }
    uint32_t cap = total + 1;
    void *bp_alloc = mem_alloc(&self->heap.mem, (size_t)cap);
    if (bp_alloc == NULL) {
        return JS_UNDEFINED;
    }
    uint8_t *buf = (uint8_t *)bp_alloc;
    if (alen > 0) {
        memcpy(buf, ap, (size_t)alen);
    }
    if (blen > 0) {
        memcpy(&buf[alen], bp, (size_t)blen);
    }
    buf[total] = 0;
    if (alen >= 3 && blen >= 3 && buf[alen - 3] == 0xEDu && buf[alen] == 0xEDu) {
        total = utf8_pair_surrogates(buf, total);
    }
    return val_local_str(heap_adopt_local_str(&self->heap, buf, total, cap));
}

static void vm_init_error_proto(VmIsolate *self, uint32_t id) {
    if (self->heap.mem.oom) {
        return;
    }
    uint32_t proto = self->heap.classes[id].proto_obj;
    heap_define_hidden(&self->heap, proto, ATOM_NAME,
                       vm_key_atom_to_val(self, self->heap.classes[id].name_atom));
    heap_define_hidden(&self->heap, proto, ATOM_MESSAGE,
                       val_local_str(heap_new_local_str(&self->heap, STR("").ptr, 0)));
    heap_define_hidden(&self->heap, proto, vm_intern_key_bytes(self, STR("constructor").ptr, 11),
                       val_class(id));
    if (id == CLASS_ID_ERROR) {
        heap_define_hidden(&self->heap, proto, vm_intern_key_bytes(self, STR("toString").ptr, 8),
                           val_native_func(NATIVE_ERROR_STRING));
    }
}

XJS_LOCAL JsVal vm_error_constructor(VmIsolate *self, uint32_t atom) {
    const SharedModule *m = self->mod;
    if (atom >= ATOM_ERROR && atom <= ATOM_RANGEERROR) {
        return val_class(atom - ATOM_ERROR);
    }
    const uint8_t *raw = NULL;
    uint32_t n = 0;
    heap_resolve_atom(&self->heap, m, atom, &raw, &n);
    if (raw == NULL) {
        return JS_UNDEFINED;
    }
    const uint8_t *p = raw;
    bool aggregate = n == 14 && memcmp(p, "AggregateError", 14) == 0;
    bool suppressed = n == 15 && memcmp(p, "SuppressedError", 15) == 0;
    if (!aggregate && !suppressed && !(n == 14 && memcmp(p, "ReferenceError", 14) == 0) &&
        !(n == 11 && memcmp(p, "SyntaxError", 11) == 0) && !(n == 8 && memcmp(p, "URIError", 8) == 0) &&
        !(n == 9 && memcmp(p, "EvalError", 9) == 0)) {
        return JS_UNDEFINED;
    }
    for (uint32_t i = 3; i < self->heap.classes_len; i++) {
        if (self->heap.classes[i].is_builtin_error != 0 && self->heap.classes[i].name_atom == atom) {
            return val_class(i);
        }
    }
    uint32_t id =
        heap_new_class(&self->heap, JS_UNDEFINED, CLASS_ID_ERROR, atom, aggregate ? 2 : (suppressed ? 3 : 1));
    vm_init_error_proto(self, id);
    return val_class(id);
}

static const HostClassEntry *vm_exotic_entry(const VmIsolate *self, JsVal obj);

// Inherited keys and Proxy [[HasProperty]] are observable. Do not
// call getters here or convert a user-supplied property key twice.
XJS_LOCAL bool vm_has_property(VmIsolate *self, JsVal obj, uint32_t atom) {
    // [[HasProperty]] examines the export list without reading a
    // possibly uninitialized binding, unlike [[GetOwnProperty]].
    if (vm_module_namespace(self, obj)) {
        return heap_obj_has_own_prop(&self->heap, val_as_u32(obj), atom);
    }
    if (vm_is_proxy(self, obj)) {
        return vm_proxy_test(self, obj, atom, false);
    }
    if (val_is_obj(obj)) {
        uint32_t cur = val_as_u32(obj);
        for (uint32_t i = 0; i < 128 && cur < self->heap.objs_len; i++) {
            if (vm_is_proxy(self, val_obj(cur))) {
                return vm_proxy_test(self, val_obj(cur), atom, false);
            }
            if (vm_string_index(self, val_obj(cur), atom) != UTF_END) {
                return true;
            }
            if (heap_obj_has_own_prop(&self->heap, cur, atom)) {
                return true;
            }
            {
                const HostClassEntry *ex = vm_exotic_entry(self, val_obj(cur));
                if (ex != NULL && ex->exotic != NULL) {
                    JsVal kv = vm_key_atom_to_val(self, atom);
                    if (ex->exotic->exotic_has != NULL) {
                        int hr = ex->exotic->exotic_has(self->host_vm, ex->opaque, val_obj(cur), kv);
                        if (self->has_exception) {
                            return false;
                        }
                        if (hr >= 0) {
                            return hr != 0;
                        }
                    } else if (ex->exotic->exotic_desc != NULL) {
                        int dr = ex->exotic->exotic_desc(self->host_vm, ex->opaque, val_obj(cur), kv, NULL,
                                                         NULL, NULL, NULL);
                        if (self->has_exception) {
                            return false;
                        }
                        if (dr > 0) {
                            return true;
                        }
                        if (dr < 0) {
                            return false;
                        }
                    }
                }
            }
            JsObject *o = &self->heap.objs[cur];
            if (o->aux != NULL && vm_stores_parent(o->special_kind) &&
                (val_is_typed(o->aux->aux_val2) || val_is_arr(o->aux->aux_val2))) {
                return vm_has_property(self, o->aux->aux_val2, atom);
            }
            if (o->proto_obj == NO_PROTO && cur != self->object_proto_obj &&
                (o->aux == NULL || o->aux->null_proto == 0)) {
                cur = self->object_proto_obj;
            } else {
                cur = o->proto_obj;
            }
        }
        return false;
    }
    uint32_t props = NO_PROTO;
    if (val_is_arr(obj) || val_is_typed(obj)) {
        if (vm_has_own(self, obj, vm_key_atom_to_val(self, atom))) {
            return true;
        }
        if (val_is_arr(obj)) {
            JsVal proto = vm_prototype_of(self, obj);
            if (proto == JS_NULL) {
                return false;
            }
            return vm_has_property(self, proto, atom);
        } else {
            if (typed_elements(self->heap.typeds[val_as_u32(obj)].kind) &&
                (vm_index_atom(self, atom) != UTF_END || vm_invalid_typed_index(self, atom))) {
                return false;
            }
            JsVal proto = vm_prototype_of(self, obj);
            return proto != JS_NULL && vm_has_property(self, proto, atom);
        }
    } else if (val_is_func(obj)) {
        props = vm_function_props(self, obj, atom, false);
        if (props == NO_PROTO) {
            props = vm_function_parent(self, obj);
        }
    } else if (val_is_promise(obj)) {
        props = vm_property_object(self, obj, false);
        if (props == NO_PROTO) {
            props = self->promise_proto_obj;
        }
    }
    return props != NO_PROTO && heap_obj_has_prop(&self->heap, props, atom);
}

// Conversion hooks can collect or move any pool in the isolate. Never
// retain an object pointer or an atom's bytes across a user call.
static void vm_end_conversion(VmIsolate *self) {
    // Conversion hooks can collect or move any pool in the isolate. Never
    // retain an object pointer or an atom's bytes across a user call.
    self->conversion_depth -= 1;
}

XJS_LOCAL JsVal vm_to_primitive(VmIsolate *self, JsVal v, bool string_hint, bool default_hint) {
    if (!vm_object_like(v)) {
        return v;
    }
    if (self->conversion_depth >= 64) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Too many nested conversions"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    self->conversion_depth += 1;
    heap_pin_val(&self->heap, v);
    uint64_t saved_v = v;
    JsVal hook = vm_get_prop_full(self, v, ATOM_SYM_BIT | SYM_TO_PRIMITIVE, self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_v);
        vm_end_conversion(self);
        return JS_UNDEFINED;
    }
    if (hook != JS_UNDEFINED && hook != JS_NULL) {
        if (vm_callable(self, hook)) {
            StrView hint = default_hint ? STR("default") : (string_hint ? STR("string") : STR("number"));
            JsVal arg = val_local_str(heap_new_local_str(&self->heap, hint.ptr, (uint32_t)hint.len));
            JsVal result = vm_call_value_at(self, hook, v, &arg, 1, self->reg_sp + 8, JS_UNDEFINED);
            if (self->has_exception || !vm_object_like(result)) {
                uint64_t result2 = result;
                heap_unpin_val(&self->heap, saved_v);
                vm_end_conversion(self);
                return result2;
            }
        }
        vm_throw_type_error(self, STR("Invalid Symbol.toPrimitive"));
        heap_unpin_val(&self->heap, saved_v);
        vm_end_conversion(self);
        return JS_UNDEFINED;
    }
    for (uint32_t i = 0; i < 2; i++) {
        bool text = (i == 0) == string_hint;
        StrView key = text ? STR("toString") : STR("valueOf");
        uint32_t atom = vm_intern_key_bytes(self, key.ptr, (uint32_t)key.len);
        JsVal method = vm_get_prop_full(self, v, atom, self->reg_sp + 8);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_v);
            vm_end_conversion(self);
            return JS_UNDEFINED;
        }
        JsVal dummy = JS_UNDEFINED;
        if (vm_callable(self, method)) {
            JsVal result = vm_call_value_at(self, method, v, &dummy, 0, self->reg_sp + 8, JS_UNDEFINED);
            if (self->has_exception || !vm_object_like(result)) {
                uint64_t result3 = result;
                heap_unpin_val(&self->heap, saved_v);
                vm_end_conversion(self);
                return result3;
            }
        } else if (text && method == JS_UNDEFINED && self->object_proto_obj == NO_PROTO &&
                   !vm_has_property(self, v, atom)) {
            // Standalone builds do not install the C prototype methods.
            if (val_is_arr(v)) {
                uint64_t result4 = vm_call_builtin_method(self, v, BM_JOIN, &dummy, 0, self->reg_sp + 8);
                heap_unpin_val(&self->heap, saved_v);
                vm_end_conversion(self);
                return result4;
            }
            uint64_t result5 = vm_string_value(self, v);
            heap_unpin_val(&self->heap, saved_v);
            vm_end_conversion(self);
            return result5;
        }
    }
    vm_throw_type_error(self, STR("Cannot convert object to primitive value"));
    heap_unpin_val(&self->heap, saved_v);
    vm_end_conversion(self);
    return JS_UNDEFINED;
}

XJS_LOCAL JsVal vm_coerce_string(VmIsolate *self, JsVal value) {
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    JsVal v = vm_to_primitive(self, value, true, false);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (val_is_symbol(v)) {
        vm_throw_type_error(self, STR("Cannot convert a Symbol to a string"));
        return JS_UNDEFINED;
    }
    return vm_string_value(self, v);
}

XJS_LOCAL double vm_coerce_number(VmIsolate *self, JsVal value) {
    if (val_is_num(value) && !self->has_exception && !self->heap.mem.oom) {
        return val_number_f64(value);
    }
    JsVal v = vm_to_primitive(self, value, false, false);
    if (self->has_exception || self->heap.mem.oom) {
        return 0.0;
    }
    if (val_is_bigint(v) || val_is_symbol(v)) {
        vm_throw_type_error(self, STR("Cannot convert value to a number"));
        return 0.0;
    }
    return val_as_f64(vm_val_to_num(self, v));
}

XJS_LOCAL bool vm_resolve_proto_location(const SharedModule *m, uint32_t pidx, uint32_t cur_pc,
                                         uint32_t *out_file, uint32_t *out_line) {
    if (m == NULL || pidx >= m->protos_len) {
        return false;
    }
    const XjbImage *image = module_image_at(m, pidx);
    const uint32_t *code = image != NULL ? image->code : m->code;
    uint32_t file = 0xFFFFFFFFu;
    if (image != NULL) {
        file = m->protos[image->entry].name_atom;
    } else if (m->proto_files != NULL && pidx < m->proto_files_cap) {
        file = m->proto_files[pidx];
    }
    uint32_t off = m->protos[pidx].code_off;
    uint32_t line = 0;
    if (code != NULL && off != 0 && dec_op(code[off - 1]) == OP_NOP) {
        uint32_t marker = code[off - 1];
        line = (marker >> 8) & 0x3FFFFFu;
        if ((marker & 0x40000000u) != 0) {
            uint32_t hdr_words = (marker & 0x80000000u) != 0 ? 4u : 1u;
            if (off > hdr_words) {
                uint32_t count = code[off - hdr_words - 1] >> 8;
                if (count > 0 && off >= hdr_words + 1u + count * 2u && cur_pc >= off) {
                    uint32_t rel = cur_pc - off;
                    const uint32_t *tab = &code[off - hdr_words - 1u - count * 2u];
                    for (uint32_t k = 0; k < count; k++) {
                        if ((tab[k * 2u] >> 8) <= rel) {
                            line = tab[k * 2u + 1u] >> 8;
                        } else {
                            break;
                        }
                    }
                }
            }
        }
    }
    if (out_file != NULL) {
        *out_file = file;
    }
    if (out_line != NULL) {
        *out_line = line;
    }
    return file < m->atoms_len || line != 0;
}

XJS_LOCAL JsVal vm_make_builtin_error(VmIsolate *self, uint32_t class_id, const JsVal *args, uint8_t argc) {
    uint32_t oid = heap_new_object_with_proto(&self->heap, self->heap.classes[class_id].proto_obj);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return vm_init_error(self, class_id, oid, args, argc);
}

static JsVal vm_init_error(VmIsolate *self, uint32_t class_id, uint32_t oid, const JsVal *args, uint8_t argc) {
    self->heap.objs[oid].special_kind = OBJ_KIND_ERROR;
    uint32_t name = self->heap.classes[class_id].name_atom;
    bool aggregate = self->heap.classes[class_id].is_builtin_error == 2;
    bool suppressed = self->heap.classes[class_id].is_builtin_error == 3;
    uint32_t mi = aggregate ? 1 : (suppressed ? 2 : 0);
    JsVal message = argc > mi ? args[mi] : JS_UNDEFINED;
    JsVal options = (!suppressed && argc > mi + 1) ? args[mi + 1] : JS_UNDEFINED;
    // Conversion and option getters can re-enter the VM and trigger GC.
    uint32_t root = self->reg_sp;
    if (root + 2 >= self->reg_cap) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    self->regs[root] = val_obj(oid);
    self->reg_sp = root + 1;
    if (message != JS_UNDEFINED) {
        if (!val_is_str(message)) {
            message = vm_coerce_string(self, message);
        }
        if (!self->has_exception) {
            heap_define_hidden(&self->heap, oid, ATOM_MESSAGE, message);
        }
    }
    if (options != JS_UNDEFINED && !self->has_exception && !self->heap.mem.oom) {
        uint32_t key = vm_intern_key_bytes(self, STR("cause").ptr, 5);
        if (vm_has_property(self, options, key) && !self->has_exception) {
            JsVal cause = vm_get_prop_full(self, options, key, self->reg_sp + 8);
            if (!self->has_exception) {
                heap_define_hidden(&self->heap, oid, key, cause);
            }
        }
    }
    if (suppressed && !self->has_exception && !self->heap.mem.oom) {
        heap_define_hidden(&self->heap, oid, vm_intern_key_bytes(self, STR("error").ptr, 5),
                           argc > 0 ? args[0] : JS_UNDEFINED);
        heap_define_hidden(&self->heap, oid, vm_intern_key_bytes(self, STR("suppressed").ptr, 10),
                           argc > 1 ? args[1] : JS_UNDEFINED);
    }
    if (aggregate && !self->has_exception && !self->heap.mem.oom) {
        uint32_t aid = heap_new_array(&self->heap, 4);
        self->regs[root + 1] = val_arr(aid);
        self->reg_sp = root + 2;
        if (!self->heap.mem.oom) {
            vm_spread_into_array(self, aid, argc != 0 ? args[0] : JS_UNDEFINED, false, JS_UNDEFINED,
                                 JS_UNDEFINED, JS_UNDEFINED);
        }
        if (!self->has_exception) {
            heap_define_hidden(&self->heap, oid, vm_intern_key_bytes(self, STR("errors").ptr, 6), val_arr(aid));
        }
    }
    self->reg_sp = root;
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (self->mod != NULL) {
        const SharedModule *m = self->mod;
        // Bound the header and each complete frame, including locations.
        uint8_t sbuf[640] = {0};
        const uint8_t *np = NULL;
        uint32_t nlen = 0;
        heap_resolve_atom(&self->heap, m, name, &np, &nlen);
        uint32_t pos = nlen < 32 ? nlen : 32;
        if (pos != 0) {
            memcpy(sbuf, np, (size_t)pos);
        }
        if (val_is_str(message)) {
            const uint8_t *ptr = NULL;
            uint32_t len = 0;
            vm_get_str_slice(self, message, &ptr, &len);
            if (len > 0) {
                if (len > 128) {
                    len = 128;
                }
                sbuf[checked_index(pos, 640)] = 58;
                sbuf[checked_index((pos + 1), 640)] = 32;
                memcpy(&sbuf[checked_index((pos + 2), 640)], ptr, (size_t)len);
                pos += len + 2;
            }
        }
        // A host call has no CallFrame for its current JS function.
        // Include the innermost linked script when it has line metadata.
        for (uint32_t i = 0; i <= self->frame_depth && i < 9 && pos + 60 < 640; i++) {
            uint32_t pidx = i == 0 ? self->active_proto
                                   : self->frames[checked_index((self->frame_depth - i), self->frame_limit)].proto_idx;
            uint32_t fpc = i == 0
                               ? self->active_pc
                               : (self->frames[checked_index((self->frame_depth - i), self->frame_limit)].pc > 0
                                      ? self->frames[checked_index((self->frame_depth - i), self->frame_limit)].pc - 1u
                                      : 0u);
            if (pidx >= m->protos_len) {
                continue;
            }
            {
                uint32_t file = 0xFFFFFFFFu;
                uint32_t line = 0;
                if (vm_resolve_proto_location(m, pidx, fpc, &file, &line) && line != 0 && file < m->atoms_len) {
                    uint32_t n = module_atom_len((SharedModule *)m, file);
                    if (n > 48) {
                        n = 48;
                    }
                    uint32_t na = m->protos[pidx].name_atom;
                    uint32_t fl = (na < m->atoms_len && na != file) ? module_atom_len((SharedModule *)m, na) : 0u;
                    const uint8_t *fp = fl > 0 ? module_atom_ptr((SharedModule *)m, na) : NULL;
                    int32_t written = 0;
                    if (fl > 0 && fp != NULL && fp[0] != '<') {
                        if (fl > 32) {
                            fl = 32;
                        }
                        written = snprintf((char *)&sbuf[checked_index(pos, 640)], (size_t)(640 - pos),
                                           "\n    at %.*s (%.*s:%u)", (int)fl, (const char *)fp, (int)n,
                                           (const char *)module_atom_ptr((SharedModule *)m, file),
                                           (unsigned)line);
                    } else {
                        written = snprintf((char *)&sbuf[checked_index(pos, 640)], (size_t)(640 - pos),
                                           "\n    at %.*s:%u", (int)n,
                                           (const char *)module_atom_ptr((SharedModule *)m, file),
                                           (unsigned)line);
                    }
                    if (written > 0 && (uint32_t)written < 640 - pos) {
                        pos += (uint32_t)written;
                    }
                    continue;
                }
            }
            if (i == 0) {
                continue;
            }
            uint32_t na = m->protos[pidx].name_atom;
            if (na >= m->atoms_len) {
                continue;
            }
            uint32_t fl = module_atom_len((SharedModule *)m, na);
            if (fl > 40) {
                fl = 40;
            }
            memcpy(&sbuf[checked_index(pos, 640)], (const uint8_t *)"\n    at ", 8);
            pos += 8;
            memcpy(&sbuf[checked_index(pos, 640)], module_atom_ptr((SharedModule *)m, na), (size_t)fl);
            pos += fl;
            memcpy(&sbuf[checked_index(pos, 640)], (const uint8_t *)" (<script>)", 11);
            pos += 11;
        }
        JsVal trace = val_local_str(heap_new_local_str(&self->heap, sbuf, pos));
        if (self->object_proto_obj == NO_PROTO) {
            // Embedders without the standard library have no stack accessor.
            uint32_t sa = heap_find_or_intern_atom(&self->heap, m, (const uint8_t *)"stack", 5);
            heap_define_hidden(&self->heap, oid, sa, trace);
        } else {
            JsObjectAux *ax = heap_ensure_obj_aux(&self->heap, oid);
            if (ax) {
                ax->aux_val0 = trace;
            }
        }
    }
    return val_obj(oid);
}

static void vm_regex_accessor(VmIsolate *self, uint32_t proto, StrView name, StrView label, uint32_t native) {
    uint32_t atom = vm_intern_key_bytes(self, name.ptr, (uint32_t)name.len);
    heap_obj_define_accessor(&self->heap, proto, atom, false, vm_native_method(self, native, label, 0), false);
}

XJS_LOCAL JsVal vm_ensure_regexp(VmIsolate *self) {
    if (self->regexp_class != NO_CLASS) {
        return val_class(self->regexp_class);
    }
    uint32_t name = vm_intern_key_bytes(self, STR("RegExp").ptr, 6);
    uint32_t id = heap_new_class(&self->heap, val_native_func(NATIVE_REGEXP), NO_CLASS, name, 0);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    self->regexp_class = id;
    uint32_t proto = self->heap.classes[id].proto_obj;
    self->regexp_proto_obj = proto;
    heap_define_hidden(&self->heap, proto, vm_intern_key_bytes(self, STR("constructor").ptr, 11),
                       val_class(id));
    vm_primitive_method(self, proto, NATIVE_RE_EXEC, STR("exec"), 1);
    vm_primitive_method(self, proto, NATIVE_RE_TEST, STR("test"), 1);
    vm_primitive_method(self, proto, NATIVE_RE_STR, STR("toString"), 0);
    vm_primitive_method(self, proto, NATIVE_RE_COMPILE, STR("compile"), 2);
    vm_primitive_method(self, self->heap.classes[id].static_obj, NATIVE_RE_ESCAPE, STR("escape"), 1);
    heap_define_hidden(&self->heap, proto, ATOM_SYM_BIT | SYM_MATCH,
                       vm_native_method(self, NATIVE_RE_SYMBOL + SYM_MATCH, STR("[Symbol.match]"), 1));
    heap_define_hidden(&self->heap, proto, ATOM_SYM_BIT | SYM_REPLACE,
                       vm_native_method(self, NATIVE_RE_SYMBOL + SYM_REPLACE, STR("[Symbol.replace]"), 2));
    heap_define_hidden(&self->heap, proto, ATOM_SYM_BIT | SYM_SEARCH,
                       vm_native_method(self, NATIVE_RE_SYMBOL + SYM_SEARCH, STR("[Symbol.search]"), 1));
    heap_define_hidden(&self->heap, proto, ATOM_SYM_BIT | SYM_SPLIT,
                       vm_native_method(self, NATIVE_RE_SYMBOL + SYM_SPLIT, STR("[Symbol.split]"), 2));
    heap_define_hidden(&self->heap, proto, ATOM_SYM_BIT | SYM_MATCH_ALL,
                       vm_native_method(self, NATIVE_RE_SYMBOL + SYM_MATCH_ALL, STR("[Symbol.matchAll]"), 1));
    vm_regex_accessor(self, proto, STR("source"), STR("get source"), NATIVE_RE_SOURCE);
    vm_regex_accessor(self, proto, STR("flags"), STR("get flags"), NATIVE_RE_FLAGS);
    vm_regex_accessor(self, proto, STR("global"), STR("get global"), NATIVE_RE_FLAG_BASE);
    vm_regex_accessor(self, proto, STR("ignoreCase"), STR("get ignoreCase"), NATIVE_RE_FLAG_BASE + 1);
    vm_regex_accessor(self, proto, STR("multiline"), STR("get multiline"), NATIVE_RE_FLAG_BASE + 2);
    vm_regex_accessor(self, proto, STR("dotAll"), STR("get dotAll"), NATIVE_RE_FLAG_BASE + 3);
    vm_regex_accessor(self, proto, STR("unicode"), STR("get unicode"), NATIVE_RE_FLAG_BASE + 4);
    vm_regex_accessor(self, proto, STR("sticky"), STR("get sticky"), NATIVE_RE_FLAG_BASE + 5);
    vm_regex_accessor(self, proto, STR("hasIndices"), STR("get hasIndices"), NATIVE_RE_FLAG_BASE + 6);
    vm_regex_accessor(self, proto, STR("unicodeSets"), STR("get unicodeSets"), NATIVE_RE_FLAG_BASE + 7);
    return val_class(id);
}

static JsVal vm_invalid_regexp(VmIsolate *self) {
    self->exception_val = vm_named_error(self, STR("SyntaxError"), STR("Invalid regular expression"));
    self->has_exception = true;
    return JS_UNDEFINED;
}

XJS_LOCAL JsVal vm_regex_create(VmIsolate *self, JsVal pat, JsVal flags) {
    vm_ensure_regexp(self);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    const uint8_t *p = NULL;
    uint32_t len = 0;
    vm_get_str_slice(self, flags, &p, &len);
    int32_t bits = xjs_rx_flags(p, len);
    if (bits < 0) {
        return vm_invalid_regexp(self);
    }
    uint8_t order[8] = {0};
    uint32_t n = (uint32_t)xjs_rx_canonical(order, bits);
    JsVal canonical = (n == len && memcmp(order, p, (size_t)n) == 0)
                          ? flags
                          : val_local_str(heap_new_local_str(&self->heap, order, n));
    uint32_t oid = heap_new_object_with_proto(&self->heap, self->regexp_proto_obj);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    self->heap.objs[oid].special_kind = OBJ_KIND_REGEX;
    {
        JsObjectAux *ax = heap_ensure_obj_aux(&self->heap, oid);
        if (ax) {
            vm_get_str_slice(self, pat, &p, &len);
            if (xjs_rx_available() != 0 && self->regexp_driver != NULL) {
                void *driver = self->regexp_driver;
                size_t bytes = xjs_rx_code_size();
                {
                    void *code = mem_zalloc(&self->heap.mem, bytes);
                    if (code) {
                        if (xjs_rx_compile(driver, code, p, len, bits, &self->heap.mem, regex_resize) == 0) {
                            mem_free_sized(&self->heap.mem, code, bytes);
                            if (self->heap.mem.oom) {
                                return JS_UNDEFINED;
                            }
                            return vm_invalid_regexp(self);
                        }
                        ax->exotic_ctx = code;
                    } else {
                        return JS_UNDEFINED;
                    }
                }
            }
            ax->aux_val0 = pat;
            ax->aux_val1 = canonical;
            ax->aux_val2 = regex_source(&self->heap, pat, p, len);
            ax->aux_f64 = (double)bits;
        }
    }
    uint32_t last = vm_intern_key_bytes(self, STR("lastIndex").ptr, 9);
    heap_obj_set_prop_direct(&self->heap, oid, last, val_i32(0));
    {
        JsPropDesc *d = heap_obj_upsert_desc(&self->heap, oid, last);
        if (d) {
            d->flags = PROP_WRITABLE;
        }
    }
    return self->heap.mem.oom ? JS_UNDEFINED : val_obj(oid);
}

static JsVal vm_regex_flags(VmIsolate *self, JsVal recv) {
    if (!vm_object_like(recv)) {
        vm_throw_type_error(self, STR("Expected an object"));
        return JS_UNDEFINED;
    }
    uint8_t buf[8] = {0};
    uint32_t n = 0;
    if (vm_truthy(self, vm_get_prop_full(self, recv, vm_intern_key_bytes(self, STR("hasIndices").ptr, 10),
                                         self->reg_sp + 8))) {
        buf[checked_index(n, 8)] = (uint8_t)'d';
        n += 1;
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (vm_truthy(self, vm_get_prop_full(self, recv, vm_intern_key_bytes(self, STR("global").ptr, 6),
                                         self->reg_sp + 8))) {
        buf[checked_index(n, 8)] = (uint8_t)'g';
        n += 1;
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (vm_truthy(self, vm_get_prop_full(self, recv, vm_intern_key_bytes(self, STR("ignoreCase").ptr, 10),
                                         self->reg_sp + 8))) {
        buf[checked_index(n, 8)] = (uint8_t)'i';
        n += 1;
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (vm_truthy(self, vm_get_prop_full(self, recv, vm_intern_key_bytes(self, STR("multiline").ptr, 9),
                                         self->reg_sp + 8))) {
        buf[checked_index(n, 8)] = (uint8_t)'m';
        n += 1;
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (vm_truthy(self, vm_get_prop_full(self, recv, vm_intern_key_bytes(self, STR("dotAll").ptr, 6),
                                         self->reg_sp + 8))) {
        buf[checked_index(n, 8)] = (uint8_t)'s';
        n += 1;
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (vm_truthy(self, vm_get_prop_full(self, recv, vm_intern_key_bytes(self, STR("unicode").ptr, 7),
                                         self->reg_sp + 8))) {
        buf[checked_index(n, 8)] = (uint8_t)'u';
        n += 1;
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (vm_truthy(self, vm_get_prop_full(self, recv, vm_intern_key_bytes(self, STR("unicodeSets").ptr, 11),
                                         self->reg_sp + 8))) {
        buf[checked_index(n, 8)] = (uint8_t)'v';
        n += 1;
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (vm_truthy(self, vm_get_prop_full(self, recv, vm_intern_key_bytes(self, STR("sticky").ptr, 6),
                                         self->reg_sp + 8))) {
        buf[checked_index(n, 8)] = (uint8_t)'y';
        n += 1;
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return val_local_str(heap_new_local_str(&self->heap, buf, n));
}

static JsVal vm_regex_compile(VmIsolate *self, JsVal recv, const JsVal *args, uint8_t argc) {
    if (!vm_is_regex(self, recv) || self->heap.objs[val_as_u32(recv)].aux->regexp_derived != 0) {
        vm_throw_type_error(self, STR("Expected an ordinary RegExp"));
        return JS_UNDEFINED;
    }
    JsVal source = argc > 0 ? args[0] : JS_UNDEFINED;
    JsVal flags = argc > 1 ? args[1] : JS_UNDEFINED;
    if (vm_is_regex(self, source)) {
        if (flags != JS_UNDEFINED) {
            vm_throw_type_error(self, STR("Flags cannot accompany a RegExp"));
            return JS_UNDEFINED;
        }
        JsObjectAux *original = self->heap.objs[val_as_u32(source)].aux;
        source = original->aux_val0;
        flags = original->aux_val1;
    }
    JsVal text = source == JS_UNDEFINED ? val_local_str(heap_new_local_str(&self->heap, STR("").ptr, 0))
                                        : vm_coerce_string(self, source);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, text);
    uint64_t saved_text = text;
    flags = flags == JS_UNDEFINED ? val_local_str(heap_new_local_str(&self->heap, STR("").ptr, 0))
                                  : vm_coerce_string(self, flags);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_text);
        return JS_UNDEFINED;
    }
    JsVal next = vm_regex_create(self, text, flags);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_text);
        return JS_UNDEFINED;
    }
    // Publish the new matcher before setting lastIndex. A non-writable
    // lastIndex throws but does not roll back the change of pattern.
    JsObjectAux *src = self->heap.objs[val_as_u32(next)].aux;
    JsObjectAux *dst = self->heap.objs[val_as_u32(recv)].aux;
    xjs_rx_release(dst->exotic_ctx);
    dst->exotic_ctx = src->exotic_ctx;
    src->exotic_ctx = NULL;
    dst->aux_val0 = src->aux_val0;
    dst->aux_val1 = src->aux_val1;
    dst->aux_val2 = src->aux_val2;
    dst->aux_f64 = src->aux_f64;
    uint32_t last = vm_intern_key_bytes(self, STR("lastIndex").ptr, 9);
    vm_set_prop_full(self, recv, last, val_i32(0), self->reg_sp + 8, true);
    uint64_t result = recv;
    heap_unpin_val(&self->heap, saved_text);
    return result;
}

static JsVal vm_regex_native(VmIsolate *self, uint32_t id, JsVal recv, const JsVal *args, uint8_t argc,
                             JsVal target) {
    if (id == NATIVE_REGEXP) {
        JsVal pat = argc > 0 ? args[0] : JS_UNDEFINED;
        JsVal flags = argc > 1 ? args[1] : JS_UNDEFINED;
        bool is_pattern = vm_pattern_marker(self, pat);
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        if (target == JS_UNDEFINED && is_pattern && flags == JS_UNDEFINED) {
            JsVal ctor = vm_get_prop_full(self, pat, vm_intern_key_bytes(self, STR("constructor").ptr, 11),
                                          self->reg_sp + 8);
            if (self->has_exception || self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            if (ctor == val_class(self->regexp_class)) {
                return pat;
            }
        }
        JsVal source = pat;
        if (vm_is_regex(self, pat)) {
            JsObjectAux *ax = self->heap.objs[val_as_u32(pat)].aux;
            if (ax) {
                if (flags == JS_UNDEFINED) {
                    flags = ax->aux_val1;
                }
                source = ax->aux_val0;
            }
        } else if (is_pattern) {
            source =
                vm_get_prop_full(self, pat, vm_intern_key_bytes(self, STR("source").ptr, 6), self->reg_sp + 8);
            if (self->has_exception || self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
        }
        heap_pin_val(&self->heap, source);
        uint64_t saved_source = source;
        if (is_pattern && !vm_is_regex(self, pat) && flags == JS_UNDEFINED) {
            flags =
                vm_get_prop_full(self, pat, vm_intern_key_bytes(self, STR("flags").ptr, 5), self->reg_sp + 8);
            if (self->has_exception || self->heap.mem.oom) {
                heap_unpin_val(&self->heap, saved_source);
                return JS_UNDEFINED;
            }
        }
        JsVal options = flags;
        heap_pin_val(&self->heap, options);
        uint64_t saved_options = options;
        JsVal proto = JS_UNDEFINED;
        if (target != JS_UNDEFINED && target != val_class(self->regexp_class)) {
            proto = vm_get_prop_full(self, target, vm_intern_key_bytes(self, STR("prototype").ptr, 9),
                                     self->reg_sp + 8);
            if (self->has_exception || self->heap.mem.oom) {
                heap_unpin_val(&self->heap, saved_options);
                heap_unpin_val(&self->heap, saved_source);
                return JS_UNDEFINED;
            }
        }
        heap_pin_val(&self->heap, proto);
        uint64_t saved_proto = proto;
        pat = source == JS_UNDEFINED ? val_local_str(heap_new_local_str(&self->heap, STR("").ptr, 0))
                                     : vm_coerce_string(self, source);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_proto);
            heap_unpin_val(&self->heap, saved_options);
            heap_unpin_val(&self->heap, saved_source);
            return JS_UNDEFINED;
        }
        heap_pin_val(&self->heap, pat);
        uint64_t saved_pat = pat;
        flags = options == JS_UNDEFINED ? val_local_str(heap_new_local_str(&self->heap, STR("").ptr, 0))
                                        : vm_coerce_string(self, options);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_pat);
            heap_unpin_val(&self->heap, saved_proto);
            heap_unpin_val(&self->heap, saved_options);
            heap_unpin_val(&self->heap, saved_source);
            return JS_UNDEFINED;
        }
        JsVal result = vm_regex_create(self, pat, flags);
        if (val_is_obj(result) && target != JS_UNDEFINED && target != val_class(self->regexp_class)) {
            self->heap.objs[val_as_u32(result)].aux->regexp_derived = 1;
        }
        if (vm_object_like(proto) && val_is_obj(result)) {
            vm_set_prototype(self, result, proto);
        }
        uint64_t result2 = result;
        heap_unpin_val(&self->heap, saved_pat);
        heap_unpin_val(&self->heap, saved_proto);
        heap_unpin_val(&self->heap, saved_options);
        heap_unpin_val(&self->heap, saved_source);
        return result2;
    }
    if (id == NATIVE_RE_FLAGS) {
        return vm_regex_flags(self, recv);
    }
    if (id == NATIVE_RE_TEST) {
        return vm_exec_method(self, recv, argc != 0 ? args[0] : JS_UNDEFINED, true);
    }
    if (id == NATIVE_RE_STR && vm_object_like(recv)) {
        uint32_t source_key = vm_intern_key_bytes(self, STR("source").ptr, 6);
        JsVal source = vm_coerce_string(self, vm_get_prop_full(self, recv, source_key, self->reg_sp + 8));
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        heap_pin_val(&self->heap, source);
        uint64_t saved_source2 = source;
        uint32_t flags_key = vm_intern_key_bytes(self, STR("flags").ptr, 5);
        JsVal flags = vm_coerce_string(self, vm_get_prop_full(self, recv, flags_key, self->reg_sp + 8));
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_source2);
            return JS_UNDEFINED;
        }
        JsVal slash = val_local_str(heap_new_local_str(&self->heap, STR("/").ptr, 1));
        uint64_t result3 = vm_concat_strings(self, vm_concat_strings(self, slash, source),
                                             vm_concat_strings(self, slash, flags));
        heap_unpin_val(&self->heap, saved_source2);
        return result3;
    }
    if (val_is_obj(recv) && val_as_u32(recv) == self->regexp_proto_obj) {
        if (id == NATIVE_RE_SOURCE) {
            return val_local_str(heap_new_local_str(&self->heap, STR("(?:)").ptr, 4));
        }
        if (id >= NATIVE_RE_FLAG_BASE) {
            return JS_UNDEFINED;
        }
    }
    if (!val_is_obj(recv) || self->heap.objs[val_as_u32(recv)].special_kind != OBJ_KIND_REGEX) {
        vm_throw_type_error(self, STR("Expected a RegExp receiver"));
        return JS_UNDEFINED;
    }
    if (id == NATIVE_RE_EXEC) {
        return vm_regex_exec(self, recv, argc != 0 ? args[0] : JS_UNDEFINED, false);
    }
    {
        JsObjectAux *ax = self->heap.objs[val_as_u32(recv)].aux;
        if (ax) {
            if (id == NATIVE_RE_SOURCE) {
                return ax->aux_val2;
            }
            return val_bool(((uint32_t)ax->aux_f64 & 1u << (id - NATIVE_RE_FLAG_BASE)) != 0);
        }
    }
    return JS_UNDEFINED;
}

// ToLength is observable even for non-global, non-sticky patterns.
// Inputs are bounded to fewer than 2^30 code units, so INT_MAX always
// represents an out-of-range index.
static uint32_t vm_regex_index(VmIsolate *self, uint32_t oid, uint32_t last) {
    JsVal value = heap_obj_get_prop_no_ic(&self->heap, oid, last);
    if (val_is_i32(value)) {
        return val_as_i32(value) > 0 ? val_as_u32(value) : 0;
    }
    double n = vm_coerce_number(self, value);
    if (!(n > 0.0)) {
        return 0;
    }
    return n > 2147483647.0 ? 0x7FFFFFFFu : (uint32_t)n;
}

// RegExpExec permits an overridden exec and checks its return type.
// The intrinsic entry itself bypasses this dispatch to allow delegation.
static JsVal vm_exec_method(VmIsolate *self, JsVal re, JsVal input, bool test) {
    if (!vm_object_like(re)) {
        vm_throw_type_error(self, STR("Expected an object"));
        return JS_UNDEFINED;
    }
    JsVal text = vm_coerce_string(self, input);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, text);
    uint64_t saved_text = text;
    uint32_t key = vm_intern_key_bytes(self, STR("exec").ptr, 4);
    JsVal method = vm_get_prop_full(self, re, key, self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_text);
        return JS_UNDEFINED;
    }
    if (method == val_native_func(NATIVE_RE_EXEC) || !vm_callable(self, method)) {
        uint64_t result2 = vm_regex_exec(self, re, text, test);
        heap_unpin_val(&self->heap, saved_text);
        return result2;
    }
    JsVal result = vm_call_value_at(self, method, re, &text, 1, self->reg_sp + 8, JS_UNDEFINED);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_text);
        return JS_UNDEFINED;
    }
    if (result != JS_NULL && !vm_object_like(result)) {
        vm_throw_type_error(self, STR("Invalid exec result"));
        heap_unpin_val(&self->heap, saved_text);
        return JS_UNDEFINED;
    }
    uint64_t result3 = test ? val_bool(result != JS_NULL) : result;
    heap_unpin_val(&self->heap, saved_text);
    return result3;
}

static double vm_regex_number(VmIsolate *self, JsVal value) {
    double number = vm_coerce_number(self, value);
    if (!(number > 0.0)) {
        return 0.0;
    }
    if (number > 9007199254740991.0) {
        return 9007199254740991.0;
    }
    return trunc(number);
}

static double vm_regex_length(VmIsolate *self, JsVal re, uint32_t key) {
    JsVal value = vm_get_prop_full(self, re, key, self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        return 0.0;
    }
    return vm_regex_number(self, value);
}

static JsVal vm_read_regex_flags(VmIsolate *self, JsVal re) {
    uint32_t key = vm_intern_key_bytes(self, STR("flags").ptr, 5);
    return vm_coerce_string(self, vm_get_prop_full(self, re, key, self->reg_sp + 8));
}

// The observable flags string can come from a getter. Look only for
// the flags the algorithm needs, without validating it as a pattern.
static uint32_t vm_match_flags(VmIsolate *self, JsVal flags) {
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_get_str_slice(self, flags, &p, &n);
    uint32_t bits = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (p[i] == 103) {
            bits |= 1;
        } else if (p[i] == 117 || p[i] == 118) {
            bits |= 16;
        } else if (p[i] == 121) {
            bits |= 32;
        }
    }
    return bits;
}

static void vm_regex_advance(VmIsolate *self, JsVal recv, JsVal input, uint32_t last, bool unicode) {
    double pos = vm_regex_length(self, recv, last);
    if (self->has_exception || self->heap.mem.oom) {
        return;
    }
    uint32_t cp = (unicode && pos < 4294967295.0) ? vm_text_at(self, input, (uint32_t)pos, true) : 0;
    double step = (cp != UTF_END && cp > 65535) ? 2.0 : 1.0;
    vm_set_prop_full(self, recv, last, val_num(pos + step), self->reg_sp + 8, true);
}

static JsVal vm_regex_search(VmIsolate *self, JsVal re, JsVal input) {
    uint32_t last = vm_intern_key_bytes(self, STR("lastIndex").ptr, 9);
    JsVal old = vm_get_prop_full(self, re, last, self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, old);
    uint64_t saved_old = old;
    if (!vm_same_value(self, old, val_i32(0))) {
        vm_set_prop_full(self, re, last, val_i32(0), self->reg_sp + 8, true);
    }
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_old);
        return JS_UNDEFINED;
    }
    JsVal item = vm_exec_method(self, re, input, false);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_old);
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, item);
    uint64_t saved_item = item;
    JsVal current = vm_get_prop_full(self, re, last, self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_item);
        heap_unpin_val(&self->heap, saved_old);
        return JS_UNDEFINED;
    }
    if (!vm_same_value(self, old, current)) {
        vm_set_prop_full(self, re, last, old, self->reg_sp + 8, true);
    }
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_item);
        heap_unpin_val(&self->heap, saved_old);
        return JS_UNDEFINED;
    }
    if (item == JS_NULL) {
        uint64_t result = val_i32(-1);
        heap_unpin_val(&self->heap, saved_item);
        heap_unpin_val(&self->heap, saved_old);
        return result;
    }
    uint64_t result2 =
        vm_get_prop_full(self, item, vm_intern_key_bytes(self, STR("index").ptr, 5), self->reg_sp + 8);
    heap_unpin_val(&self->heap, saved_item);
    heap_unpin_val(&self->heap, saved_old);
    return result2;
}

static JsVal vm_regex_part(VmIsolate *self, JsVal item) {
    uint32_t zero = vm_intern_key_bytes(self, STR("0").ptr, 1);
    heap_pin_val(&self->heap, item);
    uint64_t saved_item = item;
    uint64_t result = vm_coerce_string(self, vm_get_prop_full(self, item, zero, self->reg_sp + 8));
    heap_unpin_val(&self->heap, saved_item);
    return result;
}

// @@match collects strings. @@replace must instead collect the result
// objects before calling any replacer, even for custom exec methods.
static JsVal vm_collect_regex(VmIsolate *self, JsVal re, JsVal input, bool global, bool unicode, bool strings) {
    if (!global && strings) {
        return vm_exec_method(self, re, input, false);
    }
    uint32_t last = vm_intern_key_bytes(self, STR("lastIndex").ptr, 9);
    if (global) {
        vm_set_prop_full(self, re, last, val_i32(0), self->reg_sp + 8, true);
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t out = heap_new_array(&self->heap, 4);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, val_arr(out));
    uint64_t saved_val_arr = val_arr(out);
    while (vm_iteration_poll(self)) {
        JsVal item = vm_exec_method(self, re, input, false);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_val_arr);
            return JS_UNDEFINED;
        }
        if (item == JS_NULL) {
            uint64_t result = self->heap.arrs[out].len == 0 ? JS_NULL : val_arr(out);
            heap_unpin_val(&self->heap, saved_val_arr);
            return result;
        }
        if (!strings) {
            heap_arr_push(&self->heap, out, item);
        }
        if (!global) {
            uint64_t result2 = val_arr(out);
            heap_unpin_val(&self->heap, saved_val_arr);
            return result2;
        }
        JsVal part = vm_regex_part(self, item);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_val_arr);
            return JS_UNDEFINED;
        }
        if (strings) {
            heap_arr_push(&self->heap, out, part);
        }
        if (!vm_truthy(self, part)) {
            vm_regex_advance(self, re, input, last, unicode);
        }
    }
    heap_unpin_val(&self->heap, saved_val_arr);
    return JS_UNDEFINED;
}

XJS_LOCAL JsVal vm_regex_exec(VmIsolate *self, JsVal recv, JsVal value, bool test) {
    if (!val_is_obj(recv) || self->heap.objs[val_as_u32(recv)].special_kind != OBJ_KIND_REGEX) {
        vm_throw_type_error(self, STR("Expected a RegExp receiver"));
        return JS_UNDEFINED;
    }
    JsVal input = vm_coerce_string(self, value);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t oid = val_as_u32(recv);
    uint32_t last = vm_intern_key_bytes(self, STR("lastIndex").ptr, 9);
    heap_pin_val(&self->heap, input);
    uint64_t saved_input = input;
    uint32_t pos = vm_regex_index(self, oid, last);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_input);
        return JS_UNDEFINED;
    }
    // Coercing lastIndex can recompile this RegExp.
    JsObjectAux *ax = self->heap.objs[oid].aux;
    if (xjs_rx_available() == 0 || ax->exotic_ctx == NULL) {
        vm_throw_type_error(self, STR("RegExp engine not linked"));
        heap_unpin_val(&self->heap, saved_input);
        return JS_UNDEFINED;
    }
    void *code = ax->exotic_ctx;
    uint32_t bits = (uint32_t)ax->aux_f64;
    bool update = (bits & 33u) != 0;
    if (!update) {
        pos = 0;
    }
    RegexInput subject = {0};
    // test() uses no capture strings and makes no JS calls while
    // matching. Borrow UTF-16 instead of allocating a second full copy.
    if (test && vm_wide_text(self, input) != NULL) {
        WideText *w = vm_wide_text(self, input);
        subject.bytes = (const uint8_t *)w->units;
        subject.len = self->heap.strs[val_as_u32(input)].len;
        subject.wide = 1;
        subject.cap_bytes = xjs_rx_bytes(code);
        subject.caps = mem_alloc(&self->heap.mem, subject.cap_bytes);
        if (subject.caps == NULL) {
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_input);
            return JS_UNDEFINED;
        }
    } else if (!vm_prepare_input(self, &subject, code, input)) {
        regex_input_release(&subject, &self->heap.mem);
        heap_unpin_val(&self->heap, saved_input);
        return JS_UNDEFINED;
    }
    int32_t rc = regex_input_run(&subject, code, pos);
    if (rc < 0) {
        if (rc == -1) {
            self->heap.mem.oom = true;
        } else {
            vm_throw_type_error(self, STR("RegExp execution interrupted"));
        }
        regex_input_release(&subject, &self->heap.mem);
        heap_unpin_val(&self->heap, saved_input);
        return JS_UNDEFINED;
    }
    if (update) {
        uint32_t until = rc == 1 ? regex_input_offset(&subject, 1) : 0;
        vm_set_prop_full(self, recv, last, val_i32((int32_t)until), self->reg_sp + 8, true);
        if (self->has_exception) {
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_input);
            return JS_UNDEFINED;
        }
    }
    if (rc == 1 && self->regexp_history != NULL) {
        regex_history_update(self->regexp_history, input, &subject, code, ax->regexp_derived != 0);
    }
    if (test) {
        uint64_t result = val_bool(rc == 1);
        regex_input_release(&subject, &self->heap.mem);
        heap_unpin_val(&self->heap, saved_input);
        return result;
    }
    if (rc != 1) {
        regex_input_release(&subject, &self->heap.mem);
        heap_unpin_val(&self->heap, saved_input);
        return JS_NULL;
    }
    uint64_t result2 = vm_regex_result(self, &subject, code, bits, input);
    regex_input_release(&subject, &self->heap.mem);
    heap_unpin_val(&self->heap, saved_input);
    return result2;
}

static JsVal vm_regex_result(VmIsolate *self, RegexInput *subject, void *code, uint32_t bits, JsVal input) {
    bool indexed = (bits & 64u) != 0;
    uint32_t count = xjs_rx_count(code);
    const char *name = xjs_rx_name(code, NULL);
    JsVal groups = name == NULL ? JS_UNDEFINED : vm_new_with_parent(self, JS_NULL);
    JsVal spans = (name == NULL || !indexed) ? JS_UNDEFINED : vm_new_with_parent(self, JS_NULL);
    uint32_t result = heap_new_array(&self->heap, count);
    uint32_t indices = indexed ? heap_new_array(&self->heap, count) : FREE_NONE;
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t props = heap_new_object(&self->heap);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    self->heap.arrs[result].prop_obj = props;
    uint32_t group_key = vm_intern_key_bytes(self, STR("groups").ptr, 6);
    heap_obj_set_prop_direct(&self->heap, props, vm_intern_key_bytes(self, STR("index").ptr, 5),
                             val_i32((int32_t)regex_input_offset(subject, 0)));
    heap_obj_set_prop_direct(&self->heap, props, vm_intern_key_bytes(self, STR("input").ptr, 5), input);
    heap_obj_set_prop_direct(&self->heap, props, group_key, groups);
    if (indexed) {
        uint32_t meta = heap_new_object(&self->heap);
        if (self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        self->heap.arrs[indices].prop_obj = meta;
        heap_obj_set_prop_direct(&self->heap, meta, group_key, spans);
        heap_obj_set_prop_direct(&self->heap, props, vm_intern_key_bytes(self, STR("indices").ptr, 7),
                                 val_arr(indices));
    }
    for (uint32_t i = 0; i < count && !self->heap.mem.oom; i++) {
        uint32_t start = regex_input_offset(subject, i * 2);
        uint32_t end = regex_input_offset(subject, i * 2 + 1);
        JsVal text = JS_UNDEFINED;
        JsVal span = JS_UNDEFINED;
        if (start <= end && end <= subject->len) {
            text = regex_input_slice(subject, &self->heap, start, end);
            if (indexed) {
                uint32_t pair = heap_new_array(&self->heap, 2);
                heap_arr_push(&self->heap, pair, val_i32((int32_t)start));
                heap_arr_push(&self->heap, pair, val_i32((int32_t)end));
                span = val_arr(pair);
            }
        }
        heap_arr_push(&self->heap, result, text);
        if (indexed) {
            heap_arr_push(&self->heap, indices, span);
        }
        if (i != 0 && name != NULL) {
            size_t len = strlen(name);
            if (len != 0) {
                uint32_t key = vm_intern_key_bytes(self, (const uint8_t *)name, (uint32_t)len);
                uint32_t gid = val_as_u32(groups);
                if (text != JS_UNDEFINED || !heap_obj_has_own_prop(&self->heap, gid, key)) {
                    heap_obj_set_prop_direct(&self->heap, gid, key, text);
                    if (indexed) {
                        heap_obj_set_prop_direct(&self->heap, val_as_u32(spans), key, span);
                    }
                }
            }
            if (i + 1 < count) {
                name = xjs_rx_name(code, name);
            }
        }
    }
    return val_arr(result);
}

static bool vm_is_regex(VmIsolate *self, JsVal v) {
    return val_is_obj(v) && self->heap.objs[val_as_u32(v)].special_kind == OBJ_KIND_REGEX;
}

static bool vm_prepare_input(VmIsolate *self, RegexInput *text, void *code, JsVal input) {
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_get_str_slice(self, input, &p, &n);
    // In an embedding, a callback or a named group can grow the shared atom pool.
    bool clone_v = self->mut_mod != NULL && (val_as_u32(input) & STR_SHARED_BIT) != 0;
    return regex_input_init(text, &self->heap.mem, code, p, n, clone_v);
}

static int32_t vm_run_pattern(VmIsolate *self, RegexInput *text, void *code, uint32_t pos) {
    int32_t rc = regex_input_run(text, code, pos);
    if (rc == -1) {
        self->heap.mem.oom = true;
    } else if (rc < 0) {
        vm_throw_type_error(self, STR("RegExp execution interrupted"));
    }
    return rc;
}

XJS_LOCAL JsVal vm_iterator_result(VmIsolate *self, JsVal value, bool done) {
    uint32_t obj = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_obj_set_prop_direct(&self->heap, obj, vm_intern_key_bytes(self, STR("value").ptr, 5), value);
    heap_obj_set_prop_direct(&self->heap, obj, vm_intern_key_bytes(self, STR("done").ptr, 4), val_bool(done));
    return val_obj(obj);
}

static JsVal vm_regex_species(VmIsolate *self, JsVal re) {
    JsVal ctor =
        vm_get_prop_full(self, re, vm_intern_key_bytes(self, STR("constructor").ptr, 11), self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (ctor == JS_UNDEFINED) {
        return val_class(self->regexp_class);
    }
    if (!vm_object_like(ctor)) {
        vm_throw_type_error(self, STR("Invalid constructor"));
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, ctor);
    JsVal species = vm_get_prop_full(self, ctor, ATOM_SYM_BIT | SYM_SPECIES, self->reg_sp + 8);
    heap_unpin_val(&self->heap, ctor);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (species == JS_NULL || species == JS_UNDEFINED) {
        return val_class(self->regexp_class);
    }
    if (!vm_is_constructor(self, species)) {
        vm_throw_type_error(self, STR("Invalid RegExp species"));
        return JS_UNDEFINED;
    }
    return species;
}

static JsVal vm_regex_clone(VmIsolate *self, JsVal re, bool sticky, uint32_t *bits, bool *intrinsic) {
    JsVal ctor = vm_regex_species(self, re);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (intrinsic != NULL) {
        *intrinsic = ctor == val_class(self->regexp_class);
    }
    heap_pin_val(&self->heap, ctor);
    uint64_t saved_ctor = ctor;
    JsVal flags = vm_read_regex_flags(self, re);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_ctor);
        return JS_UNDEFINED;
    }
    *bits = vm_match_flags(self, flags);
    if (sticky && (*bits & 32u) == 0) {
        flags = vm_concat_strings(self, flags, val_local_str(heap_new_local_str(&self->heap, STR("y").ptr, 1)));
        if (self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_ctor);
            return JS_UNDEFINED;
        }
    }
    heap_pin_val(&self->heap, flags);
    uint64_t saved_flags = flags;
    uint64_t args[2] = {0};
    args[0] = re;
    args[1] = flags;
    uint64_t result = vm_construct_value_at(self, ctor, args, 2, self->reg_sp + 16, JS_UNDEFINED);
    heap_unpin_val(&self->heap, saved_flags);
    heap_unpin_val(&self->heap, saved_ctor);
    return result;
}

static JsVal vm_regex_iterator(VmIsolate *self, JsVal re, JsVal input) {
    uint32_t bits = 0;
    JsVal clone_v = vm_regex_clone(self, re, false, &bits, NULL);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, clone_v);
    uint64_t saved_clone_v = clone_v;
    uint32_t last = vm_intern_key_bytes(self, STR("lastIndex").ptr, 9);
    double index = vm_regex_length(self, re, last);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_clone_v);
        return JS_UNDEFINED;
    }
    vm_set_prop_full(self, clone_v, last, val_num(index), self->reg_sp + 8, true);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_clone_v);
        return JS_UNDEFINED;
    }
    uint32_t oid = heap_new_object_with_proto(&self->heap, vm_iterator_proto(self, 2));
    if (self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_clone_v);
        return JS_UNDEFINED;
    }
    self->heap.objs[oid].special_kind = OBJ_KIND_RE_ITER;
    {
        JsObjectAux *it = heap_ensure_obj_aux(&self->heap, oid);
        if (it) {
            it->aux_val0 = clone_v;
            it->aux_val1 = input;
            it->aux_f64 = (double)bits;
        }
    }
    uint64_t result = val_obj(oid);
    heap_unpin_val(&self->heap, saved_clone_v);
    return result;
}

static JsVal vm_regex_iter_next(VmIsolate *self, JsVal recv) {
    if (!val_is_obj(recv) || self->heap.objs[val_as_u32(recv)].special_kind != OBJ_KIND_RE_ITER) {
        vm_throw_type_error(self, STR("Expected a RegExp String Iterator"));
        return JS_UNDEFINED;
    }
    JsObjectAux *it = self->heap.objs[val_as_u32(recv)].aux;
    JsVal re = it->aux_val0;
    if (re == JS_UNDEFINED) {
        return vm_iterator_result(self, JS_UNDEFINED, true);
    }
    JsVal input = it->aux_val1;
    uint32_t bits = (uint32_t)it->aux_f64;
    heap_pin_val(&self->heap, re);
    heap_pin_val(&self->heap, input);
    uint64_t saved_re = re;
    uint64_t saved_input = input;
    JsVal match = vm_exec_method(self, re, input, false);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_input);
        heap_unpin_val(&self->heap, saved_re);
        return JS_UNDEFINED;
    }
    if (match == JS_NULL || (bits & 1u) == 0) {
        it->aux_val0 = JS_UNDEFINED;
        it->aux_val1 = JS_UNDEFINED;
        uint64_t result = vm_iterator_result(self, match == JS_NULL ? JS_UNDEFINED : match, match == JS_NULL);
        heap_unpin_val(&self->heap, saved_input);
        heap_unpin_val(&self->heap, saved_re);
        return result;
    }
    heap_pin_val(&self->heap, match);
    uint64_t saved_match = match;
    JsVal text = vm_regex_part(self, match);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_match);
        heap_unpin_val(&self->heap, saved_input);
        heap_unpin_val(&self->heap, saved_re);
        return JS_UNDEFINED;
    }
    if (!vm_truthy(self, text)) {
        vm_regex_advance(self, re, input, vm_intern_key_bytes(self, STR("lastIndex").ptr, 9),
                         (bits & 16u) != 0);
    }
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_match);
        heap_unpin_val(&self->heap, saved_input);
        heap_unpin_val(&self->heap, saved_re);
        return JS_UNDEFINED;
    }
    uint64_t result2 = vm_iterator_result(self, match, false);
    heap_unpin_val(&self->heap, saved_match);
    heap_unpin_val(&self->heap, saved_input);
    heap_unpin_val(&self->heap, saved_re);
    return result2;
}

static bool vm_builtin_exec(VmIsolate *self, JsVal re) {
    if (!vm_is_regex(self, re)) {
        return false;
    }
    uint32_t oid = val_as_u32(re);
    if (self->heap.objs[oid].proto_obj != self->regexp_proto_obj) {
        return false;
    }
    uint32_t key = vm_intern_key_bytes(self, STR("exec").ptr, 4);
    if (heap_obj_has_own_prop(&self->heap, oid, key)) {
        return false;
    }
    {
        JsPropDesc *d = heap_obj_find_desc(&self->heap, self->regexp_proto_obj, key);
        if (d) {
            if ((d->flags & PROP_ACCESSOR) != 0) {
                return false;
            }
        }
    }
    return heap_obj_get_prop_no_ic(&self->heap, self->regexp_proto_obj, key) == val_native_func(NATIVE_RE_EXEC);
}

static bool vm_split_captures(VmIsolate *self, uint32_t out, JsVal item, uint32_t limit) {
    heap_pin_val(&self->heap, item);
    uint64_t saved_item = item;
    double n = vm_regex_length(self, item, vm_intern_key_bytes(self, STR("length").ptr, 6));
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_item);
        return false;
    }
    for (uint32_t i = 1; (double)i < n; i++) {
        if (!vm_iteration_poll(self)) {
            heap_unpin_val(&self->heap, saved_item);
            return false;
        }
        JsVal value = vm_get_prop_full(self, item, vm_val_to_key_atom(self, val_u32(i)), self->reg_sp + 8);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_item);
            return false;
        }
        heap_arr_push(&self->heap, out, value);
        if (self->heap.arrs[out].len >= limit) {
            break;
        }
    }
    bool result = !self->heap.mem.oom;
    heap_unpin_val(&self->heap, saved_item);
    return result;
}

static JsVal vm_split_with_exec(VmIsolate *self, JsVal input, JsVal re, uint32_t limit, bool unicode) {
    uint32_t out = heap_new_array(&self->heap, 4);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (limit == 0) {
        return val_arr(out);
    }
    heap_pin_val(&self->heap, val_arr(out));
    uint64_t saved_val_arr = val_arr(out);
    RegexInput subject = {0};
    if (!vm_prepare_input(self, &subject, NULL, input)) {
        regex_input_release(&subject, &self->heap.mem);
        heap_unpin_val(&self->heap, saved_val_arr);
        return JS_UNDEFINED;
    }
    if (subject.len == 0) {
        if (vm_exec_method(self, re, input, false) == JS_NULL) {
            heap_arr_push(&self->heap, out, input);
        }
        uint64_t result = val_arr(out);
        regex_input_release(&subject, &self->heap.mem);
        heap_unpin_val(&self->heap, saved_val_arr);
        return result;
    }
    uint32_t last = vm_intern_key_bytes(self, STR("lastIndex").ptr, 9);
    uint32_t pos = 0;
    uint32_t prev = 0;
    while (pos < subject.len) {
        if (!vm_iteration_poll(self)) {
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_val_arr);
            return JS_UNDEFINED;
        }
        vm_set_prop_full(self, re, last, val_u32(pos), self->reg_sp + 8, true);
        if (self->has_exception || self->heap.mem.oom) {
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_val_arr);
            return JS_UNDEFINED;
        }
        JsVal item = vm_exec_method(self, re, input, false);
        if (self->has_exception || self->heap.mem.oom) {
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_val_arr);
            return JS_UNDEFINED;
        }
        if (item == JS_NULL) {
            pos = regex_input_advance(&subject, pos, unicode);
            continue;
        }
        heap_pin_val(&self->heap, item);
        double value = vm_regex_length(self, re, last);
        heap_unpin_val(&self->heap, item);
        if (self->has_exception || self->heap.mem.oom) {
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_val_arr);
            return JS_UNDEFINED;
        }
        uint32_t end = value >= (double)subject.len ? subject.len : (uint32_t)value;
        if (end == prev) {
            pos = regex_input_advance(&subject, pos, unicode);
            continue;
        }
        heap_arr_push(&self->heap, out, regex_input_slice(&subject, &self->heap, prev, pos));
        if (self->heap.arrs[out].len >= limit) {
            uint64_t result2 = val_arr(out);
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_val_arr);
            return result2;
        }
        if (!vm_split_captures(self, out, item, limit)) {
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_val_arr);
            return JS_UNDEFINED;
        }
        if (self->heap.arrs[out].len >= limit) {
            uint64_t result3 = val_arr(out);
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_val_arr);
            return result3;
        }
        pos = end;
        prev = end;
    }
    heap_arr_push(&self->heap, out, regex_input_slice(&subject, &self->heap, prev, subject.len));
    uint64_t result4 = val_arr(out);
    regex_input_release(&subject, &self->heap.mem);
    heap_unpin_val(&self->heap, saved_val_arr);
    return result4;
}

static JsVal vm_regex_split(VmIsolate *self, JsVal input, JsVal re, uint32_t limit) {
    JsObjectAux *ax = self->heap.objs[val_as_u32(re)].aux;
    if (xjs_rx_available() == 0 || ax->exotic_ctx == NULL) {
        vm_throw_type_error(self, STR("RegExp engine not linked"));
        return JS_UNDEFINED;
    }
    void *code = ax->exotic_ctx;
    uint32_t bits = (uint32_t)ax->aux_f64;
    bool unicode = (bits & 144u) != 0;
    uint32_t out = heap_new_array(&self->heap, 4);
    if (limit == 0 || self->heap.mem.oom) {
        return val_arr(out);
    }
    RegexInput subject = {0};
    if (!vm_prepare_input(self, &subject, code, input)) {
        regex_input_release(&subject, &self->heap.mem);
        return JS_UNDEFINED;
    }
    if (subject.len == 0) {
        int32_t rc = vm_run_pattern(self, &subject, code, 0);
        if (rc == 0) {
            heap_arr_push(&self->heap, out, input);
        } else if (rc == 1 && self->regexp_history != NULL) {
            regex_history_update(self->regexp_history, input, &subject, code, ax->regexp_derived != 0);
        }
        uint64_t result = val_arr(out);
        regex_input_release(&subject, &self->heap.mem);
        return result;
    }
    uint32_t pos = 0;
    uint32_t prev = 0;
    uint32_t count = xjs_rx_count(code);
    while (pos < subject.len && !self->heap.mem.oom) {
        int32_t rc = vm_run_pattern(self, &subject, code, pos);
        if (rc < 0) {
            regex_input_release(&subject, &self->heap.mem);
            return JS_UNDEFINED;
        }
        if (rc == 0) {
            if ((bits & 32u) == 0) {
                break;
            }
            pos = regex_input_advance(&subject, pos, unicode);
            continue;
        }
        {
            RegexHistory *hist = self->regexp_history;
            if (hist) {
                regex_history_update(hist, input, &subject, code, ax->regexp_derived != 0);
            }
        }
        uint32_t start = regex_input_offset(&subject, 0);
        uint32_t end = regex_input_offset(&subject, 1);
        if (start == subject.len) {
            break;
        }
        if (end == prev) {
            pos = regex_input_advance(&subject, pos, unicode);
            continue;
        }
        heap_arr_push(&self->heap, out, regex_input_slice(&subject, &self->heap, prev, start));
        if (self->heap.arrs[out].len >= limit) {
            uint64_t result2 = val_arr(out);
            regex_input_release(&subject, &self->heap.mem);
            return result2;
        }
        for (uint32_t j = 1; j < count; j++) {
            uint32_t a = regex_input_offset(&subject, j * 2);
            uint32_t b = regex_input_offset(&subject, j * 2 + 1);
            heap_arr_push(&self->heap, out,
                          (b <= subject.len && a <= b) ? regex_input_slice(&subject, &self->heap, a, b)
                                                       : JS_UNDEFINED);
            if (self->heap.arrs[out].len >= limit) {
                uint64_t result3 = val_arr(out);
                regex_input_release(&subject, &self->heap.mem);
                return result3;
            }
        }
        prev = end;
        pos = end;
    }
    heap_arr_push(&self->heap, out, regex_input_slice(&subject, &self->heap, prev, subject.len));
    uint64_t result4 = val_arr(out);
    regex_input_release(&subject, &self->heap.mem);
    return result4;
}

// A replacer receives the match, every capture, offset, input and optional
// groups. Keep all arguments rooted while user code and ToString run.
static JsVal vm_replace_callback(VmIsolate *self, RegexInput *subject, void *code, JsVal pat, JsVal fn_v,
                                 uint32_t start, JsVal input) {
    uint32_t count = code == NULL ? 1 : xjs_rx_count(code);
    bool named = code != NULL && xjs_rx_name(code, NULL) != NULL;
    uint32_t argc = count + (named ? 3u : 2u);
    uint32_t root = self->reg_sp;
    if (argc > 255 || root + argc + 16 >= self->reg_cap) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Too many replacement arguments"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    JsVal *argv = &self->regs[root];
    if (code == NULL) {
        argv[0] = pat;
    } else {
        JsVal groups = named ? vm_new_with_parent(self, JS_NULL) : JS_UNDEFINED;
        const char *name = xjs_rx_name(code, NULL);
        for (uint32_t i = 0; i < count && !self->heap.mem.oom; i++) {
            uint32_t a = regex_input_offset(subject, i * 2);
            uint32_t b = regex_input_offset(subject, i * 2 + 1);
            argv[i] =
                (b <= subject->len && a <= b) ? regex_input_slice(subject, &self->heap, a, b) : JS_UNDEFINED;
            if (i != 0 && name != NULL) {
                size_t n = strlen(name);
                if (n != 0) {
                    uint32_t key = vm_intern_key_bytes(self, (const uint8_t *)name, (uint32_t)n);
                    if (argv[i] != JS_UNDEFINED ||
                        !heap_obj_has_own_prop(&self->heap, val_as_u32(groups), key)) {
                        heap_obj_set_prop_direct(&self->heap, val_as_u32(groups), key, argv[i]);
                    }
                }
                if (i + 1 < count) {
                    name = xjs_rx_name(code, name);
                }
            }
        }
        if (named) {
            argv[count + 2] = groups;
        }
    }
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    argv[count] = val_i32((int32_t)start);
    argv[count + 1] = input;
    self->reg_sp = root + argc;
    JsVal result =
        vm_call_value_at(self, fn_v, JS_UNDEFINED, argv, (uint8_t)argc, self->reg_sp + 8, JS_UNDEFINED);
    if (!self->has_exception && !self->heap.mem.oom) {
        argv[0] = result;
        result = vm_coerce_string(self, result);
    }
    self->reg_sp = root;
    return result;
}

static bool vm_pattern_marker(VmIsolate *self, JsVal pat) {
    if (!vm_object_like(pat)) {
        return false;
    }
    JsVal marker = vm_get_prop_full(self, pat, ATOM_SYM_BIT | SYM_MATCH, self->reg_sp + 8);
    return marker == JS_UNDEFINED ? vm_is_regex(self, pat) : vm_truthy(self, marker);
}

// GetMethod precedes ToString on the receiver. An override receives
// the original receiver and replacement/limit, even in a compact build.
static bool vm_pattern_hook(VmIsolate *self, uint32_t symbol, JsVal recv, JsVal pat, JsVal extra, bool all,
                            JsVal *result) {
    if (!vm_object_like(pat)) {
        return false;
    }
    if (all && vm_pattern_marker(self, pat) && !self->has_exception) {
        uint32_t atom = vm_intern_key_bytes(self, STR("flags").ptr, 5);
        JsVal flags = vm_get_prop_full(self, pat, atom, self->reg_sp + 8);
        if (self->has_exception) {
            return true;
        }
        if (flags == JS_NULL || flags == JS_UNDEFINED) {
            vm_throw_type_error(self, STR("Expected RegExp flags"));
            return true;
        }
        flags = vm_coerce_string(self, flags);
        if (self->has_exception || self->heap.mem.oom) {
            return true;
        }
        const uint8_t *p = NULL;
        uint32_t n = 0;
        vm_get_str_slice(self, flags, &p, &n);
        bool global = false;
        for (uint32_t i = 0; i < n; i++) {
            if (p[i] == 103) {
                global = true;
                break;
            }
        }
        if (!global) {
            vm_throw_type_error(self, STR("RegExp must be global"));
            return true;
        }
    }
    if (self->has_exception || self->heap.mem.oom) {
        return true;
    }
    JsVal method = vm_get_prop_full(self, pat, ATOM_SYM_BIT | symbol, self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        return true;
    }
    if (method == JS_UNDEFINED || method == JS_NULL) {
        return false;
    }
    if (!vm_callable(self, method)) {
        vm_throw_type_error(self, STR("Invalid pattern method"));
        return true;
    }
    uint64_t params[2] = {0};
    params[0] = recv;
    params[1] = extra;
    uint8_t count = (symbol == SYM_REPLACE || symbol == SYM_SPLIT) ? 2 : 1;
    *result = vm_call_value_at(self, method, pat, params, count, self->reg_sp + 8, JS_UNDEFINED);
    return true;
}

static void vm_append_match_text(VmIsolate *self, JsonWriter *out, JsVal text) {
    if (text == JS_UNDEFINED) {
        return;
    }
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_get_str_slice(self, text, &p, &n);
    json_push_bytes(out, p, n);
}

// GetSubstitution for an observable exec result. Captures may differ
// from input slices, and named groups may be a proxy or use accessors.
static void vm_expand_replacement(VmIsolate *self, JsonWriter *out, RegexInput *subject, uint32_t start,
                                  uint32_t end, uint32_t captures, JsVal groups, JsVal repl) {
    const uint8_t *tpl = NULL;
    uint32_t n = 0;
    vm_get_str_slice(self, repl, &tpl, &n);
    uint32_t count = self->heap.arrs[captures].len;
    uint32_t i = 0;
    while (i < n && !self->heap.mem.oom) {
        uint8_t c = tpl[i];
        i += 1;
        if (c != 36 || i == n) {
            json_push_byte(out, c);
            continue;
        }
        uint8_t next = tpl[i];
        if (next == 36) {
            json_push_byte(out, 36);
            i += 1;
            continue;
        }
        if (next == 38) {
            vm_append_match_text(self, out, array_get(&self->heap.arrs[captures], 0));
            i += 1;
            continue;
        }
        if (next == 96) {
            regex_input_append(subject, out, 0, start);
            i += 1;
            continue;
        }
        if (next == 39) {
            regex_input_append(subject, out, end, subject->len);
            i += 1;
            continue;
        }
        if (next >= 48 && next <= 57) {
            uint32_t group = (uint32_t)(next - 48);
            if (i + 1 < n && tpl[i + 1] >= 48 && tpl[i + 1] <= 57) {
                uint32_t two = group * 10 + (uint32_t)tpl[i + 1] - 48;
                if (two > 0 && two < count) {
                    group = two;
                    i += 1;
                }
            }
            if (group > 0 && group < count) {
                vm_append_match_text(self, out, array_get(&self->heap.arrs[captures], group));
                i += 1;
                continue;
            }
        } else if (next == 60 && groups != JS_UNDEFINED) {
            uint32_t stop = i + 1;
            while (stop < n && tpl[stop] != 62) {
                stop += 1;
            }
            if (stop < n) {
                // Interning or calling a getter can grow the atom pool
                // containing repl. Give the name independent storage.
                JsVal key = val_local_str(heap_new_local_str(&self->heap, &tpl[i + 1], stop - i - 1));
                if (self->heap.mem.oom) {
                    return;
                }
                JsVal part = vm_get_prop_full(self, groups, vm_val_to_key_atom(self, key), self->reg_sp + 8);
                if (self->has_exception || self->heap.mem.oom) {
                    return;
                }
                if (part != JS_UNDEFINED) {
                    JsVal text = vm_coerce_string(self, part);
                    if (self->has_exception || self->heap.mem.oom) {
                        return;
                    }
                    vm_append_match_text(self, out, text);
                }
                vm_get_str_slice(self, repl, &tpl, &n);
                i = stop + 1;
                continue;
            }
        }
        json_push_byte(out, 36);
    }
}

static void vm_replace_result(VmIsolate *self, JsonWriter *writer, RegexInput *subject, JsVal input, JsVal item,
                              JsVal repl, bool callback, uint32_t *prev) {
    double length = vm_regex_length(self, item, vm_intern_key_bytes(self, STR("length").ptr, 6));
    if (self->has_exception || self->heap.mem.oom) {
        return;
    }
    JsVal matched = vm_regex_part(self, item);
    if (self->has_exception || self->heap.mem.oom) {
        return;
    }
    uint32_t args = heap_new_array(&self->heap, 4);
    if (self->heap.mem.oom) {
        return;
    }
    heap_pin_val(&self->heap, val_arr(args));
    uint64_t saved_val_arr = val_arr(args);
    heap_arr_push(&self->heap, args, matched);
    double pos = vm_regex_length(self, item, vm_intern_key_bytes(self, STR("index").ptr, 5));
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_val_arr);
        return;
    }
    uint32_t at = pos >= (double)subject->len ? subject->len : (uint32_t)pos;
    uint32_t len = vm_text_units(self, matched);
    uint32_t end = len > subject->len - at ? subject->len : at + len;
    for (uint32_t j = 1; (double)j < length; j++) {
        if (!vm_iteration_poll(self)) {
            heap_unpin_val(&self->heap, saved_val_arr);
            return;
        }
        JsVal cap = vm_get_prop_full(self, item, vm_val_to_key_atom(self, val_u32(j)), self->reg_sp + 8);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_val_arr);
            return;
        }
        if (cap != JS_UNDEFINED) {
            cap = vm_coerce_string(self, cap);
        }
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_val_arr);
            return;
        }
        heap_arr_push(&self->heap, args, cap);
        if (j == 0xFFFFFFFEu) {
            self->heap.mem.oom = true;
            heap_unpin_val(&self->heap, saved_val_arr);
            return;
        }
    }
    JsVal groups =
        vm_get_prop_full(self, item, vm_intern_key_bytes(self, STR("groups").ptr, 6), self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_val_arr);
        return;
    }
    // Overlaps still perform the observable work of substitution.
    uint32_t before = writer->len;
    if (at >= *prev) {
        regex_input_append(subject, writer, *prev, at);
    }
    if (callback) {
        heap_arr_push(&self->heap, args, val_u32(at));
        heap_arr_push(&self->heap, args, input);
        if (groups != JS_UNDEFINED) {
            heap_arr_push(&self->heap, args, groups);
        }
        if (self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_val_arr);
            return;
        }
        uint32_t argc = self->heap.arrs[args].len;
        if (argc > 255) {
            self->exception_val =
                vm_named_error(self, STR("RangeError"), STR("Too many replacement arguments"));
            self->has_exception = true;
            heap_unpin_val(&self->heap, saved_val_arr);
            return;
        }
        JsVal text = vm_call_value_at(self, repl, JS_UNDEFINED, (const uint64_t *)self->heap.arrs[args].data,
                                      (uint8_t)argc, self->reg_sp + 16, JS_UNDEFINED);
        text = vm_coerce_string(self, text);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_val_arr);
            return;
        }
        vm_append_match_text(self, writer, text);
    } else {
        if (groups != JS_UNDEFINED) {
            groups = vm_to_object(self, groups);
        }
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_val_arr);
            return;
        }
        heap_pin_val(&self->heap, groups);
        vm_expand_replacement(self, writer, subject, at, end, args, groups, repl);
        heap_unpin_val(&self->heap, groups);
    }
    if (at >= *prev) {
        *prev = end;
    } else {
        writer->len = before;
    }
    heap_unpin_val(&self->heap, saved_val_arr);
}

static JsVal vm_replace_with_exec(VmIsolate *self, JsVal re, JsVal input, JsVal repl, bool callback,
                                  uint32_t bits) {
    JsVal results = vm_collect_regex(self, re, input, (bits & 1u) != 0, (bits & 16u) != 0, false);
    if (self->has_exception || self->heap.mem.oom || !val_is_arr(results)) {
        return input;
    }
    heap_pin_val(&self->heap, results);
    uint64_t saved_results = results;
    RegexInput subject = {0};
    if (!vm_prepare_input(self, &subject, NULL, input)) {
        regex_input_release(&subject, &self->heap.mem);
        heap_unpin_val(&self->heap, saved_results);
        return JS_UNDEFINED;
    }
    JsonWriter writer = {.replacer = JS_UNDEFINED};
    json_init(&writer, &self->heap.mem, 64);
    uint32_t previous = 0;
    uint32_t aid = val_as_u32(results);
    for (uint32_t i = 0; i < self->heap.arrs[aid].len; i++) {
        if (!vm_iteration_poll(self)) {
            json_release(&writer);
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_results);
            return JS_UNDEFINED;
        }
        JsVal item = array_get(&self->heap.arrs[aid], i);
        vm_replace_result(self, &writer, &subject, input, item, repl, callback, &previous);
        if (self->has_exception || self->heap.mem.oom) {
            json_release(&writer);
            regex_input_release(&subject, &self->heap.mem);
            heap_unpin_val(&self->heap, saved_results);
            return JS_UNDEFINED;
        }
    }
    regex_input_append(&subject, &writer, previous, subject.len);
    if (!self->heap.mem.oom) {
        writer.len = utf8_pair_surrogates(writer.buf, writer.len);
    }
    uint64_t result = json_finish(&writer, &self->heap);
    json_release(&writer);
    regex_input_release(&subject, &self->heap.mem);
    heap_unpin_val(&self->heap, saved_results);
    return result;
}

static JsVal vm_pattern_method(VmIsolate *self, uint32_t symbol, JsVal re, const JsVal *args, uint8_t argc) {
    if (!vm_object_like(re)) {
        vm_throw_type_error(self, STR("Expected a RegExp receiver"));
        return JS_UNDEFINED;
    }
    JsVal input = vm_coerce_string(self, argc == 0 ? JS_UNDEFINED : args[0]);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, input);
    uint64_t saved_input = input;
    if (symbol == SYM_SEARCH) {
        uint64_t result = vm_regex_search(self, re, input);
        heap_unpin_val(&self->heap, saved_input);
        return result;
    }
    if (symbol == SYM_MATCH_ALL) {
        uint64_t result2 = vm_regex_iterator(self, re, input);
        heap_unpin_val(&self->heap, saved_input);
        return result2;
    }
    JsVal extra = argc > 1 ? args[1] : JS_UNDEFINED;
    uint32_t bits = 0;
    if (symbol == SYM_SPLIT) {
        bool builtin = false;
        JsVal splitter = vm_regex_clone(self, re, true, &bits, &builtin);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_input);
            return JS_UNDEFINED;
        }
        heap_pin_val(&self->heap, splitter);
        uint64_t saved_splitter = splitter;
        uint32_t limit =
            extra == JS_UNDEFINED ? UTF_END : (uint32_t)val_to_i32(val_num(vm_coerce_number(self, extra)));
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_splitter);
            heap_unpin_val(&self->heap, saved_input);
            return JS_UNDEFINED;
        }
        if (builtin && vm_builtin_exec(self, splitter)) {
            uint64_t result3 = vm_regex_split(self, input, splitter, limit);
            heap_unpin_val(&self->heap, saved_splitter);
            heap_unpin_val(&self->heap, saved_input);
            return result3;
        }
        uint64_t result4 = vm_split_with_exec(self, input, splitter, limit, (bits & 16u) != 0);
        heap_unpin_val(&self->heap, saved_splitter);
        heap_unpin_val(&self->heap, saved_input);
        return result4;
    }
    bool replace = symbol == SYM_REPLACE;
    bool callback = replace && vm_callable(self, extra);
    if (replace && !callback) {
        extra = vm_coerce_string(self, extra);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_input);
            return JS_UNDEFINED;
        }
    }
    heap_pin_val(&self->heap, extra);
    uint64_t saved_extra = extra;
    JsVal flags = vm_read_regex_flags(self, re);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_extra);
        heap_unpin_val(&self->heap, saved_input);
        return JS_UNDEFINED;
    }
    bits = vm_match_flags(self, flags);
    bool global = (bits & 1u) != 0;
    bool unicode = (bits & 16u) != 0;
    // The span-based matcher remains valid only for intrinsic exec
    // with the original flags and no observable lastIndex coercion.
    bool fast = vm_builtin_exec(self, re);
    if (fast) {
        uint32_t oid = val_as_u32(re);
        uint32_t actual = (uint32_t)self->heap.objs[oid].aux->aux_f64;
        fast = global == ((actual & 1u) != 0) && unicode == ((actual & 144u) != 0);
        if (fast && !global) {
            uint32_t last = vm_intern_key_bytes(self, STR("lastIndex").ptr, 9);
            fast = val_is_i32(heap_obj_get_prop_no_ic(&self->heap, oid, last));
        }
    }
    if (!replace && (!global || !fast)) {
        uint64_t result5 = vm_collect_regex(self, re, input, global, unicode, true);
        heap_unpin_val(&self->heap, saved_extra);
        heap_unpin_val(&self->heap, saved_input);
        return result5;
    }
    if (replace && (!fast || (callback && global && self->regexp_history != NULL))) {
        uint64_t result6 = vm_replace_with_exec(self, re, input, extra, callback, bits);
        heap_unpin_val(&self->heap, saved_extra);
        heap_unpin_val(&self->heap, saved_input);
        return result6;
    }
    uint64_t params[2] = {0};
    params[0] = re;
    params[1] = extra;
    uint64_t result7 = vm_string_pattern(self, symbol == SYM_MATCH ? NATIVE_STR_MATCH : NATIVE_STR_REPLACE,
                                         input, params, 2, true);
    heap_unpin_val(&self->heap, saved_extra);
    heap_unpin_val(&self->heap, saved_input);
    return result7;
}

static JsVal vm_string_pattern(VmIsolate *self, uint32_t id, JsVal recv, const JsVal *args, uint8_t argc,
                               bool direct) {
    if (recv == JS_NULL || recv == JS_UNDEFINED) {
        vm_throw_type_error(self, STR("Expected a string"));
        return JS_UNDEFINED;
    }
    JsVal pat = argc > 0 ? args[0] : JS_UNDEFINED;
    bool replace = id == NATIVE_STR_REPLACE || id == NATIVE_STR_REPLACE_ALL;
    if (!direct && vm_object_like(pat)) {
        uint32_t symbol =
            replace
                ? SYM_REPLACE
                : (id == NATIVE_STR_MATCH ? SYM_MATCH : (id == NATIVE_STR_SEARCH ? SYM_SEARCH : SYM_MATCH_ALL));
        JsVal result = JS_UNDEFINED;
        bool all = id == NATIVE_STR_REPLACE_ALL || id == NATIVE_STR_MATCH_ALL;
        if (vm_pattern_hook(self, symbol, recv, pat, argc > 1 ? args[1] : JS_UNDEFINED, all, &result)) {
            return result;
        }
    }
    JsVal input = vm_coerce_string(self, recv);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, input);
    uint64_t saved_input = input;
    if (!direct) {
        if (replace) {
            pat = vm_coerce_string(self, pat);
        } else {
            if (pat == JS_UNDEFINED) {
                pat = val_local_str(heap_new_local_str(&self->heap, STR("").ptr, 0));
            } else {
                pat = vm_coerce_string(self, pat);
            }
            if (self->has_exception || self->heap.mem.oom) {
                heap_unpin_val(&self->heap, saved_input);
                return JS_UNDEFINED;
            }
            JsVal flags = val_local_str(
                heap_new_local_str(&self->heap, STR("g").ptr, id == NATIVE_STR_MATCH_ALL ? 1 : 0));
            pat = vm_regex_create(self, pat, flags);
            if (self->has_exception || self->heap.mem.oom) {
                heap_unpin_val(&self->heap, saved_input);
                return JS_UNDEFINED;
            }
            heap_pin_val(&self->heap, pat);
            JsVal result = JS_UNDEFINED;
            uint32_t sym =
                id == NATIVE_STR_MATCH ? SYM_MATCH : (id == NATIVE_STR_SEARCH ? SYM_SEARCH : SYM_MATCH_ALL);
            bool handled = vm_pattern_hook(self, sym, input, pat, JS_UNDEFINED, false, &result);
            heap_unpin_val(&self->heap, pat);
            if (!handled) {
                vm_throw_type_error(self, STR("Missing RegExp method"));
            }
            uint64_t result2 = result;
            heap_unpin_val(&self->heap, saved_input);
            return result2;
        }
    }
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_input);
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, pat);
    uint64_t saved_pat = pat;
    uint32_t bits = 0;
    void *code = NULL;
    bool global = id == NATIVE_STR_REPLACE_ALL;
    if (vm_is_regex(self, pat)) {
        JsObjectAux *ax = self->heap.objs[val_as_u32(pat)].aux;
        bits = (uint32_t)ax->aux_f64;
        global = (bits & 1u) != 0;
        code = ax->exotic_ctx;
        if (xjs_rx_available() == 0 || code == NULL) {
            vm_throw_type_error(self, STR("RegExp engine not linked"));
            heap_unpin_val(&self->heap, saved_pat);
            heap_unpin_val(&self->heap, saved_input);
            return JS_UNDEFINED;
        }
    }
    xjs_rx_retain(code);
    void *saved_code = code;
    bool unicode = (bits & 144u) != 0;
    bool sticky = (bits & 32u) != 0;
    JsVal repl = (replace && argc > 1) ? args[1] : JS_UNDEFINED;
    bool callback = replace && vm_callable(self, repl);
    if (replace && !callback && !direct) {
        repl = vm_coerce_string(self, repl);
        if (self->has_exception || self->heap.mem.oom) {
            xjs_rx_release(saved_code);
            heap_unpin_val(&self->heap, saved_pat);
            heap_unpin_val(&self->heap, saved_input);
            return JS_UNDEFINED;
        }
    }
    uint32_t last = vm_intern_key_bytes(self, STR("lastIndex").ptr, 9);
    uint32_t pos = 0;
    if (code != NULL) {
        if (global) {
            vm_set_prop_full(self, pat, last, val_i32(0), self->reg_sp + 8, true);
            if (self->has_exception) {
                xjs_rx_release(saved_code);
                heap_unpin_val(&self->heap, saved_pat);
                heap_unpin_val(&self->heap, saved_input);
                return JS_UNDEFINED;
            }
        } else {
            heap_pin_val(&self->heap, repl);
            uint32_t index = vm_regex_index(self, val_as_u32(pat), last);
            heap_unpin_val(&self->heap, repl);
            if (self->has_exception || self->heap.mem.oom) {
                xjs_rx_release(saved_code);
                heap_unpin_val(&self->heap, saved_pat);
                heap_unpin_val(&self->heap, saved_input);
                return JS_UNDEFINED;
            }
            if (sticky) {
                pos = index;
            }
        }
    }
    RegexInput subject = {0};
    if (!vm_prepare_input(self, &subject, code, input)) {
        regex_input_release(&subject, &self->heap.mem);
        xjs_rx_release(saved_code);
        heap_unpin_val(&self->heap, saved_pat);
        heap_unpin_val(&self->heap, saved_input);
        return JS_UNDEFINED;
    }
    RegexInput needle = {0};
    if (code == NULL && !vm_prepare_input(self, &needle, NULL, pat)) {
        regex_input_release(&needle, &self->heap.mem);
        regex_input_release(&subject, &self->heap.mem);
        xjs_rx_release(saved_code);
        heap_unpin_val(&self->heap, saved_pat);
        heap_unpin_val(&self->heap, saved_input);
        return JS_UNDEFINED;
    }
    JsonWriter writer = {.replacer = JS_UNDEFINED};
    uint32_t matches = FREE_NONE;
    uint32_t prev = 0;
    bool found = false;
    while (!self->heap.mem.oom) {
        uint32_t start = UTF_END;
        uint32_t end = 0;
        if (code != NULL) {
            int32_t rc = vm_run_pattern(self, &subject, code, pos);
            if (rc < 0) {
                json_release(&writer);
                regex_input_release(&needle, &self->heap.mem);
                regex_input_release(&subject, &self->heap.mem);
                xjs_rx_release(saved_code);
                heap_unpin_val(&self->heap, saved_pat);
                heap_unpin_val(&self->heap, saved_input);
                return JS_UNDEFINED;
            }
            if (rc == 1) {
                start = regex_input_offset(&subject, 0);
                end = regex_input_offset(&subject, 1);
            }
            if (sticky && !global) {
                vm_set_prop_full(self, pat, last, val_i32((int32_t)end), self->reg_sp + 8, true);
                if (self->has_exception) {
                    json_release(&writer);
                    regex_input_release(&needle, &self->heap.mem);
                    regex_input_release(&subject, &self->heap.mem);
                    xjs_rx_release(saved_code);
                    heap_unpin_val(&self->heap, saved_pat);
                    heap_unpin_val(&self->heap, saved_input);
                    return JS_UNDEFINED;
                }
            }
        } else {
            start = regex_input_find(&subject, &needle, pos);
            if (start != UTF_END) {
                end = start + needle.len;
            }
        }
        if (start != UTF_END && code != NULL && self->regexp_history != NULL) {
            bool derived = self->heap.objs[val_as_u32(pat)].aux->regexp_derived != 0;
            regex_history_update(self->regexp_history, input, &subject, code, derived);
        }
        if (start == UTF_END) {
            break;
        }
        if (replace) {
            if (!found) {
                json_init(&writer, &self->heap.mem, 64);
            }
            regex_input_append(&subject, &writer, prev, start);
            const uint8_t *p = NULL;
            uint32_t n = 0;
            if (callback) {
                JsVal text = vm_replace_callback(self, &subject, code, pat, repl, start, input);
                if (self->has_exception || self->heap.mem.oom) {
                    json_release(&writer);
                    regex_input_release(&needle, &self->heap.mem);
                    regex_input_release(&subject, &self->heap.mem);
                    xjs_rx_release(saved_code);
                    heap_unpin_val(&self->heap, saved_pat);
                    heap_unpin_val(&self->heap, saved_input);
                    return JS_UNDEFINED;
                }
                vm_get_str_slice(self, text, &p, &n);
                json_push_bytes(&writer, p, n);
            } else {
                vm_get_str_slice(self, repl, &p, &n);
                regex_input_substitute(&subject, &writer, code, start, end, p, n);
            }
            prev = end;
        } else {
            if (!found) {
                matches = heap_new_array(&self->heap, 4);
            }
            heap_arr_push(&self->heap, matches, regex_input_slice(&subject, &self->heap, start, end));
        }
        found = true;
        if (!global) {
            break;
        }
        pos = start == end ? regex_input_advance(&subject, end, unicode) : end;
        if (pos > subject.len) {
            break;
        }
    }
    if (!replace) {
        uint64_t result3 = found ? val_arr(matches) : JS_NULL;
        json_release(&writer);
        regex_input_release(&needle, &self->heap.mem);
        regex_input_release(&subject, &self->heap.mem);
        xjs_rx_release(saved_code);
        heap_unpin_val(&self->heap, saved_pat);
        heap_unpin_val(&self->heap, saved_input);
        return result3;
    }
    if (!found) {
        uint64_t result4 = input;
        json_release(&writer);
        regex_input_release(&needle, &self->heap.mem);
        regex_input_release(&subject, &self->heap.mem);
        xjs_rx_release(saved_code);
        heap_unpin_val(&self->heap, saved_pat);
        heap_unpin_val(&self->heap, saved_input);
        return result4;
    }
    regex_input_append(&subject, &writer, prev, subject.len);
    if (!self->heap.mem.oom) {
        writer.len = utf8_pair_surrogates(writer.buf, writer.len);
    }
    uint64_t result5 = json_finish(&writer, &self->heap);
    json_release(&writer);
    regex_input_release(&needle, &self->heap.mem);
    regex_input_release(&subject, &self->heap.mem);
    xjs_rx_release(saved_code);
    heap_unpin_val(&self->heap, saved_pat);
    heap_unpin_val(&self->heap, saved_input);
    return result5;
}

static JsVal vm_native_method(VmIsolate *self, uint32_t id, StrView name, uint8_t length) {
    {
        BuiltinEntry *info = heap_builtin_entry(&self->heap, id, true);
        if (info) {
            info->name_atom = vm_intern_key_bytes(self, name.ptr, (uint32_t)name.len);
            info->length = length;
        }
    }
    return val_native_func(id);
}

static void vm_primitive_method(VmIsolate *self, uint32_t oid, uint32_t id, StrView name, uint8_t length) {
    uint32_t key = vm_intern_key_bytes(self, name.ptr, (uint32_t)name.len);
    heap_define_hidden(&self->heap, oid, key, vm_native_method(self, id, name, length));
}

// Symbol and BigInt accept calls and can be a new.target. Their own
// [[Construct]] rejects any non-undefined new.target.
XJS_LOCAL void vm_install_primitive_proto(VmIsolate *self, JsVal ctor) {
    bool sym = ctor == val_native_func(NATIVE_SYMBOL);
    if ((sym ? self->symbol_proto_obj : self->bigint_proto_obj) != NO_PROTO) {
        return;
    }
    uint32_t po = heap_func_prop_obj(&self->heap, ctor, true, self->function_proto_obj);
    uint32_t proto = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
    if (self->heap.mem.oom || po == NO_PROTO) {
        return;
    }
    if (sym) {
        self->symbol_proto_obj = proto;
    } else {
        self->bigint_proto_obj = proto;
    }
    vm_builtin_slot(self, po, vm_intern_key_bytes(self, STR("prototype").ptr, 9), val_obj(proto), 0);
    heap_define_hidden(&self->heap, proto, vm_intern_key_bytes(self, STR("constructor").ptr, 11), ctor);
    uint32_t tag =
        sym ? vm_intern_key_bytes(self, STR("Symbol").ptr, 6) : vm_intern_key_bytes(self, STR("BigInt").ptr, 6);
    vm_builtin_slot(self, proto, ATOM_SYM_BIT | SYM_TO_STRING_TAG, vm_key_atom_to_val(self, tag),
                    PROP_CONFIGURABLE);
    if (sym) {
        vm_primitive_method(self, po, NATIVE_SYMBOL_FOR, STR("for"), 1);
        vm_primitive_method(self, po, NATIVE_SYMBOL_KEY, STR("keyFor"), 1);
        vm_primitive_method(self, proto, NATIVE_SYMBOL_STR, STR("toString"), 0);
        vm_primitive_method(self, proto, NATIVE_SYMBOL_VALUE, STR("valueOf"), 0);
        vm_builtin_slot(self, proto, ATOM_SYM_BIT | SYM_TO_PRIMITIVE,
                        vm_native_method(self, NATIVE_SYMBOL_PRIMITIVE, STR("[Symbol.toPrimitive]"), 1),
                        PROP_CONFIGURABLE);
        heap_obj_define_accessor(&self->heap, proto, vm_intern_key_bytes(self, STR("description").ptr, 11),
                                 false, vm_native_method(self, NATIVE_SYMBOL_DESC, STR("get description"), 0),
                                 false);
        for (uint32_t i = 0; i <= SYM_ASYNC_DISPOSE && i < self->heap.symbols_len; i++) {
            const uint8_t *name = NULL;
            uint32_t length = 0;
            vm_get_str_slice(self, self->heap.symbols[i].desc, &name, &length);
            if (length > 7) {
                vm_builtin_slot(self, po, vm_intern_key_bytes(self, &name[7], length - 7), val_symbol(i), 0);
            }
        }
    } else {
        vm_primitive_method(self, po, NATIVE_BIG_SIGNED, STR("asIntN"), 2);
        vm_primitive_method(self, po, NATIVE_BIG_UNSIGNED, STR("asUintN"), 2);
        vm_primitive_method(self, proto, NATIVE_BIGINT_STR, STR("toString"), 0);
        vm_primitive_method(self, proto, NATIVE_BIGINT_LOCALE, STR("toLocaleString"), 0);
        vm_primitive_method(self, proto, NATIVE_BIGINT_VALUE, STR("valueOf"), 0);
    }
}

XJS_LOCAL JsVal vm_to_object(VmIsolate *self, JsVal v) {
    if (vm_object_like(v)) {
        return v;
    }
    if (v == JS_NULL || v == JS_UNDEFINED) {
        vm_throw_type_error(self, STR("Cannot convert null or undefined to object"));
        return JS_UNDEFINED;
    }
    JsVal parent = vm_prototype_of(self, v);
    uint32_t id = heap_new_object_with_proto(&self->heap,
                                             val_is_obj(parent) ? val_as_u32(parent) : self->object_proto_obj);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    self->heap.objs[id].special_kind = val_is_str(v) ? OBJ_KIND_BOXED_STRING : OBJ_KIND_BOXED_PRIMITIVE;
    {
        JsObjectAux *ax = heap_ensure_obj_aux(&self->heap, id);
        if (ax) {
            ax->aux_val0 = v;
        }
    }
    if (val_is_str(v)) {
        uint32_t length = vm_intern_key_bytes(self, STR("length").ptr, 6);
        vm_builtin_slot(self, id, length, vm_get_prop_full(self, v, length, self->reg_sp + 8), 0);
    }
    return val_obj(id);
}

static JsVal vm_sloppy_receiver(VmIsolate *self, JsVal v) {
    if (v == JS_UNDEFINED || v == JS_NULL) {
        return self->global_obj != NO_PROTO ? val_obj(self->global_obj) : v;
    }
    return vm_to_object(self, v);
}

static JsVal vm_unbox_primitive(VmIsolate *self, JsVal v) {
    if (val_is_obj(v)) {
        JsObject *o = &self->heap.objs[val_as_u32(v)];
        if (o->special_kind == OBJ_KIND_BOXED_PRIMITIVE && o->aux != NULL) {
            return o->aux->aux_val0;
        }
    }
    return v;
}

static JsVal vm_symbol_call(VmIsolate *self, uint32_t id, JsVal recv, JsVal value, JsVal target) {
    if (id == NATIVE_SYMBOL_STR || id == NATIVE_SYMBOL_VALUE || id == NATIVE_SYMBOL_KEY ||
        id == NATIVE_SYMBOL_DESC || id == NATIVE_SYMBOL_PRIMITIVE) {
        JsVal v = id == NATIVE_SYMBOL_KEY ? value : vm_unbox_primitive(self, recv);
        if (!val_is_symbol(v)) {
            vm_throw_type_error(self, STR("Expected a symbol"));
            return JS_UNDEFINED;
        }
        uint32_t sid = val_symbol_id(v);
        if (sid >= self->heap.symbols_len) {
            return JS_UNDEFINED;
        }
        JsVal desc = self->heap.symbols[sid].desc;
        if (id == NATIVE_SYMBOL_KEY) {
            return self->heap.symbols[sid].is_global != 0 ? desc : JS_UNDEFINED;
        }
        if (id == NATIVE_SYMBOL_DESC) {
            return desc;
        }
        if (id == NATIVE_SYMBOL_VALUE || id == NATIVE_SYMBOL_PRIMITIVE) {
            return v;
        }
        JsVal prefix = val_local_str(heap_new_local_str(&self->heap, STR("Symbol(").ptr, 7));
        if (desc != JS_UNDEFINED) {
            prefix = vm_concat_strings(self, prefix, desc);
        }
        return vm_concat_strings(self, prefix, val_local_str(heap_new_local_str(&self->heap, STR(")").ptr, 1)));
    }
    if (target != JS_UNDEFINED) {
        vm_throw_type_error(self, STR("Symbol is not a constructor"));
        return JS_UNDEFINED;
    }
    bool registered = id == NATIVE_SYMBOL_FOR;
    JsVal desc = (value == JS_UNDEFINED && !registered) ? JS_UNDEFINED : vm_coerce_string(self, value);
    if (self->has_exception) {
        return JS_UNDEFINED;
    }
    if (registered) {
        for (uint32_t i = 0; i < self->heap.symbols_len; i++) {
            if (self->heap.symbols[i].is_global != 0 && vm_val_equals(self, self->heap.symbols[i].desc, desc)) {
                return val_symbol(i);
            }
        }
    }
    return val_symbol(heap_new_symbol(&self->heap, desc, registered));
}

static JsVal vm_ensure_reflect(VmIsolate *self) {
    if (self->reflect_obj == NO_PROTO) {
        uint32_t oid = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
        if (self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        self->reflect_obj = oid;
        heap_define_hidden(&self->heap, oid, vm_intern_key_bytes(self, STR("ownKeys").ptr, 7),
                           val_native_func(NATIVE_OWN_KEYS));
        heap_define_hidden(&self->heap, oid, vm_intern_key_bytes(self, STR("defineProperty").ptr, 14),
                           val_native_func(NATIVE_REFLECT_DEFINE));
        heap_define_hidden(&self->heap, oid, vm_intern_key_bytes(self, STR("getOwnPropertyDescriptor").ptr, 24),
                           val_native_func(NATIVE_OBJECT_DESC));
    }
    return val_obj(self->reflect_obj);
}

XJS_LOCAL uint32_t vm_property_object(VmIsolate *self, JsVal obj, bool create) {
    if (val_is_obj(obj)) {
        return val_as_u32(obj);
    }
    if (val_is_func(obj)) {
        if (create) {
            return vm_function_props(self, obj, FREE_NONE, false);
        }
        return heap_func_prop_obj(&self->heap, obj, false, vm_function_parent(self, obj));
    }
    if (val_is_typed(obj)) {
        uint32_t tid = val_as_u32(obj);
        if (create && self->heap.typeds[tid].props_or_next == NO_PROTO) {
            uint32_t parent = vm_typed_prototype(self, self->heap.typeds[tid].kind);
            self->heap.typeds[tid].props_or_next = heap_new_object_with_proto(&self->heap, parent);
        }
        return self->heap.typeds[tid].props_or_next;
    }
    if (val_is_promise(obj)) {
        uint32_t pid = val_as_u32(obj);
        if (create && self->heap.promises[pid].props_or_next == NO_PROTO) {
            self->heap.promises[pid].props_or_next =
                heap_new_object_with_proto(&self->heap, self->promise_proto_obj);
        }
        // A resolver may have created the property object without the VM.
        uint32_t props = self->heap.promises[pid].props_or_next;
        if (props != NO_PROTO && self->heap.objs[props].proto_obj == NO_PROTO &&
            (self->heap.objs[props].aux == NULL || self->heap.objs[props].aux->null_proto == 0)) {
            self->heap.objs[props].proto_obj = self->promise_proto_obj;
        }
        return props;
    }
    if (val_is_arr(obj)) {
        uint32_t aid = val_as_u32(obj);
        if (create && self->heap.arrs[aid].prop_obj == NO_PROTO) {
            self->heap.arrs[aid].prop_obj = heap_new_object(&self->heap);
        }
        return self->heap.arrs[aid].prop_obj;
    }
    return NO_PROTO;
}

static bool vm_module_namespace(VmIsolate *self, JsVal obj) {
    return val_is_obj(obj) && self->heap.objs[val_as_u32(obj)].special_kind == OBJ_KIND_NAMESPACE &&
           self->heap.objs[val_as_u32(obj)].integrity == INTEGRITY_FROZEN;
}

static void vm_restrict_proxy(VmIsolate *self, JsVal obj, bool freeze, bool seal) {
    if (!vm_proxy_extensible(self, obj, true)) {
        if (!self->has_exception) {
            vm_throw_type_error(self, STR("Cannot prevent extensions"));
        }
        return;
    }
    if (!freeze && !seal) {
        return;
    }
    JsVal keys = vm_own_property_names(self, obj, NATIVE_OWN_KEYS);
    if (self->has_exception || self->heap.mem.oom) {
        return;
    }
    heap_pin_val(&self->heap, keys);
    uint64_t saved_keys = keys;
    uint32_t id = val_as_u32(keys);
    for (uint32_t i = 0; i < self->heap.arrs[id].len && !self->has_exception && !self->heap.mem.oom; i++) {
        uint32_t atom = vm_val_to_key_atom(self, array_get(&self->heap.arrs[id], i));
        uint64_t fields[6] = {0};
        fields[1] = JS_FALSE;
        uint32_t present = 2;
        if (freeze) {
            JsPropDesc desc = {.flags = 7};
            JsVal value = JS_UNDEFINED;
            if (!vm_proxy_descriptor(self, obj, atom, &desc, &value)) {
                continue;
            }
            if ((desc.flags & PROP_ACCESSOR) == 0) {
                fields[3] = JS_FALSE;
                present |= 8u;
            }
        }
        vm_define_fields(self, obj, atom, present, fields, false);
    }
    heap_unpin_val(&self->heap, saved_keys);
}

static const HostClassEntry *vm_exotic_entry(const VmIsolate *self, JsVal obj) {
    if (xjs_runtime_only() != 0 || !val_is_obj(obj)) {
        return NULL;
    }
    uint32_t oid = val_as_u32(obj);
    if (oid >= self->heap.objs_len || self->heap.objs[oid].special_kind != OBJ_KIND_EXOTIC ||
        self->heap.objs[oid].native_class_id == 0) {
        return NULL;
    }
    uint16_t hidx = self->heap.objs[oid].native_class_id - 1;
    return hidx < self->heap.host_class_count ? &self->heap.host_classes[hidx] : NULL;
}

static void vm_append_unique_keys(VmIsolate *self, uint32_t out_id, JsVal keys_arr) {
    if (!val_is_arr(keys_arr)) {
        return;
    }
    uint32_t src_id = val_as_u32(keys_arr);
    uint32_t sn = self->heap.arrs[src_id].len;
    for (uint32_t i = 0; i < sn && !self->heap.mem.oom; i++) {
        JsVal k = array_get(&self->heap.arrs[src_id], i);
        bool dup = false;
        uint32_t dn = self->heap.arrs[out_id].len;
        for (uint32_t j = 0; j < dn; j++) {
            if (vm_val_equals(self, array_get(&self->heap.arrs[out_id], j), k)) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            heap_arr_push(&self->heap, out_id, k);
        }
    }
}

// Dense and sparse elements share their property object's integrity
// level. Sealing a large array does not allocate a descriptor per index.
XJS_LOCAL void vm_restrict_object(VmIsolate *self, JsVal obj, bool freeze, bool seal) {
    if (!vm_object_like(obj)) {
        return;
    }
    if (vm_is_proxy(self, obj)) {
        vm_restrict_proxy(self, obj, freeze, seal);
        return;
    }
    {
        const HostClassEntry *ex = vm_exotic_entry(self, obj);
        if (ex != NULL && ex->exotic != NULL && ex->exotic->exotic_prevent != NULL) {
            int pr = ex->exotic->exotic_prevent(self->host_vm, ex->opaque, obj);
            if (self->has_exception) {
                return;
            }
            if (pr == 0) {
                vm_throw_type_error(self, STR("Cannot prevent extensions"));
                return;
            }
            if (pr > 0) {
                if (!freeze && !seal) {
                    uint32_t eoid = val_as_u32(obj);
                    if (self->heap.objs[eoid].integrity == INTEGRITY_OPEN) {
                        self->heap.objs[eoid].integrity = INTEGRITY_FIXED;
                    }
                    return;
                }
                JsVal keys = vm_own_property_names(self, obj, NATIVE_OWN_KEYS);
                if (self->has_exception || self->heap.mem.oom) {
                    return;
                }
                heap_pin_val(&self->heap, keys);
                uint32_t id = val_as_u32(keys);
                for (uint32_t i = 0; i < self->heap.arrs[id].len && !self->has_exception && !self->heap.mem.oom; i++) {
                    uint32_t atom = vm_val_to_key_atom(self, array_get(&self->heap.arrs[id], i));
                    uint64_t fields[6] = {0};
                    fields[1] = JS_FALSE;
                    uint32_t present = 2u;
                    if (freeze) {
                        JsPropDesc desc = {.flags = 7};
                        JsVal value = JS_UNDEFINED;
                        if (!vm_read_own_descriptor(self, obj, val_as_u32(obj), atom, &desc, &value)) {
                            continue;
                        }
                        if ((desc.flags & PROP_ACCESSOR) == 0) {
                            fields[3] = JS_FALSE;
                            present |= 8u;
                        }
                    }
                    vm_define_fields(self, obj, atom, present, fields, false);
                }
                heap_unpin_val(&self->heap, keys);
                return;
            }
        }
    }
    if (freeze && vm_module_namespace(self, obj) && !vm_is_frozen(self, obj, false)) {
        vm_throw_type_error(self, STR("Cannot freeze module exports"));
        return;
    }
    uint32_t oid = vm_property_object(self, obj, true);
    if (oid >= self->heap.objs_len || self->heap.mem.oom) {
        return;
    }
    JsObject *props = &self->heap.objs[oid];
    if (props->integrity == INTEGRITY_OPEN) {
        props->integrity = INTEGRITY_FIXED;
    }
    if (val_is_typed(obj) && (freeze || seal) && typed_elements(self->heap.typeds[val_as_u32(obj)].kind) &&
        (self->heap.typeds[val_as_u32(obj)].flags & BUF_IMMUTABLE) == 0 &&
        self->heap.typeds[val_as_u32(obj)].len > 0) {
        vm_throw_type_error(self, STR("Cannot restrict typed array elements"));
        return;
    }
    if (freeze) {
        props->integrity = INTEGRITY_FROZEN;
    } else if (seal && props->integrity < INTEGRITY_SEALED) {
        props->integrity = INTEGRITY_SEALED;
    }
    if (val_is_arr(obj)) {
        uint32_t aid = val_as_u32(obj);
        self->heap.arrs[aid].indexed_props = 1;
        if (freeze) {
            self->heap.arrs[aid].fixed_length = 1;
        }
    }
}

XJS_LOCAL bool vm_is_extensible(VmIsolate *self, JsVal obj) {
    if (vm_is_proxy(self, obj)) {
        return vm_proxy_extensible(self, obj, false);
    }
    {
        const HostClassEntry *ex = vm_exotic_entry(self, obj);
        if (ex != NULL && ex->exotic != NULL && ex->exotic->exotic_extensible != NULL) {
            int er = ex->exotic->exotic_extensible(self->host_vm, ex->opaque, obj);
            if (self->has_exception) {
                return false;
            }
            if (er >= 0) {
                return er != 0;
            }
        }
    }
    if (!vm_object_like(obj)) {
        return false;
    }
    uint32_t oid = vm_property_object(self, obj, false);
    return oid >= self->heap.objs_len || self->heap.objs[oid].integrity == INTEGRITY_OPEN;
}

XJS_LOCAL bool vm_is_frozen(VmIsolate *self, JsVal obj, bool seal_only) {
    if (!vm_object_like(obj)) {
        return true;
    }
    uint32_t oid = vm_property_object(self, obj, false);
    if (oid >= self->heap.objs_len) {
        return false;
    }
    if (!vm_is_proxy(self, obj)) {
        uint8_t level = self->heap.objs[oid].integrity;
        if (seal_only && level >= INTEGRITY_SEALED) {
            return true;
        }
        if (level == INTEGRITY_FROZEN) {
            // The only own key of an empty namespace is @@toStringTag.
            return !vm_module_namespace(self, obj) ||
                   self->heap.shapes[self->heap.objs[oid].shape_id].prop_count <= 1;
        }
    }
    if (vm_is_extensible(self, obj) || self->has_exception) {
        return false;
    }
    JsVal keys = vm_own_property_names(self, obj, NATIVE_OWN_KEYS);
    if (self->has_exception || self->heap.mem.oom) {
        return false;
    }
    heap_pin_val(&self->heap, keys);
    uint64_t saved_keys = keys;
    uint32_t id = val_as_u32(keys);
    for (uint32_t i = 0; i < self->heap.arrs[id].len; i++) {
        uint32_t atom = vm_val_to_key_atom(self, array_get(&self->heap.arrs[id], i));
        JsPropDesc d = {.flags = 7};
        JsVal value = JS_UNDEFINED;
        if (vm_read_own_descriptor(self, obj, oid, atom, &d, &value) &&
            ((d.flags & PROP_CONFIGURABLE) != 0 ||
             (!seal_only && (d.flags & (PROP_WRITABLE | PROP_ACCESSOR)) == PROP_WRITABLE))) {
            heap_unpin_val(&self->heap, saved_keys);
            return false;
        }
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_keys);
            return false;
        }
    }
    heap_unpin_val(&self->heap, saved_keys);
    return true;
}

static void vm_apply_integrity(VmIsolate *self, uint32_t oid, JsPropDesc *attr) {
    if (oid >= self->heap.objs_len) {
        return;
    }
    uint8_t level = self->heap.objs[oid].integrity;
    if (level >= INTEGRITY_SEALED) {
        attr->flags &= ~PROP_CONFIGURABLE;
    }
    if (level == INTEGRITY_FROZEN) {
        attr->flags &= ~PROP_WRITABLE;
    }
}

// Ordinary objects and boxed primitives have a spare GC-traced slot
// for a prototype whose identity is not an ordinary object id.
static bool vm_stores_parent(uint8_t kind) {
    return kind == OBJ_KIND_NORMAL || kind == OBJ_KIND_BOXED_STRING || kind == OBJ_KIND_BOXED_PRIMITIVE;
}

XJS_LOCAL JsVal vm_new_with_parent(VmIsolate *self, JsVal proto) {
    uint32_t oid = heap_new_object_with_proto(&self->heap, val_is_obj(proto) ? val_as_u32(proto) : NO_PROTO);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (proto == JS_NULL) {
        JsObjectAux *ax = heap_ensure_obj_aux(&self->heap, oid);
        if (ax) {
            ax->null_proto = 1;
        }
    } else if (!val_is_obj(proto) && vm_object_like(proto)) {
        vm_set_prototype(self, val_obj(oid), proto);
    }
    return val_obj(oid);
}

// A length getter can be shadowed or replaced on any typed-array
// prototype. The JIT sees this monotonic guard at each native entry.
static void vm_invalidate_typed_length(VmIsolate *self, JsVal obj, uint32_t key) {
    if (self->heap.typed_length_custom != 0 || self->typed_proto_obj == NO_PROTO) {
        return;
    }
    if (key != FREE_NONE && key != vm_intern_key_bytes(self, STR("length").ptr, 6)) {
        return;
    }
    if (val_is_typed(obj)) {
        self->heap.typed_length_custom = 1;
        return;
    }
    if (!val_is_obj(obj)) {
        return;
    }
    uint32_t oid = val_as_u32(obj);
    if (oid == self->typed_proto_obj) {
        self->heap.typed_length_custom = 1;
        return;
    }
    for (uint32_t i = 0; i < 15; i++) {
        if (typed_elements((uint8_t)i) && self->typed_kind_protos[checked_index(i, 15)] == oid) {
            self->heap.typed_length_custom = 1;
            return;
        }
    }
}

XJS_LOCAL bool vm_set_prototype(VmIsolate *self, JsVal obj, JsVal proto) {
    if (XJS_LIKELY(val_is_obj(obj) && val_is_obj(proto))) {
        uint32_t oid = val_as_u32(obj);
        uint32_t pid = val_as_u32(proto);
        if (XJS_LIKELY(oid < self->heap.objs_len && pid < self->heap.objs_len && oid != pid &&
                       oid != self->object_proto_obj)) {
            JsObject *o = &self->heap.objs[oid];
            const JsObject *po = &self->heap.objs[pid];
            if (XJS_LIKELY(o->shape_id == 0 && o->aux == NULL && (o->integrity | o->special_kind) == 0 &&
                           po->special_kind == OBJ_KIND_NORMAL && po->proto_obj == self->object_proto_obj)) {
                o->proto_obj = pid;
                return true;
            }
        }
    }
    if (proto != JS_NULL && !vm_object_like(proto)) {
        return false;
    }
    if (vm_is_proxy(self, obj)) {
        JsVal held = vm_proxy_enter(self, obj);
        if (held == JS_UNINIT_V) {
            return false;
        }
        uint64_t saved_held = held;
        uint64_t args[2] = {0};
        args[1] = proto;
        JsVal result = vm_proxy_call(self, obj, STR("setPrototypeOf"), args, 2);
        if (self->has_exception || self->heap.mem.oom) {
            vm_proxy_leave(self, saved_held);
            return false;
        }
        if (result == JS_UNINIT_V) {
            bool result2 = vm_set_prototype(self, args[0], proto);
            vm_proxy_leave(self, saved_held);
            return result2;
        }
        if (!vm_truthy(self, result)) {
            vm_proxy_leave(self, saved_held);
            return false;
        }
        if (!vm_is_extensible(self, args[0]) && !self->has_exception &&
            vm_prototype_of(self, args[0]) != proto && !self->has_exception) {
            vm_throw_type_error(self, STR("Proxy cannot change a fixed prototype"));
            vm_proxy_leave(self, saved_held);
            return false;
        }
        bool result3 = !self->has_exception;
        vm_proxy_leave(self, saved_held);
        return result3;
    }
    if (!vm_object_like(obj)) {
        return false;
    }
    if (vm_prototype_of(self, obj) == proto) {
        // Materialize the implicit Object.prototype link before installing
        // constructors. The VM's fast prototype walk reads the object id.
        if (val_is_obj(obj) && val_is_obj(proto) && self->heap.objs[val_as_u32(obj)].proto_obj == NO_PROTO) {
            self->heap.objs[val_as_u32(obj)].proto_obj = val_as_u32(proto);
        }
        return true;
    }
    if (!vm_is_extensible(self, obj) || obj == val_obj(self->object_proto_obj)) {
        return false;
    }
    JsVal parent = proto;
    for (uint32_t depth = 0; parent != JS_NULL; depth++) {
        if (parent == obj || depth >= 128) {
            return false;
        }
        if (vm_is_proxy(self, parent)) {
            break;
        }
        parent = vm_prototype_of(self, parent);
    }
    vm_invalidate_typed_length(self, obj, FREE_NONE);
    uint32_t pid = val_is_obj(proto) ? val_as_u32(proto) : NO_PROTO;
    if (val_is_obj(obj)) {
        uint32_t oid = val_as_u32(obj);
        if (oid >= self->heap.objs_len) {
            return false;
        }
        if (proto == JS_NULL || pid == NO_PROTO || self->heap.objs[oid].aux != NULL) {
            JsObjectAux *ax = heap_ensure_obj_aux(&self->heap, oid);
            if (ax) {
                ax->null_proto = proto == JS_NULL ? 1 : 0;
                if (vm_stores_parent(self->heap.objs[oid].special_kind)) {
                    ax->aux_val2 = (pid == NO_PROTO && proto != JS_NULL) ? proto : JS_UNDEFINED;
                }
            }
        }
        if (pid == NO_PROTO && proto != JS_NULL) {
            pid = vm_property_object(self, proto, true);
        }
        self->heap.objs[oid].proto_obj = pid;
        return !self->heap.mem.oom;
    }
    if (val_is_promise(obj) || val_is_typed(obj)) {
        uint32_t po = vm_property_object(self, obj, true);
        return !self->heap.mem.oom && vm_set_prototype(self, val_obj(po), proto);
    }
    if (val_is_arr(obj)) {
        uint32_t props = vm_property_object(self, obj, true);
        if (props >= self->heap.objs_len || self->heap.mem.oom) {
            return false;
        }
        {
            JsObjectAux *ax = heap_ensure_obj_aux(&self->heap, props);
            if (ax) {
                ax->aux_val2 = proto;
            }
        }
        self->heap.arrs[val_as_u32(obj)].indexed_props = 1;
        return !self->heap.mem.oom;
    }
    if (val_is_class(obj)) {
        uint32_t cid = val_as_u32(obj) & ~FUNC_CLASS_BIT;
        if (cid < self->heap.classes_len) {
            uint32_t so = self->heap.classes[cid].static_obj;
            {
                JsObjectAux *ax = heap_ensure_obj_aux(&self->heap, so);
                if (ax) {
                    ax->aux_val2 = proto;
                }
            }
            if (val_is_class(proto)) {
                uint32_t pcid = val_as_u32(proto) & ~FUNC_CLASS_BIT;
                if (pcid < self->heap.classes_len) {
                    self->heap.objs[so].proto_obj = self->heap.classes[pcid].static_obj;
                    return true;
                }
            } else if (val_is_func(proto)) {
                uint32_t ppo = vm_property_object(self, proto, true);
                if (ppo != NO_PROTO) {
                    self->heap.objs[so].proto_obj = ppo;
                    return true;
                }
            }
            self->heap.objs[so].proto_obj = pid;
            return true;
        }
    }
    if (val_is_func(obj)) {
        uint32_t po = vm_property_object(self, obj, true);
        if (po != NO_PROTO && po < self->heap.objs_len) {
            {
                JsObjectAux *ax = heap_ensure_obj_aux(&self->heap, po);
                if (ax) {
                    ax->aux_val2 = proto;
                }
            }
            if (val_is_class(proto)) {
                uint32_t pcid = val_as_u32(proto) & ~FUNC_CLASS_BIT;
                if (pcid < self->heap.classes_len) {
                    self->heap.objs[po].proto_obj = self->heap.classes[pcid].static_obj;
                    return true;
                }
            } else if (val_is_func(proto)) {
                uint32_t ppo = vm_property_object(self, proto, true);
                if (ppo != NO_PROTO) {
                    self->heap.objs[po].proto_obj = ppo;
                    return true;
                }
            }
            self->heap.objs[po].proto_obj = pid;
            return true;
        }
    }
    return false;
}

XJS_LOCAL JsVal vm_prototype_of(VmIsolate *self, JsVal obj) {
    if (vm_is_proxy(self, obj)) {
        JsVal held = vm_proxy_enter(self, obj);
        if (held == JS_UNINIT_V) {
            return JS_NULL;
        }
        uint64_t saved_held = held;
        JsVal target = JS_UNDEFINED;
        JsVal result = vm_proxy_call(self, obj, STR("getPrototypeOf"), &target, 1);
        if (self->has_exception || self->heap.mem.oom) {
            vm_proxy_leave(self, saved_held);
            return JS_NULL;
        }
        if (result == JS_UNINIT_V) {
            uint64_t result2 = vm_prototype_of(self, target);
            vm_proxy_leave(self, saved_held);
            return result2;
        }
        if (result != JS_NULL && !vm_object_like(result)) {
            vm_throw_type_error(self, STR("Proxy prototype must be an object or null"));
            vm_proxy_leave(self, saved_held);
            return JS_NULL;
        }
        heap_pin_val(&self->heap, result);
        uint64_t saved_result = result;
        if (!vm_is_extensible(self, target) && !self->has_exception &&
            vm_prototype_of(self, target) != result && !self->has_exception) {
            vm_throw_type_error(self, STR("Proxy cannot report a different prototype"));
        }
        uint64_t result3 = result;
        heap_unpin_val(&self->heap, saved_result);
        vm_proxy_leave(self, saved_held);
        return result3;
    }
    if (val_is_num(obj) && self->number_proto_obj != NO_PROTO) {
        return val_obj(self->number_proto_obj);
    }
    if (val_is_str(obj) && self->string_proto_obj != NO_PROTO) {
        return val_obj(self->string_proto_obj);
    }
    if ((obj == JS_TRUE || obj == JS_FALSE) && self->boolean_proto_obj != NO_PROTO) {
        return val_obj(self->boolean_proto_obj);
    }
    if (val_is_bigint(obj) && self->bigint_proto_obj != NO_PROTO) {
        return val_obj(self->bigint_proto_obj);
    }
    if (val_is_symbol(obj) && self->symbol_proto_obj != NO_PROTO) {
        return val_obj(self->symbol_proto_obj);
    }
    if (val_is_obj(obj)) {
        uint32_t oid = val_as_u32(obj);
        if (oid < self->heap.objs_len) {
            {
                JsObjectAux *ax = self->heap.objs[oid].aux;
                if (ax) {
                    if (ax->null_proto != 0) {
                        return JS_NULL;
                    }
                    if (vm_stores_parent(self->heap.objs[oid].special_kind) && ax->aux_val2 != JS_UNDEFINED) {
                        return ax->aux_val2;
                    }
                }
            }
            uint32_t p = self->heap.objs[oid].proto_obj;
            return p != NO_PROTO ? val_obj(p)
                                 : ((self->object_proto_obj != NO_PROTO && oid != self->object_proto_obj)
                                        ? val_obj(self->object_proto_obj)
                                        : JS_NULL);
        }
    } else if (val_is_arr(obj)) {
        uint32_t props = self->heap.arrs[val_as_u32(obj)].prop_obj;
        if (props < self->heap.objs_len && self->heap.objs[props].aux != NULL &&
            self->heap.objs[props].aux->aux_val2 != JS_UNDEFINED) {
            return self->heap.objs[props].aux->aux_val2;
        }
        if (self->array_proto_obj == NO_PROTO) {
            return JS_NULL;
        }
        if (self->heap.arrs[val_as_u32(obj)].arguments_object != 0) {
            return val_obj(self->object_proto_obj);
        }
        return val_obj(self->array_proto_obj);
    } else if (val_is_class(obj)) {
        uint32_t cid = val_as_u32(obj) & ~FUNC_CLASS_BIT;
        if (cid < self->heap.classes_len) {
            uint32_t so = self->heap.classes[cid].static_obj;
            if (so < self->heap.objs_len && self->heap.objs[so].aux != NULL &&
                self->heap.objs[so].aux->aux_val2 != JS_UNDEFINED) {
                return self->heap.objs[so].aux->aux_val2;
            }
            uint32_t pcid = self->heap.classes[cid].parent_class;
            if (pcid != NO_CLASS && pcid < self->heap.classes_len) {
                return val_class(pcid);
            }
        }
        return self->function_proto_obj != NO_PROTO ? val_obj(self->function_proto_obj) : JS_NULL;
    } else if (val_is_func(obj)) {
        uint32_t po = heap_func_prop_obj(&self->heap, obj, false, self->function_proto_obj);
        if (po != NO_PROTO && po < self->heap.objs_len) {
            if (self->heap.objs[po].aux != NULL && self->heap.objs[po].aux->aux_val2 != JS_UNDEFINED) {
                return self->heap.objs[po].aux->aux_val2;
            }
            if (self->heap.objs[po].proto_obj != NO_PROTO) {
                return val_obj(self->heap.objs[po].proto_obj);
            }
        }
        uint32_t parent = vm_function_parent(self, obj);
        return parent != NO_PROTO ? val_obj(parent) : JS_NULL;
    } else if (val_is_typed(obj)) {
        uint32_t props = vm_property_object(self, obj, false);
        if (props != NO_PROTO) {
            return vm_prototype_of(self, val_obj(props));
        }
        uint32_t proto = vm_typed_prototype(self, self->heap.typeds[val_as_u32(obj)].kind);
        return proto != NO_PROTO ? val_obj(proto) : JS_NULL;
    } else if (val_is_promise(obj)) {
        uint32_t props = vm_property_object(self, obj, false);
        if (props != NO_PROTO) {
            return vm_prototype_of(self, val_obj(props));
        }
        if (self->promise_proto_obj != NO_PROTO) {
            return val_obj(self->promise_proto_obj);
        }
    }
    return JS_NULL;
}

XJS_LOCAL bool vm_reflect_set(VmIsolate *self, JsVal target, uint32_t atom, JsVal value, JsVal receiver) {
    JsVal cur = target;
    JsPropDesc desc = {.flags = 7};
    JsVal previous = JS_UNDEFINED;
    for (uint32_t depth = 0; cur != JS_NULL && depth < 128; depth++) {
        if (val_is_typed(cur) && typed_elements(self->heap.typeds[val_as_u32(cur)].kind)) {
            uint32_t index = vm_index_atom(self, atom);
            if (index != UTF_END || vm_invalid_typed_index(self, atom)) {
                if ((self->heap.typeds[val_as_u32(cur)].flags & BUF_IMMUTABLE) != 0) {
                    return false;
                }
                if (cur == receiver) {
                    return vm_typed_write(self, val_as_u32(cur), index, value);
                }
                if (index >= self->heap.typeds[val_as_u32(cur)].len) {
                    return true;
                }
                break;
            }
        }
        if (vm_module_namespace(self, cur)) {
            return false;
        }
        if (vm_is_proxy(self, cur)) {
            return vm_proxy_set(self, cur, atom, value, receiver);
        }
        {
            const HostClassEntry *ex = vm_exotic_entry(self, cur);
            if (ex != NULL && ex->exotic != NULL &&
                (ex->exotic->exotic_set_ext != NULL || ex->exotic->exotic_set != NULL)) {
                JsVal kv = vm_key_atom_to_val(self, atom);
                int sr = ex->exotic->exotic_set_ext != NULL
                             ? ex->exotic->exotic_set_ext(self->host_vm, ex->opaque, cur, kv, value, receiver, false)
                             : (ex->exotic->exotic_set(self->host_vm, ex->opaque, cur, kv, value) ? 1 : -1);
                if (self->has_exception) {
                    return false;
                }
                if (sr >= 0) {
                    return sr != 0;
                }
            }
        }
        uint32_t oid = vm_property_object(self, cur, false);
        if (vm_read_own_descriptor(self, cur, oid, atom, &desc, &previous)) {
            if ((desc.flags & PROP_ACCESSOR) != 0) {
                if (desc.setter == JS_UNDEFINED) {
                    return false;
                }
                vm_call_value_at(self, desc.setter, receiver, &value, 1, self->reg_sp + 8, JS_UNDEFINED);
                return !self->has_exception;
            }
            if ((desc.flags & PROP_WRITABLE) == 0) {
                return false;
            }
            break;
        }
        cur = vm_prototype_of(self, cur);
    }
    if (!vm_object_like(receiver)) {
        return false;
    }
    if (val_is_typed(receiver) && typed_elements(self->heap.typeds[val_as_u32(receiver)].kind)) {
        uint32_t index = vm_index_atom(self, atom);
        if (index != UTF_END) {
            return index < self->heap.typeds[val_as_u32(receiver)].len &&
                   vm_typed_write(self, val_as_u32(receiver), index, value);
        }
        if (vm_invalid_typed_index(self, atom)) {
            return false;
        }
    }
    uint32_t oid = vm_property_object(self, receiver, true);
    if (oid >= self->heap.objs_len || self->heap.mem.oom) {
        return false;
    }
    bool exists = vm_read_own_descriptor(self, receiver, oid, atom, &desc, &previous);
    if (self->has_exception || self->heap.mem.oom) {
        return false;
    }
    if (exists && (desc.flags & (PROP_WRITABLE | PROP_ACCESSOR)) != PROP_WRITABLE) {
        return false;
    }
    if (vm_is_proxy(self, receiver)) {
        uint64_t v[6] = {0};
        v[0] = JS_TRUE;
        v[1] = JS_TRUE;
        v[2] = value;
        v[3] = JS_TRUE;
        v[4] = JS_UNDEFINED;
        v[5] = JS_UNDEFINED;
        return vm_proxy_define(self, receiver, atom, exists ? 4 : 15, v);
    }
    if (vm_exotic_entry(self, receiver) != NULL) {
        uint64_t v[6] = {JS_TRUE, JS_TRUE, value, JS_TRUE, JS_UNDEFINED, JS_UNDEFINED};
        return vm_define_fields(self, receiver, atom, exists ? 4 : 15, v, true) == JS_TRUE;
    }
    if (!exists && self->heap.objs[oid].integrity != INTEGRITY_OPEN) {
        return false;
    }
    if (val_is_arr(receiver)) {
        uint32_t aid = val_as_u32(receiver);
        if (atom == vm_intern_key_bytes(self, STR("length").ptr, 6)) {
            return vm_set_array_length(self, aid, value);
        }
        uint32_t index = vm_index_atom(self, atom);
        if (index != UTF_END) {
            if (self->heap.arrs[aid].fixed_length != 0 && index >= self->heap.arrs[aid].len) {
                return false;
            }
            heap_arr_set(&self->heap, aid, index, value);
            return !self->heap.mem.oom;
        }
    }
    if (heap_store_data_slot(&self->heap, oid, atom, value) < 0) {
        return false;
    }
    vm_sync_global_property(self, oid, atom, value);
    return true;
}

XJS_LOCAL bool vm_is_proxy(VmIsolate *self, JsVal obj) {
    return xjs_runtime_only() == 0 && val_is_obj(obj) &&
           self->heap.objs[val_as_u32(obj)].special_kind == OBJ_KIND_PROXY;
}

// A trap may revoke its own proxy. Keep the captured target alive
// through fallback dispatch and any further traps required by invariants.
static JsVal vm_proxy_enter(VmIsolate *self, JsVal obj) {
    if (self->proxy_depth >= 96) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Proxy nesting limit"));
        self->has_exception = true;
        return JS_UNINIT_V;
    }
    JsObject *p = &self->heap.objs[val_as_u32(obj)];
    if (p->aux == NULL || p->aux->aux_val1 == JS_NULL) {
        vm_throw_type_error(self, STR("Revoked proxy"));
        return JS_UNINIT_V;
    }
    JsVal target = p->aux->aux_val0;
    heap_pin_val(&self->heap, target);
    self->proxy_depth += 1;
    return target;
}

static void vm_proxy_leave(VmIsolate *self, JsVal target) {
    heap_unpin_val(&self->heap, target);
    self->proxy_depth -= 1;
}

// The first argument is also the fallback target. The internal empty
// value distinguishes a missing trap from a trap returning undefined.
static JsVal vm_proxy_call(VmIsolate *self, JsVal obj, StrView name, JsVal *args, uint8_t argc) {
    JsObject *proxy = &self->heap.objs[val_as_u32(obj)];
    args[0] = proxy->aux->aux_val0;
    JsVal handler = proxy->aux->aux_val1;
    uint32_t base = self->reg_sp;
    if (base + (uint32_t)argc + 16 >= self->reg_cap) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    for (uint8_t i = 0; i < argc; i++) {
        self->regs[self->reg_sp] = args[i];
        self->reg_sp += 1;
    }
    self->regs[self->reg_sp] = handler;
    self->reg_sp += 1;
    uint32_t key = vm_intern_key_bytes(self, name.ptr, (uint32_t)name.len);
    JsVal trap = vm_get_prop_full(self, handler, key, self->reg_sp + 8);
    JsVal result = JS_UNINIT_V;
    if (!self->has_exception && !self->heap.mem.oom && trap != JS_NULL && trap != JS_UNDEFINED) {
        if (!vm_callable(self, trap)) {
            vm_throw_type_error(self, STR("Proxy trap is not callable"));
        } else {
            result = vm_call_value_at(self, trap, handler, args, argc, self->reg_sp + 8, JS_UNDEFINED);
        }
    }
    self->reg_sp = base;
    return result;
}

static void vm_revoke_proxy(VmIsolate *self, uint32_t oid) {
    {
        JsObjectAux *ax = self->heap.objs[oid].aux;
        if (ax) {
            JsVal proxy = ax->aux_val0;
            ax->aux_val0 = JS_NULL;
            if (vm_is_proxy(self, proxy)) {
                JsObjectAux *state = self->heap.objs[val_as_u32(proxy)].aux;
                if (state) {
                    state->aux_val0 = JS_NULL;
                    state->aux_val1 = JS_NULL;
                }
            }
        }
    }
}

XJS_LOCAL bool vm_is_array(VmIsolate *self, JsVal obj) {
    while (vm_is_proxy(self, obj)) {
        JsObject *p = &self->heap.objs[val_as_u32(obj)];
        if (p->aux == NULL || p->aux->aux_val1 == JS_NULL) {
            vm_throw_type_error(self, STR("Revoked proxy"));
            return false;
        }
        obj = p->aux->aux_val0;
    }
    if (val_is_obj(obj) && val_as_u32(obj) == self->array_proto_obj) {
        return true;
    }
    return val_is_arr(obj) && self->heap.arrs[val_as_u32(obj)].arguments_object == 0;
}

static JsVal vm_proxy_invoke(VmIsolate *self, JsVal obj, JsVal receiver, const JsVal *argv, uint8_t argc,
                             uint32_t base, bool construct) {
    JsVal held = vm_proxy_enter(self, obj);
    if (held == JS_UNINIT_V) {
        return JS_UNDEFINED;
    }
    uint64_t saved_held = held;
    if (!vm_callable(self, obj)) {
        vm_throw_type_error(self, STR("Proxy target is not callable"));
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    uint32_t aid = heap_new_array(&self->heap, (uint32_t)argc);
    if (self->heap.mem.oom) {
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    for (uint32_t i = 0; i < argc; i++) {
        heap_arr_push(&self->heap, aid, argv[i]);
    }
    uint64_t args[3] = {0};
    args[1] = construct ? val_arr(aid) : receiver;
    args[2] = construct ? receiver : val_arr(aid);
    JsVal out = vm_proxy_call(self, obj, construct ? STR("construct") : STR("apply"), args, 3);
    if (self->has_exception || self->heap.mem.oom) {
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    if (out == JS_UNINIT_V) {
        if (construct) {
            uint64_t result = vm_construct_value_at(self, args[0], argv, argc, base, receiver);
            vm_proxy_leave(self, saved_held);
            return result;
        }
        uint64_t result2 = vm_call_value_at(self, args[0], receiver, argv, argc, base, JS_UNDEFINED);
        vm_proxy_leave(self, saved_held);
        return result2;
    }
    if (construct && !vm_object_like(out)) {
        vm_throw_type_error(self, STR("Proxy construct must return an object"));
    }
    uint64_t result3 = out;
    vm_proxy_leave(self, saved_held);
    return result3;
}

static bool vm_proxy_test(VmIsolate *self, JsVal obj, uint32_t atom, bool remove) {
    JsVal held = vm_proxy_enter(self, obj);
    if (held == JS_UNINIT_V) {
        return false;
    }
    uint64_t saved_held = held;
    uint64_t args[2] = {0};
    args[1] = vm_key_atom_to_val(self, atom);
    JsVal result = vm_proxy_call(self, obj, remove ? STR("deleteProperty") : STR("has"), args, 2);
    if (self->has_exception || self->heap.mem.oom) {
        vm_proxy_leave(self, saved_held);
        return false;
    }
    JsVal target = args[0];
    if (result == JS_UNINIT_V) {
        bool result2 = remove ? vm_delete_property(self, target, atom) : vm_has_property(self, target, atom);
        vm_proxy_leave(self, saved_held);
        return result2;
    }
    bool answer = vm_truthy(self, result);
    // Both traps must respect a non-configurable property and the
    // existing keys of a non-extensible target.
    if (answer == remove) {
        JsPropDesc desc = {.flags = 7};
        JsVal data = JS_UNDEFINED;
        if (vm_read_own_descriptor(self, target, vm_property_object(self, target, false), atom, &desc, &data) &&
            ((desc.flags & PROP_CONFIGURABLE) == 0 || !vm_is_extensible(self, target)) &&
            !self->has_exception) {
            vm_throw_type_error(self, STR("Proxy cannot hide a fixed property"));
            vm_proxy_leave(self, saved_held);
            return false;
        }
    }
    bool result3 = answer;
    vm_proxy_leave(self, saved_held);
    return result3;
}

static bool vm_proxy_extensible(VmIsolate *self, JsVal obj, bool prevent) {
    JsVal held = vm_proxy_enter(self, obj);
    if (held == JS_UNINIT_V) {
        return false;
    }
    uint64_t saved_held = held;
    JsVal target = JS_UNDEFINED;
    JsVal result =
        vm_proxy_call(self, obj, prevent ? STR("preventExtensions") : STR("isExtensible"), &target, 1);
    if (self->has_exception || self->heap.mem.oom) {
        vm_proxy_leave(self, saved_held);
        return false;
    }
    if (result == JS_UNINIT_V) {
        if (!prevent) {
            bool result2 = vm_is_extensible(self, target);
            vm_proxy_leave(self, saved_held);
            return result2;
        }
        bool result3 = vm_prevent_extensions(self, target);
        vm_proxy_leave(self, saved_held);
        return result3;
    }
    bool answer = vm_truthy(self, result);
    if (prevent && !answer) {
        vm_proxy_leave(self, saved_held);
        return false;
    }
    bool actual = vm_is_extensible(self, target);
    if (!self->has_exception && (prevent ? actual : actual != answer)) {
        vm_throw_type_error(self, STR("Inconsistent proxy extensibility"));
        vm_proxy_leave(self, saved_held);
        return false;
    }
    bool result4 = answer;
    vm_proxy_leave(self, saved_held);
    return result4;
}

XJS_LOCAL bool vm_prevent_extensions(VmIsolate *self, JsVal obj) {
    if (vm_is_proxy(self, obj)) {
        return vm_proxy_extensible(self, obj, true);
    }
    {
        const HostClassEntry *ex = vm_exotic_entry(self, obj);
        if (ex != NULL && ex->exotic != NULL && ex->exotic->exotic_prevent != NULL) {
            int pr = ex->exotic->exotic_prevent(self->host_vm, ex->opaque, obj);
            if (self->has_exception) {
                return false;
            }
            if (pr == 0) {
                return false;
            }
            if (pr > 0) {
                uint32_t eoid = val_as_u32(obj);
                if (self->heap.objs[eoid].integrity == INTEGRITY_OPEN) {
                    self->heap.objs[eoid].integrity = INTEGRITY_FIXED;
                }
                return true;
            }
        }
    }
    vm_restrict_object(self, obj, false, false);
    return !self->has_exception && !self->heap.mem.oom;
}

XJS_LOCAL bool vm_delete_property(VmIsolate *self, JsVal obj, uint32_t atom) {
    vm_invalidate_typed_length(self, obj, atom);
    if (vm_is_proxy(self, obj)) {
        return vm_proxy_test(self, obj, atom, true);
    }
    if (val_is_obj(obj) && heap_obj_has_own_prop(&self->heap, val_as_u32(obj), atom)) {
        if (vm_string_index(self, obj, atom) != UTF_END) {
            return false;
        }
        bool ok = heap_obj_delete_prop(&self->heap, val_as_u32(obj), atom);
        if (ok) {
            vm_sync_global_property(self, val_as_u32(obj), atom, JS_UNDEFINED);
        }
        return ok;
    }
    {
        const HostClassEntry *ex = vm_exotic_entry(self, obj);
        if (ex != NULL && ex->exotic != NULL && ex->exotic->exotic_del != NULL) {
            int dr = ex->exotic->exotic_del(self->host_vm, ex->opaque, obj, vm_key_atom_to_val(self, atom));
            if (self->has_exception) {
                return false;
            }
            if (dr >= 0) {
                return dr != 0;
            }
        }
    }
    if (val_is_obj(obj)) {
        if (vm_string_index(self, obj, atom) != UTF_END) {
            return false;
        }
        bool ok = heap_obj_delete_prop(&self->heap, val_as_u32(obj), atom);
        if (ok) {
            vm_sync_global_property(self, val_as_u32(obj), atom, JS_UNDEFINED);
        }
        return ok;
    }
    if (val_is_arr(obj)) {
        return vm_delete_array_prop(self, val_as_u32(obj), atom);
    }
    if (val_is_promise(obj)) {
        uint32_t props = vm_property_object(self, obj, false);
        return props == NO_PROTO || heap_obj_delete_prop(&self->heap, props, atom);
    }
    if (val_is_func(obj)) {
        return heap_obj_delete_prop(&self->heap, vm_function_props(self, obj, atom, false), atom);
    }
    if (val_is_typed(obj)) {
        uint32_t index = vm_index_atom(self, atom);
        if (typed_elements(self->heap.typeds[val_as_u32(obj)].kind) && index != UTF_END) {
            return index >= self->heap.typeds[val_as_u32(obj)].len;
        }
        uint32_t props = vm_property_object(self, obj, false);
        return props == NO_PROTO || heap_obj_delete_prop(&self->heap, props, atom);
    }
    if (obj == JS_NULL || obj == JS_UNDEFINED) {
        vm_throw_type_error(self, STR("Cannot delete property"));
        return false;
    }
    if (val_is_str(obj)) {
        return !vm_has_own(self, obj, vm_key_atom_to_val(self, atom));
    }
    return true;
}

static bool vm_proxy_fast_trap(VmIsolate *self, JsVal handler, uint32_t trap_atom, JsVal *out_trap) {
    if (!self->stdlib_fast_ready || trap_atom == FREE_NONE || !val_is_obj(handler) ||
        self->object_proto_obj >= self->heap.objs_len ||
        self->heap.objs[self->object_proto_obj].shape_id != self->stdlib_obj_proto_shape) {
        return false;
    }
    uint32_t cur = val_as_u32(handler);
    for (uint32_t depth = 0; depth < 6 && cur < self->heap.objs_len; depth++) {
        if (cur == self->object_proto_obj) {
            const JsObject *op = &self->heap.objs[cur];
            if (op->aux != NULL && op->aux->null_proto != 0) {
                *out_trap = JS_UNDEFINED;
                return true;
            }
            return false;
        }
        const JsObject *co = &self->heap.objs[cur];
        if (co->special_kind != OBJ_KIND_NORMAL || !vm_can_read_slot(self, cur, trap_atom, NULL)) {
            return false;
        }
        int32_t slot = heap_shape_lookup(&self->heap, co->shape_id, trap_atom);
        if (slot >= 0) {
            *out_trap = heap_obj_read_slot(co, (uint16_t)slot);
            return true;
        }
        if (co->aux != NULL && co->aux->null_proto != 0) {
            *out_trap = JS_UNDEFINED;
            return true;
        }
        cur = co->proto_obj != NO_PROTO ? co->proto_obj : self->object_proto_obj;
    }
    return false;
}

static bool vm_proxy_set(VmIsolate *self, JsVal obj, uint32_t atom, JsVal value, JsVal receiver) {
    if (XJS_UNLIKELY(self->proxy_depth >= 96)) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Proxy nesting limit"));
        self->has_exception = true;
        return false;
    }
    JsObject *p = &self->heap.objs[val_as_u32(obj)];
    if (XJS_UNLIKELY(p->aux == NULL || p->aux->aux_val1 == JS_NULL)) {
        vm_throw_type_error(self, STR("Revoked proxy"));
        return false;
    }
    uint32_t saved_sp = self->reg_sp;
    if (XJS_UNLIKELY(saved_sp + 24u >= self->reg_cap)) {
        self->has_error = true;
        return false;
    }
    JsVal target = p->aux->aux_val0;
    JsVal handler = p->aux->aux_val1;
    JsVal *rargs = &self->regs[saved_sp];
    rargs[0] = target;
    rargs[2] = value;
    rargs[3] = receiver;
    rargs[4] = handler;
    self->reg_sp = saved_sp + 5u;
    rargs[1] = vm_key_atom_to_val(self, atom);
    if (XJS_UNLIKELY(self->heap.mem.oom)) {
        self->reg_sp = saved_sp;
        return false;
    }
    self->proxy_depth += 1;
    JsVal trap = JS_UNDEFINED;
    if (!vm_proxy_fast_trap(self, handler, self->stdlib_atom_set, &trap)) {
        uint32_t key = self->stdlib_atom_set != FREE_NONE
                           ? self->stdlib_atom_set
                           : (self->stdlib_atom_set = vm_intern_key_bytes(self, STR("set").ptr, 3));
        trap = vm_get_prop_full(self, handler, key, saved_sp + 12u);
    }
    JsVal result = JS_UNINIT_V;
    if (!self->has_exception && !self->heap.mem.oom && trap != JS_NULL && trap != JS_UNDEFINED) {
        if (XJS_UNLIKELY(!vm_callable(self, trap))) {
            vm_throw_type_error(self, STR("Proxy trap is not callable"));
        } else {
            JsVal cargs[4] = {rargs[0], rargs[1], rargs[2], rargs[3]};
            result = vm_call_value_at(self, trap, handler, cargs, 4, saved_sp + 12u, JS_UNDEFINED);
        }
    }
    if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom)) {
        self->proxy_depth -= 1;
        self->reg_sp = saved_sp;
        return false;
    }
    target = self->regs[saved_sp];
    if (result == JS_UNINIT_V) {
        bool result2 = vm_reflect_set(self, target, atom, value, receiver);
        self->proxy_depth -= 1;
        self->reg_sp = saved_sp;
        return result2;
    }
    if (!vm_truthy(self, result)) {
        self->proxy_depth -= 1;
        self->reg_sp = saved_sp;
        return false;
    }
    if (val_is_obj(target)) {
        const JsObject *to = &self->heap.objs[val_as_u32(target)];
        if (XJS_LIKELY(to->aux == NULL && to->integrity == INTEGRITY_OPEN &&
                       to->special_kind == OBJ_KIND_NORMAL)) {
            self->proxy_depth -= 1;
            self->reg_sp = saved_sp;
            return !self->has_exception;
        }
    }
    JsPropDesc own = {.flags = 7};
    JsVal prior = JS_UNDEFINED;
    if (vm_read_own_descriptor(self, target, vm_property_object(self, target, false), atom, &own, &prior) &&
        (own.flags & PROP_CONFIGURABLE) == 0) {
        bool ok = (own.flags & PROP_ACCESSOR) != 0
                      ? own.setter != JS_UNDEFINED
                      : ((own.flags & PROP_WRITABLE) != 0 || vm_same_value(self, value, prior));
        if (!ok) {
            vm_throw_type_error(self, STR("Proxy set violates a fixed property"));
            self->proxy_depth -= 1;
            self->reg_sp = saved_sp;
            return false;
        }
    }
    bool result3 = !self->has_exception;
    self->proxy_depth -= 1;
    self->reg_sp = saved_sp;
    return result3;
}

static JsVal vm_descriptor_object(VmIsolate *self, uint32_t present, JsVal *v) {
    uint32_t oid = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if ((present & 4u) != 0) {
        heap_obj_set_prop_direct(&self->heap, oid, vm_intern_key_bytes(self, STR("value").ptr, 5), v[2]);
    }
    if ((present & 8u) != 0) {
        heap_obj_set_prop_direct(&self->heap, oid, vm_intern_key_bytes(self, STR("writable").ptr, 8),
                                 val_bool(vm_truthy(self, v[3])));
    }
    if ((present & 16u) != 0) {
        heap_obj_set_prop_direct(&self->heap, oid, vm_intern_key_bytes(self, STR("get").ptr, 3), v[4]);
    }
    if ((present & 32u) != 0) {
        heap_obj_set_prop_direct(&self->heap, oid, vm_intern_key_bytes(self, STR("set").ptr, 3), v[5]);
    }
    if ((present & 1u) != 0) {
        heap_obj_set_prop_direct(&self->heap, oid, vm_intern_key_bytes(self, STR("enumerable").ptr, 10),
                                 val_bool(vm_truthy(self, v[0])));
    }
    if ((present & 2u) != 0) {
        heap_obj_set_prop_direct(&self->heap, oid, vm_intern_key_bytes(self, STR("configurable").ptr, 12),
                                 val_bool(vm_truthy(self, v[1])));
    }
    return val_obj(oid);
}

static bool vm_proxy_define(VmIsolate *self, JsVal obj, uint32_t atom, uint32_t present, JsVal *v) {
    if (self->proxy_depth < 96) {
        JsObject *p = &self->heap.objs[val_as_u32(obj)];
        if (p->aux != NULL && p->aux->aux_val1 != JS_NULL) {
            JsVal trap = JS_UNDEFINED;
            if (vm_proxy_fast_trap(self, p->aux->aux_val1, self->stdlib_atom_define_prop, &trap) &&
                (trap == JS_UNDEFINED || trap == JS_NULL)) {
                JsVal target = p->aux->aux_val0;
                if (val_is_obj(target) && (present == 4u || present == 15u)) {
                    uint32_t toid = val_as_u32(target);
                    JsObject *to = &self->heap.objs[toid];
                    if (to->aux == NULL && to->special_kind == OBJ_KIND_NORMAL &&
                        to->integrity == INTEGRITY_OPEN &&
                        (present == 4u ||
                         (vm_truthy(self, v[0]) && vm_truthy(self, v[1]) && vm_truthy(self, v[3])))) {
                        int32_t slot = heap_shape_lookup(&self->heap, to->shape_id, atom);
                        if (slot >= 0) {
                            heap_obj_write_slot(&self->heap, to, (uint16_t)slot, v[2]);
                        } else {
                            heap_obj_set_prop_direct(&self->heap, toid, atom, v[2]);
                        }
                        vm_sync_global_property(self, toid, atom, v[2]);
                        return !self->heap.mem.oom;
                    }
                }
                self->proxy_depth += 1;
                bool ok_def = vm_define_fields(self, target, atom, present, v, true) == JS_TRUE;
                self->proxy_depth -= 1;
                return ok_def;
            }
        }
    }
    JsVal held = vm_proxy_enter(self, obj);
    if (held == JS_UNINIT_V) {
        return false;
    }
    uint64_t saved_held = held;
    uint64_t args[3] = {0};
    args[1] = vm_key_atom_to_val(self, atom);
    args[2] = vm_descriptor_object(self, present, v);
    if (self->heap.mem.oom) {
        vm_proxy_leave(self, saved_held);
        return false;
    }
    JsVal result = vm_proxy_call(self, obj, STR("defineProperty"), args, 3);
    if (self->has_exception || self->heap.mem.oom) {
        vm_proxy_leave(self, saved_held);
        return false;
    }
    JsVal target = args[0];
    if (result == JS_UNINIT_V) {
        bool result2 = vm_define_fields(self, target, atom, present, v, true) == JS_TRUE;
        vm_proxy_leave(self, saved_held);
        return result2;
    }
    if (!vm_truthy(self, result)) {
        vm_proxy_leave(self, saved_held);
        return false;
    }
    JsPropDesc old = {.flags = 7};
    JsVal prior = JS_UNDEFINED;
    bool exists =
        vm_read_own_descriptor(self, target, vm_property_object(self, target, false), atom, &old, &prior);
    if (self->has_exception || self->heap.mem.oom) {
        vm_proxy_leave(self, saved_held);
        return false;
    }
    heap_pin_val(&self->heap, prior);
    heap_pin_val(&self->heap, old.getter);
    heap_pin_val(&self->heap, old.setter);
    uint64_t saved_prior = prior;
    uint64_t saved_getter = old.getter;
    uint64_t saved_setter = old.setter;
    bool extensible = vm_is_extensible(self, target);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_setter);
        heap_unpin_val(&self->heap, saved_getter);
        heap_unpin_val(&self->heap, saved_prior);
        vm_proxy_leave(self, saved_held);
        return false;
    }
    bool fixed = exists && (old.flags & PROP_CONFIGURABLE) == 0;
    bool ok = (exists || extensible) && ((present & 2u) == 0 || vm_truthy(self, v[1]) == !fixed);
    if (fixed) {
        if ((present & 1u) != 0 && vm_truthy(self, v[0]) != ((old.flags & PROP_ENUMERABLE) != 0)) {
            ok = false;
        }
        if ((old.flags & PROP_ACCESSOR) != 0) {
            if ((present & 12u) != 0 || ((present & 16u) != 0 && v[4] != old.getter) ||
                ((present & 32u) != 0 && v[5] != old.setter)) {
                ok = false;
            }
        } else {
            bool writable = (old.flags & PROP_WRITABLE) != 0;
            if ((present & 48u) != 0 || ((present & 8u) != 0 && vm_truthy(self, v[3]) != writable) ||
                (!writable && (present & 4u) != 0 && !vm_same_value(self, prior, v[2]))) {
                ok = false;
            }
        }
    }
    if (!ok) {
        vm_throw_type_error(self, STR("Incompatible proxy definition"));
    }
    bool result3 = ok;
    heap_unpin_val(&self->heap, saved_setter);
    heap_unpin_val(&self->heap, saved_getter);
    heap_unpin_val(&self->heap, saved_prior);
    vm_proxy_leave(self, saved_held);
    return result3;
}

static JsVal vm_proxy_get(VmIsolate *self, JsVal obj, JsVal recv, uint32_t atom, uint32_t scratch) {
    if (XJS_UNLIKELY(self->proxy_depth >= 96)) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Proxy nesting limit"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    JsObject *p = &self->heap.objs[val_as_u32(obj)];
    if (XJS_UNLIKELY(p->aux == NULL || p->aux->aux_val1 == JS_NULL)) {
        vm_throw_type_error(self, STR("Revoked proxy"));
        return JS_UNDEFINED;
    }
    uint32_t saved_sp = self->reg_sp;
    uint32_t root = scratch > saved_sp ? scratch : saved_sp;
    if (XJS_UNLIKELY(root + 24u >= self->reg_cap)) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    JsVal target = p->aux->aux_val0;
    JsVal handler = p->aux->aux_val1;
    JsVal *rargs = &self->regs[root];
    rargs[0] = target;
    rargs[2] = recv;
    rargs[3] = handler;
    self->reg_sp = root + 4u;
    rargs[1] = vm_key_atom_to_val(self, atom);
    if (XJS_UNLIKELY(self->heap.mem.oom)) {
        self->reg_sp = saved_sp;
        return JS_UNDEFINED;
    }
    self->proxy_depth += 1;
    JsVal trap = JS_UNDEFINED;
    if (!vm_proxy_fast_trap(self, handler, self->stdlib_atom_get, &trap)) {
        uint32_t key = self->stdlib_atom_get != FREE_NONE
                           ? self->stdlib_atom_get
                           : (self->stdlib_atom_get = vm_intern_key_bytes(self, STR("get").ptr, 3));
        trap = vm_get_prop_full(self, handler, key, root + 12u);
    }
    JsVal value = JS_UNINIT_V;
    if (!self->has_exception && !self->heap.mem.oom && trap != JS_NULL && trap != JS_UNDEFINED) {
        if (XJS_UNLIKELY(!vm_callable(self, trap))) {
            vm_throw_type_error(self, STR("Proxy trap is not callable"));
        } else {
            JsVal cargs[3] = {rargs[0], rargs[1], rargs[2]};
            value = vm_call_value_at(self, trap, handler, cargs, 3, root + 12u, JS_UNDEFINED);
        }
    }
    if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom)) {
        self->proxy_depth -= 1;
        self->reg_sp = saved_sp;
        return JS_UNDEFINED;
    }
    target = self->regs[root];
    if (value == JS_UNINIT_V) {
        JsVal result = vm_get_prop_with_recv(self, target, recv, atom, root + 8u);
        self->proxy_depth -= 1;
        self->reg_sp = saved_sp;
        return result;
    }
    if (val_is_obj(target)) {
        const JsObject *to = &self->heap.objs[val_as_u32(target)];
        if (XJS_LIKELY(to->aux == NULL && to->integrity == INTEGRITY_OPEN &&
                       to->special_kind == OBJ_KIND_NORMAL)) {
            self->proxy_depth -= 1;
            self->reg_sp = saved_sp;
            return value;
        }
    }
    self->regs[root + 4u] = value;
    self->reg_sp = root + 5u;
    JsPropDesc own = {.flags = 7};
    JsVal prior = JS_UNDEFINED;
    if (vm_read_own_descriptor(self, target, vm_property_object(self, target, false), atom, &own, &prior) &&
        (own.flags & PROP_CONFIGURABLE) == 0) {
        bool ok = (own.flags & PROP_ACCESSOR) != 0
                      ? (own.getter != JS_UNDEFINED || value == JS_UNDEFINED)
                      : ((own.flags & PROP_WRITABLE) != 0 || vm_same_value(self, value, prior));
        if (!ok) {
            vm_throw_type_error(self, STR("Proxy get violates a fixed property"));
        }
    }
    self->proxy_depth -= 1;
    self->reg_sp = saved_sp;
    return value;
}

static bool vm_proxy_descriptor(VmIsolate *self, JsVal obj, uint32_t atom, JsPropDesc *attr, JsVal *value) {
    if (self->proxy_depth < 96) {
        JsObject *p = &self->heap.objs[val_as_u32(obj)];
        if (p->aux != NULL && p->aux->aux_val1 != JS_NULL) {
            JsVal trap = JS_UNDEFINED;
            if (vm_proxy_fast_trap(self, p->aux->aux_val1, self->stdlib_atom_get_own_desc, &trap) &&
                (trap == JS_UNDEFINED || trap == JS_NULL)) {
                JsVal target = p->aux->aux_val0;
                self->proxy_depth += 1;
                bool res = vm_read_own_descriptor(self, target, vm_property_object(self, target, false),
                                                  atom, attr, value);
                self->proxy_depth -= 1;
                return res;
            }
        }
    }
    JsVal held = vm_proxy_enter(self, obj);
    if (held == JS_UNINIT_V) {
        return false;
    }
    uint64_t saved_held = held;
    uint64_t args[2] = {0};
    args[1] = vm_key_atom_to_val(self, atom);
    JsVal desc = vm_proxy_call(self, obj, STR("getOwnPropertyDescriptor"), args, 2);
    if (self->has_exception || self->heap.mem.oom) {
        vm_proxy_leave(self, saved_held);
        return false;
    }
    JsVal target = args[0];
    uint32_t oid = vm_property_object(self, target, false);
    if (desc == JS_UNINIT_V) {
        bool result = vm_read_own_descriptor(self, target, oid, atom, attr, value);
        vm_proxy_leave(self, saved_held);
        return result;
    }
    if (desc != JS_UNDEFINED && !vm_object_like(desc)) {
        vm_throw_type_error(self, STR("Expected a property descriptor or undefined"));
        vm_proxy_leave(self, saved_held);
        return false;
    }
    heap_pin_val(&self->heap, desc);
    uint64_t saved_desc = desc;
    JsPropDesc old = {.flags = 7};
    JsVal prior = JS_UNDEFINED;
    bool exists = vm_read_own_descriptor(self, target, oid, atom, &old, &prior);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_desc);
        vm_proxy_leave(self, saved_held);
        return false;
    }
    bool fixed = exists && (old.flags & PROP_CONFIGURABLE) == 0;
    if (desc == JS_UNDEFINED) {
        if (exists && (fixed || !vm_is_extensible(self, target)) && !self->has_exception) {
            vm_throw_type_error(self, STR("Proxy cannot hide property"));
        }
        heap_unpin_val(&self->heap, saved_desc);
        vm_proxy_leave(self, saved_held);
        return false;
    }
    heap_pin_val(&self->heap, prior);
    heap_pin_val(&self->heap, old.getter);
    heap_pin_val(&self->heap, old.setter);
    uint64_t saved_prior = prior;
    uint64_t saved_getter = old.getter;
    uint64_t saved_setter = old.setter;
    bool extensible = vm_is_extensible(self, target);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_setter);
        heap_unpin_val(&self->heap, saved_getter);
        heap_unpin_val(&self->heap, saved_prior);
        heap_unpin_val(&self->heap, saved_desc);
        vm_proxy_leave(self, saved_held);
        return false;
    }
    uint32_t base = self->reg_sp;
    uint32_t present = vm_descriptor_fields(self, desc);
    self->reg_sp = base;
    if (self->has_exception || self->has_error || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_setter);
        heap_unpin_val(&self->heap, saved_getter);
        heap_unpin_val(&self->heap, saved_prior);
        heap_unpin_val(&self->heap, saved_desc);
        vm_proxy_leave(self, saved_held);
        return false;
    }
    JsVal *fields = &self->regs[base];
    bool accessor = (present & 48u) != 0;
    attr->flags = vm_truthy(self, fields[0]) ? PROP_ENUMERABLE : 0;
    if (vm_truthy(self, fields[1])) {
        attr->flags |= PROP_CONFIGURABLE;
    }
    if (accessor) {
        attr->flags |= PROP_ACCESSOR;
    } else if (vm_truthy(self, fields[3])) {
        attr->flags |= PROP_WRITABLE;
    }
    *value = fields[2];
    attr->getter = fields[4];
    attr->setter = fields[5];
    bool ok = (exists || extensible) && (fixed || (attr->flags & PROP_CONFIGURABLE) != 0);
    if (fixed) {
        if (((attr->flags ^ old.flags) &
             (((PROP_ENUMERABLE | PROP_CONFIGURABLE) | PROP_ACCESSOR) | PROP_WRITABLE)) != 0) {
            ok = false;
        }
        if (accessor) {
            if (attr->getter != old.getter || attr->setter != old.setter) {
                ok = false;
            }
        } else if ((old.flags & PROP_WRITABLE) == 0 && !vm_same_value(self, *value, prior)) {
            ok = false;
        }
    }
    if (!ok) {
        vm_throw_type_error(self, STR("Proxy returned an incompatible descriptor"));
    }
    bool result2 = ok;
    heap_unpin_val(&self->heap, saved_setter);
    heap_unpin_val(&self->heap, saved_getter);
    heap_unpin_val(&self->heap, saved_prior);
    heap_unpin_val(&self->heap, saved_desc);
    vm_proxy_leave(self, saved_held);
    return result2;
}

static bool vm_contains_key(VmIsolate *self, uint32_t list, JsVal key, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        if (vm_val_equals(self, array_get(&self->heap.arrs[list], i), key)) {
            return true;
        }
    }
    return false;
}

static JsVal vm_proxy_own_keys(VmIsolate *self, JsVal obj) {
    JsVal held = vm_proxy_enter(self, obj);
    if (held == JS_UNINIT_V) {
        return JS_UNDEFINED;
    }
    uint64_t saved_held = held;
    JsVal target = JS_UNDEFINED;
    JsVal proposed = vm_proxy_call(self, obj, STR("ownKeys"), &target, 1);
    if (self->has_exception || self->heap.mem.oom) {
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    if (proposed == JS_UNINIT_V) {
        uint64_t result = vm_own_property_names(self, target, NATIVE_OWN_KEYS);
        vm_proxy_leave(self, saved_held);
        return result;
    }
    if (!vm_object_like(proposed)) {
        vm_throw_type_error(self, STR("Expected an array-like key list"));
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, proposed);
    uint64_t saved_proposed = proposed;
    JsVal length =
        vm_get_prop_full(self, proposed, vm_intern_key_bytes(self, STR("length").ptr, 6), self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_proposed);
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    double size = vm_coerce_number(self, length);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_proposed);
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    if (size >= 4294967296.0) {
        self->heap.mem.oom = true;
        heap_unpin_val(&self->heap, saved_proposed);
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    uint32_t count = size > 0.0 ? (uint32_t)size : 0;
    uint32_t list = heap_new_array(&self->heap, 8);
    if (self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_proposed);
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, val_arr(list));
    uint64_t saved_val_arr = val_arr(list);
    for (uint32_t i = 0; i < count; i++) {
        JsVal key =
            vm_get_prop_full(self, proposed, vm_val_to_key_atom(self, val_num((double)i)), self->reg_sp + 8);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_val_arr);
            heap_unpin_val(&self->heap, saved_proposed);
            vm_proxy_leave(self, saved_held);
            return JS_UNDEFINED;
        }
        if (!val_is_str(key) && !val_is_symbol(key)) {
            vm_throw_type_error(self, STR("Invalid proxy property key"));
            heap_unpin_val(&self->heap, saved_val_arr);
            heap_unpin_val(&self->heap, saved_proposed);
            vm_proxy_leave(self, saved_held);
            return JS_UNDEFINED;
        }
        heap_arr_push(&self->heap, list, key);
        if (self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_val_arr);
            heap_unpin_val(&self->heap, saved_proposed);
            vm_proxy_leave(self, saved_held);
            return JS_UNDEFINED;
        }
    }
    for (uint32_t i = 1; i < count; i++) {
        if (vm_contains_key(self, list, array_get(&self->heap.arrs[list], i), i)) {
            vm_throw_type_error(self, STR("Duplicate proxy key"));
            heap_unpin_val(&self->heap, saved_val_arr);
            heap_unpin_val(&self->heap, saved_proposed);
            vm_proxy_leave(self, saved_held);
            return JS_UNDEFINED;
        }
    }
    bool extensible = vm_is_extensible(self, target);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_val_arr);
        heap_unpin_val(&self->heap, saved_proposed);
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    JsVal actual = vm_own_property_names(self, target, NATIVE_OWN_KEYS);
    if (self->has_exception || self->heap.mem.oom || !val_is_arr(actual)) {
        heap_unpin_val(&self->heap, saved_val_arr);
        heap_unpin_val(&self->heap, saved_proposed);
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, actual);
    uint64_t saved_actual = actual;
    uint32_t n = self->heap.arrs[val_as_u32(actual)].len;
    bool valid = extensible || n == count;
    for (uint32_t i = 0; i < n; i++) {
        JsVal key = array_get(&self->heap.arrs[val_as_u32(actual)], i);
        JsPropDesc own = {.flags = 7};
        JsVal value = JS_UNDEFINED;
        bool exists = vm_read_own_descriptor(self, target, vm_property_object(self, target, false),
                                             vm_val_to_key_atom(self, key), &own, &value);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_actual);
            heap_unpin_val(&self->heap, saved_val_arr);
            heap_unpin_val(&self->heap, saved_proposed);
            vm_proxy_leave(self, saved_held);
            return JS_UNDEFINED;
        }
        if ((!extensible || (exists && (own.flags & PROP_CONFIGURABLE) == 0)) &&
            !vm_contains_key(self, list, key, count)) {
            valid = false;
        }
    }
    if (!valid) {
        vm_throw_type_error(self, STR("Proxy returned inconsistent keys"));
        heap_unpin_val(&self->heap, saved_actual);
        heap_unpin_val(&self->heap, saved_val_arr);
        heap_unpin_val(&self->heap, saved_proposed);
        vm_proxy_leave(self, saved_held);
        return JS_UNDEFINED;
    }
    uint64_t result2 = val_arr(list);
    heap_unpin_val(&self->heap, saved_actual);
    heap_unpin_val(&self->heap, saved_val_arr);
    heap_unpin_val(&self->heap, saved_proposed);
    vm_proxy_leave(self, saved_held);
    return result2;
}

XJS_LOCAL JsVal vm_filtered_proxy_keys(VmIsolate *self, JsVal obj, bool all, uint8_t symbols) {
    JsVal keys = vm_proxy_own_keys(self, obj);
    if (!val_is_arr(keys) || (all && symbols == 1)) {
        return keys;
    }
    heap_pin_val(&self->heap, keys);
    uint64_t saved_keys = keys;
    uint32_t list = val_as_u32(keys);
    uint32_t n = self->heap.arrs[list].len;
    uint32_t write = 0;
    for (uint32_t i = 0; i < n; i++) {
        JsVal key = array_get(&self->heap.arrs[list], i);
        if ((symbols == 0 && val_is_symbol(key)) || (symbols == 2 && !val_is_symbol(key))) {
            continue;
        }
        if (!all) {
            JsPropDesc attr = {.flags = 7};
            JsVal data = JS_UNDEFINED;
            bool exists = vm_proxy_descriptor(self, obj, vm_val_to_key_atom(self, key), &attr, &data);
            if (self->has_exception || self->heap.mem.oom) {
                heap_unpin_val(&self->heap, saved_keys);
                return JS_UNDEFINED;
            }
            if (!exists || (attr.flags & PROP_ENUMERABLE) == 0) {
                continue;
            }
        }
        self->heap.arrs[list].data[write] = key;
        write += 1;
    }
    self->heap.arrs[list].len = write;
    uint64_t result = keys;
    heap_unpin_val(&self->heap, saved_keys);
    return result;
}

static JsVal vm_own_property_names(VmIsolate *self, JsVal obj, uint32_t id) {
    if (vm_is_proxy(self, obj)) {
        return vm_filtered_proxy_keys(self, obj, true,
                                      id == NATIVE_OWN_KEYS ? 1 : (id == NATIVE_OBJECT_SYMBOLS ? 2 : 0));
    }
    if (!vm_object_like(obj) && (id == NATIVE_OWN_KEYS || obj == JS_UNDEFINED || obj == JS_NULL)) {
        vm_throw_type_error(self, STR("Expected an object"));
        return JS_UNDEFINED;
    }
    uint8_t symbols = id == NATIVE_OWN_KEYS ? 1 : (id == NATIVE_OBJECT_SYMBOLS ? 2 : 0);
    uint32_t out = heap_new_array(&self->heap, 8);
    {
        const HostClassEntry *ex = vm_exotic_entry(self, obj);
        if (ex != NULL && ex->exotic != NULL &&
            (ex->exotic->exotic_keys_ext != NULL || ex->exotic->exotic_keys != NULL)) {
            JsVal ek = ex->exotic->exotic_keys_ext != NULL
                           ? ex->exotic->exotic_keys_ext(self->host_vm, ex->opaque, obj, false, symbols)
                           : (symbols == 2 ? JS_UNDEFINED : ex->exotic->exotic_keys(self->host_vm, ex->opaque, obj));
            if (self->has_exception || self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            vm_append_unique_keys(self, out, ek);
            uint32_t eoid = val_as_u32(obj);
            uint32_t exp_arr = heap_new_array(&self->heap, 4);
            vm_append_own_keys(self, exp_arr, eoid, true, symbols);
            vm_append_unique_keys(self, out, val_arr(exp_arr));
            return val_arr(out);
        }
    }
    if (symbols != 2 && (val_is_arr(obj) || val_is_typed(obj) || val_is_str(obj))) {
        vm_index_keys(self, out, obj, true);
        if (!val_is_typed(obj)) {
            heap_arr_push(&self->heap, out,
                          vm_key_atom_to_val(self, vm_intern_key_bytes(self, STR("length").ptr, 6)));
        }
    }
    uint32_t oid = (val_is_func(obj) && symbols != 2) ? vm_function_props(self, obj, FREE_NONE, false)
                                                      : vm_property_object(self, obj, false);
    if (oid != NO_PROTO) {
        vm_append_own_keys(self, out, oid, true, symbols);
    }
    return val_arr(out);
}

static bool vm_same_value(VmIsolate *self, JsVal x, JsVal y) {
    if (x == VAL_CANON_NAN && y == VAL_CANON_NAN) {
        return true;
    }
    if (x == 0x8000000000000000ull || y == 0x8000000000000000ull) {
        return x == y;
    }
    return vm_val_equals(self, x, y);
}

// Boxed strings expose immutable virtual index properties in UTF-16
// units. Materialize individual one-unit strings on demand.
static uint32_t vm_string_index(VmIsolate *self, JsVal obj, uint32_t atom) {
    if (!val_is_obj(obj)) {
        return UTF_END;
    }
    JsObject *box = &self->heap.objs[val_as_u32(obj)];
    if (box->special_kind != OBJ_KIND_BOXED_STRING || box->aux == NULL) {
        return UTF_END;
    }
    uint32_t idx = vm_index_atom(self, atom);
    if (idx == UTF_END) {
        return UTF_END;
    }
    return vm_text_at(self, box->aux->aux_val0, idx, false);
}

static uint32_t vm_index_atom(VmIsolate *self, uint32_t atom) {
    if ((atom & ATOM_SYM_BIT) != 0) {
        return UTF_END;
    }
    const uint8_t *key = NULL;
    uint32_t size = 0;
    heap_resolve_atom(&self->heap, self->mod, atom, &key, &size);
    return array_index(key, size);
}

// CanonicalNumericIndexString also recognizes keys such as "-0",
// "1.5" and "Infinity". They are never valid element indices.
static bool vm_invalid_typed_index(VmIsolate *self, uint32_t atom) {
    if ((atom & ATOM_SYM_BIT) != 0) {
        return false;
    }
    const uint8_t *key = NULL;
    uint32_t size = 0;
    heap_resolve_atom(&self->heap, self->mod, atom, &key, &size);
    if (size == 0) {
        return false;
    }
    if (size == 2 && key[0] == 45 && key[1] == 48) {
        return true;
    }
    if ((key[0] < 48 || key[0] > 57) && key[0] != 45 && key[0] != 73 && key[0] != 78) {
        return false;
    }
    JsVal n = vm_val_to_num(self, vm_key_atom_to_val(self, atom));
    return vm_val_to_key_atom(self, n) == atom;
}

// Numeric descriptors carry flags and accessors, never a second value
// slot. Dense element reads, reflection and JSON see the same storage.
// A hole can be skipped only if the prototype chain has no indexed
// properties. Shapes are immutable, so cache the common negative test.
XJS_LOCAL bool vm_indexed_parent(VmIsolate *self, uint32_t aid) {
    JsArray *arr = &self->heap.arrs[aid];
    if (arr->prop_obj < self->heap.objs_len && self->heap.objs[arr->prop_obj].aux != NULL &&
        self->heap.objs[arr->prop_obj].aux->aux_val2 != JS_UNDEFINED) {
        return true;
    }
    if (self->array_proto_obj == NO_PROTO) {
        return false;
    }
    uint32_t proto = self->array_proto_obj;
    if (self->object_proto_obj == NO_PROTO || self->heap.objs[proto].proto_obj != self->object_proto_obj ||
        self->heap.objs[self->object_proto_obj].proto_obj != NO_PROTO) {
        return true;
    }
    uint32_t a = self->heap.objs[proto].shape_id;
    uint32_t b = self->heap.objs[self->object_proto_obj].shape_id;
    if (a == self->plain_array_shape && b == self->plain_object_shape) {
        return false;
    }
    for (uint32_t i = 0; i < 2; i++) {
        uint32_t shape = i == 0 ? a : b;
        while (shape != 0) {
            if (vm_index_atom(self, self->heap.shapes[shape].atom_id) != UTF_END) {
                return true;
            }
            shape = self->heap.shapes[shape].parent_id;
        }
    }
    self->plain_array_shape = a;
    self->plain_object_shape = b;
    return false;
}

XJS_LOCAL bool vm_array_has_element(VmIsolate *self, uint32_t aid, uint32_t i) {
    if (array_has(&self->heap.arrs[aid], i)) {
        return true;
    }
    if (!vm_indexed_parent(self, aid)) {
        return false;
    }
    JsVal parent = vm_prototype_of(self, val_arr(aid));
    return parent != JS_NULL && vm_has_property(self, parent, vm_val_to_key_atom(self, val_u32(i)));
}

XJS_LOCAL JsVal vm_array_element(VmIsolate *self, uint32_t aid, uint32_t idx, uint32_t atom) {
    JsArray *arr = &self->heap.arrs[aid];
    if (!array_has(arr, idx)) {
        if (!vm_indexed_parent(self, aid)) {
            return JS_UNDEFINED;
        }
        JsVal parent = vm_prototype_of(self, val_arr(aid));
        if (parent == JS_NULL) {
            return JS_UNDEFINED;
        }
        if (atom == FREE_NONE) {
            atom = vm_val_to_key_atom(self, val_u32(idx));
        }
        return vm_get_prop_with_recv(self, parent, val_arr(aid), atom, self->reg_sp + 8);
    }
    if (arr->indexed_props != 0) {
        if (atom == FREE_NONE) {
            atom = vm_val_to_key_atom(self, val_u32(idx));
        }
        {
            JsPropDesc *d = heap_obj_find_desc(&self->heap, arr->prop_obj, atom);
            if (d) {
                if ((d->flags & PROP_ACCESSOR) != 0) {
                    if (d->getter == JS_UNDEFINED) {
                        return JS_UNDEFINED;
                    }
                    JsVal dummy = JS_UNDEFINED;
                    return vm_call_value_at(self, d->getter, val_arr(aid), &dummy, 0, self->reg_sp + 8,
                                            JS_UNDEFINED);
                }
            }
        }
    }
    return array_get(arr, idx);
}

static void vm_write_element(VmIsolate *self, uint32_t aid, uint32_t atom, uint32_t idx, JsVal v, bool strict) {
    JsArray *arr = &self->heap.arrs[aid];
    if (!array_has(arr, idx) && vm_indexed_parent(self, aid)) {
        if (!vm_reflect_set(self, val_arr(aid), atom, v, val_arr(aid)) && strict && !self->has_exception) {
            vm_throw_type_error(self, STR("Cannot write array element"));
        }
        return;
    }
    if (arr->fixed_length != 0 && idx >= arr->len) {
        if (strict) {
            vm_throw_type_error(self, STR("Array length is read-only"));
        }
        return;
    }
    if (arr->indexed_props != 0 && array_has(arr, idx)) {
        JsPropDesc *d = heap_obj_find_desc(&self->heap, arr->prop_obj, atom);
        if (d) {
            if ((d->flags & PROP_ACCESSOR) != 0) {
                if (d->setter != JS_UNDEFINED) {
                    vm_call_value_at(self, d->setter, val_arr(aid), &v, 1, self->reg_sp + 8, JS_UNDEFINED);
                } else if (strict) {
                    vm_throw_type_error(self, STR("Missing setter"));
                }
                return;
            }
            if ((d->flags & PROP_WRITABLE) == 0 && (d->flags & PROP_DELETED) == 0) {
                if (strict) {
                    vm_throw_type_error(self, STR("Property is read-only"));
                }
                return;
            }
        }
    }
    if (arr->indexed_props != 0) {
        JsObject *props = &self->heap.objs[arr->prop_obj];
        if (props->integrity == INTEGRITY_FROZEN ||
            (!array_has(arr, idx) && props->integrity != INTEGRITY_OPEN)) {
            if (strict) {
                vm_throw_type_error(self, STR("Cannot write array element"));
            }
            return;
        }
    }
    heap_arr_set(&self->heap, aid, idx, v);
}

// ArraySetLength performs ToUint32 followed by a separate ToNumber.
// An object may return different values or change the target on either call.
static JsVal vm_array_length_value(VmIsolate *self, JsVal value) {
    if (val_is_i32(value) && val_as_i32(value) >= 0) {
        return value;
    }
    double n = vm_coerce_number(self, value);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t length = (uint32_t)val_to_i32(val_num(n));
    if (vm_object_like(value)) {
        n = vm_coerce_number(self, value);
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
    }
    if (n != (double)length) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid array length"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    return val_num(n);
}

XJS_LOCAL bool vm_set_array_length(VmIsolate *self, uint32_t aid, JsVal value) {
    JsVal size = vm_array_length_value(self, value);
    if (self->has_exception || self->heap.mem.oom) {
        return false;
    }
    JsArray *arr = &self->heap.arrs[aid];
    uint32_t requested = (uint32_t)val_as_f64(size);
    if (arr->fixed_length != 0) {
        return requested == arr->len;
    }
    if (requested >= arr->len) {
        if (requested > arr->len) {
            heap_arr_set(&self->heap, aid, requested - 1, JS_HOLE_V);
        }
        return true;
    }
    uint32_t limit = requested;
    if (arr->indexed_props != 0) {
        if (self->heap.objs[arr->prop_obj].integrity >= INTEGRITY_SEALED) {
            if (arr->sparse != 0) {
                uint32_t count = (uint32_t)arr->data[0];
                if (count > 0) {
                    uint32_t last = (uint32_t)arr->data[count * 2 - 1];
                    if (last >= requested) {
                        limit = last + 1;
                    }
                }
            } else {
                limit = arr->len;
                while (limit > requested && !array_has(arr, limit - 1)) {
                    limit -= 1;
                }
            }
            array_truncate(arr, limit);
            return limit == requested;
        }
        {
            JsObjectAux *ax = self->heap.objs[arr->prop_obj].aux;
            if (ax) {
                // Shrinking stops at the highest non-configurable index.
                for (uint32_t i = 0; i < ax->descs_len; i++) {
                    JsPropDesc *d = &ax->descs[i];
                    if ((d->flags & (PROP_CONFIGURABLE | PROP_DELETED)) != 0) {
                        continue;
                    }
                    uint32_t idx = vm_index_atom(self, d->atom_id);
                    if (idx < arr->len && idx >= limit) {
                        limit = idx + 1;
                    }
                }
                for (uint32_t i = 0; i < ax->descs_len; i++) {
                    JsPropDesc *d = &ax->descs[i];
                    uint32_t idx = vm_index_atom(self, d->atom_id);
                    if (idx < arr->len && idx >= limit) {
                        d->flags = PROP_DEFAULT;
                        d->getter = JS_UNDEFINED;
                        d->setter = JS_UNDEFINED;
                    }
                }
            }
        }
    }
    array_truncate(arr, limit);
    return requested == limit;
}

XJS_LOCAL bool vm_read_own_descriptor(VmIsolate *self, JsVal obj, uint32_t oid, uint32_t atom, JsPropDesc *attr,
                                      JsVal *value) {
    if (val_is_func(obj)) {
        oid = vm_function_props(self, obj, atom, false);
    }
    attr->flags = PROP_DEFAULT;
    attr->getter = JS_UNDEFINED;
    attr->setter = JS_UNDEFINED;
    *value = JS_UNDEFINED;
    if (vm_is_proxy(self, obj)) {
        return vm_proxy_descriptor(self, obj, atom, attr, value);
    }
    if (val_is_str(obj)) {
        if (atom == vm_intern_key_bytes(self, STR("length").ptr, 6)) {
            attr->flags = 0;
            *value = val_u32(vm_text_units(self, obj));
            return true;
        }
        uint32_t index = vm_index_atom(self, atom);
        if (index == UTF_END) {
            return false;
        }
        uint32_t ch = vm_text_at(self, obj, index, false);
        if (ch == UTF_END) {
            return false;
        }
        attr->flags = PROP_ENUMERABLE;
        *value = vm_unit_string(self, ch);
        return true;
    }
    uint32_t unit = vm_string_index(self, obj, atom);
    if (unit != UTF_END) {
        attr->flags = PROP_ENUMERABLE;
        *value = vm_unit_string(self, unit);
        return true;
    }
    if (val_is_typed(obj) && typed_elements(self->heap.typeds[val_as_u32(obj)].kind)) {
        uint32_t tid = val_as_u32(obj);
        uint32_t index = vm_index_atom(self, atom);
        if (index != UTF_END) {
            if (index >= self->heap.typeds[tid].len) {
                return false;
            }
            if ((self->heap.typeds[tid].flags & BUF_IMMUTABLE) != 0) {
                attr->flags = PROP_ENUMERABLE;
            }
            *value = heap_typed_get(&self->heap, tid, index);
            return true;
        }
    }
    if (val_is_arr(obj)) {
        JsArray *arr = &self->heap.arrs[val_as_u32(obj)];
        if (atom == vm_intern_key_bytes(self, STR("length").ptr, 6)) {
            attr->flags = arr->fixed_length != 0 ? 0 : PROP_WRITABLE;
            *value = val_u32(arr->len);
            return true;
        }
        uint32_t index = vm_index_atom(self, atom);
        if (index != UTF_END) {
            if (!array_has(arr, index)) {
                return false;
            }
            {
                JsPropDesc *d = heap_obj_find_desc(&self->heap, oid, atom);
                if (d) {
                    *attr = *d;
                }
            }
            *value = array_get(arr, index);
            vm_apply_integrity(self, oid, attr);
            return true;
        }
    }
    if (!heap_obj_has_own_prop(&self->heap, oid, atom)) {
        const HostClassEntry *ex = vm_exotic_entry(self, obj);
        if (ex != NULL && ex->exotic != NULL && ex->exotic->exotic_desc != NULL) {
            uint8_t xf = 0;
            JsVal xv = JS_UNDEFINED, xg = JS_UNDEFINED, xs = JS_UNDEFINED;
            int rc = ex->exotic->exotic_desc(self->host_vm, ex->opaque, obj, vm_key_atom_to_val(self, atom), &xf,
                                             &xv, &xg, &xs);
            if (self->has_exception || rc <= 0) {
                return false;
            }
            attr->flags = xf;
            attr->getter = xg;
            attr->setter = xs;
            *value = xv;
            return true;
        }
        return false;
    }
    if (self->heap.objs[oid].hidden_slots != 0) {
        int32_t slot = heap_shape_lookup(&self->heap, self->heap.objs[oid].shape_id, atom);
        if ((self->heap.objs[oid].hidden_slots & hidden_slot_bit(slot)) != 0) {
            attr->flags = PROP_WRITABLE | PROP_CONFIGURABLE;
        }
    }
    {
        JsPropDesc *d = heap_obj_find_desc(&self->heap, oid, atom);
        if (d) {
            *attr = *d;
        }
    }
    // Keep the getter as the live cell internally. Reflection sees
    // a writable, non-configurable data property at its current value.
    if ((attr->flags & PROP_ACCESSOR) != 0 && vm_module_namespace(self, obj)) {
        JsVal dummy = JS_UNDEFINED;
        *value = vm_call_value_at(self, attr->getter, obj, &dummy, 0, self->reg_sp + 8, JS_UNDEFINED);
        attr->flags = PROP_ENUMERABLE | PROP_WRITABLE;
        attr->getter = JS_UNDEFINED;
        attr->setter = JS_UNDEFINED;
        return !self->has_exception;
    }
    if ((attr->flags & PROP_ACCESSOR) == 0) {
        *value = heap_obj_get_prop_no_ic(&self->heap, oid, atom);
    }
    vm_apply_integrity(self, oid, attr);
    return true;
}

static JsVal vm_describe_property(VmIsolate *self, JsVal obj, JsVal key) {
    if (obj == JS_UNDEFINED || obj == JS_NULL) {
        vm_throw_type_error(self, STR("Expected an object"));
        return JS_UNDEFINED;
    }
    uint32_t atom = vm_property_key(self, key, NULL);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t oid = vm_property_object(self, obj, false);
    JsPropDesc attr = {.flags = 7};
    JsVal value = JS_UNDEFINED;
    if (!vm_read_own_descriptor(self, obj, oid, atom, &attr, &value)) {
        if (!(val_is_str(obj) || val_is_typed(obj)) || !vm_has_own(self, obj, key)) {
            return JS_UNDEFINED;
        }
        value = vm_get_prop_full(self, obj, atom, self->reg_sp + 8);
        if (val_is_str(obj)) {
            attr.flags = atom == vm_intern_key_bytes(self, STR("length").ptr, 6) ? 0 : PROP_ENUMERABLE;
        }
    }
    uint8_t flags = attr.flags;
    JsVal getter = attr.getter;
    JsVal setter = attr.setter;
    uint32_t out = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
    if ((flags & PROP_ACCESSOR) != 0) {
        heap_obj_set_prop_direct(&self->heap, out, vm_intern_key_bytes(self, STR("get").ptr, 3), getter);
        heap_obj_set_prop_direct(&self->heap, out, vm_intern_key_bytes(self, STR("set").ptr, 3), setter);
    } else {
        heap_obj_set_prop_direct(&self->heap, out, vm_intern_key_bytes(self, STR("value").ptr, 5), value);
        heap_obj_set_prop_direct(&self->heap, out, vm_intern_key_bytes(self, STR("writable").ptr, 8),
                                 val_bool((flags & PROP_WRITABLE) != 0));
    }
    heap_obj_set_prop_direct(&self->heap, out, vm_intern_key_bytes(self, STR("enumerable").ptr, 10),
                             val_bool((flags & PROP_ENUMERABLE) != 0));
    heap_obj_set_prop_direct(&self->heap, out, vm_intern_key_bytes(self, STR("configurable").ptr, 12),
                             val_bool((flags & PROP_CONFIGURABLE) != 0));
    return val_obj(out);
}

// A plain descriptor literal can be read without observable lookups
// if Object.prototype has never had any of the six descriptor keys.
// Deleted keys keep their shape slot, so a redefinition cannot evade
// this negative check. Custom prototypes and hooks always take Has/Get.
static JsObject *vm_plain_descriptor(VmIsolate *self, JsVal desc, const uint32_t *attrs) {
    if (!val_is_obj(desc) || self->mut_mod == NULL) {
        return NULL;
    }
    JsObject *obj = &self->heap.objs[val_as_u32(desc)];
    if (obj->special_kind != 0 || obj->native_class_id != 0 || obj->aux != NULL ||
        (obj->proto_obj != NO_PROTO && obj->proto_obj != self->object_proto_obj)) {
        return NULL;
    }
    if (self->object_proto_obj != NO_PROTO) {
        JsObject *proto = &self->heap.objs[self->object_proto_obj];
        if (proto->proto_obj != NO_PROTO || proto->special_kind != 0 || proto->native_class_id != 0) {
            return NULL;
        }
        if (proto->shape_id != self->descriptor_proto_shape) {
            for (uint32_t i = 0; i < 6; i++) {
                if (heap_shape_lookup(&self->heap, proto->shape_id, attrs[i]) >= 0) {
                    return NULL;
                }
            }
            self->descriptor_proto_shape = proto->shape_id;
        }
    }
    return obj;
}

XJS_LOCAL uint32_t vm_descriptor_fields(VmIsolate *self, JsVal desc) {
    // ToPropertyDescriptor reads inherited attributes in order. A getter
    // may mutate the target or trigger a collection before validation.
    uint32_t root = self->reg_sp;
    if (root + 16 >= self->reg_cap) {
        self->has_error = true;
        return 0;
    }
    // In an extensible module these six atom IDs stay valid across
    // scripts. A stand-alone isolate may instead use GC-managed keys.
    uint32_t local_keys[6] = {0};
    uint32_t *attrs = self->mut_mod == NULL ? &local_keys[0] : &self->descriptor_keys[0];
    if (self->mut_mod == NULL || attrs[0] == FREE_NONE) {
        attrs[0] = vm_intern_key_bytes(self, STR("enumerable").ptr, 10);
        attrs[1] = vm_intern_key_bytes(self, STR("configurable").ptr, 12);
        attrs[2] = vm_intern_key_bytes(self, STR("value").ptr, 5);
        attrs[3] = vm_intern_key_bytes(self, STR("writable").ptr, 8);
        attrs[4] = vm_intern_key_bytes(self, STR("get").ptr, 3);
        attrs[5] = vm_intern_key_bytes(self, STR("set").ptr, 3);
    }
    JsVal *v = &self->regs[root];
    JsObject *plain = vm_plain_descriptor(self, desc, attrs);
    uint32_t present = 0;
    for (uint32_t i = 0; i < 6; i++) {
        // A Proxy has trap uses regs[reg_sp] for scratch even when
        // the key is absent. Publish the value only after Has/Get.
        JsVal field = JS_UNDEFINED;
        {
            JsObject *o = plain;
            if (o) {
                int32_t slot = heap_shape_lookup(&self->heap, o->shape_id, attrs[i]);
                if (slot >= 0) {
                    present |= 1u << i;
                    field = heap_obj_read_slot(o, (uint16_t)slot);
                }
            } else {
                if (vm_has_property(self, desc, attrs[i]) && !self->has_exception) {
                    present |= 1u << i;
                    field = vm_get_prop_full(self, desc, attrs[i], self->reg_sp + 8);
                }
            }
        }
        v[i] = field;
        if (i >= 4 && field != JS_UNDEFINED && !vm_callable(self, field) && !self->has_exception) {
            vm_throw_type_error(self, STR("Expected a getter or setter function"));
        }
        if (self->has_exception || self->heap.mem.oom) {
            self->reg_sp = root;
            return 0;
        }
        self->reg_sp = root + i + 1;
    }
    if ((present & 48u) != 0 && (present & 12u) != 0) {
        vm_throw_type_error(self, STR("Cannot mix accessor and data properties"));
    }
    return present;
}

XJS_LOCAL JsVal vm_define_property(VmIsolate *self, JsVal obj, JsVal key, JsVal desc, bool reflect) {
    if (!vm_object_like(obj)) {
        vm_throw_type_error(self, STR("Expected an object"));
        return JS_UNDEFINED;
    }
    uint32_t atom = vm_property_key(self, key, NULL);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (!vm_object_like(desc)) {
        vm_throw_type_error(self, STR("Expected a property descriptor"));
        return JS_UNDEFINED;
    }
    uint32_t root = self->reg_sp;
    uint32_t present = vm_descriptor_fields(self, desc);
    if (self->has_exception || self->has_error || self->heap.mem.oom) {
        self->reg_sp = root;
        return JS_UNDEFINED;
    }
    uint32_t saved_root = root;
    uint64_t result = vm_define_fields(self, obj, atom, present, &self->regs[root], reflect);
    vm_restore_reg_sp(self, saved_root);
    return result;
}

XJS_LOCAL JsVal vm_define_fields(VmIsolate *self, JsVal obj, uint32_t atom, uint32_t present, JsVal *v,
                                 bool reflect) {
    vm_invalidate_typed_length(self, obj, atom);
    if (vm_is_proxy(self, obj)) {
        bool success = vm_proxy_define(self, obj, atom, present, v);
        if (!success && !reflect && !self->has_exception) {
            vm_throw_type_error(self, STR("Proxy rejected property definition"));
        }
        return reflect ? val_bool(success) : obj;
    }
    {
        const HostClassEntry *ex = vm_exotic_entry(self, obj);
        if (ex != NULL && ex->exotic != NULL && ex->exotic->exotic_define != NULL) {
            uint8_t xf = 0;
            if ((present & 1u) != 0 && vm_truthy(self, v[0])) xf |= PROP_ENUMERABLE;
            if ((present & 2u) != 0 && vm_truthy(self, v[1])) xf |= PROP_CONFIGURABLE;
            if ((present & 8u) != 0 && vm_truthy(self, v[3])) xf |= PROP_WRITABLE;
            if ((present & 48u) != 0) xf = (xf | PROP_ACCESSOR) & (uint8_t)~PROP_WRITABLE;
            JsVal dv = (present & 4u) != 0 ? v[2] : JS_UNDEFINED;
            JsVal dg = (present & 16u) != 0 ? v[4] : JS_UNDEFINED;
            JsVal ds = (present & 32u) != 0 ? v[5] : JS_UNDEFINED;
            int rc = ex->exotic->exotic_define(self->host_vm, ex->opaque, obj, vm_key_atom_to_val(self, atom),
                                               present, dv, dg, ds, xf, !reflect);
            if (self->has_exception) {
                return JS_UNDEFINED;
            }
            if (rc >= 0) {
                if (rc == 0 && !reflect) {
                    vm_throw_type_error(self, STR("Exotic object rejected property definition"));
                    return JS_UNDEFINED;
                }
                return reflect ? val_bool(rc != 0) : obj;
            }
        }
    }
    // Integer-indexed exotic objects never create ordinary data slots
    // for canonical numeric keys, even when the index is out of range.
    if (val_is_typed(obj) && typed_elements(self->heap.typeds[val_as_u32(obj)].kind)) {
        uint32_t index = vm_index_atom(self, atom);
        if (index != UTF_END || vm_invalid_typed_index(self, atom)) {
            uint32_t tid = val_as_u32(obj);
            bool writable = (self->heap.typeds[tid].flags & BUF_IMMUTABLE) == 0;
            bool valid = index < self->heap.typeds[tid].len && (present & 48u) == 0 &&
                         ((present & 1u) == 0 || vm_truthy(self, v[0])) &&
                         ((present & 2u) == 0 || vm_truthy(self, v[1]) == writable) &&
                         ((present & 8u) == 0 || vm_truthy(self, v[3]) == writable);
            if (valid && !writable && (present & 4u) != 0) {
                valid = vm_same_value(self, v[2], heap_typed_get(&self->heap, tid, index));
            }
            if (!valid) {
                if (!reflect) {
                    vm_throw_type_error(self, STR("Invalid typed array index or descriptor"));
                }
                return JS_FALSE;
            }
            if (writable && (present & 4u) != 0 && !vm_typed_write(self, tid, index, v[2])) {
                return JS_FALSE;
            }
            return reflect ? JS_TRUE : obj;
        }
    }
    if (val_is_arr(obj) && (present & 52u) == 4u && atom == vm_intern_key_bytes(self, STR("length").ptr, 6)) {
        v[2] = vm_array_length_value(self, v[2]);
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
    }
    bool accessor = (present & 48u) != 0;
    bool data = (present & 12u) != 0;
    uint32_t oid = vm_property_object(self, obj, true);
    bool ok = oid < self->heap.objs_len;
    JsPropDesc attr = {.flags = 7};
    JsVal prior = JS_UNDEFINED;
    bool exists = vm_read_own_descriptor(self, obj, oid, atom, &attr, &prior);
    if (self->has_exception) {
        return JS_UNDEFINED;
    }
    if (vm_module_namespace(self, obj) && (atom & ATOM_SYM_BIT) == 0) {
        bool unchanged = exists && !accessor && ((present & 1u) == 0 || vm_truthy(self, v[0])) &&
                         ((present & 2u) == 0 || !vm_truthy(self, v[1])) &&
                         ((present & 4u) == 0 || vm_same_value(self, v[2], prior)) &&
                         ((present & 8u) == 0 || vm_truthy(self, v[3]));
        if (!unchanged && !reflect) {
            vm_throw_type_error(self, STR("Cannot redefine module export"));
        }
        return reflect ? val_bool(unchanged) : obj;
    }
    uint8_t old = exists ? attr.flags : 0;
    JsVal old_get = attr.getter;
    JsVal old_set = attr.setter;
    if (!exists && ok) {
        JsObject *target = &self->heap.objs[oid];
        ok = target->integrity == INTEGRITY_OPEN;
    }
    uint8_t flags = old;
    if ((present & 1u) != 0) {
        flags = vm_truthy(self, v[0]) ? flags | PROP_ENUMERABLE : flags & ~PROP_ENUMERABLE;
    }
    if ((present & 2u) != 0) {
        flags = vm_truthy(self, v[1]) ? flags | PROP_CONFIGURABLE : flags & ~PROP_CONFIGURABLE;
    }
    if (accessor) {
        flags = (flags | PROP_ACCESSOR) & ~PROP_WRITABLE;
    }
    if (data) {
        flags &= ~PROP_ACCESSOR;
    }
    if ((present & 8u) != 0) {
        flags = vm_truthy(self, v[3]) ? flags | PROP_WRITABLE : flags & ~PROP_WRITABLE;
    }
    JsVal value = (present & 4u) != 0 ? v[2] : prior;
    JsVal getter = (present & 16u) != 0 ? v[4] : old_get;
    JsVal setter = (present & 32u) != 0 ? v[5] : old_set;
    if (exists && (old & PROP_CONFIGURABLE) == 0) {
        if (((flags ^ old) & ((PROP_ACCESSOR | PROP_ENUMERABLE) | PROP_CONFIGURABLE)) != 0) {
            ok = false;
        }
        if ((old & PROP_ACCESSOR) != 0) {
            if (old_get != getter || old_set != setter) {
                ok = false;
            }
        } else if ((old & PROP_WRITABLE) == 0 &&
                   ((flags & PROP_WRITABLE) != 0 || !vm_same_value(self, prior, value))) {
            ok = false;
        }
    }
    uint32_t index = val_is_arr(obj) ? vm_index_atom(self, atom) : UTF_END;
    if (ok && val_is_arr(obj)) {
        uint32_t aid = val_as_u32(obj);
        if (index != UTF_END && index >= self->heap.arrs[aid].len && self->heap.arrs[aid].fixed_length != 0) {
            ok = false;
        }
        if (atom == vm_intern_key_bytes(self, STR("length").ptr, 6)) {
            if ((present & 4u) != 0) {
                ok = vm_set_array_length(self, aid, value);
            }
            if (self->has_exception) {
                return JS_UNDEFINED;
            }
            if ((flags & PROP_WRITABLE) == 0) {
                self->heap.arrs[aid].fixed_length = 1;
            }
            if (ok) {
                return reflect ? JS_TRUE : obj;
            }
        }
    }
    if (!ok) {
        if (!reflect) {
            vm_throw_type_error(self, STR("Cannot redefine property"));
        }
        return JS_FALSE;
    }
    if (vm_string_index(self, obj, atom) != UTF_END) {
        return reflect ? JS_TRUE : obj;
    }
    {
        JsPropDesc *d = heap_obj_upsert_desc(&self->heap, oid, atom);
        if (d) {
            d->flags = PROP_DEFAULT;
            JsVal stored = (flags & PROP_ACCESSOR) != 0 ? JS_UNDEFINED : value;
            if (index != UTF_END) {
                self->heap.arrs[val_as_u32(obj)].indexed_props = 1;
                heap_arr_set(&self->heap, val_as_u32(obj), index, stored);
            } else {
                heap_obj_set_prop_direct(&self->heap, oid, atom, stored);
                vm_sync_global_property(self, oid, atom, stored);
            }
            d->flags = flags;
            d->getter = (flags & PROP_ACCESSOR) != 0 ? getter : JS_UNDEFINED;
            d->setter = (flags & PROP_ACCESSOR) != 0 ? setter : JS_UNDEFINED;
            if ((flags & PROP_ACCESSOR) != 0) {
                JsObjectAux *ax = self->heap.objs[oid].aux;
                if (ax) {
                    aux_note_accessor(ax, d->getter, d->setter);
                }
            }
        }
    }
    return reflect ? JS_TRUE : obj;
}

// Host and bytecode builds share the same prototype methods. The
// operation ID also encodes the brand used for borrowed-method checks.
XJS_LOCAL void vm_install_collection_proto(VmIsolate *self, uint32_t p, uint8_t kind) {
    uint32_t base = NATIVE_COLLECTION + ((uint32_t)kind << 4);
    bool set_mode = kind == OBJ_KIND_SET || kind == OBJ_KIND_WEAKSET;
    bool weak = kind == OBJ_KIND_WEAKMAP || kind == OBJ_KIND_WEAKSET;
    StrView name = STR("Map");
    if (kind == OBJ_KIND_SET) {
        name = STR("Set");
    }
    if (kind == OBJ_KIND_WEAKMAP) {
        name = STR("WeakMap");
    }
    if (kind == OBJ_KIND_WEAKSET) {
        name = STR("WeakSet");
    }
    uint32_t tag = vm_intern_key_bytes(self, name.ptr, (uint32_t)name.len);
    vm_builtin_slot(self, p, ATOM_SYM_BIT | SYM_TO_STRING_TAG, vm_key_atom_to_val(self, tag),
                    PROP_CONFIGURABLE);
    if (set_mode) {
        vm_primitive_method(self, p, base + 1, STR("add"), 1);
    } else {
        vm_primitive_method(self, p, base, STR("get"), 1);
        vm_primitive_method(self, p, base + 1, STR("set"), 2);
        vm_primitive_method(self, p, base + 7, STR("getOrInsert"), 2);
        vm_primitive_method(self, p, base + 8, STR("getOrInsertComputed"), 2);
    }
    vm_primitive_method(self, p, base + 2, STR("has"), 1);
    vm_primitive_method(self, p, base + 3, STR("delete"), 1);
    if (weak) {
        return;
    }
    vm_primitive_method(self, p, base + 4, STR("clear"), 0);
    uint32_t size = vm_intern_key_bytes(self, STR("size").ptr, 4);
    heap_obj_define_accessor(&self->heap, p, size, false, vm_native_method(self, base + 5, STR("get size"), 0),
                             false);
    vm_primitive_method(self, p, base + 6, STR("forEach"), 1);
    uint32_t id = set_mode ? NATIVE_SET_ITER : NATIVE_MAP_ITER;
    vm_primitive_method(self, p, id, STR("values"), 0);
    vm_primitive_method(self, p, id + 2, STR("entries"), 0);
    if (set_mode) {
        heap_define_hidden(&self->heap, p, vm_intern_key_bytes(self, STR("keys").ptr, 4), val_native_func(id));
        vm_primitive_method(self, p, base + SET_UNION, STR("union"), 1);
        vm_primitive_method(self, p, base + SET_INTERSECTION, STR("intersection"), 1);
        vm_primitive_method(self, p, base + SET_DIFFERENCE, STR("difference"), 1);
        vm_primitive_method(self, p, base + SET_SYMMETRIC, STR("symmetricDifference"), 1);
        vm_primitive_method(self, p, base + SET_SUBSET, STR("isSubsetOf"), 1);
        vm_primitive_method(self, p, base + SET_SUPERSET, STR("isSupersetOf"), 1);
        vm_primitive_method(self, p, base + SET_DISJOINT, STR("isDisjointFrom"), 1);
    } else {
        vm_primitive_method(self, p, id + 1, STR("keys"), 0);
    }
    heap_define_hidden(&self->heap, p, ATOM_SYM_BIT | SYM_ITERATOR, val_native_func(set_mode ? id : id + 2));
}

static uint32_t vm_ensure_collection_proto(VmIsolate *self, bool is_map) {
    uint32_t proto = is_map ? self->map_proto_obj : self->set_proto_obj;
    if (proto != NO_PROTO) {
        return proto;
    }
    proto = heap_new_object(&self->heap);
    if (self->heap.mem.oom) {
        return NO_PROTO;
    }
    if (is_map) {
        self->map_proto_obj = proto;
    } else {
        self->set_proto_obj = proto;
    }
    vm_install_collection_proto(self, proto, is_map ? OBJ_KIND_MAP : OBJ_KIND_SET);
    return proto;
}

static JsVal vm_list_element(VmIsolate *self, JsVal src, uint32_t i) {
    if (val_is_arr(src) && array_has(&self->heap.arrs[val_as_u32(src)], i)) {
        return vm_array_element(self, val_as_u32(src), i, FREE_NONE);
    }
    return vm_get_prop_full(self, src, vm_val_to_key_atom(self, val_num((double)i)), self->reg_sp + 8);
}

// Native loops may never hit a bytecode back edge. Check for a host
// interrupt and collect dead results while inputs are in traced slots.
XJS_LOCAL bool vm_iteration_poll(VmIsolate *self) {
    if (self->has_exception || self->has_error || self->heap.mem.oom) {
        return false;
    }
    if (!vm_poll_interrupt(self, true)) {
        return false;
    }
    if (self->heap.alloc_since_gc >= self->heap.gc_threshold) {
        vm_run_gc(self, self->reg_sp, NO_CLOSURE, JS_UNDEFINED);
    }
    return !self->heap.mem.oom;
}

// Iterate constructors, fromEntries and groupBy with the same closing
// rules as for-of. The target and callback stay rooted across user code.
XJS_LOCAL JsVal vm_collect_items(VmIsolate *self, JsVal target, JsVal src, JsVal callback, bool pairs,
                                 bool group) {
    if (!val_is_obj(target) || (group && !vm_callable(self, callback))) {
        vm_throw_type_error(self, STR("Invalid collection or callback"));
        return JS_UNDEFINED;
    }
    uint32_t oid = val_as_u32(target);
    bool map = self->heap.objs[oid].special_kind == OBJ_KIND_MAP;
    uint32_t mid = map ? (uint32_t)(size_t)self->heap.objs[oid].native_ptr : 0;
    uint32_t root = self->reg_sp;
    if (root + 32 >= self->reg_cap) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    uint32_t saved_root = root;
    JsVal *it = &self->regs[root];
    for (uint32_t i = 0; i < 12; i++) {
        it[i] = JS_UNDEFINED;
    }
    it[5] = target;
    it[6] = src;
    it[7] = callback;
    self->reg_sp = root + 12;
    vm_open_iterator(self, it, src, false, false, JS_UNINIT_V);
    double index = 0.0;
    while (!self->has_exception && !self->has_error && !self->heap.mem.oom) {
        vm_iterator_step(self, it, &it[3], false);
        if (self->has_exception || self->heap.mem.oom) {
            break;
        }
        vm_iterator_read(self, it, &it[3], false, false);
        if (self->has_exception || self->heap.mem.oom || it[4] == JS_TRUE) {
            break;
        }
        if (xjs_runtime_only() == 0 && group) {
            it[8] = it[3];
            it[9] = val_num(index);
            it[10] = vm_call_value_at(self, callback, JS_UNDEFINED, &it[8], 2, self->reg_sp + 8, JS_UNDEFINED);
            index += 1.0;
            if (!self->has_exception && !self->heap.mem.oom) {
                if (map) {
                    JsVal key = it[10];
                    if (val_is_num(key) && val_as_f64(key) == 0.0) {
                        key = val_i32(0);
                    }
                    it[11] = heap_map_get(&self->heap, self->mod, mid, key);
                    if (it[11] == JS_UNDEFINED) {
                        it[11] = val_arr(heap_new_array(&self->heap, 4));
                        heap_map_set(&self->heap, self->mod, mid, key, it[11]);
                    }
                } else {
                    uint32_t atom = vm_property_key(self, it[10], NULL);
                    if (!self->has_exception && !self->heap.mem.oom) {
                        if (heap_obj_has_own_prop(&self->heap, oid, atom)) {
                            it[11] = vm_get_prop_full(self, target, atom, self->reg_sp + 8);
                        } else {
                            it[11] = val_arr(heap_new_array(&self->heap, 4));
                            heap_obj_set_prop_direct(&self->heap, oid, atom, it[11]);
                        }
                    }
                }
                if (!self->has_exception && !self->heap.mem.oom && val_is_arr(it[11])) {
                    heap_arr_push(&self->heap, val_as_u32(it[11]), it[3]);
                }
            }
        } else {
            if (pairs) {
                if (!vm_object_like(it[3])) {
                    vm_throw_type_error(self, STR("Iterator entry is not an object"));
                } else {
                    it[8] = vm_list_element(self, it[3], 0);
                    if (!self->has_exception) {
                        it[9] = vm_list_element(self, it[3], 1);
                    }
                }
            } else {
                it[8] = it[3];
            }
            if (!self->has_exception && !self->heap.mem.oom) {
                if (xjs_runtime_only() == 0 && callback == JS_UNDEFINED) {
                    uint32_t atom = vm_property_key(self, it[8], NULL);
                    if (!self->has_exception && !self->heap.mem.oom) {
                        heap_obj_set_prop_direct(&self->heap, oid, atom, it[9]);
                    }
                } else {
                    vm_call_value_at(self, callback, target, &it[8], pairs ? 2 : 1, self->reg_sp + 8,
                                     JS_UNDEFINED);
                }
            }
        }
        if (self->has_exception) {
            it[11] = self->exception_val;
            self->has_exception = false;
            self->exception_val = JS_UNDEFINED;
            vm_iterator_close(self, it, true, false);
            self->has_exception = true;
            self->exception_val = it[11];
            break;
        }
        if (!vm_iteration_poll(self)) {
            break;
        }
    }
    uint64_t result = target;
    vm_restore_reg_sp(self, saved_root);
    return result;
}

XJS_LOCAL void vm_restore_reg_sp(VmIsolate *self, uint32_t top) {
    self->reg_sp = top;
}

static bool vm_code_builder(JsVal fn_v) {
    return fn_v == val_native_func(NATIVE_FROM_CHAR_CODE) || fn_v == val_native_func(NATIVE_FROM_CODE_POINT);
}

// Native character builders consume a list without an 8-bit bytecode
// argument count. Get every argument before running ToNumber callbacks.
static JsVal vm_build_characters(VmIsolate *self, JsVal fn_v, JsVal src, uint32_t count, bool spread) {
    uint32_t mark = self->reg_sp;
    if (mark + 272 >= self->reg_cap) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    uint32_t saved_mark = mark;
    self->regs[mark] = src;
    self->reg_sp = mark + 1;
    uint32_t aid = val_as_u32(src);
    if (!spread) {
        aid = heap_new_array(&self->heap, count);
        if (self->heap.mem.oom) {
            vm_restore_reg_sp(self, saved_mark);
            return JS_UNDEFINED;
        }
        self->regs[mark + 1] = val_arr(aid);
        self->reg_sp = mark + 2;
        for (uint32_t i = 0; i < count; i++) {
            if ((i & 255u) == 0 && !vm_iteration_poll(self)) {
                vm_restore_reg_sp(self, saved_mark);
                return JS_UNDEFINED;
            }
            JsVal value = vm_list_element(self, src, i);
            if (self->has_exception || self->heap.mem.oom) {
                vm_restore_reg_sp(self, saved_mark);
                return JS_UNDEFINED;
            }
            heap_arr_push(&self->heap, aid, value);
        }
    }
    bool units = fn_v == val_native_func(NATIVE_FROM_CHAR_CODE);
    WideText *owner = vm_new_text(self, units ? count : count * 2);
    if (owner == NULL) {
        vm_restore_reg_sp(self, saved_mark);
        return JS_UNDEFINED;
    }
    WideText *w = owner;
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; i++) {
        if ((i & 255u) == 0 && !vm_iteration_poll(self)) {
            wide_text_release(w, &self->heap.mem);
            vm_restore_reg_sp(self, saved_mark);
            return JS_UNDEFINED;
        }
        JsVal v = array_get(&self->heap.arrs[aid], i);
        double x = vm_coerce_number(self, v);
        if (self->has_exception || self->heap.mem.oom || self->has_error) {
            wide_text_release(w, &self->heap.mem);
            vm_restore_reg_sp(self, saved_mark);
            return JS_UNDEFINED;
        }
        if (units) {
            w->units[n] = (uint16_t)(uint32_t)val_to_i32(val_num(x));
            n += 1;
        } else if (!(x >= 0.0 && x <= 1114111.0 && trunc(x) == x)) {
            wide_text_release(w, &self->heap.mem);
            self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid code point"));
            self->has_exception = true;
            vm_restore_reg_sp(self, saved_mark);
            return JS_UNDEFINED;
        } else {
            uint32_t cp = (uint32_t)x;
            if (cp > 65535) {
                cp -= 65536;
                w->units[n] = (uint16_t)(0xD800u | cp >> 10);
                n += 1;
                cp = 0xDC00u | (cp & 1023u);
            }
            w->units[n] = (uint16_t)cp;
            n += 1;
        }
    }
    uint64_t result = heap_wide_prefix(&self->heap, w, n, n);
    vm_restore_reg_sp(self, saved_mark);
    return result;
}

XJS_LOCAL JsVal vm_apply_list(VmIsolate *self, JsVal fn_v, JsVal recv, JsVal src, bool construct) {
    if (construct) {
        if (!vm_is_constructor(self, fn_v) || !vm_is_constructor(self, recv)) {
            vm_throw_type_error(self, STR("Reflect.construct requires constructors"));
            return JS_UNDEFINED;
        }
    } else if (!vm_callable(self, fn_v)) {
        vm_throw_type_error(self, STR("Expected a callable function"));
        return JS_UNDEFINED;
    }
    if (!vm_object_like(src)) {
        vm_throw_type_error(self, STR("Expected an arguments object"));
        return JS_UNDEFINED;
    }
    uint32_t mark = self->reg_sp;
    if (mark + 540 >= self->reg_cap) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    uint32_t saved_mark = mark;
    JsVal len = vm_get_prop_full(self, src, vm_intern_key_bytes(self, STR("length").ptr, 6), self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        vm_restore_reg_sp(self, saved_mark);
        return JS_UNDEFINED;
    }
    double size = floor(vm_coerce_number(self, len));
    if (self->has_exception || self->heap.mem.oom) {
        vm_restore_reg_sp(self, saved_mark);
        return JS_UNDEFINED;
    }
    if (size > 255.0) {
        if (!construct && vm_code_builder(fn_v) && size <= 536870911.0) {
            uint64_t result = vm_build_characters(self, fn_v, src, (uint32_t)size, false);
            vm_restore_reg_sp(self, saved_mark);
            return result;
        }
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Too many arguments"));
        self->has_exception = true;
        vm_restore_reg_sp(self, saved_mark);
        return JS_UNDEFINED;
    }
    uint8_t count = size > 0.0 ? (uint8_t)size : 0;
    for (uint32_t i = 0; i < count; i++) {
        JsVal value = vm_list_element(self, src, i);
        if (self->has_exception || self->heap.mem.oom) {
            vm_restore_reg_sp(self, saved_mark);
            return JS_UNDEFINED;
        }
        self->regs[mark + i] = value;
        self->reg_sp += 1;
    }
    if (construct) {
        uint64_t result2 = vm_construct_value_at(self, fn_v, &self->regs[mark], count, self->reg_sp + 8, recv);
        vm_restore_reg_sp(self, saved_mark);
        return result2;
    }
    uint64_t result3 =
        vm_call_value_at(self, fn_v, recv, &self->regs[mark], count, self->reg_sp + 8, JS_UNDEFINED);
    vm_restore_reg_sp(self, saved_mark);
    return result3;
}

// GetSetRecord observes size, has and keys exactly once, in that order.
// Callbacks can rehash either set or allocate more maps. Retain map IDs
// and insertion cursors across those calls, never pointers to entries.
static JsVal vm_set_operation(VmIsolate *self, uint32_t method, JsVal recv, uint32_t mid, JsVal other) {
    if (!vm_object_like(other)) {
        vm_throw_type_error(self, STR("Expected a set-like object"));
        return JS_UNDEFINED;
    }
    uint32_t root = self->reg_sp;
    if (root + 32 >= self->reg_cap) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    uint32_t saved_root = root;
    JsVal *r = &self->regs[root];
    for (uint32_t i = 0; i < 12; i++) {
        r[i] = JS_UNDEFINED;
    }
    r[5] = recv;
    r[6] = other;
    self->reg_sp = root + 12;
    r[7] = vm_get_prop_full(self, other, vm_intern_key_bytes(self, STR("size").ptr, 4), self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        vm_restore_reg_sp(self, saved_root);
        return JS_UNDEFINED;
    }
    double n = trunc(vm_coerce_number(self, r[7]));
    if (self->has_exception || self->heap.mem.oom) {
        vm_restore_reg_sp(self, saved_root);
        return JS_UNDEFINED;
    }
    if (n != n) {
        vm_throw_type_error(self, STR("Invalid set size"));
        vm_restore_reg_sp(self, saved_root);
        return JS_UNDEFINED;
    }
    if (n < 0.0) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Negative set size"));
        self->has_exception = true;
        vm_restore_reg_sp(self, saved_root);
        return JS_UNDEFINED;
    }
    r[8] = vm_get_prop_full(self, other, vm_intern_key_bytes(self, STR("has").ptr, 3), self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        vm_restore_reg_sp(self, saved_root);
        return JS_UNDEFINED;
    }
    if (!vm_callable(self, r[8])) {
        vm_throw_type_error(self, STR("Expected a has method"));
        vm_restore_reg_sp(self, saved_root);
        return JS_UNDEFINED;
    }
    r[9] = vm_get_prop_full(self, other, vm_intern_key_bytes(self, STR("keys").ptr, 4), self->reg_sp + 8);
    if (self->has_exception || self->heap.mem.oom) {
        vm_restore_reg_sp(self, saved_root);
        return JS_UNDEFINED;
    }
    if (!vm_callable(self, r[9])) {
        vm_throw_type_error(self, STR("Expected a keys method"));
        vm_restore_reg_sp(self, saved_root);
        return JS_UNDEFINED;
    }
    double size = (double)self->heap.maps[mid].size;
    if ((method == SET_SUBSET && size > n) || (method == SET_SUPERSET && size < n)) {
        vm_restore_reg_sp(self, saved_root);
        return JS_FALSE;
    }
    bool direct =
        method == SET_SUBSET ||
        ((method == SET_INTERSECTION || method == SET_DIFFERENCE || method == SET_DISJOINT) && size <= n);
    // union and symmetricDifference acquire the iterator before the copy.
    // difference copies first, even when keys() will mutate the receiver.
    if (method == SET_UNION || method == SET_SYMMETRIC) {
        vm_open_iterator(self, r, other, false, false, r[9]);
        if (self->has_exception || self->heap.mem.oom) {
            vm_restore_reg_sp(self, saved_root);
            return JS_UNDEFINED;
        }
    }
    uint32_t out = FREE_NONE;
    const SharedModule *m = self->mod;
    if (method <= SET_SYMMETRIC) {
        uint32_t oid = heap_new_map_obj(&self->heap, true);
        if (self->heap.mem.oom) {
            vm_restore_reg_sp(self, saved_root);
            return JS_UNDEFINED;
        }
        r[10] = val_obj(oid);
        self->heap.objs[oid].proto_obj = self->set_proto_obj;
        out = (uint32_t)(size_t)self->heap.objs[oid].native_ptr;
        if (method != SET_INTERSECTION) {
            JsMap *mp = &self->heap.maps[mid];
            for (uint32_t i = 0; i < mp->entries_len && !self->heap.mem.oom; i++) {
                JsVal k = mp->entries[i].key;
                if (k != JS_HOLE_V) {
                    heap_map_set(&self->heap, m, out, k, JS_TRUE);
                }
            }
        }
    } else {
        r[10] = JS_TRUE;
    }
    if (direct) {
        uint32_t from = method == SET_DIFFERENCE ? out : mid;
        uint32_t cursor = js_map_first_sequence(&self->heap.maps[from]);
        while (!self->has_exception && !self->has_error && !self->heap.mem.oom) {
            JsMap *mp = &self->heap.maps[from];
            uint32_t i = js_map_cursor_index(mp, cursor);
            if (i >= mp->entries_len) {
                break;
            }
            cursor = mp->entries[i].sequence + 1;
            r[11] = mp->entries[i].key;
            JsVal answer = vm_call_value_at(self, r[8], other, &r[11], 1, self->reg_sp + 8, JS_UNDEFINED);
            if (self->has_exception || self->heap.mem.oom) {
                vm_restore_reg_sp(self, saved_root);
                return JS_UNDEFINED;
            }
            bool found = vm_truthy(self, answer);
            if (method == SET_SUBSET && !found) {
                vm_restore_reg_sp(self, saved_root);
                return JS_FALSE;
            }
            if (method == SET_DISJOINT && found) {
                vm_restore_reg_sp(self, saved_root);
                return JS_FALSE;
            }
            if (method == SET_DIFFERENCE && found) {
                heap_map_delete(&self->heap, m, out, r[11]);
            }
            if (method == SET_INTERSECTION && found) {
                heap_map_set(&self->heap, m, out, r[11], JS_TRUE);
            }
            if (!vm_iteration_poll(self)) {
                break;
            }
        }
    } else {
        if (method != SET_UNION && method != SET_SYMMETRIC && !self->heap.mem.oom) {
            vm_open_iterator(self, r, other, false, false, r[9]);
        }
        while (!self->has_exception && !self->has_error && !self->heap.mem.oom) {
            vm_iterator_step(self, r, &r[3], false);
            if (self->has_exception || self->heap.mem.oom) {
                break;
            }
            vm_iterator_read(self, r, &r[3], false, false);
            if (self->has_exception || self->heap.mem.oom || r[4] == JS_TRUE) {
                break;
            }
            JsVal k = r[3];
            if (method == SET_UNION) {
                heap_map_set(&self->heap, m, out, k, JS_TRUE);
            } else if (method == SET_DIFFERENCE) {
                heap_map_delete(&self->heap, m, out, k);
            } else {
                bool found = heap_map_has(&self->heap, m, mid, k);
                if ((method == SET_SUPERSET && !found) || (method == SET_DISJOINT && found)) {
                    vm_iterator_close(self, r, false, false);
                    vm_restore_reg_sp(self, saved_root);
                    return JS_FALSE;
                }
                if (method == SET_INTERSECTION && found) {
                    heap_map_set(&self->heap, m, out, k, JS_TRUE);
                }
                if (method == SET_SYMMETRIC) {
                    if (found) {
                        heap_map_delete(&self->heap, m, out, k);
                    } else {
                        heap_map_set(&self->heap, m, out, k, JS_TRUE);
                    }
                }
            }
            if (!vm_iteration_poll(self)) {
                break;
            }
        }
    }
    uint64_t result = r[10];
    vm_restore_reg_sp(self, saved_root);
    return result;
}

// Each prototype gets distinct native identities, even for operations
// with the same name. Calling one with a different brand must throw.
static JsVal vm_collection_call(VmIsolate *self, uint32_t id, JsVal recv, const JsVal *args, uint8_t argc) {
    uint8_t kind = (uint8_t)(id >> 4);
    uint32_t method = id & 15;
    if (!val_is_obj(recv) || self->heap.objs[val_as_u32(recv)].special_kind != kind) {
        vm_throw_type_error(self, STR("Invalid collection receiver"));
        return JS_UNDEFINED;
    }
    uint32_t mid = (uint32_t)(size_t)self->heap.objs[val_as_u32(recv)].native_ptr;
    const SharedModule *m = self->mod;
    bool is_set = kind == OBJ_KIND_SET || kind == OBJ_KIND_WEAKSET;
    bool weak = kind == OBJ_KIND_WEAKMAP || kind == OBJ_KIND_WEAKSET;
    JsVal key = argc > 0 ? args[0] : JS_UNDEFINED;
    JsVal arg = argc > 1 ? args[1] : JS_UNDEFINED;
    if (XJS_UNLIKELY(val_is_f64(key) && val_raw_f64(key) == 0.0)) {
        key = val_i32(0);
    }
    switch (method) {
        case 0: {
            return heap_map_get(&self->heap, m, mid, key);
        }
        case 1: {
            if (weak && !heap_can_hold_weakly(&self->heap, key)) {
                vm_throw_type_error(self, STR("Invalid weak key"));
                return JS_UNDEFINED;
            }
            heap_map_set(&self->heap, m, mid, key, is_set ? JS_TRUE : arg);
            return recv;
        }
        case 2: {
            return val_bool(heap_map_has(&self->heap, m, mid, key));
        }
        case 3: {
            return val_bool(heap_map_delete(&self->heap, m, mid, key));
        }
        case 4: {
            heap_map_clear(&self->heap, mid);
            return JS_UNDEFINED;
        }
        case 5: {
            return val_u32(self->heap.maps[mid].size);
        }
        case 6: {
            if (!vm_callable(self, key)) {
                vm_throw_type_error(self, STR("Expected a callback"));
                return JS_UNDEFINED;
            }
            uint32_t cursor = js_map_first_sequence(&self->heap.maps[mid]);
            while (!self->has_exception && !self->has_error && !self->heap.mem.oom) {
                JsMap *mp = &self->heap.maps[mid];
                uint32_t i = js_map_cursor_index(mp, cursor);
                if (i == mp->entries_len) {
                    break;
                }
                cursor = mp->entries[i].sequence + 1;
                uint64_t params[3] = {0};
                params[0] = is_set ? mp->entries[i].key : mp->entries[i].val;
                params[1] = mp->entries[i].key;
                params[2] = recv;
                vm_call_value_at(self, key, arg, params, 3, self->reg_sp + 8, JS_UNDEFINED);
                if (!vm_iteration_poll(self)) {
                    break;
                }
            }
            return JS_UNDEFINED;
        }
        case 7:
        case 8: {
            if (weak && !heap_can_hold_weakly(&self->heap, key)) {
                vm_throw_type_error(self, STR("Invalid weak key"));
                return JS_UNDEFINED;
            }
            if (method == 8 && !vm_callable(self, arg)) {
                vm_throw_type_error(self, STR("Expected a callback"));
                return JS_UNDEFINED;
            }
            if (heap_map_has(&self->heap, m, mid, key)) {
                return heap_map_get(&self->heap, m, mid, key);
            }
            if (method == 8) {
                arg = vm_call_value_at(self, arg, JS_UNDEFINED, &key, 1, self->reg_sp + 8, JS_UNDEFINED);
                if (self->has_exception || self->has_error || self->heap.mem.oom) {
                    return JS_UNDEFINED;
                }
            }
            heap_map_set(&self->heap, m, mid, key, arg);
            return arg;
        }
        default: {
            return vm_set_operation(self, method, recv, mid, key);
        }
    }
}

// Keep native calls and descriptor cache hits in the interpreter's frame.
// Leave size-oriented, Xtensa 32 KiB I-cache, and unoptimized builds out-of-line.
#if defined(__GNUC__) && defined(__OPTIMIZE__) && !defined(__OPTIMIZE_SIZE__) && !defined(__XTENSA__)
#define VM_INLINE XJS_LOCAL __attribute__((always_inline))
#else
#define VM_INLINE XJS_LOCAL
#endif

VM_INLINE JsVal vm_call_native(VmIsolate *self, uint32_t native_id, JsVal this_v, const JsVal *args,
                               uint8_t argc, JsVal new_target) {
    if (xjs_runtime_only() || native_id < HOST_NATIVE_BASE)
        return vm_call_builtin_native(self, native_id, this_v, args, argc, new_target);

    uint32_t index = native_id - HOST_NATIVE_BASE;
    if (index >= self->heap.host_native_count) return JS_UNDEFINED;
    const HostNativeEntry *native = &self->heap.host_natives[index];
    if (!native->fn_ptr) return JS_UNDEFINED;

    JsVal previous = self->cur_new_target;
    self->cur_new_target = new_target;
    JsVal result = native->fn_ptr(self->host_vm, native->user_data, this_v, argc, args);
    self->cur_new_target = previous;
    return result;
}

static JsVal vm_call_builtin_native(VmIsolate *self, uint32_t native_id, JsVal this_v, const JsVal *args,
                                    uint8_t argc, JsVal new_target) {
    if (native_id >= NATIVE_COLLECTION && native_id < NATIVE_COLLECTION + 128) {
        return vm_collection_call(self, native_id - NATIVE_COLLECTION, this_v, args, argc);
    }
    if (native_id >= NATIVE_GEN_NEXT && native_id < NATIVE_ASYNC_GEN_NEXT + 3) {
        return vm_generator_request(self, native_id, this_v, argc > 0 ? args[0] : JS_UNDEFINED);
    }
    if (native_id == NATIVE_ITER_SELF || native_id == NATIVE_ASYNC_ITER_SELF) {
        return this_v;
    }
    if ((native_id >= NATIVE_ITER_VALUES && native_id <= NATIVE_ITER_STRING) ||
        (native_id >= NATIVE_MAP_ITER && native_id <= NATIVE_TYPED_ITER + 2)) {
        return vm_index_iterator(self, this_v, native_id);
    }
    if (native_id == NATIVE_INDEX_NEXT || (native_id >= NATIVE_MAP_NEXT && native_id <= NATIVE_STRING_NEXT)) {
        return vm_indexed_next(self, this_v, native_id);
    }
    if (native_id >= NATIVE_PROMISE_METHOD && native_id < NATIVE_PROMISE_METHOD + 3) {
        if (!val_is_promise(this_v)) {
            vm_throw_type_error(self, STR("Expected Promise receiver"));
            return JS_UNDEFINED;
        }
        uint8_t bm = BM_THEN + (uint8_t)(native_id - NATIVE_PROMISE_METHOD);
        return vm_call_builtin_method(self, this_v, bm, args, argc, self->reg_sp + 8);
    }
    if (xjs_rx_available() != 0 && native_id == NATIVE_RE_ITER_NEXT) {
        return vm_regex_iter_next(self, this_v);
    }
    if (native_id >= NATIVE_RE_SYMBOL + SYM_MATCH && native_id <= NATIVE_RE_SYMBOL + SYM_MATCH_ALL) {
        return vm_pattern_method(self, native_id - NATIVE_RE_SYMBOL, this_v, args, argc);
    }
    if (native_id >= NATIVE_STR_REPLACE && native_id <= NATIVE_STR_MATCH_ALL) {
        return vm_string_pattern(self, native_id, this_v, args, argc, false);
    }
    if (native_id == NATIVE_RE_ESCAPE) {
        if (argc == 0 || !val_is_str(args[0])) {
            vm_throw_type_error(self, STR("RegExp.escape needs a string"));
            return JS_UNDEFINED;
        }
        const uint8_t *text = NULL;
        uint32_t length = 0;
        vm_get_str_slice(self, args[0], &text, &length);
        if (self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        return regex_escape(&self->heap, text, length);
    }
    if (native_id == NATIVE_RE_COMPILE) {
        return vm_regex_compile(self, this_v, args, argc);
    }
    if (native_id >= NATIVE_REGEXP && native_id < NATIVE_RE_FLAG_BASE + 8) {
        return vm_regex_native(self, native_id, this_v, args, argc, new_target);
    }
    if (native_id == NATIVE_ERROR_STRING) {
        if (!vm_object_like(this_v)) {
            vm_throw_type_error(self, STR("Invalid error receiver"));
            return JS_UNDEFINED;
        }
        JsVal name = vm_get_prop_full(self, this_v, ATOM_NAME, self->reg_sp + 16);
        if (self->has_exception) {
            return JS_UNDEFINED;
        }
        name = name == JS_UNDEFINED ? val_shared_str(ATOM_ERROR) : vm_coerce_string(self, name);
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        heap_pin_val(&self->heap, name);
        uint64_t saved_name = name;
        JsVal msg = vm_get_prop_full(self, this_v, ATOM_MESSAGE, self->reg_sp + 16);
        if (msg == JS_UNDEFINED || self->has_exception) {
            uint64_t result2 = name;
            heap_unpin_val(&self->heap, saved_name);
            return result2;
        }
        msg = vm_coerce_string(self, msg);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_name);
            return JS_UNDEFINED;
        }
        const uint8_t *p = NULL;
        uint32_t n = 0;
        vm_get_str_slice(self, msg, &p, &n);
        if (n == 0) {
            uint64_t result3 = name;
            heap_unpin_val(&self->heap, saved_name);
            return result3;
        }
        vm_get_str_slice(self, name, &p, &n);
        if (n == 0) {
            uint64_t result4 = msg;
            heap_unpin_val(&self->heap, saved_name);
            return result4;
        }
        uint64_t result5 = vm_concat_strings(
            self,
            vm_concat_strings(self, name, val_local_str(heap_new_local_str(&self->heap, STR(": ").ptr, 2))),
            msg);
        heap_unpin_val(&self->heap, saved_name);
        return result5;
    }
    if (native_id >= STR_METHOD_BASE && native_id <= STR_METHOD_BASE + BM_REPEAT) {
        if (this_v == JS_NULL || this_v == JS_UNDEFINED) {
            vm_throw_type_error(self, STR("String method requires a receiver"));
            return JS_UNDEFINED;
        }
        if (native_id == STR_METHOD_BASE + BM_SPLIT) {
            return vm_split_string(self, this_v, args, argc);
        }
        JsVal recv = this_v;
        if (!val_is_str(recv)) {
            recv = vm_coerce_string(self, recv);
            if (self->has_exception || self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            heap_pin_val(&self->heap, recv);
            JsVal result = vm_call_builtin_method(self, recv, (uint8_t)(native_id - STR_METHOD_BASE), args,
                                                  argc, self->reg_sp + 16);
            heap_unpin_val(&self->heap, recv);
            return result;
        }
        return vm_call_builtin_method(self, recv, (uint8_t)(native_id - STR_METHOD_BASE), args, argc,
                                      self->reg_sp + 16);
    }
    if (native_id == NATIVE_FROM_CHAR_CODE || native_id == NATIVE_FROM_CODE_POINT) {
        uint8_t buf[1024] = {0};
        uint32_t n = 0;
        for (uint8_t i = 0; i < argc; i++) {
            JsVal num = val_num(vm_coerce_number(self, args[i]));
            if (self->has_exception || self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            uint32_t cp = 0;
            if (native_id == NATIVE_FROM_CHAR_CODE) {
                cp = (uint32_t)val_to_i32(num) & 65535u;
            } else {
                double x = val_as_f64(num);
                if (!(x >= 0.0 && x <= 1114111.0 && trunc(x) == x)) {
                    self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid code point"));
                    self->has_exception = true;
                    return JS_UNDEFINED;
                }
                cp = (uint32_t)x;
            }
            utf8_append(buf, &n, cp);
        }
        return val_local_str(heap_new_local_str(&self->heap, buf, n));
    }
    if (native_id == NATIVE_ARRAY_IS_ARRAY) {
        return val_bool(argc > 0 && vm_is_array(self, args[0]));
    }
    if (native_id == NATIVE_ARRAY_FROM || native_id == NATIVE_ARRAY) {
        if (native_id == NATIVE_ARRAY && argc == 1 && val_is_num(args[0])) {
            double len = val_as_f64(args[0]);
            if (len >= 0.0 && len <= 4294967295.0 && trunc(len) == len) {
                return val_arr(heap_new_array_len(&self->heap, (uint32_t)len));
            }
            self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid array length"));
            self->has_exception = true;
            return JS_UNDEFINED;
        }
        if (native_id == NATIVE_ARRAY) {
            uint32_t id = heap_new_array(&self->heap, 4);
            for (uint8_t i = 0; i < argc; i++) {
                heap_arr_push(&self->heap, id, args[i]);
            }
            return val_arr(id);
        }
        if (argc == 0 || args[0] == JS_NULL || args[0] == JS_UNDEFINED ||
            (argc > 1 && args[1] != JS_UNDEFINED && !vm_callable(self, args[1]))) {
            vm_throw_type_error(self, STR("Invalid Array.from arguments"));
            return JS_UNDEFINED;
        }
        return vm_spread_into_array(self, FREE_NONE, args[0], true, argc > 1 ? args[1] : JS_UNDEFINED,
                                    argc > 2 ? args[2] : JS_UNDEFINED, this_v);
    }
    if ((native_id >= NATIVE_SYMBOL && native_id <= NATIVE_SYMBOL_VALUE) || native_id == NATIVE_SYMBOL_DESC ||
        native_id == NATIVE_SYMBOL_PRIMITIVE) {
        return vm_symbol_call(self, native_id, this_v, argc > 0 ? args[0] : JS_UNDEFINED, new_target);
    }
    if (native_id == NATIVE_OBJECT_DEFINE || native_id == NATIVE_REFLECT_DEFINE) {
        if (argc < 3) {
            vm_throw_type_error(self, STR("Expected three arguments"));
            return JS_UNDEFINED;
        }
        return vm_define_property(self, args[0], args[1], args[2], native_id == NATIVE_REFLECT_DEFINE);
    }
    if (native_id == NATIVE_OBJECT_DESC) {
        return vm_describe_property(self, argc > 0 ? args[0] : JS_UNDEFINED, argc > 1 ? args[1] : JS_UNDEFINED);
    }
    if (native_id == NATIVE_OWN_KEYS || native_id == NATIVE_OBJECT_NAMES ||
        native_id == NATIVE_OBJECT_SYMBOLS) {
        return vm_own_property_names(self, argc > 0 ? args[0] : JS_UNDEFINED, native_id);
    }
    if (native_id == NATIVE_OBJECT) {
        if (argc == 0 || args[0] == JS_NULL || args[0] == JS_UNDEFINED) {
            return val_obj(heap_new_object(&self->heap));
        }
        return args[0];
    }
    if (native_id == NATIVE_SET_PROTO) {
        if (argc < 2 || args[0] == JS_NULL || args[0] == JS_UNDEFINED ||
            (args[1] != JS_NULL && !vm_object_like(args[1]))) {
            vm_throw_type_error(self, STR("Expected an object or null prototype"));
            return JS_UNDEFINED;
        }
        if (vm_object_like(args[0]) && !vm_set_prototype(self, args[0], args[1]) && !self->has_exception) {
            vm_throw_type_error(self, STR("Cannot set prototype"));
        }
        return args[0];
    }
    if (native_id == NATIVE_OBJECT_CREATE) {
        if (argc == 0 || (args[0] != JS_NULL && !vm_object_like(args[0]))) {
            vm_throw_type_error(self, STR("Invalid object prototype"));
            return JS_UNDEFINED;
        }
        return vm_new_with_parent(self, args[0]);
    }
    if (native_id == NATIVE_OBJECT_HAS_OWN) {
        if (argc == 0 || args[0] == JS_NULL || args[0] == JS_UNDEFINED) {
            vm_throw_type_error(self, STR("Cannot convert null or undefined to object"));
            return JS_UNDEFINED;
        }
        return val_bool(vm_has_own(self, args[0], argc > 1 ? args[1] : JS_UNDEFINED));
    }
    if (native_id == NATIVE_OBJECT_IS) {
        JsVal x = argc > 0 ? args[0] : JS_UNDEFINED;
        JsVal y = argc > 1 ? args[1] : JS_UNDEFINED;
        return val_bool(vm_same_value(self, x, y));
    }
    if (native_id == NATIVE_BIGINT) {
        if (new_target != JS_UNDEFINED) {
            vm_throw_type_error(self, STR("BigInt is not a constructor"));
            return JS_UNDEFINED;
        }
        JsVal value = argc == 0 ? JS_UNDEFINED : vm_to_primitive(self, args[0], false, false);
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        return vm_to_bigint(self, value, false);
    }
    if (native_id == NATIVE_BIG_SIGNED || native_id == NATIVE_BIG_UNSIGNED) {
        double width = argc == 0 ? 0.0 : trunc(vm_coerce_number(self, args[0]));
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        if (width != width) {
            width = 0.0;
        }
        if (width < 0.0 || width > 9007199254740991.0) {
            self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid bit count"));
            self->has_exception = true;
            return JS_UNDEFINED;
        }
        JsVal v = vm_require_bigint(self, argc > 1 ? args[1] : JS_UNDEFINED);
        if (!val_is_bigint(v)) {
            return JS_UNDEFINED;
        }
        BigDigits x = {0};
        BigDigits result = {0};
        heap_big_view(&self->heap, v, &x);
        bool want_sign = native_id == NATIVE_BIG_SIGNED;
        if (width > (double)(x.len * 32) && (want_sign || !x.neg)) {
            return v;
        }
        if (width >= 2147483648.0) {
            self->exception_val = vm_named_error(self, STR("RangeError"), STR("BigInt is too large"));
            self->has_exception = true;
            return JS_UNDEFINED;
        }
        if (!big_narrow(&result, &self->heap.mem, &x, (uint32_t)width, want_sign)) {
            big_release(&result, &self->heap.mem);
            return JS_UNDEFINED;
        }
        uint64_t result6 = heap_big_adopt(&self->heap, &result);
        big_release(&result, &self->heap.mem);
        return result6;
    }
    if (native_id == NATIVE_BIGINT64_ARRAY || native_id == NATIVE_BIGUINT64_ARRAY) {
        if (new_target != val_native_func(native_id)) {
            vm_throw_type_error(self, STR("TypedArray requires new"));
            return JS_UNDEFINED;
        }
        uint8_t kind = native_id == NATIVE_BIGINT64_ARRAY ? TYPED_BIGINT64 : TYPED_BIGUINT64;
        JsVal input = argc > 0 ? args[0] : JS_UNDEFINED;
        if (val_is_bigint(input)) {
            vm_throw_type_error(self, STR("Invalid array length"));
            return JS_UNDEFINED;
        }
        double size = val_is_arr(input)
                          ? (double)self->heap.arrs[val_as_u32(input)].len
                          : (val_is_typed(input) ? (double)self->heap.typeds[val_as_u32(input)].len
                                                 : trunc(vm_val_to_f64(self, input)));
        if (size != size) {
            size = 0.0;
        }
        if (size < 0.0 || size > 536870911.0) {
            self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid array length"));
            self->has_exception = true;
            return JS_UNDEFINED;
        }
        uint32_t count = (uint32_t)size;
        uint32_t tid = heap_new_typed_array(&self->heap, kind, count);
        if (self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        if (val_is_arr(input) || val_is_typed(input)) {
            for (uint32_t i = 0; i < count; i++) {
                JsVal v = val_is_arr(input) ? array_get(&self->heap.arrs[val_as_u32(input)], i)
                                            : heap_typed_get(&self->heap, val_as_u32(input), i);
                if (!vm_typed_write(self, tid, i, v)) {
                    return JS_UNDEFINED;
                }
            }
        }
        return val_typed(tid);
    }
    if (native_id == NATIVE_NUMBER) {
        return argc == 0 ? val_i32(0) : vm_number_value(self, args[0]);
    }
    if (native_id == NATIVE_BOOLEAN) {
        return val_bool(argc > 0 && vm_truthy(self, args[0]));
    }
    if (native_id == NATIVE_STRING) {
        if (argc == 0) {
            return val_local_str(heap_new_local_str(&self->heap, (const uint8_t *)"", 0));
        }
        return val_is_symbol(args[0]) ? vm_string_value(self, args[0]) : vm_coerce_string(self, args[0]);
    }
    if (native_id == NATIVE_BIGINT_STR || native_id == NATIVE_BIGINT_VALUE ||
        native_id == NATIVE_BIGINT_LOCALE) {
        this_v = vm_unbox_primitive(self, this_v);
        if (!val_is_bigint(this_v)) {
            vm_throw_type_error(self, STR("Expected BigInt receiver"));
            return JS_UNDEFINED;
        }
        if (native_id == NATIVE_BIGINT_VALUE) {
            return this_v;
        }
        if (native_id == NATIVE_BIGINT_LOCALE) {
            return heap_big_string(&self->heap, this_v, 10);
        }
        double radix = (argc == 0 || args[0] == JS_UNDEFINED) ? 10.0 : trunc(vm_coerce_number(self, args[0]));
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        if (!(radix >= 2.0 && radix <= 36.0)) {
            self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid radix"));
            self->has_exception = true;
            return JS_UNDEFINED;
        }
        return heap_big_string(&self->heap, this_v, (uint32_t)radix);
    }
    if (native_id == NATIVE_APPLY) {
        JsVal recv = argc > 0 ? args[0] : JS_UNDEFINED;
        if (argc > 1 && args[1] != JS_NULL && args[1] != JS_UNDEFINED) {
            return vm_apply_list(self, this_v, recv, args[1], false);
        }
        return vm_call_value_at(self, this_v, recv, args, 0, self->reg_sp + 16, JS_UNDEFINED);
    }
    if (native_id == NATIVE_CALL) {
        if (argc == 0) {
            return vm_call_value_at(self, this_v, JS_UNDEFINED, args, 0, self->reg_sp + 16, JS_UNDEFINED);
        }
        return vm_call_value_at(self, this_v, args[0], &args[1], argc - 1, self->reg_sp + 16, JS_UNDEFINED);
    }
    if (native_id == NATIVE_AT) {
        if (argc > 0 && (val_is_bigint(args[0]) || val_is_symbol(args[0]))) {
            vm_throw_type_error(self, STR("Invalid index"));
            return JS_UNDEFINED;
        }
        if (!val_is_arr(this_v) && !val_is_typed(this_v)) {
            if (this_v == JS_NULL || this_v == JS_UNDEFINED) {
                vm_throw_type_error(self, STR("Array.at requires a receiver"));
                return JS_UNDEFINED;
            }
            uint32_t la = vm_intern_key_bytes(self, (const uint8_t *)"length", 6);
            JsVal length = vm_get_prop_full(self, this_v, la, self->reg_sp + 16);
            if (self->has_exception) {
                return JS_UNDEFINED;
            }
            if (val_is_bigint(length) || val_is_symbol(length)) {
                vm_throw_type_error(self, STR("Invalid length"));
                return JS_UNDEFINED;
            }
            int32_t count = vm_str_index(self, length);
            int32_t at = argc > 0 ? vm_str_index(self, args[0]) : 0;
            if (at < 0 && count > 0) {
                at += count;
            }
            if (at < 0 || at >= count) {
                return JS_UNDEFINED;
            }
            return vm_get_prop_full(self, this_v, vm_val_to_key_atom(self, val_i32(at)), self->reg_sp + 16);
        }
        uint32_t id = val_as_u32(this_v);
        int32_t size = (int32_t)(val_is_arr(this_v) ? self->heap.arrs[id].len : self->heap.typeds[id].len);
        int32_t idx = argc > 0 ? vm_str_index(self, args[0]) : 0;
        if (idx < 0) {
            idx += size;
        }
        if (idx < 0 || idx >= size) {
            return JS_UNDEFINED;
        }
        return val_is_arr(this_v) ? vm_array_element(self, id, (uint32_t)idx, FREE_NONE)
                                  : heap_typed_get(&self->heap, id, (uint32_t)idx);
    }
    {
        if (native_id == NATIVE_BRIDGE_INC) {
            if (argc >= 1 && val_is_i32(args[0])) {
                return val_i32(val_as_i32(args[0]) + 1);
            }
            return val_num((argc >= 1 ? val_as_f64(args[0]) : 0.0) + 1.0);
        } else if (native_id == NATIVE_MAP_GET || native_id == NATIVE_MAP_SET || native_id == NATIVE_MAP_ADD ||
                   native_id == NATIVE_MAP_HAS || native_id == NATIVE_MAP_DELETE ||
                   native_id == NATIVE_MAP_CLEAR) {
            // Preserve the original native IDs in older bytecode.
            uint32_t kind = native_id == NATIVE_MAP_ADD ? OBJ_KIND_SET : OBJ_KIND_MAP;
            if (native_id >= NATIVE_MAP_HAS && val_is_obj(this_v) &&
                self->heap.objs[val_as_u32(this_v)].special_kind == OBJ_KIND_SET) {
                kind = OBJ_KIND_SET;
            }
            uint32_t method = native_id - (native_id >= NATIVE_MAP_ADD ? NATIVE_MAP_SET : NATIVE_MAP_GET);
            return vm_collection_call(self, (kind << 4) + method, this_v, args, argc);
        } else if (native_id == NATIVE_PRINT) {
            if (!self->quiet_print) {
                for (uint8_t i = 0; i < argc; i++) {
                    if (i > 0) {
                        printf(" ");
                    }
                    vm_print_val_inline(self, args[i]);
                }
                printf("\n");
            }
            return JS_UNDEFINED;
        } else if (native_id == NATIVE_JSON_STRINGIFY) {
            return vm_json_stringify(self, argc > 0 ? args[0] : JS_UNDEFINED, argc > 1 ? args[1] : JS_UNDEFINED,
                                     argc > 2 ? args[2] : JS_UNDEFINED);
        } else if (native_id == NATIVE_JSON_PARSE) {
            return vm_json_parse(self, argc > 0 ? args[0] : JS_UNDEFINED, argc > 1 ? args[1] : JS_UNDEFINED);
        } else if (native_id == NATIVE_OBJ_KEYS) {
            if (argc == 0 || args[0] == JS_NULL || args[0] == JS_UNDEFINED) {
                vm_throw_type_error(self, STR("Cannot convert null or undefined to object"));
                return JS_UNDEFINED;
            }
            return vm_collect_keys(self, args[0], false);
        } else if (native_id == NATIVE_OBJ_FREEZE || native_id == NATIVE_OBJ_PREVENT ||
                   native_id == NATIVE_OBJ_SEAL) {
            if (argc == 0) {
                return JS_UNDEFINED;
            }
            vm_restrict_object(self, args[0], native_id == NATIVE_OBJ_FREEZE, native_id == NATIVE_OBJ_SEAL);
            return args[0];
        } else if (native_id == NATIVE_OBJ_IS_FROZEN || native_id == NATIVE_OBJ_IS_SEALED) {
            return val_bool(argc == 0 || vm_is_frozen(self, args[0], native_id == NATIVE_OBJ_IS_SEALED));
        } else if (native_id == NATIVE_OBJ_EXTENSIBLE) {
            return val_bool(argc != 0 && vm_is_extensible(self, args[0]));
        } else if (native_id == NATIVE_MATH_SQRT) {
            return argc >= 1 ? val_f64(sqrt(vm_coerce_number(self, args[0]))) : VAL_CANON_NAN;
        } else if (native_id == NATIVE_MATH_MIN || native_id == NATIVE_MATH_MAX) {
            bool biggest = native_id == NATIVE_MATH_MAX;
            double acc = biggest ? -1.0 / 0.0 : 1.0 / 0.0;
            for (uint8_t i = 0; i < argc; i++) {
                if (val_is_bigint(args[i])) {
                    vm_throw_type_error(self, STR("Cannot convert BigInt to Number"));
                    return JS_UNDEFINED;
                }
                double x = vm_val_to_f64(self, args[i]);
                if (x != x || (biggest ? x > acc : x < acc)) {
                    acc = x;
                }
            }
            return val_num(acc);
        } else if (native_id == NATIVE_PROMISE_RESOLVE) {
            JsVal rv = argc >= 1 ? args[0] : JS_UNDEFINED;
            if (val_is_promise(rv)) {
                return rv;
            }
            uint32_t pid = heap_new_promise(&self->heap);
            if (self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            vm_promise_resolve_val(self, pid, rv);
            return val_promise(pid);
        } else if (native_id == NATIVE_PROMISE_REJECT) {
            JsVal rj = argc >= 1 ? args[0] : JS_UNDEFINED;
            uint32_t pid = heap_new_promise(&self->heap);
            if (self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            vm_promise_reject_val(self, pid, rj);
            return val_promise(pid);
        } else if (native_id == NATIVE_PROMISE_ALL) {
            return vm_promise_join(self, argc >= 1 ? args[0] : JS_UNDEFINED, true);
        } else if (native_id == NATIVE_PROMISE_RACE) {
            return vm_promise_join(self, argc >= 1 ? args[0] : JS_UNDEFINED, false);
        } else if (native_id == NATIVE_QUEUE_MICROTASK) {
            if (argc >= 1 && val_is_func(args[0])) {
                heap_enqueue_job(&self->heap, JOB_CALLBACK, 0, 0, args[0]);
            }
            return JS_UNDEFINED;
        } else {
            return JS_UNDEFINED;
        }
    }
}

static void vm_promise_attach_reaction(VmIsolate *self, uint32_t pid, uint32_t rid) {
    if (pid >= self->heap.promises_len || rid == FREE_NONE) {
        return;
    }
    JsPromise *p = &self->heap.promises[pid];
    bool late = p->state == PROMISE_REJECTED && (p->flags & PROMISE_HANDLED) == 0;
    p->flags |= PROMISE_HANDLED;
    if (p->state == PROMISE_PENDING) {
        if (p->reactions_tail == FREE_NONE) {
            p->reactions_head = rid;
            p->reactions_tail = rid;
        } else {
            self->heap.reactions[p->reactions_tail].next_reaction = rid;
            p->reactions_tail = rid;
        }
    } else {
        uint8_t is_rej = p->state == PROMISE_REJECTED ? 1 : 0;
        PromiseReaction *rx = &self->heap.reactions[rid];
        if (rx->kind == REACT_ASYNC_RESUME) {
            heap_enqueue_job(&self->heap, JOB_ASYNC_RESUME, is_rej, rx->aux_id, p->result);
        } else {
            heap_enqueue_job(&self->heap, JOB_REACTION, is_rej, rid, p->result);
        }
    }
    if (late && xjs_runtime_only() == 0) {
        void (*cb)(void *, uint64_t, uint64_t, bool) = self->rejection_fn;
        if (cb) {
            cb(self->rejection_opaque, val_promise(pid), p->result, true);
        }
    }
}

// Consuming a resolver is separate from settling its promise. A pending
// thenable may take arbitrarily long to call either of its own resolvers.
XJS_LOCAL void vm_promise_resolve_val(VmIsolate *self, uint32_t pid, JsVal v) {
    if (pid >= self->heap.promises_len || (self->heap.promises[pid].flags & PROMISE_LOCKED) != 0) {
        return;
    }
    self->heap.promises[pid].flags |= PROMISE_LOCKED;
    vm_resolve_pending(self, pid, v);
}

XJS_LOCAL void vm_promise_reject_val(VmIsolate *self, uint32_t pid, JsVal reason) {
    if (pid >= self->heap.promises_len || (self->heap.promises[pid].flags & PROMISE_LOCKED) != 0) {
        return;
    }
    self->heap.promises[pid].flags |= PROMISE_LOCKED;
    vm_settle_promise(self, pid, 1, reason);
}

XJS_LOCAL bool vm_callable(VmIsolate *self, JsVal v) {
    if (val_is_func(v)) {
        return true;
    }
    if (xjs_runtime_only() != 0 || !val_is_obj(v)) {
        return false;
    }
    JsObject *obj = &self->heap.objs[val_as_u32(v)];
    if (val_as_u32(v) == self->function_proto_obj || obj->special_kind == OBJ_KIND_BOUND_FN ||
        obj->special_kind == OBJ_KIND_REVOKER) {
        return true;
    }
    if (obj->special_kind == OBJ_KIND_PROXY && obj->aux != NULL) {
        JsVal flags = obj->aux->aux_val2;
        return val_is_i32(flags) ? val_as_u32(flags) != 0 : val_is_func(obj->aux->aux_val0);
    }
    return false;
}

static inline bool vm_stdlib_prop_ok(const VmIsolate *self, uint32_t oid, uint32_t expect_shape,
                                     uint32_t expect_descs_len, const StdlibPropGuard *g) {
    if (oid >= self->heap.objs_len || g->val == JS_UNDEFINED) {
        return false;
    }
    const JsObject *o = &self->heap.objs[oid];
    if (o->shape_id != expect_shape || o->proto_obj != self->object_proto_obj) {
        return false;
    }
    const JsObjectAux *aux = o->aux;
    uint32_t dlen = aux != NULL ? aux->descs_len : 0u;
    if (dlen != expect_descs_len || (aux != NULL && aux->null_proto != 0)) {
        return false;
    }
    if (g->desc_idx != 0xFFFFu &&
        (aux == NULL || g->desc_idx >= dlen ||
         (aux->descs[g->desc_idx].flags & (PROP_DELETED | PROP_ACCESSOR)) != 0)) {
        return false;
    }
    return heap_obj_read_slot(o, g->slot) == g->val;
}

static inline bool vm_stdlib_species_ok(const VmIsolate *self, uint32_t static_oid, uint32_t expect_shape,
                                        uint16_t sp_di, JsVal expect_getter) {
    if (static_oid >= self->heap.objs_len || expect_getter == JS_UNDEFINED) {
        return false;
    }
    const JsObject *so = &self->heap.objs[static_oid];
    if (so->shape_id != expect_shape || so->aux == NULL || sp_di >= so->aux->descs_len) {
        return false;
    }
    const JsPropDesc *d = &so->aux->descs[sp_di];
    return (d->flags & (PROP_DELETED | PROP_ACCESSOR)) == PROP_ACCESSOR && d->getter == expect_getter;
}

static inline bool vm_array_stdlib_fast_ok(VmIsolate *self, uint32_t aid, uint8_t bm_id) {
    if (self->function_proto_obj == NO_PROTO) {
        return true;
    }
    if (!self->stdlib_fast_ready || bm_id >= 24 || aid >= self->heap.arrs_len) {
        return false;
    }
    const JsArray *arr = &self->heap.arrs[aid];
    if (arr->prop_obj != NO_PROTO || arr->arguments_object != 0) {
        return false;
    }
    if (!vm_stdlib_prop_ok(self, self->array_proto_obj, self->stdlib_arr_proto_shape,
                           self->stdlib_arr_proto_descs_len, &self->stdlib_arr_bm[bm_id])) {
        return false;
    }
    if (bm_id == BM_SLICE || bm_id == BM_MAP || bm_id == BM_FILTER) {
        if (!vm_stdlib_prop_ok(self, self->array_proto_obj, self->stdlib_arr_proto_shape,
                               self->stdlib_arr_proto_descs_len, &self->stdlib_arr_ctor_prop) ||
            !vm_stdlib_species_ok(self, self->stdlib_arr_static_obj, self->stdlib_arr_static_shape,
                                  self->stdlib_arr_species_di, self->stdlib_arr_species_getter)) {
            return false;
        }
    }
    return !vm_indexed_parent(self, aid);
}

static inline bool vm_promise_stdlib_fast_ok(const VmIsolate *self, uint32_t pid, uint8_t bm_id) {
    if (self->promise_proto_obj == NO_PROTO) {
        return true;
    }
    if (!self->stdlib_fast_ready || pid >= self->heap.promises_len) {
        return false;
    }
    if (self->heap.promises[pid].props_or_next != NO_PROTO) {
        return false;
    }
    if (!vm_stdlib_prop_ok(self, self->promise_proto_obj, self->stdlib_prom_proto_shape,
                           self->stdlib_prom_proto_descs_len, &self->stdlib_prom_ctor_prop) ||
        !vm_stdlib_species_ok(self, self->stdlib_prom_static_obj, self->stdlib_prom_static_shape,
                              self->stdlib_prom_species_di, self->stdlib_prom_species_getter) ||
        !vm_stdlib_prop_ok(self, self->promise_proto_obj, self->stdlib_prom_proto_shape,
                           self->stdlib_prom_proto_descs_len, &self->stdlib_prom_then)) {
        return false;
    }
    if (bm_id == 15u) { // BM_CATCH
        return vm_stdlib_prop_ok(self, self->promise_proto_obj, self->stdlib_prom_proto_shape,
                                 self->stdlib_prom_proto_descs_len, &self->stdlib_prom_catch);
    }
    return bm_id == 14u; // BM_THEN
}

static void vm_resolve_pending(VmIsolate *self, uint32_t pid, JsVal v) {
    if (self->heap.promises[pid].state != PROMISE_PENDING) {
        return;
    }
    JsVal then_fn = JS_UNDEFINED;
    if (val_is_promise(v) && val_as_u32(v) == pid) {
        JsVal msg = val_local_str(
            heap_new_local_str(&self->heap, (const uint8_t *)"Chaining cycle detected for promise", 35));
        vm_settle_promise(self, pid, 1, vm_make_builtin_error(self, CLASS_ID_TYPEERROR, &msg, 1));
        return;
    }
    bool direct = val_is_promise(v) && vm_promise_stdlib_fast_ok(self, val_as_u32(v), 14u);
    if (!direct && vm_object_like(v)) {
        // Get "then" once, synchronously. The getter may allocate or re-enter JS.
        uint32_t root = self->reg_sp;
        if (root + 272 >= self->reg_cap) {
            self->has_error = true;
            return;
        }
        self->regs[root] = val_promise(pid);
        self->regs[root + 1] = v;
        self->reg_sp = root + 2;
        uint32_t key = vm_intern_key_bytes(self, (const uint8_t *)"then", 4);
        then_fn = vm_get_prop_full(self, v, key, root + 8);
        self->reg_sp = root;
        if (self->has_exception) {
            JsVal err = self->exception_val;
            self->has_exception = false;
            self->exception_val = JS_UNDEFINED;
            vm_settle_promise(self, pid, 1, err);
            return;
        }
    }
    if (direct || vm_callable(self, then_fn)) {
        uint32_t rid = heap_new_reaction(&self->heap, REACT_THENABLE, pid, 0, 0, then_fn, JS_UNDEFINED);
        if (rid != FREE_NONE) {
            heap_enqueue_job(&self->heap, JOB_REACTION, 0, rid, v);
        }
        return;
    }
    vm_settle_promise(self, pid, 0, v);
}

static void vm_settle_promise(VmIsolate *self, uint32_t pid, uint8_t rejected, JsVal v) {
    JsPromise *p = &self->heap.promises[pid];
    if (p->state != PROMISE_PENDING) {
        return;
    }
    p->state = rejected != 0 ? PROMISE_REJECTED : PROMISE_FULFILLED;
    p->result = v;
    uint32_t rid = p->reactions_head;
    p->reactions_head = FREE_NONE;
    p->reactions_tail = FREE_NONE;
    while (rid != FREE_NONE && rid < self->heap.reactions_len) {
        uint32_t nxt = self->heap.reactions[rid].next_reaction;
        self->heap.reactions[rid].next_reaction = FREE_NONE;
        if (self->heap.reactions[rid].kind == REACT_ASYNC_RESUME) {
            heap_enqueue_job(&self->heap, JOB_ASYNC_RESUME, rejected, self->heap.reactions[rid].aux_id, v);
        } else {
            heap_enqueue_job(&self->heap, JOB_REACTION, rejected, rid, v);
        }
        rid = nxt;
    }
    if (rejected != 0 && (p->flags & PROMISE_HANDLED) == 0 && xjs_runtime_only() == 0) {
        void (*cb)(void *, uint64_t, uint64_t, bool) = self->rejection_fn;
        if (cb) {
            cb(self->rejection_opaque, val_promise(pid), v, false);
        }
    }
}

XJS_LOCAL JsVal vm_promise_then(VmIsolate *self, uint32_t pid, JsVal on_ful, JsVal on_rej) {
    uint32_t child = heap_new_promise(&self->heap);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t rid = heap_new_reaction(&self->heap, REACT_THEN, child, 0, 0,
                                     vm_callable(self, on_ful) ? on_ful : JS_UNDEFINED,
                                     vm_callable(self, on_rej) ? on_rej : JS_UNDEFINED);
    if (rid != FREE_NONE) {
        vm_promise_attach_reaction(self, pid, rid);
    }
    return val_promise(child);
}

XJS_LOCAL JsVal vm_promise_finally(VmIsolate *self, uint32_t pid, JsVal on_fin) {
    uint32_t child = heap_new_promise(&self->heap);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t rid = heap_new_reaction(&self->heap, REACT_FINALLY, child, 0, 0,
                                     vm_callable(self, on_fin) ? on_fin : JS_UNDEFINED, JS_UNDEFINED);
    if (rid != FREE_NONE) {
        vm_promise_attach_reaction(self, pid, rid);
    }
    return val_promise(child);
}

static JsVal vm_promise_join(VmIsolate *self, JsVal arr_v, bool all) {
    uint32_t out_pid = heap_new_promise(&self->heap);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (!val_is_arr(arr_v)) {
        JsVal msg = all ? val_local_str(
                              heap_new_local_str(&self->heap, (const uint8_t *)"Promise.all expects Array", 25))
                        : val_local_str(heap_new_local_str(&self->heap,
                                                           (const uint8_t *)"Promise.race expects Array", 26));
        vm_promise_reject_val(self, out_pid, vm_make_builtin_error(self, CLASS_ID_TYPEERROR, &msg, 1));
        return val_promise(out_pid);
    }
    uint32_t in_aid = val_as_u32(arr_v);
    uint32_t n = self->heap.arrs[in_aid].len;
    uint32_t asid = 0;
    if (all) {
        uint32_t res_aid = heap_new_array_len(&self->heap, n);
        if (self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        if (n == 0) {
            vm_promise_resolve_val(self, out_pid, val_arr(res_aid));
            return val_promise(out_pid);
        }
        asid = heap_new_all_state(&self->heap, res_aid, out_pid, n);
        if (asid == FREE_NONE) {
            return JS_UNDEFINED;
        }
    }
    uint32_t root = self->reg_sp;
    if (root + 2 >= self->reg_cap) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    self->regs[root] = arr_v;
    self->reg_sp = root + 2;
    for (uint32_t i = 0; i < n; i++) {
        JsVal item = array_get(&self->heap.arrs[in_aid], i);
        uint32_t rid = heap_new_reaction(&self->heap, all ? REACT_ALL : REACT_RACE, out_pid, asid, i,
                                         JS_UNDEFINED, JS_UNDEFINED);
        if (rid == FREE_NONE) {
            break;
        }
        uint32_t item_pid = val_as_u32(item);
        if (!val_is_promise(item)) {
            item_pid = heap_new_promise(&self->heap);
            if (self->heap.mem.oom) {
                break;
            }
            // The pending reaction owns the output and Promise.all state.
            self->regs[root + 1] = val_promise_resolver(rid | FUNC_REACTION_BIT, false);
            vm_promise_resolve_val(self, item_pid, item);
        }
        vm_promise_attach_reaction(self, item_pid, rid);
    }
    self->reg_sp = root;
    return val_promise(out_pid);
}

static void vm_call_resolver_fn(VmIsolate *self, uint32_t raw, const JsVal *args, uint8_t argc) {
    uint32_t pid = raw & FUNC_RESOLVER_ID_MASK;
    bool is_rej = (raw & FUNC_RESOLVER_REJ_BIT) != 0;
    JsVal v = argc >= 1 ? args[0] : JS_UNDEFINED;
    if ((pid & FUNC_REACTION_BIT) != 0) {
        // Both callbacks share this reaction. Drop its target before invoking
        // getters so a re-entrant or late second call cannot win.
        uint32_t rid = pid & ~FUNC_REACTION_BIT;
        if (rid >= self->heap.reactions_len) {
            return;
        }
        pid = self->heap.reactions[rid].target_promise;
        if (pid == FREE_NONE) {
            return;
        }
        self->heap.reactions[rid].target_promise = FREE_NONE;
        if (is_rej) {
            vm_settle_promise(self, pid, 1, v);
        } else {
            vm_resolve_pending(self, pid, v);
        }
        return;
    }
    if (is_rej) {
        vm_promise_reject_val(self, pid, v);
    } else {
        vm_promise_resolve_val(self, pid, v);
    }
}

XJS_HOT_INLINE JsVal vm_read_capture(VmIsolate *self, uint32_t closure, uint8_t index) {
    uint32_t id = closure_upval_ptr(&self->heap.closures[closure])[index];
    JsUpval *u = &self->heap.upvals[id];
    return u->is_open ? self->regs[u->stack_slot] : u->closed_val;
}

// Nested arrows forward the original context cell. Older images may
// have no new.target capture, in which case super() must fail cleanly.
static JsVal vm_arrow_new_target(VmIsolate *self, uint32_t closure) {
    if (closure == NO_CLOSURE) return JS_UNDEFINED;
    JsClosure *cl = &self->heap.closures[closure];
    const uint32_t *ids = closure_upval_ptr(cl);
    for (uint16_t i = 0; i < cl->upval_count; ++i) {
        const JsUpval *u = &self->heap.upvals[ids[i]];
        if (u->context_op == OP_NEW_TARGET) return u->closed_val;
    }
    return JS_UNDEFINED;
}

// Spread creates a fresh array at the top of the expression's register
// window. Unpack it into the same slots used by an ordinary call.
static uint8_t vm_unpack_arguments(VmIsolate *self, uint32_t start, JsVal array) {
    if (!val_is_arr(array)) {
        return 0;
    }
    JsArray *src = &self->heap.arrs[val_as_u32(array)];
    if (src->len > 255 || start + src->len + 256 >= self->reg_cap) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Too many arguments"));
        self->has_exception = true;
        return 0;
    }
    for (uint32_t i = 0; i < src->len; i++) {
        self->regs[start + i] = array_get(src, i);
    }
    return (uint8_t)src->len;
}

// Large register windows can exhaust the register stack before the
// frame limit. Leave room for a full bytecode window and its scratch.
static bool vm_can_enter_frame(VmIsolate *self, uint32_t start) {
    if (self->frame_depth < self->frame_limit && start + 256 + 8 < self->reg_cap) {
        return true;
    }
    self->exception_val = vm_named_error(self, STR("RangeError"), STR("Maximum call stack size exceeded"));
    self->has_exception = true;
    return false;
}

static JsVal vm_copy_arguments(VmIsolate *self, const JsVal *args, uint8_t argc) {
    uint32_t id = heap_new_array(&self->heap, (uint32_t)argc);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    JsArray *arr = &self->heap.arrs[id];
    for (uint8_t i = 0; i < argc; i++) {
        arr->data[i] = args[i];
    }
    arr->arguments_object = 1;
    arr->len = (uint32_t)argc;
    return val_arr(id);
}

static JsVal vm_read_context(VmIsolate *self, uint8_t op, JsVal this_v, uint32_t async_id,
                             uint32_t stop_depth) {
    if (op == OP_THIS) {
        return this_v;
    }
    if (async_id != FREE_NONE && self->frame_depth == stop_depth) {
        return op == OP_ARGUMENTS ? self->heap.async_frames[async_id].args_val : JS_UNDEFINED;
    }
    if (self->frame_depth == 0) {
        return JS_UNDEFINED;
    }
    CallFrame *active = &self->frames[checked_index((self->frame_depth - 1), self->frame_limit)];
    if (op == OP_ARGUMENTS) {
        return (active->call_flags & CALL_FLAG_HAS_ARGS) != 0 ? active->args_val : JS_UNDEFINED;
    }
    return (active->call_flags & (CALL_FLAG_CONSTRUCT | CALL_FLAG_SUPER | CALL_FLAG_NEW_TARGET)) != 0
               ? active->new_target
               : JS_UNDEFINED;
}

// The caller has popped the frame. A base constructor may have
// substituted its own object, including through multiple super() calls.
static JsVal vm_finish_call(VmIsolate *self, CallFrame *cf, JsVal result, JsVal receiver) {
    if ((cf->call_flags & CALL_FLAG_SUPER) != 0) {
        JsVal obj = vm_object_like(result) ? result : receiver;
        self->regs[cf->ret_slot] = obj;
        if (self->frame_depth > 0) {
            self->frames[checked_index((self->frame_depth - 1), self->frame_limit)].constructed_obj = obj;
        }
        return obj;
    }
    self->regs[cf->ret_slot] =
        ((cf->call_flags & CALL_FLAG_CONSTRUCT) != 0 && !vm_object_like(result)) ? cf->constructed_obj : result;
    return cf->this_val;
}

// Async functions and both kinds of generator use one suspension format.
// The frame pool can move during a nested call. Retain indices across JS.
static void vm_link_coroutine(VmIsolate *self, uint32_t id) {
    self->heap.async_frames[id].next_free = self->active_async_head;
    self->active_async_head = id;
}

static void vm_unlink_coroutine(VmIsolate *self, uint32_t id) {
    self->active_async_head = self->heap.async_frames[id].next_free;
    self->heap.async_frames[id].next_free = FREE_NONE;
}

static bool vm_suspend_frame(VmIsolate *self, uint32_t id, uint32_t base, uint32_t pc, uint8_t dst,
                             uint8_t width, uint32_t stop_try, uint8_t state) {
    JsAsyncFrame *af = &self->heap.async_frames[id];
    vm_suspend_upvals(self, base, af);
    if (af->saved_trys != NULL) {
        mem_free_sized(&self->heap.mem, af->saved_trys, (size_t)af->saved_try_count * sizeof(AsyncTrySave));
        af->saved_trys = NULL;
        af->saved_try_count = 0;
    }
    af->saved_reg_count = 0;
    if (width != 0) {
        size_t n = (size_t)width * sizeof(uint64_t);
        if (width <= ASYNC_INLINE_REGS) {
            memcpy(af->inline_regs, &self->regs[base], n);
            af->saved_reg_count = width;
        } else if (af->saved_regs != NULL && af->saved_reg_cap >= width) {
            memcpy(af->saved_regs, &self->regs[base], n);
            af->saved_reg_count = width;
        } else {
            if (af->saved_regs != NULL) {
                mem_free_sized(&self->heap.mem, af->saved_regs, (size_t)af->saved_reg_cap * sizeof(uint64_t));
                af->saved_regs = NULL;
                af->saved_reg_cap = 0;
            }
            void *buf = mem_alloc(&self->heap.mem, n);
            if (buf) {
                memcpy(buf, &self->regs[base], n);
                af->saved_regs = (uint64_t *)buf;
                af->saved_reg_cap = width;
                af->saved_reg_count = width;
            } else {
                self->try_depth = stop_try;
                return false;
            }
        }
    }
    uint8_t count = (uint8_t)(self->try_depth - stop_try);
    self->try_depth = stop_try;
    if (count != 0) {
        void *buf = mem_alloc(&self->heap.mem, (size_t)count * sizeof(AsyncTrySave));
        if (buf) {
            AsyncTrySave *dest = (AsyncTrySave *)buf;
            for (uint32_t i = 0; i < (uint32_t)count; i++) {
                TryHandler *handler = &self->try_stack[checked_index((stop_try + i), 64)];
                dest[i].catch_pc = handler->catch_pc;
                dest[i].err_reg = handler->err_reg;
                dest[i].cleanup = handler->cleanup;
            }
            af->saved_trys = dest;
            af->saved_try_count = count;
        } else {
            return false;
        }
    }
    af->pc = pc;
    af->resume_reg = dst;
    af->state = state;
    return true;
}

static void vm_await_value(VmIsolate *self, uint32_t aid, JsVal value) {
    if (!vm_object_like(value)) {
        heap_enqueue_job(&self->heap, JOB_ASYNC_RESUME, 0, aid, value);
        return;
    }
    if (val_is_promise(value)) {
        uint32_t pid = val_as_u32(value);
        JsPromise *p = &self->heap.promises[pid];
        if (p->state != PROMISE_PENDING) {
            bool late = p->state == PROMISE_REJECTED && (p->flags & PROMISE_HANDLED) == 0;
            p->flags |= PROMISE_HANDLED;
            uint8_t is_rej = p->state == PROMISE_REJECTED ? 1 : 0;
            heap_enqueue_job(&self->heap, JOB_ASYNC_RESUME, is_rej, aid, p->result);
            if (late && xjs_runtime_only() == 0) {
                void (*cb)(void *, uint64_t, uint64_t, bool) = self->rejection_fn;
                if (cb) {
                    cb(self->rejection_opaque, val_promise(pid), p->result, true);
                }
            }
            return;
        }
        uint32_t rid =
            heap_new_reaction(&self->heap, REACT_ASYNC_RESUME, FREE_NONE, aid, 0, JS_UNDEFINED, JS_UNDEFINED);
        if (rid != FREE_NONE) {
            vm_promise_attach_reaction(self, pid, rid);
        }
        return;
    }
    uint32_t pid = heap_new_promise(&self->heap);
    if (self->heap.mem.oom) {
        return;
    }
    vm_promise_resolve_val(self, pid, value);
    uint32_t rid =
        heap_new_reaction(&self->heap, REACT_ASYNC_RESUME, FREE_NONE, aid, 0, JS_UNDEFINED, JS_UNDEFINED);
    if (rid != FREE_NONE) {
        vm_promise_attach_reaction(self, pid, rid);
    }
}

static void vm_settle_async(VmIsolate *self, uint32_t pid, JsVal result) {
    if (self->has_exception) {
        JsVal err = self->exception_val;
        self->has_exception = false;
        self->exception_val = JS_UNDEFINED;
        vm_promise_reject_val(self, pid, err);
    } else {
        vm_promise_resolve_val(self, pid, result);
    }
}

static void vm_complete_frame(VmIsolate *self, uint32_t aid) {
    JsAsyncFrame *af = &self->heap.async_frames[aid];
    heap_free_async_frame_buffers(&self->heap, af);
    af->state = FRAME_DONE;
    af->this_val = JS_UNDEFINED;
    af->args_val = JS_UNDEFINED;
    af->closure_id = NO_CLOSURE;
    af->suspended_upvals = FREE_NONE;
}

static JsVal vm_start_async_call(VmIsolate *self, uint32_t proto_idx, uint32_t clo_id, JsVal this_v,
                                 const JsVal *args, uint8_t argc, uint32_t call_base) {
    const SharedModule *m = self->mod;
    const FnProto *fp = &m->protos[proto_idx];
    bool gen = (fp->flags & FN_FLAG_GENERATOR) != 0;
    uint32_t pid = gen ? FREE_NONE : heap_new_promise(&self->heap);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t width = (uint32_t)(argc > fp->max_regs ? argc : fp->max_regs);
    if (call_base + width + 8 >= self->reg_cap) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Maximum call stack size exceeded"));
        self->has_exception = true;
        if (gen) {
            return JS_UNDEFINED;
        }
        vm_settle_async(self, pid, JS_UNDEFINED);
        return val_promise(pid);
    }
    uint32_t aid = heap_new_async_frame(&self->heap, proto_idx, clo_id, this_v, pid);
    if (aid == FREE_NONE) {
        return JS_UNDEFINED;
    }
    vm_link_coroutine(self, aid);
    uint32_t saved_aid = aid;
    if (gen) {
        self->heap.async_frames[aid].generator = (fp->flags & FN_FLAG_ASYNC) != 0 ? 2 : 1;
    }
    if ((fp->flags & FN_FLAG_HAS_ARGS) != 0) {
        self->heap.async_frames[aid].args_val = vm_copy_arguments(self, args, argc);
    }
    JsVal *regs = &self->regs[call_base];
    if (argc != 0) {
        memmove(regs, args, (size_t)argc * sizeof(uint64_t));
    }
    for (uint8_t i = argc; i < fp->max_regs; i++) {
        regs[i] = JS_UNDEFINED;
    }
    if ((fp->flags & FN_FLAG_HAS_REST) != 0) {
        vm_pack_rest_args(self, regs, fp->arity, argc);
    }
    JsVal result = JS_UNDEFINED;
    XjbImage *image = module_image_at(m, proto_idx);
    if (gen && (image != NULL ? image->version < XJB7_MAGIC : m->legacy_generators)) {
        vm_suspend_frame(self, aid, call_base, fp->code_off, 0, fp->max_regs, self->try_depth, FRAME_START);
    } else {
        result = vm_exec_loop(self, proto_idx, clo_id, this_v, call_base, self->frame_depth, self->try_depth,
                              fp->code_off, aid);
    }
    if (self->heap.mem.oom) {
        vm_unlink_coroutine(self, saved_aid);
        return JS_UNDEFINED;
    }
    if (gen) {
        if (self->has_exception || self->heap.async_frames[aid].state != FRAME_START) {
            vm_complete_frame(self, aid);
            vm_unlink_coroutine(self, saved_aid);
            return JS_UNDEFINED;
        }
        JsVal fn_v = clo_id == NO_CLOSURE ? val_func(proto_idx) : val_closure(clo_id);
        uint32_t proto = vm_ensure_func_prototype(self, fn_v);
        uint32_t oid = heap_new_object_with_proto(&self->heap, proto);
        if (self->heap.mem.oom) {
            vm_unlink_coroutine(self, saved_aid);
            return JS_UNDEFINED;
        }
        self->heap.objs[oid].special_kind = OBJ_KIND_GEN;
        {
            JsObjectAux *aux = heap_ensure_obj_aux(&self->heap, oid);
            if (aux) {
                aux->aux_val0 = val_i32((int32_t)aid);
            }
        }
        uint64_t result2 = val_obj(oid);
        vm_unlink_coroutine(self, saved_aid);
        return result2;
    }
    if (self->heap.async_frames[aid].state != FRAME_AWAIT) {
        vm_complete_frame(self, aid);
        vm_settle_async(self, pid, result);
    }
    uint64_t result3 = val_promise(pid);
    vm_unlink_coroutine(self, saved_aid);
    if (self->heap.async_frames[saved_aid].generator == 0 &&
        self->heap.async_frames[saved_aid].state == FRAME_DONE) {
        JsAsyncFrame *done_af = &self->heap.async_frames[saved_aid];
        done_af->gc_alive = 0;
        done_af->gc_mark = 0;
        done_af->next_free = self->heap.free_async_frame;
        self->heap.free_async_frame = saved_aid;
    }
    return result3;
}

// A return skips catch handlers. Only finally blocks intercept it.
// Other non-local jumps cross exactly the handlers counted by OP_LEAVE.
static uint32_t vm_enter_cleanup(VmIsolate *self, uint32_t base, uint32_t stop_try, JsVal result,
                                 uint32_t kind) {
    while (self->try_depth > stop_try &&
           self->try_stack[checked_index((self->try_depth - 1), 64)].frame_depth == self->frame_depth) {
        if (kind == 3) {
            break;
        }
        if (kind > 3) {
            kind -= 1;
        }
        self->try_depth -= 1;
        TryHandler *handler = &self->try_stack[checked_index(self->try_depth, 64)];
        if (handler->cleanup == 0) {
            continue;
        }
        uint32_t slot = base + (uint32_t)handler->err_reg;
        vm_close_upvals(self, slot);
        self->regs[slot] = result;
        self->regs[slot + 1] = val_i32((int32_t)kind);
        return handler->catch_pc;
    }
    return FREE_NONE;
}

static JsVal vm_resume_frame(VmIsolate *self, uint32_t aid, uint8_t mode, JsVal val, uint32_t base) {
    JsAsyncFrame *af = &self->heap.async_frames[aid];
    uint8_t state = af->state;
    if (state == FRAME_DONE || (state == FRAME_START && mode != RESUME_NEXT)) {
        vm_complete_frame(self, aid);
        if (mode == RESUME_THROW) {
            self->has_exception = true;
            self->exception_val = val;
        }
        return mode == RESUME_RETURN ? val : JS_UNDEFINED;
    }
    if (state == FRAME_RUNNING) {
        vm_throw_type_error(self, STR("Generator is already running"));
        return JS_UNDEFINED;
    }
    if (base + (uint32_t)af->saved_reg_count + 8 >= self->reg_cap ||
        self->try_depth + (uint32_t)af->saved_try_count > VM_MAX_TRY) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Maximum call stack size exceeded"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    uint32_t stop_try = self->try_depth;
    JsVal *regs = &self->regs[base];
    if (af->saved_reg_count != 0) {
        const uint64_t *sr = af->saved_regs != NULL ? af->saved_regs : af->inline_regs;
        memcpy(regs, sr, (size_t)af->saved_reg_count * sizeof(uint64_t));
        af->saved_reg_count = 0;
    }
    {
        AsyncTrySave *st = af->saved_trys;
        if (st) {
            for (uint8_t i = 0; i < af->saved_try_count; i++) {
                TryHandler record = {.closure_id = 0xFFFFFFFFu};
                record.frame_depth = self->frame_depth;
                record.base = base;
                record.proto_idx = af->proto_idx;
                record.closure_id = af->closure_id;
                record.this_val = af->this_val;
                record.catch_pc = st[i].catch_pc;
                record.err_reg = st[i].err_reg;
                record.cleanup = st[i].cleanup;
                self->try_stack[checked_index(self->try_depth++, 64)] = record;
            }
            mem_free_sized(&self->heap.mem, st, (size_t)af->saved_try_count * sizeof(AsyncTrySave));
            af->saved_trys = NULL;
            af->saved_try_count = 0;
        }
    }
    vm_resume_upvals(self, base, af);
    af->state = FRAME_RUNNING;
    uint32_t pc = af->pc;
    if (state == FRAME_DELEGATE) {
        regs[af->resume_reg] = val;
        regs[(uint32_t)af->resume_reg + 1] = val_i32((int32_t)mode);
    } else if (mode == RESUME_THROW) {
        if (self->try_depth == stop_try) {
            vm_close_upvals(self, base);
            vm_complete_frame(self, aid);
            self->exception_val = val;
            self->has_exception = true;
            return JS_UNDEFINED;
        }
        self->try_depth -= 1;
        TryHandler *handler = &self->try_stack[checked_index(self->try_depth, 64)];
        vm_close_upvals(self, base + (uint32_t)handler->err_reg);
        regs[handler->err_reg] = val;
        if (handler->cleanup != 0) {
            regs[(uint32_t)handler->err_reg + 1] = val_i32(1);
        }
        pc = handler->catch_pc;
    } else if (mode == RESUME_RETURN) {
        pc = vm_enter_cleanup(self, base, stop_try, val, 2);
        if (pc == FREE_NONE) {
            vm_close_upvals(self, base);
            vm_complete_frame(self, aid);
            return val;
        }
    } else if (state != FRAME_START) {
        regs[af->resume_reg] = val;
    }
    JsVal result = vm_exec_loop(self, af->proto_idx, af->closure_id, af->this_val, base, self->frame_depth,
                                stop_try, pc, aid);
    if (self->heap.async_frames[aid].state == FRAME_RUNNING) {
        vm_complete_frame(self, aid);
    }
    return result;
}

// Each async request owns a separate promise. The queue is traced with
// the frame even when the iterator itself has gone out of scope.
static void vm_drive_generator(VmIsolate *self, uint32_t aid, uint32_t base, bool resumed, uint8_t mode,
                               JsVal val) {
    vm_link_coroutine(self, aid);
    uint32_t saved_aid = aid;
    self->heap.async_frames[aid].driving = true;
    while (!self->heap.mem.oom && !self->has_error) {
        JsAsyncFrame *af = &self->heap.async_frames[aid];
        uint32_t q = val_as_u32(af->requests);
        uint32_t head = af->request_pos;
        if (head >= self->heap.arrs[q].len) {
            self->heap.arrs[q].len = 0;
            af->request_pos = 0;
            break;
        }
        if (!resumed) {
            mode = (uint8_t)val_as_u32(array_get(&self->heap.arrs[q], head + 1));
            val = array_get(&self->heap.arrs[q], head + 2);
            if (mode == RESUME_RETURN) {
                af->awaiting_return = true;
                vm_await_value(self, aid, val);
                break;
            }
        } else if (af->awaiting_return) {
            af->awaiting_return = false;
            if (mode == RESUME_NEXT) {
                mode = RESUME_RETURN;
            }
        }
        resumed = false;
        JsVal result = vm_resume_frame(self, aid, mode, val, base);
        uint8_t state = self->heap.async_frames[aid].state;
        if (state == FRAME_AWAIT || self->heap.mem.oom) {
            break;
        }
        if (!self->has_exception) {
            result = vm_iterator_result(self, result, state == FRAME_DONE);
        }
        uint32_t pid = val_as_u32(array_get(&self->heap.arrs[q], head));
        vm_settle_async(self, pid, result);
        for (uint32_t i = 0; i < 3; i++) {
            self->heap.arrs[q].data[head + i] = JS_UNDEFINED;
        }
        self->heap.async_frames[aid].request_pos = head + 3;
    }
    self->heap.async_frames[aid].driving = false;
    vm_unlink_coroutine(self, saved_aid);
}

static JsVal vm_generator_request(VmIsolate *self, uint32_t id, JsVal recv, JsVal val) {
    bool async_gen = id >= NATIVE_ASYNC_GEN_NEXT;
    uint8_t mode = (uint8_t)(id - (async_gen ? NATIVE_ASYNC_GEN_NEXT : NATIVE_GEN_NEXT));
    uint32_t aid = FREE_NONE;
    if (val_is_obj(recv) && self->heap.objs[val_as_u32(recv)].special_kind == OBJ_KIND_GEN) {
        JsObjectAux *ax = self->heap.objs[val_as_u32(recv)].aux;
        if (ax) {
            if (val_is_i32(ax->aux_val0)) {
                aid = val_as_u32(ax->aux_val0);
            }
        }
    }
    uint32_t pid = async_gen ? heap_new_promise(&self->heap) : FREE_NONE;
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (aid >= self->heap.async_frames_len || self->heap.async_frames[aid].generator != (async_gen ? 2 : 1)) {
        vm_throw_type_error(self, STR("Invalid generator receiver"));
        if (!async_gen) {
            return JS_UNDEFINED;
        }
        vm_settle_async(self, pid, JS_UNDEFINED);
        return val_promise(pid);
    }
    uint32_t base = self->reg_sp + 8;
    JsAsyncFrame *af = &self->heap.async_frames[aid];
    if (!async_gen) {
        if (af->state == FRAME_RUNNING) {
            vm_throw_type_error(self, STR("Generator is already running"));
            return JS_UNDEFINED;
        }
        vm_link_coroutine(self, aid);
        uint32_t saved_aid = aid;
        JsVal result = vm_resume_frame(self, aid, mode, val, base);
        if (self->has_exception || self->heap.mem.oom) {
            vm_unlink_coroutine(self, saved_aid);
            return JS_UNDEFINED;
        }
        uint64_t result2 = vm_iterator_result(self, result, self->heap.async_frames[aid].state == FRAME_DONE);
        vm_unlink_coroutine(self, saved_aid);
        return result2;
    }
    if (af->requests == JS_UNDEFINED) {
        af->requests = val_arr(heap_new_array(&self->heap, 6));
    }
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t q = val_as_u32(af->requests);
    heap_arr_push(&self->heap, q, val_promise(pid));
    heap_arr_push(&self->heap, q, val_i32((int32_t)mode));
    heap_arr_push(&self->heap, q, val);
    if (!af->driving && af->state != FRAME_AWAIT && !af->awaiting_return) {
        vm_drive_generator(self, aid, base, false, RESUME_NEXT, JS_UNDEFINED);
    }
    return val_promise(pid);
}

static void vm_resume_async_frame(VmIsolate *self, uint32_t aid, uint8_t is_rej, JsVal val,
                                  uint32_t call_base) {
    if (aid >= self->heap.async_frames_len) {
        return;
    }
    JsAsyncFrame *af = &self->heap.async_frames[aid];
    if (af->state != FRAME_AWAIT && !af->awaiting_return) {
        return;
    }
    if (af->generator == 2) {
        vm_drive_generator(self, aid, call_base, true, is_rej, val);
        return;
    }
    uint32_t pid = af->result_promise;
    bool prev_has_fb = self->has_fallback_muted;
    bool prev_fb_muted = self->fallback_muted;
    uint32_t prev_b_exec = self->muted_boundary_exec;
    uint32_t prev_b_depth = self->muted_boundary_depth;
    self->has_fallback_muted = true;
    self->fallback_muted = (self->mod != NULL && self->mod->proto_muted != NULL &&
                            af->proto_idx < self->mod->proto_muted_cap &&
                            (self->mod->proto_muted[af->proto_idx] & PROTO_META_MUTED) != 0);
    self->muted_boundary_exec = self->exec_depth;
    self->muted_boundary_depth = self->frame_depth;
    vm_link_coroutine(self, aid);
    uint32_t saved_aid = aid;
    JsVal result = vm_resume_frame(self, aid, is_rej, val, call_base);
    if (self->heap.async_frames[aid].state != FRAME_AWAIT) {
        vm_settle_async(self, pid, result);
    }
    vm_unlink_coroutine(self, saved_aid);
    self->has_fallback_muted = prev_has_fb;
    self->fallback_muted = prev_fb_muted;
    self->muted_boundary_exec = prev_b_exec;
    self->muted_boundary_depth = prev_b_depth;
    if (self->heap.async_frames[saved_aid].generator == 0 &&
        self->heap.async_frames[saved_aid].state == FRAME_DONE) {
        JsAsyncFrame *done_af = &self->heap.async_frames[saved_aid];
        done_af->gc_alive = 0;
        done_af->gc_mark = 0;
        done_af->next_free = self->heap.free_async_frame;
        self->heap.free_async_frame = saved_aid;
    }
}

static void vm_run_reaction_job(VmIsolate *self, uint32_t rid, uint8_t is_rej, JsVal val, uint32_t call_base) {
    if (rid >= self->heap.reactions_len) {
        return;
    }
    // A callback can grow the reaction pool. Keep a snapshot across it.
    PromiseReaction rx = {
        .target_promise = 0xFFFFFFFFu, .next_reaction = 0xFFFFFFFFu, .next_free = 0xFFFFFFFFu};
    rx = self->heap.reactions[rid];
    JsVal *regs = self->regs;
    // Root target promise & incoming value on register stack during callback execution
    regs[call_base] = rx.target_promise != FREE_NONE ? val_promise(rx.target_promise) : JS_UNDEFINED;
    regs[call_base + 1] = val;
    regs[call_base + 2] = rx.on_fulfilled;
    regs[call_base + 3] = rx.on_rejected;
    uint32_t sub_base = call_base + 6;
    switch (rx.kind) {
        case 6: {
            if (val_is_promise(val) && rx.on_fulfilled == JS_UNDEFINED) {
                self->heap.reactions[rid].kind = REACT_FORWARD;
                vm_promise_attach_reaction(self, val_as_u32(val), rid);
            } else {
                self->heap.reactions[rid].on_fulfilled = JS_UNDEFINED;
                regs[call_base + 4] = val_promise_resolver(rid | FUNC_REACTION_BIT, false);
                regs[call_base + 5] = val_promise_resolver(rid | FUNC_REACTION_BIT, true);
                vm_call_value_at(self, rx.on_fulfilled, val, &regs[call_base + 4], 2, sub_base, JS_UNDEFINED);
                if (self->has_exception) {
                    JsVal err = self->exception_val;
                    self->has_exception = false;
                    self->exception_val = JS_UNDEFINED;
                    vm_call_resolver_fn(self, (rid | FUNC_REACTION_BIT) | FUNC_RESOLVER_REJ_BIT, &err, 1);
                }
            }
            break;
        }
        case 4: {
            if (is_rej != 0) {
                vm_settle_promise(self, rx.target_promise, 1, val);
            } else {
                vm_resolve_pending(self, rx.target_promise, val);
            }
            break;
        }
        case 3: {
            if (is_rej != 0) {
                vm_promise_reject_val(self, rx.target_promise, val);
            } else {
                vm_promise_resolve_val(self, rx.target_promise, val);
            }
            break;
        }
        case 2: {
            if (rx.aux_id < self->heap.all_states_len) {
                JsPromiseAllState *al = &self->heap.all_states[rx.aux_id];
                if (al->settled != 0) {
                    return;
                }
                if (is_rej != 0) {
                    al->settled = 1;
                    vm_promise_reject_val(self, al->out_promise, val);
                } else {
                    self->heap.arrs[al->arr_id].data[rx.slot_idx] = val;
                    al->remaining -= 1;
                    if (al->remaining == 0) {
                        al->settled = 1;
                        vm_promise_resolve_val(self, al->out_promise, val_arr(al->arr_id));
                    }
                }
            }
            break;
        }
        case 0: {
            JsVal handler = is_rej != 0 ? rx.on_rejected : rx.on_fulfilled;
            if (!vm_callable(self, handler)) {
                if (is_rej != 0) {
                    vm_promise_reject_val(self, rx.target_promise, val);
                } else {
                    vm_promise_resolve_val(self, rx.target_promise, val);
                }
            } else {
                JsVal arg0 = val;
                self->has_exception = false;
                self->exception_val = JS_UNDEFINED;
                JsVal out = vm_call_value_at(self, handler, JS_UNDEFINED, &arg0, 1, sub_base, JS_UNDEFINED);
                if (self->has_exception) {
                    JsVal err = self->exception_val;
                    self->has_exception = false;
                    self->exception_val = JS_UNDEFINED;
                    vm_promise_reject_val(self, rx.target_promise, err);
                } else {
                    vm_promise_resolve_val(self, rx.target_promise, out);
                }
            }
            break;
        }
        case 5: {
            if (rx.aux_id == 1) {
                // Continuation after onFinally returned a Promise:
                // if that promise rejected, propagate its reason; else restore original outcome!
                if (is_rej != 0) {
                    vm_promise_reject_val(self, rx.target_promise, val);
                } else if (rx.slot_idx != 0) {
                    vm_promise_reject_val(self, rx.target_promise, rx.on_rejected);
                } else {
                    vm_promise_resolve_val(self, rx.target_promise, rx.on_rejected);
                }
            } else if (!vm_callable(self, rx.on_fulfilled)) {
                if (is_rej != 0) {
                    vm_promise_reject_val(self, rx.target_promise, val);
                } else {
                    vm_promise_resolve_val(self, rx.target_promise, val);
                }
            } else {
                JsVal dummy = JS_UNDEFINED;
                self->has_exception = false;
                self->exception_val = JS_UNDEFINED;
                JsVal out =
                    vm_call_value_at(self, rx.on_fulfilled, JS_UNDEFINED, &dummy, 0, sub_base, JS_UNDEFINED);
                if (self->has_exception) {
                    JsVal err = self->exception_val;
                    self->has_exception = false;
                    self->exception_val = JS_UNDEFINED;
                    vm_promise_reject_val(self, rx.target_promise, err);
                } else {
                    uint32_t inner = val_as_u32(out);
                    if (!val_is_promise(out)) {
                        inner = heap_new_promise(&self->heap);
                        if (self->heap.mem.oom) {
                            return;
                        }
                        vm_promise_resolve_val(self, inner, out);
                    }
                    uint32_t cont_rid = heap_new_reaction(&self->heap, REACT_FINALLY, rx.target_promise, 1,
                                                          (uint32_t)is_rej, JS_UNDEFINED, val);
                    if (cont_rid != FREE_NONE) {
                        vm_promise_attach_reaction(self, inner, cont_rid);
                    }
                }
            }
            break;
        }
        default: {
            (void)0;
        }
    }
}

XJS_LOCAL int32_t vm_step_microtask(VmIsolate *self) {
    if (self->heap.mem.oom) {
        return -1;
    }
    Microtask mt = {0};
    if (!heap_dequeue_job(&self->heap, &mt)) {
        return 0;
    }
    uint32_t call_base = self->frame_depth == 0 ? 64u : (self->frame_depth + 1) * 48u + 512u;
    if (call_base <= self->reg_sp) {
        call_base = self->reg_sp + 16;
    }
    if (call_base + 128u >= self->reg_cap) {
        self->has_error = true;
        return -1;
    }
    if (mt.kind == JOB_REACTION) {
        uint32_t root = self->reg_sp;
        self->reg_sp = call_base + 6;
        vm_run_reaction_job(self, mt.target_id, mt.is_rejected, mt.val, call_base);
        self->reg_sp = root;
    } else if (mt.kind == JOB_ASYNC_RESUME) {
        uint32_t root = self->reg_sp;
        vm_resume_async_frame(self, mt.target_id, mt.is_rejected, mt.val, call_base);
        self->reg_sp = root;
    } else if (mt.kind == JOB_CALLBACK) {
        if (val_is_func(mt.val)) {
            uint32_t root = self->reg_sp;
            JsVal dummy = JS_UNDEFINED;
            self->has_exception = false;
            self->exception_val = JS_UNDEFINED;
            vm_call_value_at(self, mt.val, JS_UNDEFINED, &dummy, 0, call_base, JS_UNDEFINED);
            self->reg_sp = root;
            if (self->has_exception) {
                return -1;
            }
        }
    }
    if (self->heap.alloc_since_gc >= self->heap.gc_threshold) {
        vm_run_gc(self, 0, NO_CLOSURE, JS_UNDEFINED);
    }
    vm_finish_job(self);
    if (self->heap.mem.oom || self->has_error || self->has_exception) {
        return -1;
    }
    return 1;
}

// A dereferenced target remains live until control returns to the host
// and outstanding microtasks are drained. Nested eval/call cannot shorten
// the interval. The temporary Set deduplicates repeated dereferences.
XJS_LOCAL void vm_finish_job(VmIsolate *self) {
    if (self->frame_depth == 0 && self->reg_sp == 0 && self->heap.jobs_head == self->heap.jobs_tail) {
        self->kept_objects = NO_PROTO;
    }
}

XJS_LOCAL bool vm_drain_microtasks(VmIsolate *self) {
    while (true) {
        int32_t rc = vm_step_microtask(self);
        if (rc == 0) {
            break;
        }
        if (rc < 0) {
            vm_finish_job(self);
            return false;
        }
    }
    bool result = !self->heap.mem.oom && !self->has_error;
    vm_finish_job(self);
    return result;
}

// CLI and bytecode runtime share one exit policy. A pending exception
// must not be lost when a queued job begins a fresh call.
XJS_LOCAL int32_t vm_finish_script(VmIsolate *self) {
    if (self->module_pending) {
        fprintf(stderr, "Top-level await is pending with no remaining jobs\n");
        return 13;
    }
    if (!self->has_exception && !self->heap.mem.oom && !self->has_error && vm_drain_microtasks(self)) {
        return 0;
    }
    if (self->heap.mem.oom) {
        fprintf(stderr, "Out of memory\n");
        return 3;
    }
    if (!self->has_exception) {
        fprintf(stderr, "Execution failed\n");
        return 2;
    }
    JsVal err = self->exception_val;
    JsVal msg = JS_UNDEFINED;
    if (val_is_obj(err)) {
        uint32_t id = val_as_u32(err);
        JsVal name = heap_obj_get_prop_no_ic(&self->heap, id, ATOM_NAME);
        if (val_is_str(name)) {
            msg = heap_obj_get_prop_no_ic(&self->heap, id, ATOM_MESSAGE);
            err = name;
        }
    }
    char buf[64] = {0};
    const uint8_t *p = NULL;
    uint32_t len = 0;
    vm_val_to_str_buf(self, err, buf, &p, &len);
    fprintf(stderr, "Uncaught %.*s", (int)len, p);
    if (val_is_str(msg)) {
        vm_get_str_slice(self, msg, &p, &len);
        fprintf(stderr, ": %.*s", (int)len, p);
    }
    fprintf(stderr, "\n");
    return 2;
}

static JsVal vm_invoke_bound(VmIsolate *self, JsObjectAux *ax, const JsVal *args, uint8_t argc, uint32_t base,
                             bool construct, JsVal new_target) {
    JsVal target = ax->aux_val0;
    JsVal receiver = ax->aux_val1;
    JsVal bound = ax->aux_val2;
    uint32_t prefix = val_is_arr(bound) ? self->heap.arrs[val_as_u32(bound)].len : 0;
    if (base < self->reg_sp) {
        base = self->reg_sp;
    }
    if (prefix > 255u - (uint32_t)argc || base + 520 >= self->reg_cap) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Too many arguments"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    uint32_t total = prefix + (uint32_t)argc;
    JsVal *buf = &self->regs[base];
    if (argc != 0) {
        memmove(&buf[prefix], args, (size_t)argc * sizeof(uint64_t));
    }
    for (uint32_t i = 0; i < prefix; i++) {
        buf[i] = array_get(&self->heap.arrs[val_as_u32(bound)], i);
    }
    uint32_t root = self->reg_sp;
    if (base + total > root) {
        self->reg_sp = base + total;
    }
    uint32_t next = base + total + 4;
    JsVal result = construct
                       ? vm_construct_value_at(self, target, buf, (uint8_t)total, next, new_target)
                       : vm_call_value_at(self, target, receiver, buf, (uint8_t)total, next, JS_UNDEFINED);
    self->reg_sp = root;
    return result;
}

XJS_LOCAL JsVal vm_call_value_at(VmIsolate *self, JsVal fn_v, JsVal this_v, const JsVal *args, uint8_t argc,
                                 uint32_t call_base, JsVal new_target) {
    // Only C hosts can create bound-function and Proxy wrapper objects.
    if (xjs_runtime_only() == 0 && val_is_obj(fn_v)) {
        uint32_t oid = val_as_u32(fn_v);
        if (oid < self->heap.objs_len && self->heap.objs[oid].special_kind == OBJ_KIND_BOUND_FN &&
            self->heap.objs[oid].aux != NULL) {
            JsObjectAux *ax = self->heap.objs[oid].aux;
            return vm_invoke_bound(self, ax, args, argc, call_base, false, JS_UNDEFINED);
        }
        if (oid == self->function_proto_obj) {
            return JS_UNDEFINED;
        }
        if (vm_is_proxy(self, fn_v)) {
            return vm_proxy_invoke(self, fn_v, this_v, args, argc, call_base, false);
        }
        if (self->heap.objs[oid].special_kind == OBJ_KIND_REVOKER) {
            vm_revoke_proxy(self, oid);
            return JS_UNDEFINED;
        }
        vm_throw_type_error(self, STR("Value is not callable"));
        return JS_UNDEFINED;
    }
    if (!val_is_func(fn_v)) {
        vm_throw_type_error(self, STR("Value is not callable"));
        return JS_UNDEFINED;
    }
    uint32_t raw = val_as_u32(fn_v);
    if ((raw & FUNC_NATIVE_BIT) != 0) {
        return vm_call_native(self, raw & ~FUNC_NATIVE_BIT, this_v, args, argc, JS_UNDEFINED);
    }
    if ((raw & FUNC_RESOLVER_BIT) != 0) {
        vm_call_resolver_fn(self, raw, args, argc);
        return JS_UNDEFINED;
    }
    uint32_t proto_idx = 0;
    uint32_t clo_id = NO_CLOSURE;
    if ((raw & FUNC_CLOSURE_BIT) != 0) {
        clo_id = raw & ~FUNC_CLOSURE_BIT;
        proto_idx = self->heap.closures[clo_id].proto_idx;
    } else if ((raw & FUNC_CLASS_BIT) != 0) {
        uint32_t cid = raw & ~FUNC_CLASS_BIT;
        if (self->heap.classes[cid].is_builtin_error != 0) {
            return vm_make_builtin_error(self, cid, args, argc);
        }
        if (val_is_func(self->heap.classes[cid].ctor_fn) &&
            (val_as_u32(self->heap.classes[cid].ctor_fn) & FUNC_NATIVE_BIT) != 0) {
            return vm_call_native(self, val_as_u32(self->heap.classes[cid].ctor_fn) & ~FUNC_NATIVE_BIT, this_v,
                                  args, argc, JS_UNDEFINED);
        }
        return JS_UNDEFINED;
    } else {
        proto_idx = raw;
    }
    const SharedModule *m = self->mod;
    const FnProto *fp = &m->protos[proto_idx];
    if ((fp->flags & FN_FLAG_STRICT) == 0) {
        this_v = vm_sloppy_receiver(self, this_v);
    }
    if ((fp->flags & (FN_FLAG_ASYNC | FN_FLAG_GENERATOR)) != 0) {
        if (new_target != JS_UNDEFINED) {
            vm_throw_type_error(self, STR("Function is not a constructor"));
            return JS_UNDEFINED;
        }
        return vm_start_async_call(self, proto_idx, clo_id, this_v, args, argc, call_base);
    }
    if (!vm_can_enter_frame(self, call_base)) {
        return JS_UNDEFINED;
    }
    // Root the receiver and closure even if a native callback collects
    // while this re-entrant JS invocation is still running.
    CallFrame caller = {.proto_idx = self->active_proto,
                        .closure_id = 0xFFFFFFFFu,
                        .pc = self->active_pc > 0 ? self->active_pc + 1u : 0u};
    caller.this_val = this_v;
    caller.closure_id = clo_id;
    caller.argc = argc;
    if (new_target != JS_UNDEFINED) {
        caller.new_target = new_target;
        caller.constructed_obj = this_v;
        caller.call_flags |= CALL_FLAG_CONSTRUCT | CALL_FLAG_NEW_TARGET;
    }
    if ((fp->flags & FN_FLAG_HAS_ARGS) != 0) {
        caller.args_val = vm_copy_arguments(self, args, argc);
        caller.call_flags |= CALL_FLAG_HAS_ARGS;
    }
    self->frames[checked_index(self->frame_depth, self->frame_limit)] = caller;
    self->frame_depth += 1;
    JsVal *regs = self->regs;
    for (uint8_t i = 0; i < argc; i++) {
        regs[call_base + (uint32_t)i] = args[i];
    }
    for (uint8_t i = argc; i < fp->max_regs; i++) {
        regs[call_base + (uint32_t)i] = JS_UNDEFINED;
    }
    uint32_t saved_sp = self->reg_sp;
    {
        uint32_t arg_top = call_base + (uint32_t)(argc > fp->max_regs ? argc : fp->max_regs) + 4u;
        if (arg_top > self->reg_sp) {
            self->reg_sp = arg_top;
        }
    }
    if ((fp->flags & FN_FLAG_HAS_REST) != 0) {
        vm_pack_rest_args(self, &regs[call_base], fp->arity, argc);
    }
    uint32_t stop_depth = self->frame_depth;
    uint32_t stop_try = self->try_depth;
    JsVal res =
        vm_exec_loop(self, proto_idx, clo_id, this_v, call_base, stop_depth, stop_try, fp->code_off, FREE_NONE);
    self->frame_depth = stop_depth - 1;
    self->reg_sp = saved_sp;
    if (new_target != JS_UNDEFINED && !vm_object_like(res)) {
        return self->frames[checked_index(self->frame_depth, self->frame_limit)].constructed_obj;
    }
    return res;
}

XJS_LOCAL bool vm_is_constructor(VmIsolate *self, JsVal value) {
    for (uint32_t depth = 0; depth < 64 && val_is_obj(value); depth++) {
        JsObject *obj = &self->heap.objs[val_as_u32(value)];
        if (obj->aux == NULL ||
            (obj->special_kind != OBJ_KIND_BOUND_FN && obj->special_kind != OBJ_KIND_PROXY)) {
            return false;
        }
        if (obj->special_kind == OBJ_KIND_PROXY && val_is_i32(obj->aux->aux_val2)) {
            return val_as_u32(obj->aux->aux_val2) == 2;
        }
        value = obj->aux->aux_val0;
    }
    if (val_is_class(value)) {
        return true;
    }
    if (!val_is_func(value)) {
        return false;
    }
    uint32_t raw = val_as_u32(value);
    if ((raw & FUNC_NATIVE_BIT) != 0) {
        uint32_t idx = raw & ~FUNC_NATIVE_BIT;
        if (idx < HOST_NATIVE_BASE) {
            return idx == NATIVE_ARRAY || idx == NATIVE_OBJECT || idx == NATIVE_STRING ||
                   idx == NATIVE_NUMBER || idx == NATIVE_BOOLEAN || idx == NATIVE_SYMBOL ||
                   idx == NATIVE_BIGINT || idx == NATIVE_BIGINT64_ARRAY || idx == NATIVE_BIGUINT64_ARRAY;
        }
        return xjs_runtime_only() == 0 && idx - HOST_NATIVE_BASE < self->heap.host_native_count &&
               self->heap.host_natives[idx - HOST_NATIVE_BASE].kind == HOST_CTOR;
    }
    if ((raw & FUNC_RESOLVER_BIT) != 0) {
        return false;
    }
    if ((raw & FUNC_CLOSURE_BIT) != 0) {
        raw = self->heap.closures[raw & ~FUNC_CLOSURE_BIT].proto_idx;
    }
    const SharedModule *m = self->mod;
    return raw < m->protos_len &&
           (m->protos[raw].flags & (((FN_FLAG_ASYNC | FN_FLAG_GENERATOR) | FN_FLAG_ARROW) | FN_FLAG_METHOD)) ==
               0;
}

XJS_LOCAL JsVal vm_construct_value_at(VmIsolate *self, JsVal cv, const JsVal *args, uint8_t argc,
                                      uint32_t call_base, JsVal target) {
    JsVal nt = target == JS_UNDEFINED ? cv : target;
    if (!vm_is_constructor(self, cv)) {
        vm_throw_type_error(self, STR("Function is not a constructor"));
        return JS_UNDEFINED;
    }
    if (vm_is_proxy(self, cv)) {
        return vm_proxy_invoke(self, cv, nt, args, argc, call_base, true);
    }
    if (val_is_obj(cv)) {
        if (xjs_runtime_only() != 0) {
            return JS_UNDEFINED;
        }
        uint32_t oid = val_as_u32(cv);
        if (oid < self->heap.objs_len && self->heap.objs[oid].special_kind == OBJ_KIND_BOUND_FN &&
            self->heap.objs[oid].aux != NULL) {
            JsObjectAux *ax = self->heap.objs[oid].aux;
            return vm_invoke_bound(self, ax, args, argc, call_base, true, nt == cv ? JS_UNDEFINED : nt);
        }
        return JS_UNDEFINED;
    }
    JsVal res = JS_UNDEFINED;
    JsVal ctor = cv;
    uint32_t proto = self->object_proto_obj;
    if (val_is_class(cv)) {
        uint32_t cid = val_as_u32(cv) & ~FUNC_CLASS_BIT;
        JsClass *cls = &self->heap.classes[cid];
        if (cls->is_builtin_error != 0) {
            if (nt == cv) {
                return vm_make_builtin_error(self, cid, args, argc);
            }
            JsVal parent = vm_get_prop_full(self, nt, vm_intern_key_bytes(self, STR("prototype").ptr, 9),
                                            self->reg_sp + 8);
            if (self->has_exception || self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            if (!vm_object_like(parent)) {
                return vm_make_builtin_error(self, cid, args, argc);
            }
            JsVal instance = vm_new_with_parent(self, parent);
            if (self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            return vm_init_error(self, cid, val_as_u32(instance), args, argc);
        }
        ctor = cls->ctor_fn;
        proto = cls->proto_obj;
    }
    if (val_is_func(ctor) && (val_as_u32(ctor) & FUNC_NATIVE_BIT) != 0) {
        return vm_call_native(self, val_as_u32(ctor) & ~FUNC_NATIVE_BIT, cv, args, argc, nt);
    }
    if (nt != cv) {
        JsVal parent =
            vm_get_prop_full(self, nt, vm_intern_key_bytes(self, STR("prototype").ptr, 9), self->reg_sp + 8);
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        proto = val_is_obj(parent) ? val_as_u32(parent) : self->object_proto_obj;
    }
    JsVal inst = (nt == cv && !val_is_class(cv)) ? vm_function_instance(self, cv)
                                                 : val_obj(heap_new_object_with_proto(&self->heap, proto));
    JsVal cr = vm_call_value_at(self, ctor, inst, args, argc, call_base, nt);
    res = vm_object_like(cr) ? cr : inst;
    return res;
}

static void vm_pack_rest_args(VmIsolate *self, JsVal *frame_R, uint8_t arity, uint8_t argc) {
    uint32_t cnt = argc > arity ? (uint32_t)(argc - arity) : 0u;
    uint32_t raid = heap_new_array(&self->heap, cnt);
    for (uint32_t i = 0; i < cnt; i++) {
        heap_arr_push(&self->heap, raid, frame_R[(uint32_t)arity + i]);
    }
    frame_R[(uint32_t)arity] = val_arr(raid);
}

XJS_LOCAL bool vm_object_like(JsVal value) {
    return val_is_obj(value) || val_is_arr(value) || val_is_func(value) || val_is_typed(value) ||
           val_is_promise(value);
}

static uint32_t vm_index_proto_kind(uint32_t method) {
    if (method == NATIVE_ITER_STRING) {
        return 8;
    }
    if (method >= NATIVE_MAP_ITER && method < NATIVE_TYPED_ITER) {
        return method >= NATIVE_SET_ITER ? 7 : 6;
    }
    return 3;
}

static inline uint32_t vm_index_next_id(uint32_t kind) {
    if (kind == 6) {
        return NATIVE_MAP_NEXT;
    }
    if (kind == 7) {
        return NATIVE_SET_NEXT;
    }
    return kind == 8 ? NATIVE_STRING_NEXT : NATIVE_INDEX_NEXT;
}

// Registers hold the iterator, cached next method (or an integer cursor)
// and whether the source implements the asynchronous protocol.
static inline bool vm_stdlib_iter_chain_ok(const VmIsolate *self, uint32_t kind) {
    uint32_t proto = self->iterator_protos[checked_index(kind, 11)];
    uint32_t base = self->iterator_protos[4];
    uint32_t objp = self->object_proto_obj;
    if (proto != NO_PROTO) {
        if (proto >= self->heap.objs_len) {
            return false;
        }
        const JsObject *po = &self->heap.objs[proto];
        if (po->proto_obj != base || po->aux == NULL || po->aux->descs_len != 2 ||
            po->shape_id >= self->heap.shapes_len || self->heap.shapes[po->shape_id].prop_count != 2 ||
            (po->aux->descs[0].flags & (PROP_DELETED | PROP_ACCESSOR)) != 0 ||
            (po->aux->descs[1].flags & PROP_DELETED) != 0 ||
            po->aux->descs[1].atom_id != (ATOM_SYM_BIT | SYM_TO_STRING_TAG) ||
            po->inline_slots[0] != val_native_func(vm_index_next_id(kind))) {
            return false;
        }
    }
    if (base == NO_PROTO && objp == NO_PROTO) {
        return true;
    }
    if (!self->stdlib_fast_ready || objp >= self->heap.objs_len ||
        self->heap.objs[objp].shape_id != self->stdlib_obj_proto_shape) {
        return false;
    }
    if (base != NO_PROTO) {
        if (base >= self->heap.objs_len) {
            return false;
        }
        const JsObject *bo = &self->heap.objs[base];
        if (bo->proto_obj != objp || bo->shape_id != self->stdlib_iter_base_shape) {
            return false;
        }
    }
    return true;
}

static inline bool vm_fast_sync_iter_open(VmIsolate *self, JsVal *it, JsVal src) {
    if (val_is_arr(src)) {
        uint32_t aid = val_as_u32(src);
        const JsArray *arr = &self->heap.arrs[aid];
        if (XJS_LIKELY(arr->prop_obj == NO_PROTO && arr->arguments_object == 0 &&
                       vm_stdlib_iter_chain_ok(self, 3) &&
                       (self->array_proto_obj == NO_PROTO ||
                        vm_stdlib_prop_ok(self, self->array_proto_obj, self->stdlib_arr_proto_shape,
                                          self->stdlib_arr_proto_descs_len, &self->stdlib_arr_iter_sym)))) {
            it[0] = src;
            it[1] = val_i32(0);
            it[2] = JS_FALSE;
            return true;
        }
        return false;
    }
    if (val_is_obj(src)) {
        uint32_t oid = val_as_u32(src);
        const JsObject *o = &self->heap.objs[oid];
        if (o->shape_id == 0 && o->aux == NULL) {
            if (o->special_kind == OBJ_KIND_MAP && o->proto_obj == self->map_proto_obj &&
                vm_stdlib_iter_chain_ok(self, 6) &&
                (self->function_proto_obj == NO_PROTO ||
                 vm_stdlib_prop_ok(self, self->map_proto_obj, self->stdlib_map_proto_shape,
                                   self->stdlib_map_proto_descs_len, &self->stdlib_map_iter_sym))) {
                uint32_t mid = (uint32_t)(size_t)o->native_ptr;
                it[0] = src;
                it[1] = val_i32((int32_t)js_map_first_sequence(&self->heap.maps[mid]));
                it[2] = JS_FALSE;
                return true;
            }
            if (o->special_kind == OBJ_KIND_SET && o->proto_obj == self->set_proto_obj &&
                vm_stdlib_iter_chain_ok(self, 7) &&
                (self->function_proto_obj == NO_PROTO ||
                 vm_stdlib_prop_ok(self, self->set_proto_obj, self->stdlib_set_proto_shape,
                                   self->stdlib_set_proto_descs_len, &self->stdlib_set_iter_sym))) {
                uint32_t mid = (uint32_t)(size_t)o->native_ptr;
                it[0] = src;
                it[1] = val_i32((int32_t)js_map_first_sequence(&self->heap.maps[mid]));
                it[2] = JS_FALSE;
                return true;
            }
        }
    }
    return false;
}

static void vm_open_iterator(VmIsolate *self, JsVal *it, JsVal src, bool async_iter, bool array_like,
                             JsVal cached) {
    if (!async_iter && cached == JS_UNINIT_V && vm_fast_sync_iter_open(self, it, src)) {
        return;
    }
    it[0] = src;
    it[1] = JS_UNDEFINED;
    it[2] = JS_FALSE;
    JsVal method = JS_UNDEFINED;
    if (async_iter && (val_is_obj(src) || val_is_arr(src) || val_is_func(src))) {
        method = vm_get_prop_full(self, src, ATOM_SYM_BIT | SYM_ASYNC_ITERATOR, self->reg_sp + 8);
        if (self->has_exception) {
            return;
        }
        it[2] = val_bool(method != JS_UNDEFINED && method != JS_NULL);
    }
    if (it[2] == JS_FALSE) {
        method = cached == JS_UNINIT_V
                     ? vm_get_prop_full(self, src, ATOM_SYM_BIT | SYM_ITERATOR, self->reg_sp + 8)
                     : cached;
        if (self->has_exception) {
            return;
        }
        if (method != JS_UNDEFINED && method == vm_default_iteration(self, src) &&
            vm_plain_index_iterator(self, val_as_u32(method) & ~FUNC_NATIVE_BIT)) {
            it[1] = vm_initial_cursor(self, src);
            return;
        }
    }
    if (array_like && (method == JS_UNDEFINED || method == JS_NULL)) {
        return;
    }
    if (!vm_callable(self, method)) {
        vm_throw_type_error(self, STR("Expected an iterable"));
        return;
    }
    JsVal dummy = JS_UNDEFINED;
    it[0] = vm_call_value_at(self, method, src, &dummy, 0, self->reg_sp + 8, JS_UNDEFINED);
    if (self->has_exception) {
        return;
    }
    if (!vm_object_like(it[0])) {
        vm_throw_type_error(self, STR("Invalid iterator"));
        return;
    }
    it[1] = vm_get_prop_full(self, it[0], vm_intern_key_bytes(self, STR("next").ptr, 4), self->reg_sp + 8);
    // The getter runs at acquisition. Check callability at the first
    // step, so an empty binding can close without ever calling next.
    // Reserve integer cursors and undefined for builtins and array-likes.
    if (!self->has_exception && !vm_callable(self, it[1])) {
        it[1] = JS_NULL;
    }
}

// The integer cursor bypasses iterator allocation and caches next.
// Stop using it after observable next, return or throw overrides.
static bool vm_plain_index_iterator(VmIsolate *self, uint32_t method) {
    uint32_t kind = vm_index_proto_kind(method);
    uint32_t proto = self->iterator_protos[checked_index(kind, 11)];
    uint32_t base = self->iterator_protos[4];
    if (proto != NO_PROTO) {
        if (self->heap.objs[proto].proto_obj != base) {
            return false;
        }
        uint32_t next = vm_intern_key_bytes(self, STR("next").ptr, 4);
        if (heap_obj_get_prop_no_ic(&self->heap, proto, next) != val_native_func(vm_index_next_id(kind))) {
            return false;
        }
    }
    if (base != NO_PROTO && self->heap.objs[base].proto_obj != self->object_proto_obj) {
        return false;
    }
    if (proto == NO_PROTO && base == NO_PROTO && self->object_proto_obj == NO_PROTO) {
        return true;
    }
    if (vm_stdlib_iter_chain_ok(self, kind)) {
        return true;
    }
    uint32_t ret = vm_intern_key_bytes(self, STR("return").ptr, 6);
    uint32_t thr = vm_intern_key_bytes(self, STR("throw").ptr, 5);
    for (uint32_t i = 0; i < 3; i++) {
        uint32_t id = i == 0 ? proto : (i == 1 ? base : self->object_proto_obj);
        if (id == NO_PROTO) {
            continue;
        }
        uint32_t shape = self->heap.objs[id].shape_id;
        if (heap_shape_lookup(&self->heap, shape, ret) >= 0 ||
            heap_shape_lookup(&self->heap, shape, thr) >= 0) {
            return false;
        }
    }
    return true;
}

static JsVal vm_default_iteration(VmIsolate *self, JsVal src) {
    if (val_is_str(src)) {
        return val_native_func(NATIVE_ITER_STRING);
    }
    if (val_is_arr(src)) {
        return val_native_func(NATIVE_ITER_VALUES);
    }
    if (val_is_typed(src) && typed_elements(self->heap.typeds[val_as_u32(src)].kind)) {
        return val_native_func(self->typed_proto_obj == NO_PROTO ? NATIVE_ITER_VALUES : NATIVE_TYPED_ITER);
    }
    if (val_is_obj(src)) {
        uint8_t kind = self->heap.objs[val_as_u32(src)].special_kind;
        if (kind == OBJ_KIND_MAP) {
            return val_native_func(NATIVE_MAP_ITER + 2);
        }
        if (kind == OBJ_KIND_SET) {
            return val_native_func(NATIVE_SET_ITER);
        }
    }
    return JS_UNDEFINED;
}

static JsVal vm_initial_cursor(VmIsolate *self, JsVal src) {
    if (!val_is_obj(src)) {
        return val_i32(0);
    }
    uint32_t mid = (uint32_t)(size_t)self->heap.objs[val_as_u32(src)].native_ptr;
    return val_i32((int32_t)js_map_first_sequence(&self->heap.maps[mid]));
}

static JsVal vm_index_iterator(VmIsolate *self, JsVal src, uint32_t method) {
    if (src == JS_NULL || src == JS_UNDEFINED) {
        vm_throw_type_error(self, STR("Invalid iterator receiver"));
        return JS_UNDEFINED;
    }
    bool collection = method >= NATIVE_MAP_ITER && method < NATIVE_TYPED_ITER;
    if (method == NATIVE_ITER_STRING) {
        src = vm_coerce_string(self, src);
    } else if (collection) {
        uint8_t kind = method >= NATIVE_SET_ITER ? OBJ_KIND_SET : OBJ_KIND_MAP;
        if (!val_is_obj(src) || self->heap.objs[val_as_u32(src)].special_kind != kind) {
            vm_throw_type_error(self, STR("Invalid collection receiver"));
            return JS_UNDEFINED;
        }
    } else if (method >= NATIVE_TYPED_ITER) {
        if (!val_is_typed(src) || !typed_elements(self->heap.typeds[val_as_u32(src)].kind) ||
            (self->heap.typeds[val_as_u32(src)].flags & VIEW_INVALID) != 0) {
            vm_throw_type_error(self, STR("Invalid typed array receiver"));
            return JS_UNDEFINED;
        }
    } else {
        src = vm_to_object(self, src);
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t oid =
        heap_new_object_with_proto(&self->heap, vm_iterator_proto(self, vm_index_proto_kind(method)));
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    self->heap.objs[oid].special_kind = OBJ_KIND_INDEX_ITER;
    {
        JsObjectAux *ax = heap_ensure_obj_aux(&self->heap, oid);
        if (ax) {
            ax->aux_val0 = src;
            ax->aux_val1 = collection ? vm_initial_cursor(self, src) : val_i32(0);
            ax->aux_val2 = val_i32((int32_t)method);
        }
    }
    return val_obj(oid);
}

static JsVal vm_indexed_next(VmIsolate *self, JsVal recv, uint32_t method) {
    if (!val_is_obj(recv) || self->heap.objs[val_as_u32(recv)].special_kind != OBJ_KIND_INDEX_ITER) {
        vm_throw_type_error(self, STR("Invalid iterator receiver"));
        return JS_UNDEFINED;
    }
    JsObjectAux *ax = self->heap.objs[val_as_u32(recv)].aux;
    if (method != vm_index_next_id(vm_index_proto_kind(val_as_u32(ax->aux_val2)))) {
        vm_throw_type_error(self, STR("Incompatible iterator receiver"));
        return JS_UNDEFINED;
    }
    if (ax->aux_val0 == JS_UNDEFINED) {
        return vm_iterator_result(self, JS_UNDEFINED, true);
    }
    uint64_t it[2] = {0};
    uint64_t step[2] = {0};
    it[0] = ax->aux_val0;
    it[1] = ax->aux_val1;
    vm_indexed_step(self, it, step, val_as_u32(ax->aux_val2), ax);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (step[1] == JS_TRUE) {
        ax->aux_val0 = JS_UNDEFINED;
    } else if (val_is_typed(it[0]) || val_as_u32(ax->aux_val2) >= NATIVE_ITER_STRING) {
        ax->aux_val1 = it[1];
    }
    return vm_iterator_result(self, step[0], step[1] == JS_TRUE);
}

// No result object for a loop using the unmodified built-in iterator.
// Explicit next() uses the same cursor, even when a getter reenters it.
static void vm_indexed_step(VmIsolate *self, JsVal *it, JsVal *out, uint32_t method, JsObjectAux *owner) {
    uint32_t pos = val_as_u32(it[1]);
    JsVal src = it[0];
    uint32_t id = val_as_u32(src);
    JsVal key = val_u32(pos);
    JsVal value = JS_UNDEFINED;
    out[0] = JS_UNDEFINED;
    out[1] = JS_TRUE;
    bool collection = method == 0 ? val_is_obj(src) : (method >= NATIVE_MAP_ITER && method < NATIVE_TYPED_ITER);
    if (method >= NATIVE_MAP_ITER) {
        method = NATIVE_ITER_VALUES + (method - NATIVE_MAP_ITER) % 3;
    }
    if (val_is_arr(src)) {
        if (pos >= self->heap.arrs[id].len) {
            return;
        }
        {
            JsObjectAux *ax = owner;
            if (ax) {
                ax->aux_val1 = val_i32((int32_t)(pos + 1));
            }
        }
        if (method != NATIVE_ITER_KEYS) {
            value = vm_array_element(self, id, pos, FREE_NONE);
        }
        if (self->has_exception) {
            return;
        }
        pos += 1;
    } else if (val_is_typed(src)) {
        if ((self->heap.typeds[id].flags & VIEW_INVALID) != 0) {
            vm_throw_type_error(self, STR("Invalid typed array iterator view"));
            return;
        }
        if (pos >= self->heap.typeds[id].len) {
            return;
        }
        value = heap_typed_get(&self->heap, id, pos++);
    } else if (val_is_str(src)) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        vm_get_str_slice(self, src, &p, &n);
        if (pos >= n) {
            return;
        }
        uint32_t start = pos;
        utf8_next(p, n, &pos);
        value = val_local_str(heap_new_local_str(&self->heap, &p[start], pos - start));
    } else if (!collection) {
        JsVal length =
            vm_get_prop_full(self, src, vm_intern_key_bytes(self, STR("length").ptr, 6), self->reg_sp + 8);
        if (self->has_exception || self->heap.mem.oom) {
            return;
        }
        double size = floor(vm_coerce_number(self, length));
        if (self->has_exception || self->heap.mem.oom || !(size > (double)pos)) {
            return;
        }
        {
            JsObjectAux *ax = owner;
            if (ax) {
                ax->aux_val1 = val_i32((int32_t)(pos + 1));
            }
        }
        if (method != NATIVE_ITER_KEYS) {
            value = vm_list_element(self, src, pos);
        }
        if (self->has_exception) {
            return;
        }
        pos += 1;
    } else {
        uint32_t mid = (uint32_t)(size_t)self->heap.objs[id].native_ptr;
        JsMap *map = &self->heap.maps[mid];
        uint32_t i = js_map_cursor_index(map, pos);
        if (i >= map->entries_len) {
            return;
        }
        pos = map->entries[i].sequence + 1;
        key = map->entries[i].key;
        if (self->heap.objs[id].special_kind == OBJ_KIND_MAP) {
            if (method == 0) {
                method = NATIVE_ITER_ENTRIES;
            }
            value = map->entries[i].val;
        } else {
            value = key;
        }
    }
    if (method == NATIVE_ITER_ENTRIES) {
        uint32_t pair = heap_new_array(&self->heap, 2);
        if (!self->heap.mem.oom) {
            JsArray *pa = &self->heap.arrs[pair];
            pa->data[0] = key;
            pa->data[1] = value;
            pa->len = 2;
        }
        out[0] = val_arr(pair);
    } else {
        out[0] = method == NATIVE_ITER_KEYS ? key : value;
    }
    it[1] = val_i32((int32_t)pos);
    out[1] = JS_FALSE;
}

static void vm_iterator_step(VmIsolate *self, JsVal *it, JsVal *out, bool delegated) {
    uint32_t mode = delegated ? val_as_u32(it[4]) : 0;
    if (val_is_i32(it[1])) {
        if (mode == RESUME_THROW) {
            vm_throw_type_error(self, STR("Iterator has no throw method"));
            return;
        }
        if (mode == RESUME_RETURN) {
            out[0] = it[3];
            out[1] = JS_TRUE;
            return;
        }
        vm_indexed_step(self, it, out, 0, NULL);
        return;
    }
    JsVal fn_v = it[1];
    JsVal arg = delegated ? it[3] : JS_UNDEFINED;
    uint8_t argc = delegated ? 1 : 0;
    if (mode != RESUME_NEXT) {
        uint32_t ret_key = vm_intern_key_bytes(self, STR("return").ptr, 6);
        uint32_t key = mode == RESUME_THROW ? vm_intern_key_bytes(self, STR("throw").ptr, 5) : ret_key;
        fn_v = vm_get_prop_full(self, it[0], key, self->reg_sp + 8);
        if (self->has_exception) {
            return;
        }
        if (fn_v == JS_UNDEFINED || fn_v == JS_NULL) {
            if (mode == RESUME_RETURN) {
                out[0] = vm_iterator_result(self, arg, true);
                return;
            }
            // Missing throw must first run IteratorClose. For an async
            // delegate the result is awaited before reporting TypeError.
            fn_v = vm_get_prop_full(self, it[0], ret_key, self->reg_sp + 8);
            if (self->has_exception) {
                return;
            }
            if (fn_v == JS_UNDEFINED || fn_v == JS_NULL) {
                vm_throw_type_error(self, STR("Iterator has no throw method"));
                return;
            }
            it[4] = val_i32(3);
            argc = 0;
        }
    }
    if (!vm_callable(self, fn_v)) {
        vm_throw_type_error(self, STR("Invalid iterator method"));
        return;
    }
    out[0] = vm_call_value_at(self, fn_v, it[0], &arg, argc, self->reg_sp + 8, JS_UNDEFINED);
}

static void vm_iterator_read(VmIsolate *self, JsVal *it, JsVal *out, bool delegated, bool elision) {
    if (val_is_i32(it[1])) {
        return;
    }
    if (!vm_object_like(out[0])) {
        vm_throw_type_error(self, STR("Invalid iterator result"));
        return;
    }
    if (delegated && val_as_u32(it[4]) == 3) {
        vm_throw_type_error(self, STR("Iterator has no throw method"));
        return;
    }
    JsVal done =
        vm_get_prop_full(self, out[0], vm_intern_key_bytes(self, STR("done").ptr, 4), self->reg_sp + 8);
    if (self->has_exception) {
        return;
    }
    out[1] = val_bool(vm_truthy(self, done));
    if (elision || (!delegated && out[1] == JS_TRUE)) {
        out[0] = JS_UNDEFINED;
        return;
    }
    out[0] = vm_get_prop_full(self, out[0], vm_intern_key_bytes(self, STR("value").ptr, 5), self->reg_sp + 8);
}

static void vm_acquire_resource(VmIsolate *self, JsVal *resource, JsVal value, bool async_mode) {
    resource[0] = value;
    resource[1] = JS_UNDEFINED;
    resource[2] = JS_FALSE;
    if (value == JS_NULL || value == JS_UNDEFINED) {
        return;
    }
    if (!vm_object_like(value)) {
        vm_throw_type_error(self, STR("Expected a disposable object"));
        return;
    }
    if (async_mode) {
        resource[1] = vm_get_prop_full(self, value, ATOM_SYM_BIT | SYM_ASYNC_DISPOSE, self->reg_sp + 8);
        if (self->has_exception || self->heap.mem.oom) {
            return;
        }
        if (resource[1] != JS_UNDEFINED && resource[1] != JS_NULL) {
            resource[2] = JS_TRUE;
        }
    }
    if (resource[2] == JS_FALSE) {
        resource[1] = vm_get_prop_full(self, value, ATOM_SYM_BIT | SYM_DISPOSE, self->reg_sp + 8);
    }
    if (!self->has_exception && !self->heap.mem.oom && !vm_callable(self, resource[1])) {
        vm_throw_type_error(self, STR("Missing disposal method"));
    }
}

static JsVal vm_suppressed_error(VmIsolate *self, JsVal error, JsVal pending) {
    uint64_t args[2] = {0};
    args[0] = error;
    args[1] = pending;
    JsVal cls = vm_error_constructor(self, vm_intern_key_bytes(self, STR("SuppressedError").ptr, 15));
    if (!val_is_class(cls) || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return vm_make_builtin_error(self, val_as_u32(cls) & ~FUNC_CLASS_BIT, args, 2);
}

// A pattern keeps done in it[3] and the step record in it[4..5].
// Failure in next/done/value finishes the record without IteratorClose.
// Failure in a subsequent default or store still needs the close handler.
static void vm_iterator_take(VmIsolate *self, JsVal *it, JsVal *target, uint8_t mode) {
    *target = mode == 2 ? val_arr(heap_new_array(&self->heap, 4)) : JS_UNDEFINED;
    while (it[3] != JS_TRUE && !self->heap.mem.oom && !self->has_error) {
        it[3] = JS_TRUE;
        vm_iterator_step(self, it, &it[4], false);
        if (self->has_exception || self->heap.mem.oom) {
            return;
        }
        vm_iterator_read(self, it, &it[4], false, mode == 1);
        if (self->has_exception || self->heap.mem.oom || it[5] == JS_TRUE) {
            return;
        }
        it[3] = JS_FALSE;
        if (mode == 1) {
            return;
        }
        if (mode == 0) {
            *target = it[4];
            return;
        }
        heap_arr_push(&self->heap, val_as_u32(*target), it[4]);
        if (self->heap.alloc_since_gc >= self->heap.gc_threshold) {
            vm_run_gc(self, self->reg_sp, NO_CLOSURE, JS_UNDEFINED);
        }
    }
}

static void vm_iterator_close(VmIsolate *self, JsVal *it, bool throwing, bool async_iter) {
    if (val_is_i32(it[1])) {
        it[0] = JS_UNDEFINED;
        it[1] = JS_FALSE;
        return;
    }
    JsVal method =
        vm_get_prop_full(self, it[0], vm_intern_key_bytes(self, STR("return").ptr, 6), self->reg_sp + 8);
    it[1] = JS_FALSE;
    JsVal result = JS_UNDEFINED;
    if (!self->has_exception && method != JS_NULL && method != JS_UNDEFINED) {
        if (!vm_callable(self, method)) {
            vm_throw_type_error(self, STR("Invalid iterator return method"));
        } else {
            JsVal dummy = JS_UNDEFINED;
            result = vm_call_value_at(self, method, it[0], &dummy, 0, self->reg_sp + 8, JS_UNDEFINED);
            it[1] = val_bool(!self->has_exception);
            if (!self->has_exception && (!async_iter || it[2] == JS_FALSE) && !vm_object_like(result)) {
                vm_throw_type_error(self, STR("Invalid iterator return result"));
            }
        }
    }
    if (throwing) {
        self->has_exception = false;
        self->exception_val = JS_UNDEFINED;
    }
    it[0] = result;
}

// Iterable constructors gather the entire list before converting its
// elements. The array-like fallback converts each value before Get(i+1).
XJS_LOCAL JsVal vm_typed_from_items(VmIsolate *self, uint8_t kind, JsVal src, JsVal ctor, JsVal mapper,
                                    JsVal recv) {
    if (src == JS_NULL || src == JS_UNDEFINED) {
        vm_throw_type_error(self, STR("Missing typed array source"));
        return JS_UNDEFINED;
    }
    uint32_t root = self->reg_sp;
    if (root + 28 >= self->reg_cap) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    JsVal *it = &self->regs[root];
    for (uint32_t i = 0; i < 7; i++) {
        it[i] = JS_UNDEFINED;
    }
    it[7] = src;
    it[8] = ctor;
    it[9] = mapper;
    it[10] = recv;
    self->reg_sp = root + 11;
    vm_open_iterator(self, it, src, false, true, JS_UNINIT_V);
    bool indexed = it[1] == JS_UNDEFINED;
    double count = 0.0;
    uint32_t list = FREE_NONE;
    if (!self->has_exception && !self->heap.mem.oom) {
        if (indexed) {
            JsVal len =
                vm_get_prop_full(self, src, vm_intern_key_bytes(self, STR("length").ptr, 6), self->reg_sp + 8);
            if (!self->has_exception) {
                double size = floor(vm_coerce_number(self, len));
                if (size > 0.0) {
                    count = size > 9007199254740991.0 ? 9007199254740991.0 : size;
                }
            }
        } else {
            list = heap_new_array(&self->heap, 8);
            it[5] = val_arr(list);
            while (!self->heap.mem.oom && !self->has_error) {
                vm_iterator_step(self, it, &it[3], false);
                if (self->has_exception || self->heap.mem.oom) {
                    break;
                }
                vm_iterator_read(self, it, &it[3], false, false);
                if (self->has_exception || it[4] == JS_TRUE || self->heap.mem.oom) {
                    break;
                }
                heap_arr_push(&self->heap, list, it[3]);
                count += 1.0;
                if (self->heap.alloc_since_gc >= self->heap.gc_threshold) {
                    vm_run_gc(self, self->reg_sp, NO_CLOSURE, JS_UNDEFINED);
                }
            }
        }
    }
    if (!self->has_exception && !self->heap.mem.oom && !self->has_error) {
        if (ctor != JS_UNDEFINED) {
            JsVal size = val_num(count);
            it[6] = vm_construct_value_at(self, ctor, &size, 1, self->reg_sp + 8, JS_UNDEFINED);
            if (!self->has_exception && !self->heap.mem.oom) {
                if (!val_is_typed(it[6]) || !typed_elements(self->heap.typeds[val_as_u32(it[6])].kind) ||
                    (self->heap.typeds[val_as_u32(it[6])].flags & (VIEW_INVALID | BUF_IMMUTABLE)) != 0 ||
                    (double)self->heap.typeds[val_as_u32(it[6])].len < count) {
                    vm_throw_type_error(self, STR("Invalid TypedArray.from result"));
                }
            }
        } else if (count > (double)(0xFFFFFFFFu / heap_typed_elem_size(kind))) {
            self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid typed array length"));
            self->has_exception = true;
        } else {
            it[6] = val_typed(heap_new_typed_array(&self->heap, kind, (uint32_t)count));
        }
    }
    if (!self->has_exception && !self->heap.mem.oom && !self->has_error) {
        uint32_t tid = val_as_u32(it[6]);
        for (uint32_t i = 0; i < (uint32_t)count; i++) {
            it[3] = indexed ? vm_get_prop_full(self, src, vm_val_to_key_atom(self, val_num((double)i)),
                                               self->reg_sp + 8)
                            : array_get(&self->heap.arrs[list], i);
            if (self->has_exception || self->heap.mem.oom) {
                break;
            }
            if (mapper != JS_UNDEFINED) {
                it[4] = val_num((double)i);
                it[3] = vm_call_value_at(self, mapper, recv, &it[3], 2, self->reg_sp + 8, JS_UNDEFINED);
            }
            if (self->has_exception || self->heap.mem.oom || !vm_typed_write(self, tid, i, it[3])) {
                break;
            }
            if (self->heap.alloc_since_gc >= self->heap.gc_threshold) {
                vm_run_gc(self, self->reg_sp, NO_CLOSURE, JS_UNDEFINED);
            }
        }
    }
    self->reg_sp = root;
    return (self->has_exception || self->heap.mem.oom) ? JS_UNDEFINED : it[6];
}

// Array.from performs GetMethod before constructing the destination,
// and calls the cached iterator method afterwards. Ordinary spread
// appends directly to the already allocated array literal instead.
static JsVal vm_spread_into_array(VmIsolate *self, uint32_t dst_aid, JsVal src, bool array_like, JsVal mapper,
                                  JsVal recv, JsVal ctor) {
    uint32_t root = self->reg_sp;
    if (root + 26 >= self->reg_cap) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    JsVal *it = &self->regs[root];
    it[0] = src;
    for (uint32_t j = 1; j < 7; j++) {
        it[j] = JS_UNDEFINED;
    }
    it[7] = dst_aid == FREE_NONE ? JS_UNDEFINED : val_arr(dst_aid);
    it[8] = mapper;
    it[9] = recv;
    it[10] = JS_UNDEFINED;
    it[11] = ctor;
    self->reg_sp = root + 12;
    bool indexed = false;
    uint32_t length = 0;
    if (array_like) {
        it[10] = vm_get_prop_full(self, src, ATOM_SYM_BIT | SYM_ITERATOR, self->reg_sp + 8);
        indexed = it[10] == JS_UNDEFINED || it[10] == JS_NULL;
        if (!self->has_exception && indexed) {
            JsVal len =
                vm_get_prop_full(self, src, vm_intern_key_bytes(self, STR("length").ptr, 6), self->reg_sp + 8);
            if (!self->has_exception) {
                double n = vm_coerce_number(self, len);
                if (n > 4294967295.0) {
                    self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid array length"));
                    self->has_exception = true;
                } else if (n > 0.0) {
                    length = (uint32_t)n;
                }
            }
        } else if (!self->has_exception && !vm_callable(self, it[10])) {
            vm_throw_type_error(self, STR("Invalid iterator method"));
        }
        if (!self->has_exception && !self->heap.mem.oom) {
            if (vm_is_constructor(self, ctor)) {
                JsVal size = val_num((double)length);
                it[7] =
                    vm_construct_value_at(self, ctor, &size, indexed ? 1 : 0, self->reg_sp + 8, JS_UNDEFINED);
                if (!self->has_exception && !vm_object_like(it[7])) {
                    vm_throw_type_error(self, STR("Invalid Array.from result"));
                }
            } else {
                it[7] = val_arr(heap_new_array(&self->heap, 4));
            }
        }
    }
    if (!indexed && !self->has_exception && !self->heap.mem.oom) {
        vm_open_iterator(self, it, src, false, false, array_like ? it[10] : JS_UNINIT_V);
    }
    uint32_t i = 0;
    while (!self->has_exception && !self->has_error && !self->heap.mem.oom) {
        if (indexed) {
            if (i >= length) {
                break;
            }
            it[3] = vm_get_prop_full(self, src, vm_val_to_key_atom(self, val_num((double)i)), self->reg_sp + 8);
        } else {
            vm_iterator_step(self, it, &it[3], false);
            if (self->has_exception || self->heap.mem.oom) {
                break;
            }
            vm_iterator_read(self, it, &it[3], false, false);
            if (it[4] == JS_TRUE) {
                break;
            }
        }
        if (self->has_exception || self->heap.mem.oom) {
            break;
        }
        if (mapper != JS_UNDEFINED) {
            it[4] = val_num((double)i);
            it[3] = vm_call_value_at(self, mapper, recv, &it[3], 2, self->reg_sp + 8, JS_UNDEFINED);
        }
        if (!self->has_exception && !self->heap.mem.oom) {
            if (!array_like) {
                heap_arr_push(&self->heap, dst_aid, it[3]);
            } else if (val_is_arr(it[7])) {
                uint32_t aid = val_as_u32(it[7]);
                if (self->heap.arrs[aid].prop_obj == NO_PROTO && self->heap.arrs[aid].len == i) {
                    heap_arr_push(&self->heap, aid, it[3]);
                } else {
                    vm_write_element(self, aid, vm_val_to_key_atom(self, val_num((double)i)), i, it[3], true);
                }
            } else if (val_is_typed(it[7])) {
                vm_typed_write(self, val_as_u32(it[7]), i, it[3]);
            } else {
                vm_define_class_field(self, it[7], vm_val_to_key_atom(self, val_num((double)i)), it[3]);
            }
        }
        if (self->has_exception) {
            if (!indexed) {
                it[6] = self->exception_val;
                self->has_exception = false;
                vm_iterator_close(self, it, true, false);
                self->exception_val = it[6];
                self->has_exception = true;
            }
            break;
        }
        i += 1;
        if (self->heap.alloc_since_gc >= self->heap.gc_threshold) {
            vm_run_gc(self, self->reg_sp, NO_CLOSURE, JS_UNDEFINED);
        }
    }
    if (array_like && !self->has_exception && !self->heap.mem.oom) {
        vm_set_prop_full(self, it[7], vm_intern_key_bytes(self, STR("length").ptr, 6), val_num((double)i),
                         self->reg_sp + 8, true);
    }
    self->reg_sp = root;
    return it[7];
}

static int32_t vm_find_substr(const uint8_t *hay, uint32_t hlen, const uint8_t *ned, uint32_t nlen) {
    if (nlen == 0) {
        return 0;
    }
    if (nlen > hlen) {
        return -1;
    }
    uint32_t lim = hlen - nlen;
    for (uint32_t i = 0; i <= lim; i++) {
        if (hay[i] == ned[0] && (nlen == 1 || memcmp(&hay[i], ned, (size_t)nlen) == 0)) {
            return (int32_t)i;
        }
    }
    return -1;
}

static int32_t vm_str_index(VmIsolate *self, JsVal v) {
    if (val_is_i32(v)) {
        return val_as_i32(v);
    }
    double d = vm_val_to_f64(self, v);
    if (d != d) {
        return 0;
    }
    if (d >= 2147483647.0) {
        return 2147483647;
    }
    if (d <= -2147483648.0) {
        return -2147483648;
    }
    return (int32_t)d;
}

XJS_LOCAL JsVal vm_unit_string(VmIsolate *self, uint32_t unit) {
    if (unit == UTF_END) {
        return JS_UNDEFINED;
    }
    uint8_t buf[4] = {0};
    uint32_t n = 0;
    utf8_append(buf, &n, unit);
    return val_local_str(heap_new_local_str(&self->heap, buf, n));
}

// Only the two boundaries can split a pair. Copy the interior directly.
XJS_LOCAL JsVal vm_str_slice(VmIsolate *self, const uint8_t *p, uint32_t n, uint32_t start, uint32_t end) {
    if (end <= start) {
        return val_local_str(heap_new_local_str(&self->heap, p, 0));
    }
    Utf16Cursor cur = {0};
    utf16_init(&cur, p, n);
    utf16_skip(&cur, start);
    uint32_t pos = cur.pos;
    uint32_t low = cur.low;
    utf16_skip(&cur, end - start);
    uint32_t stop = cur.pos;
    if (low == 0 && cur.low == 0) {
        return val_local_str(heap_new_local_str(&self->heap, &p[pos], stop - pos));
    }
    uint32_t hi = 0;
    if (cur.low != 0) {
        stop -= 4;
        uint32_t off = stop;
        hi = 0xD800u + ((utf8_next(p, n, &off) - 0x10000u) >> 10);
    }
    uint32_t cap = stop - pos + 1;
    if (low != 0) {
        cap += 3;
    }
    if (hi != 0) {
        cap += 3;
    }
    {
        void *raw = mem_alloc(&self->heap.mem, (size_t)cap);
        if (raw) {
            uint8_t *buf = raw;
            uint32_t len = 0;
            if (low != 0) {
                utf8_append(buf, &len, low);
            }
            if (stop > pos) {
                memcpy(&buf[len], &p[pos], (size_t)(stop - pos));
                len += stop - pos;
            }
            if (hi != 0) {
                utf8_append(buf, &len, hi);
            }
            buf[len] = 0;
            return val_local_str(heap_adopt_local_str(&self->heap, buf, len, cap));
        }
    }
    return JS_UNDEFINED;
}

static JsVal vm_string_fill(VmIsolate *self, JsVal recv, uint8_t method, const JsVal *args, uint8_t argc) {
    double target = argc > 0 ? trunc(vm_coerce_number(self, args[0])) : 0.0;
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (target != target) {
        target = 0.0;
    }
    bool repeat = method == BM_REPEAT;
    if ((!repeat && target <= 0.0) || (repeat && target == 1.0)) {
        return recv;
    }
    if (target < 0.0 || (repeat && target > 4294967294.0 &&
                         (val_num(target) == 0x7FF0000000000000ull || vm_text_units(self, recv) != 0))) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid string length"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_get_str_slice(self, recv, &p, &n);
    const uint8_t *fill = p;
    uint32_t fill_n = n;
    uint32_t count = target > 4294967294.0 ? UTF_END : (uint32_t)target;
    const uint8_t *tail = NULL;
    uint32_t tail_n = 0;
    if (!repeat) {
        uint32_t length = utf16_length(p, n);
        if (count <= length) {
            return recv;
        }
        count -= length;
        if (argc < 2 || args[1] == JS_UNDEFINED) {
            fill = (const uint8_t *)" ";
            fill_n = 1;
        } else {
            JsVal pad = vm_coerce_string(self, args[1]);
            if (self->has_exception || self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            vm_get_str_slice(self, pad, &fill, &fill_n);
        }
        if (fill_n == 0) {
            return recv;
        }
        if (target > 4294967294.0) {
            self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid string length"));
            self->has_exception = true;
            return JS_UNDEFINED;
        }
        uint32_t units = utf16_length(fill, fill_n);
        uint32_t remaining = count % units;
        count /= units;
        if (remaining != 0) {
            JsVal end = vm_str_slice(self, fill, fill_n, 0, remaining);
            if (self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            vm_get_str_slice(self, end, &tail, &tail_n);
        }
    } else {
        if (n == 0) {
            return recv;
        }
        n = 0;
    }
    uint64_t total = (uint64_t)count * (uint64_t)fill_n + (uint64_t)tail_n + (uint64_t)n;
    if (total >= 0xFFFFFFFFull) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid string length"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    uint32_t cap = (uint32_t)total + 1;
    {
        void *raw = mem_alloc(&self->heap.mem, (size_t)cap);
        if (raw) {
            uint8_t *buf = raw;
            uint32_t pos = 0;
            if (method == BM_PAD_END && n != 0) {
                memcpy(buf, p, (size_t)n);
                pos = n;
            }
            for (uint32_t i = 0; i < count; i++) {
                memcpy(&buf[pos], fill, (size_t)fill_n);
                pos += fill_n;
            }
            if (tail_n != 0) {
                memcpy(&buf[pos], tail, (size_t)tail_n);
                pos += tail_n;
            }
            if (method == BM_PAD_START && n != 0) {
                memcpy(&buf[pos], p, (size_t)n);
                pos += n;
            }
            buf[pos] = 0;
            pos = utf8_pair_surrogates(buf, pos);
            return val_local_str(heap_adopt_local_str(&self->heap, buf, pos, cap));
        }
    }
    return JS_UNDEFINED;
}

static void vm_end_join(VmIsolate *self, uint32_t aid) {
    if (aid != FREE_NONE) {
        self->heap.arrs[aid].joining = 0;
    }
}

// Keep the separator and current item alive across user callbacks.
// Only the C standard library needs the generic and locale branches.
XJS_LOCAL JsVal vm_join_list(VmIsolate *self, JsVal recv, JsVal separator, bool locale, bool typed_only) {
    uint32_t aid = val_is_arr(recv) ? val_as_u32(recv) : FREE_NONE;
    uint32_t n = 0;
    if (typed_only && (!val_is_typed(recv) || !typed_elements(self->heap.typeds[val_as_u32(recv)].kind) ||
                       (self->heap.typeds[val_as_u32(recv)].flags & VIEW_INVALID) != 0)) {
        vm_throw_type_error(self, STR("Expected a typed array"));
        return JS_UNDEFINED;
    }
    if (aid != FREE_NONE) {
        n = self->heap.arrs[aid].len;
        if (self->heap.arrs[aid].joining != 0) {
            return val_local_str(heap_new_local_str(&self->heap, STR("").ptr, 0));
        }
        self->heap.arrs[aid].joining = 1;
    } else if (val_is_typed(recv)) {
        n = self->heap.typeds[val_as_u32(recv)].len;
    } else {
        JsVal length =
            vm_get_prop_full(self, recv, vm_intern_key_bytes(self, STR("length").ptr, 6), self->reg_sp + 8);
        if (self->has_exception) {
            return JS_UNDEFINED;
        }
        double count = vm_coerce_number(self, length);
        if (self->has_exception) {
            return JS_UNDEFINED;
        }
        if (count > 4294967295.0) {
            self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid array length"));
            self->has_exception = true;
            return JS_UNDEFINED;
        }
        if (count > 0.0) {
            n = (uint32_t)count;
        }
    }
    uint32_t saved_aid = aid;
    JsVal sep = separator == JS_UNDEFINED ? JS_UNDEFINED : vm_coerce_string(self, separator);
    if (self->has_exception || self->heap.mem.oom) {
        vm_end_join(self, saved_aid);
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, sep);
    uint64_t saved_sep = sep;
    uint32_t method = locale ? vm_intern_key_bytes(self, STR("toLocaleString").ptr, 14) : FREE_NONE;
    JsonWriter text = {.replacer = JS_UNDEFINED};
    json_init(&text, &self->heap.mem, 64);
    for (uint32_t i = 0; i < n && !self->heap.mem.oom; i++) {
        const uint8_t *p = NULL;
        uint32_t len = 0;
        if (i != 0) {
            if (sep == JS_UNDEFINED) {
                json_push_byte(&text, 44);
            } else {
                vm_get_str_slice(self, sep, &p, &len);
                json_push_bytes(&text, p, len);
            }
        }
        JsVal item = JS_UNDEFINED;
        if (aid != FREE_NONE) {
            item = vm_array_element(self, aid, i, FREE_NONE);
        } else if (val_is_typed(recv)) {
            item = heap_typed_get(&self->heap, val_as_u32(recv), i);
        } else {
            item = vm_get_prop_full(self, recv, vm_val_to_key_atom(self, val_num((double)i)), self->reg_sp + 8);
        }
        if (self->has_exception || self->heap.mem.oom) {
            json_release(&text);
            heap_unpin_val(&self->heap, saved_sep);
            vm_end_join(self, saved_aid);
            return JS_UNDEFINED;
        }
        if (item == JS_NULL || item == JS_UNDEFINED) {
            continue;
        }
        if (locale) {
            heap_pin_val(&self->heap, item);
            JsVal fn_v = vm_get_prop_full(self, item, method, self->reg_sp + 8);
            JsVal dummy = JS_UNDEFINED;
            JsVal result = JS_UNDEFINED;
            if (!self->has_exception && !self->heap.mem.oom) {
                result = vm_call_value_at(self, fn_v, item, &dummy, 0, self->reg_sp + 8, JS_UNDEFINED);
            }
            heap_unpin_val(&self->heap, item);
            if (self->has_exception || self->heap.mem.oom) {
                json_release(&text);
                heap_unpin_val(&self->heap, saved_sep);
                vm_end_join(self, saved_aid);
                return JS_UNDEFINED;
            }
            item = result;
        }
        if (vm_object_like(item) || val_is_symbol(item) || val_is_bigint(item)) {
            item = vm_coerce_string(self, item);
        }
        if (self->has_exception || self->heap.mem.oom) {
            json_release(&text);
            heap_unpin_val(&self->heap, saved_sep);
            vm_end_join(self, saved_aid);
            return JS_UNDEFINED;
        }
        char buf[64] = {0};
        vm_val_to_str_buf(self, item, buf, &p, &len);
        json_push_bytes(&text, p, len);
    }
    if (!self->heap.mem.oom) {
        text.len = utf8_pair_surrogates(text.buf, text.len);
    }
    uint64_t result2 = json_finish(&text, &self->heap);
    json_release(&text);
    heap_unpin_val(&self->heap, saved_sep);
    vm_end_join(self, saved_aid);
    return result2;
}

static uint32_t vm_relative_index(VmIsolate *self, JsVal value, uint32_t length) {
    double i = trunc(vm_coerce_number(self, value));
    if (i < 0.0) {
        i += (double)length;
    }
    if (!(i > 0.0)) {
        return 0;
    }
    return i >= (double)length ? length : (uint32_t)i;
}

// Compiled and incrementally appended sites have distinct offsets. The
// frozen arrays belong to this isolate, never to its shared bytecode.
static JsVal vm_template_object(VmIsolate *self, uint32_t offset, const XjbImage *image) {
    const SharedModule *m = self->mod;
    uint32_t count = image != NULL ? image->constants_len : m->consts_len;
    if (offset >= count) {
        vm_throw_type_error(self, STR("Invalid template"));
        return JS_UNDEFINED;
    }
    if (self->templates == NO_PROTO) {
        self->templates = heap_new_object_with_proto(&self->heap, NO_PROTO);
    }
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t key = vm_val_to_key_atom(self, val_u32(image != NULL ? image->template_top - offset : offset));
    JsVal cached = heap_obj_get_prop_no_ic(&self->heap, self->templates, key);
    if (val_is_arr(cached)) {
        return cached;
    }
    uint32_t n = val_as_u32(image != NULL ? image_constant((XjbImage *)image, offset) : m->consts[offset]);
    if (n > (count - offset - 1) / 2) {
        vm_throw_type_error(self, STR("Invalid template"));
        return JS_UNDEFINED;
    }
    uint32_t cooked = heap_new_array(&self->heap, n);
    uint32_t raw = heap_new_array(&self->heap, n);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    for (uint32_t i = 0; i < n; i++) {
        heap_arr_push(&self->heap, cooked,
                      image != NULL ? image_constant((XjbImage *)image, offset + 1 + i * 2)
                                    : m->consts[offset + 1 + i * 2]);
        heap_arr_push(&self->heap, raw,
                      image != NULL ? image_constant((XjbImage *)image, offset + 2 + i * 2)
                                    : m->consts[offset + 2 + i * 2]);
    }
    uint32_t prop = vm_property_object(self, val_arr(cooked), true);
    vm_builtin_slot(self, prop, vm_intern_key_bytes(self, STR("raw").ptr, 3), val_arr(raw), 0);
    vm_restrict_object(self, val_arr(raw), true, false);
    vm_restrict_object(self, val_arr(cooked), true, false);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_obj_set_prop_direct(&self->heap, self->templates, key, val_arr(cooked));
    return val_arr(cooked);
}

static JsVal vm_split_string(VmIsolate *self, JsVal receiver, const JsVal *args, uint8_t argc) {
    JsVal separator = argc > 0 ? args[0] : JS_UNDEFINED;
    JsVal limit = argc > 1 ? args[1] : JS_UNDEFINED;
    JsVal result = JS_UNDEFINED;
    if (vm_pattern_hook(self, SYM_SPLIT, receiver, separator, limit, false, &result)) {
        return result;
    }
    JsVal recv = vm_coerce_string(self, receiver);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_pin_val(&self->heap, recv);
    uint64_t saved_recv = recv;
    uint32_t lim_cnt =
        limit == JS_UNDEFINED ? UTF_END : (uint32_t)val_to_i32(val_num(vm_coerce_number(self, limit)));
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_recv);
        return JS_UNDEFINED;
    }
    JsVal key = vm_coerce_string(self, separator);
    if (self->has_exception || self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_recv);
        return JS_UNDEFINED;
    }
    uint32_t aid = heap_new_array(&self->heap, 4);
    if (self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_recv);
        return JS_UNDEFINED;
    }
    if (lim_cnt == 0) {
        uint64_t result2 = val_arr(aid);
        heap_unpin_val(&self->heap, saved_recv);
        return result2;
    }
    if (separator == JS_UNDEFINED) {
        heap_arr_push(&self->heap, aid, recv);
        uint64_t result3 = val_arr(aid);
        heap_unpin_val(&self->heap, saved_recv);
        return result3;
    }
    const uint8_t *sp = NULL;
    uint32_t sl = 0;
    vm_get_str_slice(self, recv, &sp, &sl);
    const uint8_t *sep = NULL;
    uint32_t sepl = 0;
    vm_get_str_slice(self, key, &sep, &sepl);
    if (self->heap.mem.oom) {
        heap_unpin_val(&self->heap, saved_recv);
        return JS_UNDEFINED;
    }
    if (sepl == 0) {
        Utf16Cursor units = {0};
        utf16_init(&units, sp, sl);
        for (uint32_t i = 0; i < lim_cnt && !self->heap.mem.oom; i++) {
            uint32_t unit = utf16_next(&units);
            if (unit == UTF_END) {
                break;
            }
            heap_arr_push(&self->heap, aid, vm_unit_string(self, unit));
        }
        uint64_t result4 = val_arr(aid);
        heap_unpin_val(&self->heap, saved_recv);
        return result4;
    }
    if (needs_unit_match(sep, sepl)) {
        uint32_t start = 0;
        uint32_t length = utf16_length(sp, sl);
        uint32_t width = utf16_length(sep, sepl);
        for (uint32_t i = 0; i < lim_cnt && !self->heap.mem.oom; i++) {
            int32_t cut = utf16_find(sp, sl, sep, sepl, start, false, false);
            heap_arr_push(&self->heap, aid,
                          vm_str_slice(self, sp, sl, start, cut < 0 ? length : (uint32_t)cut));
            if (cut < 0) {
                break;
            }
            start = (uint32_t)cut + width;
        }
        uint64_t result5 = val_arr(aid);
        heap_unpin_val(&self->heap, saved_recv);
        return result5;
    }
    uint32_t cur = 0;
    uint32_t pushed = 0;
    while (cur <= sl && pushed < lim_cnt && !self->heap.mem.oom) {
        int32_t rel = vm_find_substr(&sp[cur], sl - cur, sep, sepl);
        if (rel < 0) {
            heap_arr_push(&self->heap, aid, val_local_str(heap_new_local_str(&self->heap, &sp[cur], sl - cur)));
            break;
        }
        heap_arr_push(&self->heap, aid,
                      val_local_str(heap_new_local_str(&self->heap, &sp[cur], (uint32_t)rel)));
        pushed += 1;
        cur += (uint32_t)rel + sepl;
    }
    uint64_t result6 = val_arr(aid);
    heap_unpin_val(&self->heap, saved_recv);
    return result6;
}

static JsVal vm_call_builtin_method(VmIsolate *self, JsVal recv, uint8_t bm_id, const JsVal *args, uint8_t argc,
                                    uint32_t scratch_base) {
    // 1. String methods
    if (val_is_str(recv)) {
        if (bm_id == BM_CHAR_CODE || bm_id == BM_CODE_POINT || bm_id == BM_AT || bm_id == BM_CHAR_AT) {
            int32_t idx = argc == 0 ? 0 : vm_str_index(self, val_num(vm_coerce_number(self, args[0])));
            if (self->has_exception || self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            if (idx < 0 && bm_id == BM_AT) {
                idx += (int32_t)vm_text_units(self, recv);
            }
            uint32_t c = vm_text_at(self, recv, (uint32_t)idx, bm_id == BM_CODE_POINT);
            if (c == UTF_END) {
                if (bm_id == BM_CHAR_AT) {
                    return val_local_str(heap_new_local_str(&self->heap, STR("").ptr, 0));
                }
                return bm_id == BM_CHAR_CODE ? VAL_CANON_NAN : JS_UNDEFINED;
            }
            if (bm_id == BM_AT || bm_id == BM_CHAR_AT) {
                return vm_unit_string(self, c);
            }
            return val_i32((int32_t)c);
        }
        const uint8_t *sp = NULL;
        uint32_t sl = 0;
        vm_get_str_slice(self, recv, &sp, &sl);
        {
            if (bm_id == BM_PAD_START || bm_id == BM_PAD_END || bm_id == BM_REPEAT) {
                return vm_string_fill(self, recv, bm_id, args, argc);
            } else if (bm_id == BM_INDEX_OF || bm_id == BM_INCLUDES || bm_id == BM_STARTS_WITH ||
                       bm_id == BM_ENDS_WITH || bm_id == BM_LAST_INDEX) {
                JsVal key = argc > 0 ? args[0] : JS_UNDEFINED;
                bool last = bm_id == BM_LAST_INDEX;
                if (bm_id != BM_INDEX_OF && !last) {
                    bool matched = vm_pattern_marker(self, key);
                    if (self->has_exception) {
                        return JS_UNDEFINED;
                    }
                    if (matched) {
                        vm_throw_type_error(self, STR("Expected a string pattern"));
                        return JS_UNDEFINED;
                    }
                }
                key = vm_coerce_string(self, key);
                if (self->has_exception || self->heap.mem.oom) {
                    return JS_UNDEFINED;
                }
                int32_t from = last ? 2147483647 : 0;
                if (argc > 1) {
                    heap_pin_val(&self->heap, key);
                    double pos = vm_coerce_number(self, args[1]);
                    heap_unpin_val(&self->heap, key);
                    if (self->has_exception || self->heap.mem.oom) {
                        return JS_UNDEFINED;
                    }
                    if (!last || pos == pos) {
                        from = vm_str_index(self, val_num(pos));
                    }
                }
                const uint8_t *np = NULL;
                uint32_t nl = 0;
                vm_get_str_slice(self, key, &np, &nl);
                if (self->heap.mem.oom) {
                    return JS_UNDEFINED;
                }
                if (from < 0) {
                    from = 0;
                }
                // With default offsets, boolean tests need no byte-to-unit
                // conversion unless the key can split a surrogate pair.
                if (argc < 2 && (bm_id == BM_INCLUDES || bm_id == BM_STARTS_WITH || bm_id == BM_ENDS_WITH) &&
                    !needs_unit_match(np, nl)) {
                    if (nl == 0) {
                        return JS_TRUE;
                    }
                    if (nl > sl) {
                        return JS_FALSE;
                    }
                    if (bm_id == BM_INCLUDES) {
                        return val_bool(vm_find_substr(sp, sl, np, nl) >= 0);
                    }
                    uint32_t at = bm_id == BM_ENDS_WITH ? sl - nl : 0u;
                    return val_bool(memcmp(&sp[at], np, (size_t)nl) == 0);
                }
                if (bm_id == BM_ENDS_WITH) {
                    int32_t count = (int32_t)utf16_length(sp, sl);
                    if (argc < 2 || args[1] == JS_UNDEFINED || from > count) {
                        from = count;
                    }
                    from -= (int32_t)utf16_length(np, nl);
                    if (from < 0) {
                        return JS_FALSE;
                    }
                }
                bool anchor = bm_id == BM_STARTS_WITH || bm_id == BM_ENDS_WITH;
                int32_t pos = utf16_find(sp, sl, np, nl, (uint32_t)from, anchor, last);
                return (bm_id == BM_INDEX_OF || last) ? val_i32(pos) : val_bool(pos >= 0);
            } else if (bm_id == BM_SLICE || bm_id == BM_SUBSTRING || bm_id == BM_SUBSTR) {
                int32_t len_i = (int32_t)utf16_length(sp, sl);
                int32_t s0 = argc >= 1 ? vm_str_index(self, val_num(vm_coerce_number(self, args[0]))) : 0;
                if (self->has_exception || self->heap.mem.oom) {
                    return JS_UNDEFINED;
                }
                int32_t s1 = (argc >= 2 && args[1] != JS_UNDEFINED)
                                 ? vm_str_index(self, val_num(vm_coerce_number(self, args[1])))
                                 : len_i;
                if (self->has_exception || self->heap.mem.oom) {
                    return JS_UNDEFINED;
                }
                if (s0 < 0 && bm_id != BM_SUBSTRING) {
                    s0 += len_i;
                }
                if (s0 < 0) {
                    s0 = 0;
                }
                if (s0 > len_i) {
                    s0 = len_i;
                }
                if (s1 < 0 && bm_id == BM_SLICE) {
                    s1 += len_i;
                }
                if (s1 < 0) {
                    s1 = 0;
                }
                if (bm_id == BM_SUBSTR) {
                    s1 = s1 > len_i - s0 ? len_i : s0 + s1;
                }
                if (s1 > len_i) {
                    s1 = len_i;
                }
                if (bm_id == BM_SUBSTRING && s1 < s0) {
                    int32_t t = s0;
                    s0 = s1;
                    s1 = t;
                }
                return vm_str_slice(self, sp, sl, (uint32_t)s0, (uint32_t)s1);
            } else if (bm_id == BM_SPLIT) {
                return vm_split_string(self, recv, args, argc);
            } else {
                (void)0;
            }
        }
    }
    // Compact builds have no standard-library prototype to dispatch to.
    if (val_is_typed(recv) && self->typed_proto_obj == NO_PROTO && bm_id == BM_FILL) {
        uint32_t tid = val_as_u32(recv);
        uint32_t len = self->heap.typeds[tid].len;
        JsVal value = vm_typed_value(self, self->heap.typeds[tid].kind, argc >= 1 ? args[0] : JS_UNDEFINED);
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        heap_pin_val(&self->heap, value);
        uint64_t saved_value = value;
        uint32_t start = argc > 1 ? vm_relative_index(self, args[1], len) : 0;
        if (self->has_exception) {
            heap_unpin_val(&self->heap, saved_value);
            return JS_UNDEFINED;
        }
        uint32_t end = (argc > 2 && args[2] != JS_UNDEFINED) ? vm_relative_index(self, args[2], len) : len;
        if (self->has_exception) {
            heap_unpin_val(&self->heap, saved_value);
            return JS_UNDEFINED;
        }
        for (uint32_t i = start; i < end; i++) {
            heap_typed_set(&self->heap, tid, i, value);
        }
        uint64_t result = recv;
        heap_unpin_val(&self->heap, saved_value);
        return result;
    }
    // 3. Array methods
    if (val_is_arr(recv) && vm_array_stdlib_fast_ok(self, val_as_u32(recv), bm_id)) {
        uint32_t aid = val_as_u32(recv);
        JsVal *regs = self->regs;
        {
            if (bm_id == BM_POP) {
                uint32_t n = self->heap.arrs[aid].len;
                if (self->heap.arrs[aid].fixed_length != 0) {
                    vm_throw_type_error(self, STR("Array length is read-only"));
                    return JS_UNDEFINED;
                }
                if (n == 0) {
                    return JS_UNDEFINED;
                }
                JsVal last = vm_array_element(self, aid, n - 1, FREE_NONE);
                if (self->has_exception) {
                    return JS_UNDEFINED;
                }
                if (self->heap.arrs[aid].indexed_props != 0 &&
                    !vm_delete_array_prop(self, aid, vm_val_to_key_atom(self, val_u32(n - 1)))) {
                    vm_throw_type_error(self, STR("Cannot delete array element"));
                    return JS_UNDEFINED;
                }
                array_truncate(&self->heap.arrs[aid], n - 1);
                return last;
            } else if (bm_id == BM_PUSH) {
                if (self->heap.arrs[aid].fixed_length != 0) {
                    vm_throw_type_error(self, STR("Array length is read-only"));
                    return JS_UNDEFINED;
                }
                if (argc != 0 && self->heap.arrs[aid].indexed_props != 0 && !vm_is_extensible(self, recv)) {
                    vm_throw_type_error(self, STR("Array is not extensible"));
                    return JS_UNDEFINED;
                }
                if ((uint32_t)argc > FREE_NONE - self->heap.arrs[aid].len) {
                    self->exception_val = vm_named_error(self, STR("RangeError"), STR("Invalid array length"));
                    self->has_exception = true;
                    return JS_UNDEFINED;
                }
                for (uint8_t pi = 0; pi < argc; pi++) {
                    heap_arr_push(&self->heap, aid, args[pi]);
                }
                return val_u32(self->heap.arrs[aid].len);
            } else if (bm_id == BM_INDEX_OF || bm_id == BM_INCLUDES) {
                JsVal key = argc != 0 ? args[0] : JS_UNDEFINED;
                uint32_t n = self->heap.arrs[aid].len;
                uint32_t start = 0;
                if (n != 0 && argc > 1) {
                    double from = trunc(vm_coerce_number(self, args[1]));
                    if (self->has_exception || self->heap.mem.oom) {
                        return JS_UNDEFINED;
                    }
                    if (from < 0.0) {
                        from += (double)n;
                    }
                    if (from >= (double)n) {
                        return bm_id == BM_INCLUDES ? JS_FALSE : val_i32(-1);
                    }
                    if (from > 0.0) {
                        start = (uint32_t)from;
                    }
                }
                for (uint32_t i = start; i < n; i++) {
                    if (self->heap.arrs[aid].sparse != 0 && !vm_indexed_parent(self, aid)) {
                        uint32_t next = array_next_index(&self->heap.arrs[aid], i);
                        if (bm_id == BM_INCLUDES && key == JS_UNDEFINED && next > i) {
                            return JS_TRUE;
                        }
                        if (next >= n) {
                            break;
                        }
                        i = next;
                    }
                    if (bm_id == BM_INDEX_OF && !vm_array_has_element(self, aid, i)) {
                        if (self->has_exception) {
                            return JS_UNDEFINED;
                        }
                        continue;
                    }
                    JsVal item = vm_array_element(self, aid, i, FREE_NONE);
                    if (self->has_exception) {
                        return JS_UNDEFINED;
                    }
                    if (vm_val_equals(self, item, key) ||
                        (bm_id == BM_INCLUDES && item == VAL_CANON_NAN && key == item)) {
                        return bm_id == BM_INCLUDES ? JS_TRUE : val_u32(i);
                    }
                }
                return bm_id == BM_INCLUDES ? JS_FALSE : val_i32(-1);
            } else if (bm_id == BM_SLICE) {
                uint32_t len = self->heap.arrs[aid].len;
                uint32_t start = argc > 0 ? vm_relative_index(self, args[0], len) : 0;
                if (self->has_exception) {
                    return JS_UNDEFINED;
                }
                uint32_t end =
                    (argc > 1 && args[1] != JS_UNDEFINED) ? vm_relative_index(self, args[1], len) : len;
                if (self->has_exception) {
                    return JS_UNDEFINED;
                }
                uint32_t out_id = heap_new_array_len(&self->heap, end > start ? end - start : 0);
                if (self->heap.mem.oom) {
                    return JS_UNDEFINED;
                }
                heap_pin_val(&self->heap, val_arr(out_id));
                uint64_t saved_val_arr = val_arr(out_id);
                for (uint32_t i = start; i < end && !self->has_exception && !self->heap.mem.oom; i++) {
                    if (self->heap.arrs[aid].sparse != 0 && !vm_indexed_parent(self, aid)) {
                        i = array_next_index(&self->heap.arrs[aid], i);
                        if (i >= end) {
                            break;
                        }
                    } else if (!vm_array_has_element(self, aid, i)) {
                        continue;
                    }
                    heap_arr_set(&self->heap, out_id, i - start, vm_array_element(self, aid, i, FREE_NONE));
                }
                uint64_t result2 = val_arr(out_id);
                heap_unpin_val(&self->heap, saved_val_arr);
                return result2;
            } else if (bm_id == BM_FILL) {
                JsVal fv = argc >= 1 ? args[0] : JS_UNDEFINED;
                uint32_t n = self->heap.arrs[aid].len;
                uint32_t start = argc > 1 ? vm_relative_index(self, args[1], n) : 0;
                if (self->has_exception) {
                    return JS_UNDEFINED;
                }
                uint32_t end = (argc > 2 && args[2] != JS_UNDEFINED) ? vm_relative_index(self, args[2], n) : n;
                for (uint32_t i = start; i < end && !self->has_exception && !self->heap.mem.oom; i++) {
                    if (self->heap.arrs[aid].indexed_props == 0 && i < self->heap.arrs[aid].len) {
                        self->heap.arrs[aid].data[i] = fv;
                    } else {
                        vm_write_element(self, aid, vm_val_to_key_atom(self, val_u32(i)), i, fv, true);
                    }
                }
                return recv;
            } else if (bm_id == BM_JOIN) {
                return vm_join_list(self, recv, argc > 0 ? args[0] : JS_UNDEFINED, false, false);
            } else if (bm_id == BM_MAP || bm_id == BM_FILTER || bm_id == BM_FOREACH || bm_id == BM_REDUCE) {
                if (argc == 0 || !vm_callable(self, args[0])) {
                    vm_throw_type_error(self, STR("Expected a callback"));
                    return JS_UNDEFINED;
                }
                bool reduce = bm_id == BM_REDUCE;
                bool map = bm_id == BM_MAP;
                uint32_t n = self->heap.arrs[aid].len;
                uint32_t root = self->reg_sp;
                if (root + 20 >= self->reg_cap) {
                    self->has_error = true;
                    return JS_UNDEFINED;
                }
                JsVal *live = &regs[root];
                live[0] = JS_UNDEFINED;
                if (map) {
                    live[0] = val_arr(heap_new_array_len(&self->heap, n));
                } else if (bm_id == BM_FILTER) {
                    live[0] = val_arr(heap_new_array(&self->heap, 4));
                }
                live[1] = argc >= 2 ? args[1] : JS_UNDEFINED;
                live[2] = JS_UNDEFINED;
                live[3] = JS_UNDEFINED;
                live[4] = recv;
                self->reg_sp = root + 5;
                bool need_first = reduce && argc < 2;
                for (uint32_t i = 0; i < n && !self->heap.mem.oom; i++) {
                    JsArray *cur_arr = &self->heap.arrs[aid];
                    if (XJS_LIKELY(cur_arr->indexed_props == 0 && array_has(cur_arr, i))) {
                        live[2] = cur_arr->data[i];
                    } else {
                        if (cur_arr->sparse != 0 && !vm_indexed_parent(self, aid)) {
                            i = array_next_index(cur_arr, i);
                            if (i >= n) {
                                break;
                            }
                        } else if (!vm_array_has_element(self, aid, i)) {
                            if (self->has_exception) {
                                break;
                            }
                            continue;
                        }
                        live[2] = vm_array_element(self, aid, i, FREE_NONE);
                        if (self->has_exception) {
                            break;
                        }
                    }
                    if (need_first) {
                        live[1] = live[2];
                        need_first = false;
                        continue;
                    }
                    live[3] = val_u32(i);
                    JsVal v =
                        vm_call_value_at(self, args[0], reduce ? JS_UNDEFINED : live[1], &live[reduce ? 1 : 2],
                                         reduce ? 4 : 3, self->reg_sp + 8, JS_UNDEFINED);
                    if (self->has_exception) {
                        break;
                    }
                    if (reduce) {
                        live[1] = v;
                    } else if (map) {
                        heap_arr_set(&self->heap, val_as_u32(live[0]), i, v);
                    } else if (bm_id == BM_FILTER && vm_truthy(self, v)) {
                        heap_arr_push(&self->heap, val_as_u32(live[0]), live[2]);
                    }
                }
                self->reg_sp = root;
                if (need_first && !self->has_exception) {
                    vm_throw_type_error(self, STR("Reduce of empty array"));
                }
                return reduce ? live[1] : live[0];
            } else {
                (void)0;
            }
        }
    }
    // 3b. Promise receiver methods (.then / .catch / .finally)
    if (val_is_promise(recv) && vm_promise_stdlib_fast_ok(self, val_as_u32(recv), bm_id)) {
        uint32_t pid = val_as_u32(recv);
        {
            if (bm_id == BM_THEN) {
                JsVal on_f = argc >= 1 ? args[0] : JS_UNDEFINED;
                JsVal on_r = argc >= 2 ? args[1] : JS_UNDEFINED;
                return vm_promise_then(self, pid, on_f, on_r);
            } else if (bm_id == BM_CATCH) {
                JsVal on_r = argc >= 1 ? args[0] : JS_UNDEFINED;
                return vm_promise_then(self, pid, JS_UNDEFINED, on_r);
            } else if (bm_id == BM_FINALLY) {
                JsVal on_fin = argc >= 1 ? args[0] : JS_UNDEFINED;
                return vm_promise_finally(self, pid, on_fin);
            } else {
                return JS_UNDEFINED;
            }
        }
    }
    // 4. Fallback: resolve method via full prototype/getter/Proxy lookup on any receiver
    if (recv != JS_NULL && recv != JS_UNDEFINED) {
        StrView mname = STR("");
        switch (bm_id) {
            case 0: {
                mname = STR("includes");
                break;
            }
            case 1: {
                mname = STR("indexOf");
                break;
            }
            case 2: {
                mname = STR("slice");
                break;
            }
            case 3: {
                mname = STR("startsWith");
                break;
            }
            case 4: {
                mname = STR("endsWith");
                break;
            }
            case 5: {
                mname = STR("charCodeAt");
                break;
            }
            case 6: {
                mname = STR("split");
                break;
            }
            case 7: {
                mname = STR("join");
                break;
            }
            case 8: {
                mname = STR("pop");
                break;
            }
            case 9: {
                mname = STR("fill");
                break;
            }
            case 10: {
                mname = STR("map");
                break;
            }
            case 11: {
                mname = STR("filter");
                break;
            }
            case 12: {
                mname = STR("forEach");
                break;
            }
            case 13: {
                mname = STR("reduce");
                break;
            }
            case 14: {
                mname = STR("then");
                break;
            }
            case 15: {
                mname = STR("catch");
                break;
            }
            case 16: {
                mname = STR("finally");
                break;
            }
            case 17: {
                mname = STR("get");
                break;
            }
            case 18: {
                mname = STR("set");
                break;
            }
            case 19: {
                mname = STR("has");
                break;
            }
            case 20: {
                mname = STR("delete");
                break;
            }
            case 21: {
                mname = STR("clear");
                break;
            }
            case 22: {
                mname = STR("add");
                break;
            }
            case 23: {
                mname = STR("push");
                break;
            }
            default: {
                return JS_UNDEFINED;
            }
        }
        uint32_t atom = vm_intern_key_bytes(self, mname.ptr, (uint32_t)mname.len);
        JsVal fn_v = vm_get_prop_full(self, recv, atom, scratch_base);
        if (self->has_exception) {
            return JS_UNDEFINED;
        }
        return vm_call_value_at(self, fn_v, recv, args, argc, scratch_base, JS_UNDEFINED);
    }
    vm_throw_type_error(self, STR("Cannot call a method of null or undefined"));
    return JS_UNDEFINED;
}

XJS_LOCAL uint32_t vm_intern_key_bytes(VmIsolate *self, const uint8_t *p, uint32_t l) {
    if (xjs_runtime_only() == 0) {
        SharedModule *mm = self->mut_mod;
        if (mm) {
            return module_intern_atom(mm, p, l);
        }
    }
    return heap_find_or_intern_atom(&self->heap, self->mod, p, l);
}

// ToPropertyKey preserves a Symbol returned by a conversion hook.
// Callers check for abrupt completion before reading or writing a slot.
XJS_LOCAL uint32_t vm_property_key(VmIsolate *self, JsVal key, JsVal *cached) {
    if (val_is_str(key) && (val_as_u32(key) & STR_SHARED_BIT) != 0) {
        return val_as_u32(key) & ~STR_SHARED_BIT;
    }
    if (vm_object_like(key)) {
        key = vm_to_primitive(self, key, true, false);
        if (self->has_exception || self->heap.mem.oom) {
            return FREE_NONE;
        }
        // A computed update reuses the reference after GetValue. Keep the
        // primitive in its temporary so PutValue cannot call the hook again.
        {
            uint64_t *slot = cached;
            if (slot) {
                slot[0] = key;
            }
        }
    }
    if (val_is_bigint(key)) {
        key = heap_big_string(&self->heap, key, 10);
    }
    return vm_val_to_key_atom(self, key);
}

XJS_LOCAL uint32_t vm_val_to_key_atom(VmIsolate *self, JsVal key) {
    if (val_is_symbol(key)) {
        return ATOM_SYM_BIT | val_symbol_id(key);
    }
    if (val_is_str(key)) {
        uint32_t raw = val_as_u32(key);
        if ((raw & STR_SHARED_BIT) != 0) {
            return raw & ~STR_SHARED_BIT;
        }
        LocalStr *ls = &self->heap.strs[raw];
        if (ls->wide != 0 && !local_str_flatten(ls, &self->heap.mem)) {
            return 0;
        }
        return vm_intern_key_bytes(self, (const uint8_t *)ls->data, ls->len);
    }
    char sb[64] = {0};
    const uint8_t *sp = NULL;
    uint32_t sl = 0;
    vm_val_to_str_buf(self, key, sb, &sp, &sl);
    return vm_intern_key_bytes(self, sp, sl);
}

XJS_LOCAL JsVal vm_number_value(VmIsolate *self, JsVal v) {
    v = vm_to_primitive(self, v, false, false);
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (val_is_symbol(v)) {
        vm_throw_type_error(self, STR("Cannot convert a Symbol to a number"));
        return JS_UNDEFINED;
    }
    return vm_val_to_num(self, v);
}

XJS_LOCAL JsVal vm_val_to_num(VmIsolate *self, JsVal v) {
    if (val_is_num(v)) {
        return v;
    }
    if (val_is_bigint(v)) {
        JsVal s = heap_big_string(&self->heap, v, 10);
        if (!val_is_str(s)) {
            return VAL_CANON_NAN;
        }
        return val_num(strtod((const char *)self->heap.strs[val_as_u32(s)].data, NULL));
    }
    if (v == JS_TRUE) {
        return val_i32(1);
    }
    if (v == JS_FALSE || v == JS_NULL) {
        return val_i32(0);
    }
    if (v == JS_UNDEFINED) {
        return VAL_CANON_NAN;
    }
    if (val_is_str(v)) {
        const uint8_t *sp = NULL;
        uint32_t sl = 0;
        vm_get_str_slice(self, v, &sp, &sl);
        uint32_t i = 0;
        uint32_t e = sl;
        trim_numeric_string(sp, &i, &e);
        if (i == e) {
            return val_i32(0);
        }
        if (e - i >= 2 && sp[i] == 48) {
            uint32_t prefix = (uint32_t)sp[i + 1] | 32u;
            if (prefix == 120 || prefix == 98 || prefix == 111) {
                return radix_number(&sp[i + 2], e - i - 2, prefix == 120 ? 4u : (prefix == 98 ? 1u : 3u),
                                    false);
            }
        }
        // C accepts case-insensitive infinities and signed hex floats.
        // ECMAScript allows only decimal or the exact Infinity spelling here.
        uint32_t j = (sp[i] == 43 || sp[i] == 45) ? i + 1 : i;
        if (j == e) {
            return VAL_CANON_NAN;
        }
        if (sp[j] < 48 || sp[j] > 57) {
            if (sp[j] != 46 && !(e - j == 8 && memcmp(&sp[j], "Infinity", 8) == 0)) {
                return VAL_CANON_NAN;
            }
        } else if (e - j > 1 && sp[j] == 48 && (sp[j + 1] | 32u) == 120) {
            return VAL_CANON_NAN;
        }
        // Local strings and shared atoms both carry a trailing NUL.
        const char *start = (const char *)&sp[i];
        char *endp = NULL;
        double d = strtod(start, &endp);
        if (endp != NULL && (size_t)endp == (size_t)start + (size_t)(e - i)) {
            return val_num(d);
        }
        return VAL_CANON_NAN;
    }
    return VAL_CANON_NAN;
}

static bool vm_val_loose_equals(VmIsolate *self, JsVal a, JsVal b) {
    if (a == b) {
        if (val_is_f64(a)) {
            double d = val_raw_f64(a);
            return d == d;
        }
        return true;
    }
    if ((a == JS_NULL && b == JS_UNDEFINED) || (a == JS_UNDEFINED && b == JS_NULL)) {
        return true;
    }
    if (a == JS_NULL || a == JS_UNDEFINED || b == JS_NULL || b == JS_UNDEFINED) {
        return false;
    }
    if (vm_object_like(a)) {
        if (vm_object_like(b)) {
            return false;
        }
        a = vm_to_primitive(self, a, false, true);
    } else if (vm_object_like(b)) {
        b = vm_to_primitive(self, b, false, true);
    }
    if (self->has_exception || self->heap.mem.oom) {
        return false;
    }
    if (val_is_symbol(a) || val_is_symbol(b)) {
        return a == b;
    }
    if (val_is_num(a) && val_is_num(b)) {
        return val_as_f64(a) == val_as_f64(b);
    }
    if (val_is_str(a) && val_is_str(b)) {
        return vm_val_equals(self, a, b);
    }
    if (val_is_bigint(a) || val_is_bigint(b)) {
        if (a == JS_NULL || b == JS_NULL) {
            return false;
        }
        return vm_big_compare(self, a, b) == 0;
    }
    if (a == JS_TRUE || a == JS_FALSE) {
        return vm_val_loose_equals(self, val_i32(a == JS_TRUE ? 1 : 0), b);
    }
    if (b == JS_TRUE || b == JS_FALSE) {
        return vm_val_loose_equals(self, a, val_i32(b == JS_TRUE ? 1 : 0));
    }
    if (val_is_num(a) && val_is_str(b)) {
        return vm_val_loose_equals(self, a, vm_val_to_num(self, b));
    }
    if (val_is_str(a) && val_is_num(b)) {
        return vm_val_loose_equals(self, vm_val_to_num(self, a), b);
    }
    return false;
}

// Resolve the intrinsic even before the first global read. In older
// bundles the class name can be an isolate-local atom.
XJS_LOCAL JsVal vm_named_error(VmIsolate *self, StrView name, StrView msg) {
    uint32_t atom = vm_intern_key_bytes(self, name.ptr, (uint32_t)name.len);
    JsVal cls = vm_error_constructor(self, atom);
    if (self->heap.mem.oom || !val_is_class(cls)) {
        return JS_UNDEFINED;
    }
    JsVal arg = val_local_str(heap_new_local_str(&self->heap, msg.ptr, (uint32_t)msg.len));
    return vm_make_builtin_error(self, val_as_u32(cls) & ~FUNC_CLASS_BIT, &arg, 1);
}

// Callbacks can allocate, collect or recursively enter JSON. Root the
// active path and callbacks in the VM register stack, never in pool pointers.
static bool vm_json_window(VmIsolate *self, JsVal input, JsVal callback) {
    uint32_t base = self->reg_sp;
    if (base + 73 + 16 + 256 >= self->reg_cap) {
        self->has_error = true;
        return false;
    }
    for (uint32_t i = 0; i < 73; i++) {
        self->regs[base + i] = JS_UNDEFINED;
    }
    self->regs[base + 66] = input;
    self->regs[base + 67] = callback;
    self->reg_sp = base + 73;
    return true;
}

static JsVal vm_json_key(VmIsolate *self, uint32_t atom, uint32_t idx) {
    if (idx != FREE_NONE) {
        return vm_string_value(self, val_num((double)idx));
    }
    return vm_key_atom_to_val(self, atom);
}

static uint32_t vm_json_length(VmIsolate *self, JsVal array) {
    if (val_is_arr(array)) {
        return self->heap.arrs[val_as_u32(array)].len;
    }
    uint32_t length = vm_intern_key_bytes(self, STR("length").ptr, 6);
    JsVal raw = vm_get_prop_full(self, array, length, self->reg_sp + 16);
    if (self->has_exception) {
        return 0;
    }
    double len = vm_coerce_number(self, raw);
    if (self->has_exception || !(len > 0.0)) {
        return 0;
    }
    if (len > 4294967295.0) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("JSON array too large"));
        self->has_exception = true;
        return 0;
    }
    return (uint32_t)len;
}

static uint32_t vm_json_record(VmIsolate *self, uint32_t trace, uint32_t parent, uint32_t *cursor,
                               uint32_t key) {
    if (parent == FREE_NONE) {
        return FREE_NONE;
    }
    JsArray *a = &self->heap.arrs[trace];
    uint32_t stop = val_as_u32(a->data[parent + 4]);
    // Usually the keys are visited in parse order. Integer keys and
    // keys inserted by an earlier reviver can break that ordering.
    uint32_t pos = *cursor;
    JsVal k = val_i32((int32_t)key);
    if (pos >= stop || a->data[pos] != k) {
        pos = parent + 5;
        while (pos < stop && a->data[pos] != k) {
            pos = val_as_u32(a->data[pos + 4]);
        }
        if (pos >= stop) {
            return FREE_NONE;
        }
    }
    *cursor = val_as_u32(a->data[pos + 4]);
    return pos;
}

static JsVal vm_json_revive(VmIsolate *self, JsVal *roots, JsVal holder, uint32_t atom, uint32_t idx, JsVal v,
                            uint32_t depth, uint32_t pos) {
    if (depth > 64) {
        vm_throw_type_error(self, STR("JSON nesting limit"));
        return JS_UNDEFINED;
    }
    roots[depth] = v;
    uint32_t trace = val_as_u32(roots[72]);
    if (pos != FREE_NONE && !vm_same_value(self, v, self->heap.arrs[trace].data[pos + 1])) {
        pos = FREE_NONE;
    }
    if (vm_object_like(v)) {
        bool array = vm_is_array(self, v);
        if (self->has_exception) {
            return JS_UNDEFINED;
        }
        JsVal keys = array ? JS_UNDEFINED : vm_collect_keys(self, v, false);
        if (self->has_exception || self->heap.mem.oom) {
            return JS_UNDEFINED;
        }
        heap_pin_val(&self->heap, keys);
        uint64_t saved_keys = keys;
        uint32_t count = array ? vm_json_length(self, v) : self->heap.arrs[val_as_u32(keys)].len;
        uint32_t cursor = pos == FREE_NONE ? FREE_NONE : pos + 5;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t key = array ? vm_val_to_key_atom(self, val_u32(i))
                                 : vm_val_to_key_atom(self, array_get(&self->heap.arrs[val_as_u32(keys)], i));
            uint32_t child_pos = vm_json_record(self, trace, pos, &cursor, array ? i : key);
            JsVal child = vm_get_prop_full(self, v, key, self->reg_sp + 16);
            if (self->has_exception || self->heap.mem.oom || self->has_error) {
                heap_unpin_val(&self->heap, saved_keys);
                return JS_UNDEFINED;
            }
            JsVal next =
                vm_json_revive(self, roots, v, key, array ? i : FREE_NONE, child, depth + 1, child_pos);
            if (self->has_exception || self->heap.mem.oom || self->has_error) {
                heap_unpin_val(&self->heap, saved_keys);
                return JS_UNDEFINED;
            }
            // InternalizeJSONProperty ignores a false result, but an
            // exception from a proxy's delete/define trap propagates.
            if (next == JS_UNDEFINED) {
                vm_delete_property(self, v, key);
            } else if (val_is_arr(v) && self->heap.arrs[val_as_u32(v)].indexed_props == 0 &&
                       self->heap.arrs[val_as_u32(v)].fixed_length == 0) {
                heap_arr_set(&self->heap, val_as_u32(v), i, next);
            } else {
                roots[depth + 1] = next;
                uint64_t fields[6] = {0};
                fields[0] = JS_TRUE;
                fields[1] = JS_TRUE;
                fields[2] = next;
                fields[3] = JS_TRUE;
                vm_define_fields(self, v, key, 15, fields, true);
            }
            if (self->has_exception || self->heap.mem.oom || self->has_error) {
                heap_unpin_val(&self->heap, saved_keys);
                return JS_UNDEFINED;
            }
        }
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_keys);
            return JS_UNDEFINED;
        }
        heap_unpin_val(&self->heap, saved_keys);
    }
    roots[68] = vm_json_key(self, atom, idx);
    roots[69] = v;
    uint32_t ctx = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    roots[70] = val_obj(ctx);
    if (pos != FREE_NONE && !vm_object_like(v)) {
        const uint8_t *text = NULL;
        uint32_t len = 0;
        vm_get_str_slice(self, roots[71], &text, &len);
        uint32_t start = val_as_u32(self->heap.arrs[trace].data[pos + 2]);
        uint32_t end = val_as_u32(self->heap.arrs[trace].data[pos + 3]);
        if (end >= start && end <= len) {
            JsVal source = val_local_str(heap_new_local_str(&self->heap, &text[start], end - start));
            heap_obj_set_prop_direct(&self->heap, ctx, vm_intern_key_bytes(self, STR("source").ptr, 6), source);
        }
    }
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return vm_call_value_at(self, roots[67], holder, &roots[68], 3, self->reg_sp + 16, JS_UNDEFINED);
}

XJS_LOCAL JsVal vm_json_parse(VmIsolate *self, JsVal input, JsVal reviver) {
    if (!val_is_str(input)) {
        input = vm_coerce_string(self, input);
    }
    if (self->has_exception || self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t trace = vm_callable(self, reviver) ? heap_new_array(&self->heap, 16) : FREE_NONE;
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    char buf[64] = {0};
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_val_to_str_buf(self, input, buf, &p, &n);
    const SharedModule *m = self->mod;
    // Interning new keys can relocate the module's string pool.
    uint8_t *source_buf = NULL;
    SharedModule *mm = xjs_runtime_only() != 0 ? NULL : self->mut_mod;
    if (mm != NULL && val_is_str(input) && (val_as_u32(input) & STR_SHARED_BIT) != 0 && n != 0) {
        void *buf_ptr = mem_alloc(&self->heap.mem, (size_t)n);
        if (buf_ptr) {
            memcpy(buf_ptr, p, (size_t)n);
            source_buf = (uint8_t *)buf_ptr;
            p = source_buf;
        } else {
            return JS_UNDEFINED;
        }
    }
    JsVal out = xjs_json_parse(&self->heap, m, mm, p, n, trace);
    if (source_buf != NULL) {
        mem_free_sized(&self->heap.mem, source_buf, (size_t)n);
    }
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (out == JS_EXCEPTION_V) {
        self->exception_val = vm_named_error(self, STR("SyntaxError"), STR("Invalid JSON"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    if (trace == FREE_NONE) {
        return out;
    }
    uint32_t root = heap_new_object(&self->heap);
    uint32_t empty = heap_find_or_intern_atom(&self->heap, m, (const uint8_t *)"", 0);
    heap_obj_set_prop_direct(&self->heap, root, empty, out);
    uint32_t base = self->reg_sp;
    if (self->heap.mem.oom || !vm_json_window(self, val_obj(root), reviver)) {
        return JS_UNDEFINED;
    }
    self->regs[base + 71] = input;
    self->regs[base + 72] = val_arr(trace);
    JsVal result = vm_json_revive(self, &self->regs[base], val_obj(root), empty, FREE_NONE, out, 0, 0);
    self->reg_sp = base;
    return result;
}

static void vm_json_filter(VmIsolate *self, JsonWriter *w, JsVal replacer) {
    if (vm_callable(self, replacer)) {
        w->replacer = replacer;
        return;
    }
    if (!vm_is_array(self, replacer) || self->has_exception) {
        return;
    }
    w->filtered = true;
    uint32_t count = vm_json_length(self, replacer);
    if (self->has_exception) {
        return;
    }
    w->filter.ids = &w->filter.small[0];
    if (count > 16) {
        size_t size = (size_t)count * sizeof(uint32_t);
        if (size / sizeof(uint32_t) != count) {
            self->heap.mem.oom = true;
            return;
        }
        {
            void *buf = mem_alloc(&self->heap.mem, size);
            if (buf) {
                w->filter.ids = (uint32_t *)buf;
                w->filter.allocated = size;
            } else {
                return;
            }
        }
    }
    for (uint32_t i = 0; i < count && !self->heap.mem.oom; i++) {
        JsVal key =
            val_is_arr(replacer)
                ? vm_array_element(self, val_as_u32(replacer), i, FREE_NONE)
                : vm_get_prop_full(self, replacer, vm_val_to_key_atom(self, val_u32(i)), self->reg_sp + 16);
        if (self->has_exception) {
            return;
        }
        if (val_is_obj(key) && (val_is_num(vm_unbox_primitive(self, key)) ||
                                self->heap.objs[val_as_u32(key)].special_kind == OBJ_KIND_BOXED_STRING)) {
            w->path[71] = key;
            key = vm_coerce_string(self, key);
            if (self->has_exception) {
                return;
            }
        }
        if (!val_is_num(key) && !val_is_str(key)) {
            continue;
        }
        uint32_t atom = vm_val_to_key_atom(self, key);
        uint32_t j = 0;
        while (j < w->filter.count && w->filter.ids[j] != atom) {
            j += 1;
        }
        if (j == w->filter.count) {
            w->filter.ids[w->filter.count] = atom;
            w->filter.count += 1;
        }
    }
}

static void vm_json_options(VmIsolate *self, JsonWriter *w, JsVal replacer, JsVal gap) {
    const SharedModule *m = self->mod;
    w->hook = heap_find_or_intern_atom(&self->heap, m, (const uint8_t *)"toJSON", 6);
    vm_json_filter(self, w, replacer);
    if (self->has_exception || self->heap.mem.oom) {
        return;
    }
    if (val_is_obj(gap)) {
        if (val_is_num(vm_unbox_primitive(self, gap))) {
            gap = val_num(vm_coerce_number(self, gap));
        } else if (self->heap.objs[val_as_u32(gap)].special_kind == OBJ_KIND_BOXED_STRING) {
            gap = vm_coerce_string(self, gap);
        }
        if (self->has_exception || self->heap.mem.oom) {
            return;
        }
    }
    if (val_is_num(gap)) {
        double count = val_as_f64(gap);
        w->gap_size = count > 10.0 ? 10 : (count > 0.0 ? (uint32_t)count : 0);
        memset(&w->gap[0], 32, (size_t)w->gap_size);
    } else if (val_is_str(gap)) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        vm_get_str_slice(self, gap, &p, &n);
        Utf16Cursor cur = {0};
        utf16_init(&cur, p, n);
        for (uint32_t i = 0; i < 10; i++) {
            uint32_t unit = utf16_next(&cur);
            if (unit == UTF_END) {
                break;
            }
            utf8_append(&w->gap[0], &w->gap_size, unit);
        }
    }
}

static JsVal vm_json_transform(VmIsolate *self, JsonWriter *w, JsVal holder, uint32_t atom, uint32_t idx,
                               JsVal v, uint32_t depth) {
    if (self->has_exception || self->heap.mem.oom || self->has_error) {
        return JS_UNDEFINED;
    }
    JsVal method = JS_UNDEFINED;
    if (vm_object_like(v) || val_is_bigint(v)) {
        w->path[depth] = v;
        method = vm_get_prop_full(self, v, w->hook, self->reg_sp + 16);
        if (self->has_exception || self->heap.mem.oom || self->has_error) {
            return JS_UNDEFINED;
        }
    }
    if (!vm_callable(self, method) && w->replacer == JS_UNDEFINED) {
        return v;
    }
    w->path[68] = vm_json_key(self, atom, idx);
    if (self->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (vm_callable(self, method)) {
        v = vm_call_value_at(self, method, v, &w->path[68], 1, self->reg_sp + 16, JS_UNDEFINED);
        if (self->has_exception || self->heap.mem.oom || self->has_error) {
            return JS_UNDEFINED;
        }
    }
    if (w->replacer == JS_UNDEFINED) {
        return v;
    }
    w->path[69] = v;
    return vm_call_value_at(self, w->replacer, holder, &w->path[68], 2, self->reg_sp + 16, JS_UNDEFINED);
}

static void vm_release_json_keys(VmIsolate *self, JsVal names) {
    if (names != JS_UNDEFINED) {
        heap_unpin_val(&self->heap, names);
    }
}

static void vm_json_write(VmIsolate *self, JsonWriter *w, JsVal v, uint32_t depth) {
    if (self->has_exception || self->heap.mem.oom || self->has_error) {
        return;
    }
    // A toJSON or replacer result can be reachable only from this frame.
    w->path[depth] = v;
    if (val_is_obj(v)) {
        if (self->heap.objs[val_as_u32(v)].special_kind == OBJ_KIND_RAW_JSON) {
            JsVal raw = heap_obj_get_prop_no_ic(&self->heap, val_as_u32(v),
                                                vm_intern_key_bytes(self, STR("rawJSON").ptr, 7));
            const uint8_t *text = NULL;
            uint32_t n = 0;
            vm_get_str_slice(self, raw, &text, &n);
            json_push_bytes(w, text, n);
            return;
        }
        JsVal inner = vm_unbox_primitive(self, v);
        if (val_is_num(inner)) {
            v = val_num(vm_coerce_number(self, v));
        } else if (inner == JS_TRUE || inner == JS_FALSE || val_is_bigint(inner)) {
            v = inner;
        } else if (self->heap.objs[val_as_u32(v)].special_kind == OBJ_KIND_BOXED_STRING) {
            v = vm_coerce_string(self, v);
        }
        if (self->has_exception || self->heap.mem.oom) {
            return;
        }
    }
    if (val_is_bigint(v)) {
        vm_throw_type_error(self, STR("Cannot serialize BigInt"));
        return;
    }
    const SharedModule *m = self->mod;
    if (!vm_object_like(v) || vm_callable(self, v)) {
        json_write_scalar(w, &self->heap, m, vm_callable(self, v) ? JS_NULL : v);
        return;
    }
    if (depth > 64) {
        vm_throw_type_error(self, STR("JSON nesting limit"));
        return;
    }
    for (uint32_t i = 0; i < depth; i++) {
        if (w->path[i] == v) {
            vm_throw_type_error(self, STR("Circular JSON value"));
            return;
        }
    }
    uint32_t id = val_as_u32(v);
    if (vm_is_array(self, v)) {
        uint32_t n = vm_json_length(self, v);
        if (self->has_exception) {
            return;
        }
        json_push_byte(w, 91);
        for (uint32_t i = 0; i < n && !self->heap.mem.oom && !self->has_exception && !self->has_error; i++) {
            if (i > 0) {
                json_push_byte(w, 44);
            }
            if (w->gap_size != 0) {
                json_indent(w, depth + 1);
            }
            JsVal child = val_is_arr(v) ? vm_array_element(self, id, i, FREE_NONE)
                                        : vm_get_prop_full(self, v, vm_val_to_key_atom(self, val_u32(i)),
                                                           self->reg_sp + 16);
            child = vm_json_transform(self, w, v, 0, i, child, depth + 1);
            vm_json_write(self, w, child, depth + 1);
        }
        if (n > 0 && w->gap_size != 0) {
            json_indent(w, depth);
        }
        json_push_byte(w, 93);
        return;
    }
    if (self->has_exception) {
        return;
    }
    OwnKeys keys = {0};
    bool generic =
        !val_is_obj(v) || vm_is_proxy(self, v) || self->heap.objs[id].special_kind == OBJ_KIND_NAMESPACE;
    JsVal names = JS_UNDEFINED;
    if (!w->filtered) {
        if (generic) {
            names = vm_collect_keys(self, v, false);
        } else {
            heap_own_keys(&self->heap, m, id, false, 0, &keys);
        }
    }
    if (self->has_exception || self->heap.mem.oom) {
        own_keys_release(&keys, &self->heap.mem);
        return;
    }
    if (names != JS_UNDEFINED) {
        heap_pin_val(&self->heap, names);
    }
    uint64_t saved_names = names;
    uint32_t count =
        w->filtered ? w->filter.count : (generic ? self->heap.arrs[val_as_u32(names)].len : keys.count);
    json_push_byte(w, 123);
    bool first = true;
    for (uint32_t i = 0; i < count && !self->heap.mem.oom && !self->has_exception && !self->has_error; i++) {
        // Snapshot keys once, but re-read the property after each callback.
        uint32_t atom =
            w->filtered ? w->filter.ids[i]
                        : (generic ? vm_val_to_key_atom(self, array_get(&self->heap.arrs[val_as_u32(names)], i))
                                   : self->heap.shapes[keys.ids[i]].atom_id);
        JsVal child = JS_UNDEFINED;
        if (w->filtered || generic || self->heap.objs[id].aux != NULL) {
            child = vm_get_prop_full(self, v, atom, self->reg_sp + 16);
        } else {
            child = heap_obj_read_slot(&self->heap.objs[id], self->heap.shapes[keys.ids[i]].prop_count - 1);
        }
        child = vm_json_transform(self, w, v, atom, FREE_NONE, child, depth + 1);
        if (child == JS_UNDEFINED || vm_callable(self, child) || val_is_symbol(child)) {
            continue;
        }
        const uint8_t *p = NULL;
        uint32_t n = 0;
        heap_resolve_atom(&self->heap, m, atom, &p, &n);
        if (!first) {
            json_push_byte(w, 44);
        }
        first = false;
        if (w->gap_size != 0) {
            json_indent(w, depth + 1);
        }
        json_push_escaped_str(w, p, n);
        json_push_byte(w, 58);
        if (w->gap_size != 0) {
            json_push_byte(w, 32);
        }
        vm_json_write(self, w, child, depth + 1);
    }
    if (!first && w->gap_size != 0) {
        json_indent(w, depth);
    }
    json_push_byte(w, 125);
    vm_release_json_keys(self, saved_names);
    own_keys_release(&keys, &self->heap.mem);
}

XJS_LOCAL JsVal vm_json_stringify(VmIsolate *self, JsVal input, JsVal replacer, JsVal gap) {
    JsonWriter w = {.replacer = JS_UNDEFINED};
    json_init(&w, &self->heap.mem, 256);
    if (self->heap.mem.oom) {
        json_release(&w);
        return JS_UNDEFINED;
    }
    uint32_t base = self->reg_sp;
    if (!vm_json_window(self, input, replacer)) {
        json_release(&w);
        return JS_UNDEFINED;
    }
    uint32_t saved_base = base;
    w.path = &self->regs[base];
    w.path[72] = gap;
    if (self->heap.alloc_since_gc >= 1024u &&
        (self->heap.gc_byte_threshold != 0 ||
         (self->heap.mem.limit != 0 && self->heap.mem.live_bytes >= (self->heap.mem.limit >> 1)))) {
        vm_run_gc(self, self->reg_sp, NO_CLOSURE, JS_UNDEFINED);
    }
    vm_json_options(self, &w, replacer, gap);
    if (self->has_exception || self->heap.mem.oom) {
        vm_restore_reg_sp(self, saved_base);
        json_release(&w);
        return JS_UNDEFINED;
    }
    uint32_t empty = heap_find_or_intern_atom(&self->heap, self->mod, (const uint8_t *)"", 0);
    JsVal holder = JS_UNDEFINED;
    if (w.replacer != JS_UNDEFINED) {
        uint32_t root = heap_new_object(&self->heap);
        heap_obj_set_prop_direct(&self->heap, root, empty, input);
        holder = val_obj(root);
        w.path[66] = holder;
    }
    JsVal v = vm_json_transform(self, &w, holder, empty, FREE_NONE, input, 0);
    bool skip = v == JS_UNDEFINED || vm_callable(self, v) || val_is_symbol(v);
    if (!skip) {
        vm_json_write(self, &w, v, 0);
    }
    if (skip || self->has_exception || self->has_error) {
        vm_restore_reg_sp(self, saved_base);
        json_release(&w);
        return JS_UNDEFINED;
    }
    uint64_t result = json_finish(&w, &self->heap);
    vm_restore_reg_sp(self, saved_base);
    json_release(&w);
    return result;
}

XJS_LOCAL void vm_throw_type_error(VmIsolate *self, StrView msg) {
    uint32_t sid = heap_new_local_str(&self->heap, msg.ptr, (uint32_t)msg.len);
    JsVal arg = val_local_str(sid);
    self->exception_val = vm_make_builtin_error(self, CLASS_ID_TYPEERROR, &arg, 1);
    self->has_exception = true;
    self->uncaught_captured = false;
}

XJS_LOCAL JsVal vm_key_atom_to_val(VmIsolate *self, uint32_t atom_id) {
    if ((atom_id & ATOM_SYM_BIT) != 0) {
        return val_symbol(atom_id & ~ATOM_SYM_BIT);
    }
    if ((atom_id & ATOM_LOCAL_BIT) != 0) {
        const SharedModule *m = self->mod;
        const uint8_t *p = NULL;
        uint32_t l = 0;
        heap_resolve_atom(&self->heap, m, atom_id, &p, &l);
        return val_local_str(heap_new_local_str(&self->heap, p, l));
    }
    return val_shared_str(atom_id);
}

XJS_LOCAL uint32_t vm_iterator_proto(VmIsolate *self, uint32_t kind) {
    if (self->iterator_protos[checked_index(kind, 11)] != NO_PROTO) {
        return self->iterator_protos[checked_index(kind, 11)];
    }
    uint32_t base = (kind == 1 || kind == 5) ? 5 : 4;
    if (self->iterator_protos[checked_index(base, 11)] == NO_PROTO) {
        uint32_t parent = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
        if (self->heap.mem.oom) {
            return NO_PROTO;
        }
        self->iterator_protos[checked_index(base, 11)] = parent;
        heap_define_hidden(
            &self->heap, parent, ATOM_SYM_BIT | (base == 5 ? SYM_ASYNC_ITERATOR : SYM_ITERATOR),
            vm_native_method(self, base == 5 ? NATIVE_ASYNC_ITER_SELF : NATIVE_ITER_SELF,
                             base == 5 ? STR("[Symbol.asyncIterator]") : STR("[Symbol.iterator]"), 0));
    }
    if (kind == base) {
        return self->iterator_protos[checked_index(base, 11)];
    }
    uint32_t oid = heap_new_object_with_proto(&self->heap, self->iterator_protos[checked_index(base, 11)]);
    if (self->heap.mem.oom) {
        return NO_PROTO;
    }
    self->iterator_protos[checked_index(kind, 11)] = oid;
    if (kind >= 9) {
        return oid; // Iterator.from wrapper and helper methods are installed by the host.
    }
    uint32_t method = kind == 0 ? NATIVE_GEN_NEXT
                                : (kind == 1 ? NATIVE_ASYNC_GEN_NEXT
                                             : (kind == 2 ? NATIVE_RE_ITER_NEXT : vm_index_next_id(kind)));
    vm_primitive_method(self, oid, method, STR("next"), kind < 2 ? 1 : 0);
    if (kind < 2) {
        vm_primitive_method(self, oid, method + 1, STR("throw"), 1);
        vm_primitive_method(self, oid, method + 2, STR("return"), 1);
    } else {
        StrView tag = STR("Array Iterator");
        if (kind == 2) {
            tag = STR("RegExp String Iterator");
        }
        if (kind == 6) {
            tag = STR("Map Iterator");
        }
        if (kind == 7) {
            tag = STR("Set Iterator");
        }
        if (kind == 8) {
            tag = STR("String Iterator");
        }
        uint32_t atom = vm_intern_key_bytes(self, tag.ptr, (uint32_t)tag.len);
        vm_builtin_slot(self, oid, ATOM_SYM_BIT | SYM_TO_STRING_TAG, vm_key_atom_to_val(self, atom),
                        PROP_CONFIGURABLE);
    }
    return oid;
}

// A function usually never exposes its own properties. Materialize the
// standard descriptors only when observed or changed. A deleted property
// keeps its shape slot, preventing later reads from resurrecting it.
XJS_LOCAL void vm_builtin_slot(VmIsolate *self, uint32_t oid, uint32_t atom, JsVal value, uint8_t flags) {
    if (oid >= self->heap.objs_len ||
        heap_shape_lookup(&self->heap, self->heap.objs[oid].shape_id, atom) >= 0) {
        return;
    }
    if (heap_store_data_slot(&self->heap, oid, atom, value) < 0) {
        return;
    }
    {
        JsPropDesc *d = heap_obj_upsert_desc(&self->heap, oid, atom);
        if (d) {
            d->flags = flags;
        }
    }
}

static uint32_t vm_function_parent(VmIsolate *self, JsVal fn_v) {
    uint32_t raw = val_as_u32(fn_v);
    if ((raw & ((FUNC_NATIVE_BIT | FUNC_RESOLVER_BIT) | FUNC_CLASS_BIT)) == 0) {
        uint32_t idx =
            (raw & FUNC_CLOSURE_BIT) != 0 ? self->heap.closures[raw & ~FUNC_CLOSURE_BIT].proto_idx : raw;
        const SharedModule *m = self->mod;
        if (idx < m->protos_len) {
            uint16_t flags = m->protos[idx].flags;
            if ((flags & (FN_FLAG_ASYNC | FN_FLAG_GENERATOR)) != 0) {
                uint32_t k = (flags & FN_FLAG_GENERATOR) == 0 ? 0 : ((flags & FN_FLAG_ASYNC) == 0 ? 1 : 2);
                if (self->function_kinds[checked_index(k, 3)] != NO_PROTO) {
                    return self->function_kinds[checked_index(k, 3)];
                }
            }
        }
    }
    return self->function_proto_obj;
}

XJS_LOCAL uint32_t vm_function_props(VmIsolate *self, JsVal fn_v, uint32_t atom, bool create) {
    const SharedModule *m = self->mod;
    bool all = atom == FREE_NONE;
    bool proto = all;
    if (!all) {
        const uint8_t *key = NULL;
        uint32_t size = 0;
        heap_resolve_atom(&self->heap, m, atom, &key, &size);
        proto = size == 9 && memcmp(key, "prototype", 9) == 0;
        if (!proto && !(size == 4 && memcmp(key, "name", 4) == 0) &&
            !(size == 6 && (memcmp(key, "length", 6) == 0 || memcmp(key, "caller", 6) == 0)) &&
            !(size == 9 && memcmp(key, "arguments", 9) == 0)) {
            if (create) {
                return vm_function_props(self, fn_v, FREE_NONE, false);
            }
            return heap_func_prop_obj(&self->heap, fn_v, false, self->function_proto_obj);
        }
    }
    uint32_t oid = heap_func_prop_obj(&self->heap, fn_v, true, vm_function_parent(self, fn_v));
    if (oid >= self->heap.objs_len || self->heap.mem.oom) {
        return NO_PROTO;
    }
    if (!all && heap_shape_lookup(&self->heap, self->heap.objs[oid].shape_id, atom) >= 0) {
        return oid;
    }
    uint32_t raw = val_as_u32(fn_v);
    uint32_t name = FREE_NONE;
    uint32_t length = 0;
    bool legacy = false;
    if (val_is_class(fn_v)) {
        uint32_t cid = raw & ~FUNC_CLASS_BIT;
        name = self->heap.classes[cid].name_atom;
        JsVal ctor = self->heap.classes[cid].ctor_fn;
        raw = val_is_func(ctor) ? val_as_u32(ctor) : FUNC_RESOLVER_BIT;
        length = self->heap.classes[cid].is_builtin_error;
        if (self->heap.classes[cid].no_prototype != 0) {
            proto = false;
        }
    }
    if ((raw & FUNC_NATIVE_BIT) != 0) {
        uint32_t nid = raw & ~FUNC_NATIVE_BIT;
        if (xjs_runtime_only() == 0 && nid >= HOST_NATIVE_BASE &&
            nid - HOST_NATIVE_BASE < self->heap.host_native_count) {
            HostNativeEntry *native = &self->heap.host_natives[nid - HOST_NATIVE_BASE];
            if (name == FREE_NONE && native->name_atom != 65535) {
                name = native->name_atom;
            }
            length = native->length;
        } else if (nid == NATIVE_REGEXP) {
            length = 2;
        } else {
            BuiltinEntry *info = heap_builtin_entry(&self->heap, nid, false);
            if (info) {
                if (name == FREE_NONE) {
                    name = info->name_atom;
                }
                length = info->length;
            }
        }
    } else if ((raw & FUNC_RESOLVER_BIT) != 0) {
        // Built-in error classes have no constructor closure.
        if (!val_is_class(fn_v)) {
            length = 1;
            proto = false;
        }
    } else {
        uint32_t idx =
            (raw & FUNC_CLOSURE_BIT) != 0 ? self->heap.closures[raw & ~FUNC_CLOSURE_BIT].proto_idx : raw;
        if (idx >= m->protos_len) {
            return oid;
        }
        const FnProto *fp = &m->protos[idx];
        uint16_t flags = fp->flags;
        length = flags >> 8 != 0 ? (flags >> 8) - 1 : fp->arity;
        legacy = !val_is_class(fn_v) &&
                 (flags & ((((FN_FLAG_STRICT | FN_FLAG_ASYNC) | FN_FLAG_GENERATOR) | FN_FLAG_ARROW) |
                           FN_FLAG_METHOD)) == 0;
        if (name == FREE_NONE) {
            name = fp->name_atom;
        }
        if ((flags & FN_FLAG_GENERATOR) == 0 &&
            (flags & ((FN_FLAG_ASYNC | FN_FLAG_ARROW) | FN_FLAG_METHOD)) != 0) {
            proto = false;
        }
    }
    if (name == FREE_NONE) {
        name = vm_intern_key_bytes(self, STR("").ptr, 0);
    }
    vm_builtin_slot(self, oid, vm_intern_key_bytes(self, STR("length").ptr, 6), val_i32((int32_t)length),
                    PROP_CONFIGURABLE);
    vm_builtin_slot(self, oid, vm_intern_key_bytes(self, STR("name").ptr, 4), vm_key_atom_to_val(self, name),
                    PROP_CONFIGURABLE);
    // Sloppy ordinary functions shadow the throwing accessors on
    // Function.prototype. XJS never exposes a live caller or stack.
    if (legacy) {
        vm_builtin_slot(self, oid, vm_intern_key_bytes(self, STR("arguments").ptr, 9), JS_NULL, 0);
        vm_builtin_slot(self, oid, vm_intern_key_bytes(self, STR("caller").ptr, 6), JS_NULL, 0);
    }
    if (proto && !self->heap.mem.oom) {
        if (val_is_class(fn_v)) {
            uint32_t cid = val_as_u32(fn_v) & ~FUNC_CLASS_BIT;
            vm_builtin_slot(self, oid, vm_intern_key_bytes(self, STR("prototype").ptr, 9),
                            val_obj(self->heap.classes[cid].proto_obj), 0);
        } else if ((raw & (FUNC_NATIVE_BIT | FUNC_RESOLVER_BIT)) == 0) {
            vm_ensure_func_prototype(self, fn_v);
        }
    }
    return oid;
}

static JsVal vm_function_instance(VmIsolate *self, JsVal fn_v) {
    uint32_t proto = vm_ensure_func_prototype(self, fn_v);
    if (proto == self->object_proto_obj && !self->heap.mem.oom) {
        uint32_t oid = heap_func_prop_obj(&self->heap, fn_v, false, vm_function_parent(self, fn_v));
        if (oid != NO_PROTO) {
            uint32_t key = vm_intern_key_bytes(self, STR("prototype").ptr, 9);
            JsVal value = heap_obj_get_prop_no_ic(&self->heap, oid, key);
            if (vm_object_like(value)) {
                return vm_new_with_parent(self, value);
            }
        }
    }
    return val_obj(heap_new_object_with_proto(&self->heap, proto));
}

static uint32_t vm_ensure_func_prototype(VmIsolate *self, JsVal fn_v) {
    if (val_is_class(fn_v)) {
        uint32_t cid = val_as_u32(fn_v) & ~FUNC_CLASS_BIT;
        return cid < self->heap.classes_len ? self->heap.classes[cid].proto_obj : self->object_proto_obj;
    }
    uint32_t po = heap_func_prop_obj(&self->heap, fn_v, true, vm_function_parent(self, fn_v));
    if (po == NO_PROTO) {
        return self->object_proto_obj;
    }
    uint32_t pa = vm_intern_key_bytes(self, STR("prototype").ptr, 9);
    if (heap_obj_has_own_prop(&self->heap, po, pa)) {
        JsVal cur = heap_obj_get_prop_no_ic(&self->heap, po, pa);
        return val_is_obj(cur) ? val_as_u32(cur) : self->object_proto_obj;
    }
    uint32_t raw = val_as_u32(fn_v);
    if ((raw & (FUNC_NATIVE_BIT | FUNC_RESOLVER_BIT)) == 0) {
        uint32_t idx =
            (raw & FUNC_CLOSURE_BIT) != 0 ? self->heap.closures[raw & ~FUNC_CLOSURE_BIT].proto_idx : raw;
        const SharedModule *m = self->mod;
        if (idx < m->protos_len && (m->protos[idx].flags & FN_FLAG_GENERATOR) != 0) {
            uint32_t parent = vm_iterator_proto(self, (m->protos[idx].flags & FN_FLAG_ASYNC) != 0 ? 1 : 0);
            uint32_t child = heap_new_object_with_proto(&self->heap, parent);
            vm_builtin_slot(self, po, pa, val_obj(child), PROP_WRITABLE);
            return child;
        }
    }
    uint32_t new_p = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
    uint32_t ca = vm_intern_key_bytes(self, STR("constructor").ptr, 11);
    heap_define_hidden(&self->heap, new_p, ca, fn_v);
    vm_builtin_slot(self, po, pa, val_obj(new_p), PROP_WRITABLE);
    return new_p;
}

static uint32_t vm_typed_prototype(VmIsolate *self, uint8_t kind) {
    if (kind < 15 && self->typed_kind_protos[checked_index(kind, 15)] != NO_PROTO) {
        return self->typed_kind_protos[checked_index(kind, 15)];
    }
    return self->typed_proto_obj;
}

static bool vm_is_instanceof_full(VmIsolate *self, JsVal obj_v, JsVal ctor_v) {
    if (!vm_object_like(ctor_v)) {
        vm_throw_type_error(self, STR("Invalid instanceof target"));
        return false;
    }
    if (xjs_runtime_only() == 0 && val_is_obj(ctor_v)) {
        JsObject *wrapper = &self->heap.objs[val_as_u32(ctor_v)];
        if (wrapper->special_kind == OBJ_KIND_BOUND_FN && wrapper->aux != NULL) {
            return vm_is_instanceof_full(self, obj_v, wrapper->aux->aux_val0);
        }
    }
    if (!vm_callable(self, ctor_v)) {
        vm_throw_type_error(self, STR("Expected a callable constructor"));
        return false;
    }
    if (!vm_object_like(obj_v)) {
        return false;
    }
    JsVal proto = JS_UNDEFINED;
    if (val_is_class(ctor_v)) {
        uint32_t cid = val_as_u32(ctor_v) & ~FUNC_CLASS_BIT;
        if (cid < self->heap.classes_len && self->heap.classes[cid].proto_obj != NO_PROTO) {
            proto = val_obj(self->heap.classes[cid].proto_obj);
        }
    } else {
        proto = vm_get_prop_full(self, ctor_v, vm_intern_key_bytes(self, STR("prototype").ptr, 9),
                                 self->reg_sp + 8);
    }
    if (self->has_exception || self->heap.mem.oom) {
        return false;
    }
    if (!vm_object_like(proto)) {
        vm_throw_type_error(self, STR("Invalid constructor prototype"));
        return false;
    }
    heap_pin_val(&self->heap, proto);
    uint64_t saved_proto = proto;
    JsVal cur = obj_v;
    for (uint32_t depth = 0; depth < 128; depth++) {
        cur = vm_prototype_of(self, cur);
        if (cur == JS_NULL || self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_proto);
            return false;
        }
        if (cur == proto) {
            heap_unpin_val(&self->heap, saved_proto);
            return true;
        }
    }
    heap_unpin_val(&self->heap, saved_proto);
    return false;
}

// A DOM setter can be several prototypes away from the receiver.
// Record only normal intermediates with no descriptor for this key,
// including tombstones that could later uncover a data slot.
static void vm_cache_holder(VmIsolate *self, IcEntry *ic, uint32_t shape, uint32_t proto, uint32_t holder,
                            uint32_t depth, uint16_t slot, uint32_t atom) {
    bool accessor = (slot & 0x8000u) != 0;
    if (depth > (accessor ? 3 : 1) || self->heap.objs[holder].special_kind != OBJ_KIND_NORMAL) {
        return;
    }
    uint32_t first = NO_PROTO;
    uint32_t second = NO_PROTO;
    uint16_t third = 0xFFFFu;
    uint32_t cur = proto;
    for (uint32_t i = 0; i < depth; i++) {
        JsObject *mid = &self->heap.objs[cur];
        if (mid->special_kind != OBJ_KIND_NORMAL ||
            (mid->aux != NULL &&
             (!accessor || mid->aux->null_proto != 0 || heap_obj_find_desc_idx(&self->heap, cur, atom) >= 0))) {
            return;
        }
        if (i == 0) {
            first = mid->shape_id;
        } else if (i == 1) {
            second = mid->shape_id;
        } else if (mid->shape_id < 0xFFFFu) {
            third = (uint16_t)mid->shape_id;
        } else {
            return;
        }
        cur = mid->proto_obj;
    }
    if (!accessor && self->heap.objs[holder].aux != NULL) {
        JsObjectAux *haux = self->heap.objs[holder].aux;
        int32_t hdi = heap_obj_find_desc_idx(&self->heap, holder, atom);
        if (hdi >= 0 && hdi < 0x7FFF) {
            third = (uint16_t)hdi;
        } else if (hdi < 0 && haux->descs_len < 0x7FFFu) {
            third = (uint16_t)(0x8000u | haux->descs_len);
        }
    }
    ic->shape_id = shape;
    ic->proto_guard = proto;
    ic->holder_obj = holder;
    ic->trans_from = first;
    ic->trans_to = accessor ? second : self->heap.objs[holder].shape_id;
    ic->trans_slot = third;
    ic->slot_idx = slot;
}

// A descriptor hit and a full prototype walk share the same calls.
// Native DOM accessors do not need a JS call frame.
VM_INLINE JsVal vm_call_getter(VmIsolate *self, JsVal getter, JsVal receiver, uint32_t scratch_base) {
    if (!val_is_func(getter)) {
        return JS_UNDEFINED;
    }
    uint32_t raw = val_as_u32(getter);
    JsVal dummy = JS_UNDEFINED;
    if ((raw & FUNC_NATIVE_BIT) != 0) {
        return vm_call_native(self, raw & ~FUNC_NATIVE_BIT, receiver, &dummy, 0, JS_UNDEFINED);
    }
    return vm_call_value_at(self, getter, receiver, &dummy, 0, scratch_base, JS_UNDEFINED);
}

VM_INLINE void vm_call_setter(VmIsolate *self, JsVal setter, JsVal receiver, JsVal value, uint32_t scratch_base,
                              bool strict) {
    if (!val_is_func(setter)) {
        if (strict) {
            vm_throw_type_error(self, STR("Property has no setter"));
        }
        return;
    }
    uint32_t raw = val_as_u32(setter);
    if ((raw & FUNC_NATIVE_BIT) != 0) {
        vm_call_native(self, raw & ~FUNC_NATIVE_BIT, receiver, &value, 1, JS_UNDEFINED);
    } else {
        vm_call_value_at(self, setter, receiver, &value, 1, scratch_base, JS_UNDEFINED);
    }
}

XJS_LOCAL bool vm_can_read_slot(VmIsolate *self, uint32_t oid, uint32_t atom, IcEntry *own) {
    JsObjectAux *aux = self->heap.objs[oid].aux;
    if (aux == NULL || (aux->desc_keys & 1u << (atom & 31u)) == 0) {
        return true;
    }
    // Own reads have no prototype guard. Use that word as a hint for
    // the descriptor index, never as proof that this slot is data.
    uint32_t idx = (own != NULL && own->holder_obj == NO_PROTO) ? own->proto_guard : FREE_NONE;
    if (idx >= aux->descs_len || aux->descs[idx].atom_id != atom) {
        int32_t hit = heap_obj_find_desc_idx(&self->heap, oid, atom);
        if (hit < 0) {
            return true;
        }
        idx = (uint32_t)hit;
        if (own != NULL && own->holder_obj == NO_PROTO) {
            own->proto_guard = idx;
        }
    }
    return (aux->descs[idx].flags & (PROP_DELETED | PROP_ACCESSOR)) == 0;
}

// A direct prototype hit needs no walk of intermediate objects.
static bool vm_cached_chain(VmIsolate *self, const IcEntry *ic, uint32_t atom, uint32_t limit) {
    uint32_t cur = ic->proto_guard;
    uint32_t depth = 0;
    while (cur != ic->holder_obj) {
        if (cur >= self->heap.objs_len || depth >= limit) {
            return false;
        }
        JsObject *mid = &self->heap.objs[cur];
        uint32_t shape = depth == 0 ? ic->trans_from : (depth == 1 ? ic->trans_to : (uint32_t)ic->trans_slot);
        if (depth == 2 && shape == 0xFFFFu) {
            return false;
        }
        if (mid->shape_id != shape || mid->special_kind != OBJ_KIND_NORMAL ||
            (mid->aux != NULL &&
             (mid->aux->null_proto != 0 || heap_obj_find_desc_idx(&self->heap, cur, atom) >= 0))) {
            return false;
        }
        cur = mid->proto_obj;
        depth += 1;
    }
    return true;
}

VM_INLINE bool vm_cached_holder(VmIsolate *self, const IcEntry *ic, uint32_t atom) {
    if (ic->holder_obj >= self->heap.objs_len) {
        return false;
    }
    bool accessor = (ic->slot_idx & 0x8000u) != 0;
    if (ic->proto_guard != ic->holder_obj && !vm_cached_chain(self, ic, atom, accessor ? 3 : 1)) {
        return false;
    }
    JsObject *holder = &self->heap.objs[ic->holder_obj];
    if (holder->special_kind != OBJ_KIND_NORMAL) {
        return false;
    }
    if (!accessor) {
        if (holder->shape_id != ic->trans_to) {
            return false;
        }
        JsObjectAux *haux = holder->aux;
        if (haux == NULL || (haux->desc_keys & (1u << (atom & 31u))) == 0) {
            return true;
        }
        uint16_t hint = ic->trans_slot;
        if (hint < 0x7FFFu) {
            return hint < haux->descs_len && haux->descs[hint].atom_id == atom &&
                   (haux->descs[hint].flags & (PROP_DELETED | PROP_ACCESSOR)) == 0;
        }
        if (hint != 0xFFFFu && (hint & 0x7FFFu) == haux->descs_len) {
            return true;
        }
        return vm_can_read_slot(self, ic->holder_obj, atom, NULL);
    }
    uint32_t idx = ic->slot_idx & 0x7FFFu;
    return holder->aux != NULL && idx < holder->aux->descs_len && holder->aux->descs[idx].atom_id == atom &&
           (holder->aux->descs[idx].flags & (PROP_DELETED | PROP_ACCESSOR)) == PROP_ACCESSOR;
}

VM_INLINE JsVal vm_read_inherited_or_miss(VmIsolate *self, uint32_t oid, JsVal vo, uint32_t atom, IcEntry *ic,
                                          uint32_t scratch) {
    JsObject *o = &self->heap.objs[oid];
    if (o->shape_id == ic->shape_id && o->proto_obj == ic->proto_guard && vm_cached_holder(self, ic, atom)) {
        if (self->track_ic) {
            self->ic_hits += 1;
        }
        JsObject *ho = &self->heap.objs[ic->holder_obj];
        if ((ic->slot_idx & 0x8000u) == 0) {
            return heap_obj_read_slot(ho, ic->slot_idx);
        }
        JsVal getter = ho->aux->descs[ic->slot_idx & 0x7FFFu].getter;
        return vm_call_getter(self, getter, vo, scratch);
    }
    if (self->track_ic) {
        self->ic_misses += 1;
    }
    return vm_get_prop_obj_ic(self, oid, vo, atom, ic, scratch);
}

static JsVal vm_get_prop_obj_ic(VmIsolate *self, uint32_t oid, JsVal vo, uint32_t atom_id, IcEntry *ic,
                                uint32_t scratch_base) {
    JsObject *recv = &self->heap.objs[oid];
    uint32_t orig_shape = recv->shape_id;
    uint32_t orig_proto = recv->proto_obj;
    int32_t own_slot = heap_shape_lookup(&self->heap, orig_shape, atom_id);
    if (own_slot >= 0) {
        // Keep the first own shape stable for compiled guards.
        // A second may appear after OSR compilation.
        if (ic->holder_obj == NO_PROTO && ic->shape_id != 0xFFFFFFFFu && ic->shape_id != orig_shape) {
            ic_entry_second_shape(ic, recv, (uint16_t)own_slot);
            return heap_obj_read_slot(recv, ic->trans_slot);
        }
        if (ic->trans_slot != IC_ABSENT_SLOT || (ic->trans_from & IC_ABSENT_TAG) != IC_ABSENT_TAG) {
            ic->trans_from = 0xFFFFFFFFu;
        }
        ic->shape_id = orig_shape;
        ic->proto_guard = orig_proto;
        ic->holder_obj = NO_PROTO;
        ic->slot_idx = (uint16_t)own_slot;
        return heap_obj_read_slot(recv, (uint16_t)own_slot);
    }
    uint32_t cur = orig_proto;
    uint32_t guard = 0;
    while (cur != NO_PROTO && cur < self->heap.objs_len && guard < 32) {
        JsObject *po = &self->heap.objs[cur];
        bool is_del = false;
        if (vm_is_proxy(self, val_obj(cur))) {
            return vm_proxy_get(self, val_obj(cur), vo, atom_id, scratch_base);
        }
        if (po->special_kind == OBJ_KIND_BOXED_STRING) {
            uint32_t unit = vm_string_index(self, val_obj(cur), atom_id);
            if (unit != UTF_END) {
                return vm_unit_string(self, unit);
            }
        }
        if (po->aux != NULL) {
            int32_t di = heap_obj_find_desc_idx(&self->heap, cur, atom_id);
            if (di >= 0) {
                JsPropDesc *d = &po->aux->descs[(uint32_t)di];
                if ((d->flags & PROP_DELETED) != 0) {
                    is_del = true;
                } else if ((d->flags & PROP_ACCESSOR) != 0) {
                    if ((uint32_t)di < 0x7FFFu) {
                        vm_cache_holder(self, ic, orig_shape, orig_proto, cur, guard, (uint16_t)di | 0x8000u,
                                        atom_id);
                    }
                    return vm_call_getter(self, d->getter, vo, scratch_base);
                }
            }
        }
        if (!is_del) {
            int32_t slot = heap_shape_lookup(&self->heap, po->shape_id, atom_id);
            if (slot >= 0) {
                if ((uint32_t)slot < 0x7FFFu) {
                    vm_cache_holder(self, ic, orig_shape, orig_proto, cur, guard, (uint16_t)slot, atom_id);
                }
                return heap_obj_read_slot(po, (uint16_t)slot);
            }
        }
        if (po->aux != NULL && po->aux->null_proto != 0) {
            return JS_UNDEFINED;
        }
        cur = po->proto_obj;
        guard += 1;
    }
    if (self->object_proto_obj != NO_PROTO && oid != self->object_proto_obj) {
        JsObject *root = &self->heap.objs[self->object_proto_obj];
        if (root->special_kind == OBJ_KIND_NORMAL && root->proto_obj == NO_PROTO &&
            (root->aux == NULL || (!val_is_typed(root->aux->aux_val2) && !val_is_arr(root->aux->aux_val2))) &&
            !heap_obj_has_own_prop(&self->heap, self->object_proto_obj, atom_id)) {
            if (ic->holder_obj == NO_PROTO &&
                (orig_proto == NO_PROTO || orig_proto == self->object_proto_obj) &&
                self->stdlib_fast_ready && root->shape_id == self->stdlib_obj_proto_shape &&
                heap_shape_lookup(&self->heap, self->stdlib_obj_proto_shape, atom_id) < 0) {
                ic->trans_from = (orig_shape & 0x3FFFFFFFu) | IC_ABSENT_TAG;
                ic->trans_slot = IC_ABSENT_SLOT;
            }
            return JS_UNDEFINED;
        }
        return vm_get_prop_with_recv(self, val_obj(self->object_proto_obj), vo, atom_id, scratch_base);
    }
    return JS_UNDEFINED;
}

static inline uint32_t vm_non_obj_proto_for_ic(VmIsolate *self, JsVal vo, uint32_t atom) {
    if (vo < VAL_TAG_PRIM) {
        return self->number_proto_obj;
    }
    if (vo == JS_TRUE || vo == JS_FALSE) {
        return self->boolean_proto_obj;
    }
    if (XJS_UNLIKELY(self->stdlib_atom_length == FREE_NONE) || atom == self->stdlib_atom_length) {
        return NO_PROTO;
    }
    if (val_is_str(vo)) {
        return self->string_proto_obj;
    }
    if (val_is_arr(vo)) {
        const JsArray *arr = &self->heap.arrs[val_as_u32(vo)];
        return (arr->prop_obj == NO_PROTO && arr->arguments_object == 0) ? self->array_proto_obj : NO_PROTO;
    }
    if (val_is_promise(vo)) {
        return self->heap.promises[val_as_u32(vo)].props_or_next == NO_PROTO ? self->promise_proto_obj : NO_PROTO;
    }
    if (val_is_func(vo) && atom != ATOM_NAME && atom != self->stdlib_atom_prototype &&
        atom != self->stdlib_atom_arguments && atom != self->stdlib_atom_caller &&
        (val_as_u32(vo) & FUNC_CLASS_BIT) == 0 && vo != val_native_func(NATIVE_OBJECT) &&
        heap_func_prop_obj(&self->heap, vo, false, NO_PROTO) == NO_PROTO) {
        return vm_function_parent(self, vo);
    }
    return NO_PROTO;
}

// Use the secondary slot for own data on descriptor-bearing objects
// and built-in primitive/array/function prototypes. Leave the primary
// shape for plain-object JIT guards.
XJS_NOINLINE static JsVal vm_get_aux_prop_ic(VmIsolate *self, JsVal vo, uint32_t atom, IcEntry *ic,
                                             uint32_t scratch_base) {
    uint32_t oid = val_is_obj(vo) ? val_as_u32(vo) : vm_non_obj_proto_for_ic(self, vo, atom);
    if (oid < self->heap.objs_len) {
        JsObject *o = &self->heap.objs[oid];
        if ((o->special_kind == OBJ_KIND_NORMAL || o->special_kind == OBJ_KIND_BOXED_PRIMITIVE ||
             o->special_kind == OBJ_KIND_BOXED_STRING) &&
            vm_can_read_slot(self, oid, atom, ic)) {
            if (ic->holder_obj == NO_PROTO && (o->shape_id | IC_SECOND_SHAPE) == ic->trans_from &&
                ic->trans_to == o->proto_obj) {
                if (self->track_ic) {
                    self->ic_hits += 1;
                }
                return heap_obj_read_slot(o, ic->trans_slot);
            }
            int32_t slot = heap_shape_lookup(&self->heap, o->shape_id, atom);
            if (slot >= 0) {
                if (self->track_ic) {
                    self->ic_misses += 1;
                }
                if (ic->holder_obj == NO_PROTO) {
                    ic_entry_second_shape(ic, o, (uint16_t)slot);
                }
                return heap_obj_read_slot(o, (uint16_t)slot);
            }
        }
    }
    return vm_get_prop_full(self, vo, atom, scratch_base);
}

// An index-only host (e.g. CSSStyleDeclaration) still inherits ordinary
// named setters. Cache only an immediate prototype accessor on an empty
// receiver. Indexed keys, expandos and redefinitions retain the full path.
XJS_LOCAL bool vm_indexed_host_setter(VmIsolate *self, JsObject *o, JsVal vo, uint32_t atom, JsVal value,
                                      IcEntry *ic, uint32_t scratch, bool strict) {
    uint16_t cls = o->native_class_id;
    uint32_t proto = o->proto_obj;
    if (cls == 0 || cls > self->heap.host_class_count || !self->heap.host_classes[cls - 1].index_only ||
        o->shape_id != 0 || proto >= self->heap.objs_len || (o->aux != NULL && o->aux->descs_len != 0) ||
        vm_index_atom(self, atom) != UTF_END) {
        return false;
    }
    JsObject *holder = &self->heap.objs[proto];
    if (holder->special_kind != OBJ_KIND_NORMAL || holder->aux == NULL) {
        return false;
    }
    uint32_t di = ic->slot_idx & 0x7FFFu;
    if (ic->holder_obj != proto || (ic->slot_idx & 0x8000u) == 0 || di >= holder->aux->descs_len ||
        holder->aux->descs[di].atom_id != atom) {
        int32_t found = heap_obj_find_desc_idx(&self->heap, proto, atom);
        if (found < 0 || found >= 0x7FFF) {
            return false;
        }
        di = (uint32_t)found;
        if ((holder->aux->descs[di].flags & (PROP_DELETED | PROP_ACCESSOR)) != PROP_ACCESSOR) {
            return false;
        }
        vm_cache_holder(self, ic, 0, proto, proto, 0, (uint16_t)(di | 0x8000u), atom);
        if (self->track_ic) {
            self->ic_misses += 1;
        }
    } else if (self->track_ic) {
        self->ic_hits += 1;
    }
    JsPropDesc *d = &holder->aux->descs[di];
    if ((d->flags & (PROP_DELETED | PROP_ACCESSOR)) != PROP_ACCESSOR) {
        return false;
    }
    vm_call_setter(self, d->setter, vo, value, scratch, strict);
    return true;
}

#undef VM_INLINE

// An ordinary prototype with only writable data cannot intercept
// an assignment. Recheck descriptors and links on every transition,
// including Object.prototype when the VM supplies it implicitly.
static bool vm_plain_store_path(VmIsolate *self, uint32_t proto, uint32_t atom) {
    if ((proto == NO_PROTO || proto == self->object_proto_obj) && self->stdlib_fast_ready &&
        self->object_proto_obj < self->heap.objs_len) {
        const JsObject *op = &self->heap.objs[self->object_proto_obj];
        if (op->shape_id == self->stdlib_obj_proto_shape && op->special_kind == OBJ_KIND_NORMAL &&
            op->integrity != INTEGRITY_FROZEN && op->proto_obj == NO_PROTO &&
            op->aux != NULL && op->aux->null_proto != 0 &&
            (self->heap.shapes[self->stdlib_obj_proto_shape].keys & (1u << (atom & 31u))) == 0 &&
            (op->aux->desc_keys & (1u << (atom & 31u))) == 0) {
            return true;
        }
    }
    uint32_t cur = proto == NO_PROTO ? self->object_proto_obj : proto;
    uint32_t depth = 0;
    while (cur != NO_PROTO) {
        if (cur >= self->heap.objs_len || depth == 4) {
            return false;
        }
        JsObject *po = &self->heap.objs[cur];
        if (po->special_kind != OBJ_KIND_NORMAL || po->integrity == INTEGRITY_FROZEN) {
            return false;
        }
        if (po->aux != NULL) {
            if (val_is_arr(po->aux->aux_val2) || val_is_typed(po->aux->aux_val2)) {
                return false;
            }
            if (heap_obj_find_desc_idx(&self->heap, cur, atom) >= 0) {
                return false;
            }
            if (po->aux->null_proto != 0) {
                return true;
            }
        }
        if (po->proto_obj == NO_PROTO && cur != self->object_proto_obj) {
            cur = self->object_proto_obj;
        } else {
            cur = po->proto_obj;
        }
        depth += 1;
    }
    return true;
}

XJS_LOCAL void vm_set_prop_obj_ic(VmIsolate *self, uint32_t oid, JsVal vo, uint32_t atom_id, JsVal vv,
                                  IcEntry *ic, uint32_t scratch_base, bool strict) {
    // Both callers require an open receiver with no descriptors.
    // Own slots beyond the inline array are still fixed by shape.
    if (self->heap.mem.oom) {
        return;
    }
    JsObject *recv = &self->heap.objs[oid];
    uint32_t orig_shape = recv->shape_id;
    uint32_t orig_proto = recv->proto_obj;
    bool transition = ic->holder_obj == NO_PROTO && orig_shape == ic->trans_from;
    if (!transition) {
        if (ic->holder_obj == NO_PROTO && orig_shape == ic->shape_id) {
            heap_obj_write_slot(&self->heap, recv, ic->slot_idx, vv);
            return;
        }
        int32_t slot = heap_shape_lookup(&self->heap, orig_shape, atom_id);
        if (slot >= 0) {
            // An inherited cache uses the transition fields as guards.
            if (ic->holder_obj != NO_PROTO) {
                ic->trans_from = NO_PROTO;
            }
            ic->shape_id = orig_shape;
            ic->holder_obj = NO_PROTO;
            ic->slot_idx = (uint16_t)slot;
            heap_obj_write_slot(&self->heap, recv, ic->slot_idx, vv);
            return;
        }
    }
    // A cached transition proves absence on the receiver only.
    // Recheck prototypes for setters and non-writable properties.
    uint32_t cur = orig_proto;
    uint32_t guard = 0;
    while (cur != NO_PROTO && cur < self->heap.objs_len && guard < 32) {
        JsObject *po = &self->heap.objs[cur];
        if (po->special_kind != OBJ_KIND_NORMAL) {
            vm_set_prop_full(self, vo, atom_id, vv, scratch_base, strict);
            return;
        }
        if (po->aux != NULL && po->aux->accessors != 0) {
            int32_t di = heap_obj_find_desc_idx(&self->heap, cur, atom_id);
            if (di >= 0) {
                JsPropDesc *d = &po->aux->descs[(uint32_t)di];
                if ((d->flags & PROP_ACCESSOR) != 0 && (d->flags & PROP_DELETED) == 0) {
                    if ((uint32_t)di < 0x7FFFu) {
                        vm_cache_holder(self, ic, orig_shape, orig_proto, cur, guard, (uint16_t)di | 0x8000u,
                                        atom_id);
                    }
                    vm_call_setter(self, d->setter, vo, vv, scratch_base, strict);
                    return;
                }
            }
        }
        if (heap_obj_has_own_prop(&self->heap, cur, atom_id) || (po->aux != NULL && po->aux->null_proto != 0)) {
            vm_set_prop_full(self, vo, atom_id, vv, scratch_base, strict);
            return;
        }
        cur = po->proto_obj;
        guard += 1;
    }
    if (self->object_proto_obj != NO_PROTO &&
        heap_obj_has_own_prop(&self->heap, self->object_proto_obj, atom_id)) {
        vm_set_prop_full(self, vo, atom_id, vv, scratch_base, strict);
        return;
    }
    if (!transition) {
        ShapeSlot resolved = heap_shape_transition(&self->heap, orig_shape, atom_id);
        uint32_t next_shape = resolved.shape;
        uint16_t slot = resolved.slot;
        if (self->heap.mem.oom) {
            return;
        }
        // Do not turn a previously inherited slot into an own slot.
        if (ic->holder_obj != NO_PROTO) {
            ic->shape_id = NO_PROTO;
        }
        ic->holder_obj = NO_PROTO;
        ic->trans_from = orig_shape;
        ic->trans_to = next_shape;
        ic->trans_slot = slot;
        recv = &self->heap.objs[oid];
    }
    recv->shape_id = ic->trans_to;
    heap_obj_write_slot(&self->heap, recv, ic->trans_slot, vv);
}

XJS_LOCAL JsVal vm_get_prop_full(VmIsolate *self, JsVal obj_v, uint32_t atom_id, uint32_t scratch_base) {
    return vm_get_prop_with_recv(self, obj_v, obj_v, atom_id, scratch_base);
}

XJS_LOCAL JsVal vm_get_prop_with_recv(VmIsolate *self, JsVal obj_v, JsVal recv_v, uint32_t atom_id,
                                      uint32_t scratch_base) {
    if (obj_v == JS_NULL || obj_v == JS_UNDEFINED) {
        vm_throw_type_error(self, STR("Cannot read property of null or undefined"));
        return JS_UNDEFINED;
    }
    const SharedModule *m = self->mod;
    if (val_is_obj(obj_v)) {
        uint32_t oid = val_as_u32(obj_v);
        if (oid >= self->heap.objs_len) {
            return JS_UNDEFINED;
        }
        if (vm_is_proxy(self, obj_v)) {
            return vm_proxy_get(self, obj_v, recv_v, atom_id, scratch_base);
        }
        // Walk own + prototype chain checking accessors & deleted tombstones before exotic traps
        uint32_t cur = oid;
        uint32_t guard = 0;
        while (cur != NO_PROTO && cur < self->heap.objs_len && guard < 32) {
            JsObject *o = &self->heap.objs[cur];
            if (cur != oid && vm_is_proxy(self, val_obj(cur))) {
                return vm_proxy_get(self, val_obj(cur), recv_v, atom_id, scratch_base);
            }
            if (o->special_kind == OBJ_KIND_BOXED_STRING) {
                uint32_t unit = vm_string_index(self, val_obj(cur), atom_id);
                if (unit != UTF_END) {
                    return vm_unit_string(self, unit);
                }
            }
            bool is_del = false;
            if (o->aux != NULL) {
                JsPropDesc *d = heap_obj_find_desc(&self->heap, cur, atom_id);
                if (d) {
                    if ((d->flags & PROP_DELETED) != 0) {
                        is_del = true;
                    } else if ((d->flags & PROP_ACCESSOR) != 0) {
                        return vm_call_getter(self, d->getter, recv_v, scratch_base);
                    }
                }
            }
            if (!is_del) {
                int32_t slot = heap_shape_lookup(&self->heap, o->shape_id, atom_id);
                if (slot >= 0) {
                    return heap_obj_read_slot(o, (uint16_t)slot);
                }
            }
            if (xjs_runtime_only() == 0 && o->special_kind == OBJ_KIND_EXOTIC && o->native_class_id != 0) {
                uint16_t hidx = o->native_class_id - 1;
                if (hidx < self->heap.host_class_count && self->heap.host_classes[hidx].exotic != NULL) {
                    HostClassEntry *hc = &self->heap.host_classes[hidx];
                    const HostExoticOps *ex = hc->exotic;
                    JsVal kv = vm_key_atom_to_val(self, atom_id);
                    JsVal out_v = JS_UNDEFINED;
                    if (ex->exotic_get_recv != NULL) {
                        if (ex->exotic_get_recv(self->host_vm, hc->opaque, val_obj(cur), kv, recv_v, &out_v)) {
                            return out_v;
                        }
                    } else if (ex->exotic_get != NULL) {
                        if (ex->exotic_get(self->host_vm, hc->opaque, val_obj(cur), kv, &out_v)) {
                            return out_v;
                        }
                    }
                    o = &self->heap.objs[cur];
                }
            }
            if (o->aux != NULL && vm_stores_parent(o->special_kind) &&
                (val_is_typed(o->aux->aux_val2) || val_is_arr(o->aux->aux_val2))) {
                return vm_get_prop_with_recv(self, o->aux->aux_val2, recv_v, atom_id, scratch_base);
            }
            if (o->aux != NULL && o->aux->null_proto != 0) {
                return JS_UNDEFINED;
            }
            cur = o->proto_obj;
            guard += 1;
        }
        if (self->object_proto_obj != NO_PROTO && oid != self->object_proto_obj) {
            return vm_get_prop_with_recv(self, val_obj(self->object_proto_obj), recv_v, atom_id, scratch_base);
        }
        return JS_UNDEFINED;
    }
    if ((val_is_arr(obj_v) && self->array_proto_obj == NO_PROTO) ||
        (val_is_typed(obj_v) && self->typed_proto_obj == NO_PROTO &&
         typed_elements(self->heap.typeds[val_as_u32(obj_v)].kind))) {
        uint32_t props = val_is_arr(obj_v) ? self->heap.arrs[val_as_u32(obj_v)].prop_obj : NO_PROTO;
        if (props == NO_PROTO || !heap_obj_has_own_prop(&self->heap, props, atom_id)) {
            if (atom_id == (ATOM_SYM_BIT | SYM_ITERATOR)) {
                return val_native_func(NATIVE_ITER_VALUES);
            }
            const uint8_t *p = NULL;
            uint32_t n = 0;
            heap_resolve_atom(&self->heap, m, atom_id, &p, &n);
            if (n == 6 && memcmp(p, "values", 6) == 0) {
                return val_native_func(NATIVE_ITER_VALUES);
            }
            if (n == 4 && memcmp(p, "keys", 4) == 0) {
                return val_native_func(NATIVE_ITER_KEYS);
            }
            if (n == 7 && memcmp(p, "entries", 7) == 0) {
                return val_native_func(NATIVE_ITER_ENTRIES);
            }
        }
    }
    if (val_is_str(obj_v) && self->string_proto_obj == NO_PROTO && atom_id == (ATOM_SYM_BIT | SYM_ITERATOR)) {
        return val_native_func(NATIVE_ITER_STRING);
    }
    if (val_is_promise(obj_v) && self->promise_proto_obj == NO_PROTO) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        heap_resolve_atom(&self->heap, m, atom_id, &p, &n);
        if (n == 4 && memcmp(p, "then", 4) == 0) {
            return val_native_func(NATIVE_PROMISE_METHOD);
        }
        if (n == 5 && memcmp(p, "catch", 5) == 0) {
            return val_native_func(NATIVE_PROMISE_METHOD + 1);
        }
        if (n == 7 && memcmp(p, "finally", 7) == 0) {
            return val_native_func(NATIVE_PROMISE_METHOD + 2);
        }
    }
    if ((obj_v == val_native_func(NATIVE_STRING) || obj_v == val_native_func(NATIVE_ARRAY)) &&
        (atom_id & ATOM_SYM_BIT) == 0) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        heap_resolve_atom(&self->heap, m, atom_id, &p, &n);
        if (obj_v == val_native_func(NATIVE_STRING)) {
            JsVal method = string_builtin(p, n);
            if (method == val_native_func(NATIVE_FROM_CHAR_CODE) ||
                method == val_native_func(NATIVE_FROM_CODE_POINT)) {
                return method;
            }
        } else if (n == 4 && memcmp(p, "from", 4) == 0) {
            return val_native_func(NATIVE_ARRAY_FROM);
        } else if (n == 9 && memcmp(p, "prototype", 9) == 0) {
            if (self->array_proto_obj == NO_PROTO) {
                self->array_proto_obj = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
                if (self->heap.mem.oom) {
                    return JS_UNDEFINED;
                }
                uint32_t at = vm_intern_key_bytes(self, (const uint8_t *)"at", 2);
                heap_obj_set_prop_direct(&self->heap, self->array_proto_obj, at, val_native_func(NATIVE_AT));
            }
            return val_obj(self->array_proto_obj);
        }
    }
    if (val_is_symbol(obj_v) && self->symbol_proto_obj != NO_PROTO) {
        return vm_get_prop_with_recv(self, val_obj(self->symbol_proto_obj), recv_v, atom_id, scratch_base);
    }
    if (val_is_bigint(obj_v) && self->bigint_proto_obj != NO_PROTO) {
        return vm_get_prop_with_recv(self, val_obj(self->bigint_proto_obj), recv_v, atom_id, scratch_base);
    }
    if (self->bigint_proto_obj == NO_PROTO && obj_v == val_native_func(NATIVE_BIGINT) &&
        (atom_id & ATOM_SYM_BIT) == 0) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        heap_resolve_atom(&self->heap, m, atom_id, &p, &n);
        if (n == 6 && memcmp(p, "asIntN", 6) == 0) {
            return val_native_func(NATIVE_BIG_SIGNED);
        }
        if (n == 7 && memcmp(p, "asUintN", 7) == 0) {
            return val_native_func(NATIVE_BIG_UNSIGNED);
        }
    }
    if (self->symbol_proto_obj == NO_PROTO &&
        (obj_v == val_native_func(NATIVE_SYMBOL) || val_is_symbol(obj_v)) && (atom_id & ATOM_SYM_BIT) == 0) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        heap_resolve_atom(&self->heap, m, atom_id, &p, &n);
        if (val_is_symbol(obj_v)) {
            uint32_t sid = val_symbol_id(obj_v);
            if (n == 11 && memcmp(p, "description", 11) == 0 && sid < self->heap.symbols_len) {
                return self->heap.symbols[sid].desc;
            }
            if (n == 8 && memcmp(p, "toString", 8) == 0) {
                return val_native_func(NATIVE_SYMBOL_STR);
            }
            if (n == 7 && memcmp(p, "valueOf", 7) == 0) {
                return val_native_func(NATIVE_SYMBOL_VALUE);
            }
            return JS_UNDEFINED;
        }
        if (n == 3 && memcmp(p, "for", 3) == 0) {
            return val_native_func(NATIVE_SYMBOL_FOR);
        }
        if (n == 6 && memcmp(p, "keyFor", 6) == 0) {
            return val_native_func(NATIVE_SYMBOL_KEY);
        }
        for (uint32_t i = 0; i <= SYM_ASYNC_DISPOSE && i < self->heap.symbols_len; i++) {
            const uint8_t *name = NULL;
            uint32_t length = 0;
            vm_get_str_slice(self, self->heap.symbols[i].desc, &name, &length);
            if (length == n + 7 && memcmp(p, &name[7], (size_t)n) == 0) {
                return val_symbol(i);
            }
        }
    }
    if (obj_v == val_native_func(NATIVE_OBJECT) && (atom_id & ATOM_SYM_BIT) == 0) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        heap_resolve_atom(&self->heap, m, atom_id, &p, &n);
        if (n == 14 && memcmp(p, "setPrototypeOf", 14) == 0) {
            return val_native_func(NATIVE_SET_PROTO);
        }
        if (n == 6 && memcmp(p, "create", 6) == 0) {
            return val_native_func(NATIVE_OBJECT_CREATE);
        }
        if (n == 6 && memcmp(p, "hasOwn", 6) == 0) {
            return val_native_func(NATIVE_OBJECT_HAS_OWN);
        }
        if (n == 14 && memcmp(p, "defineProperty", 14) == 0) {
            return val_native_func(NATIVE_OBJECT_DEFINE);
        }
        if (n == 24 && memcmp(p, "getOwnPropertyDescriptor", 24) == 0) {
            return val_native_func(NATIVE_OBJECT_DESC);
        }
        if (n == 19 && memcmp(p, "getOwnPropertyNames", 19) == 0) {
            return val_native_func(NATIVE_OBJECT_NAMES);
        }
        if (n == 21 && memcmp(p, "getOwnPropertySymbols", 21) == 0) {
            return val_native_func(NATIVE_OBJECT_SYMBOLS);
        }
        if (n == 2 && memcmp(p, "is", 2) == 0) {
            return val_native_func(NATIVE_OBJECT_IS);
        }
        if (n == 4 && memcmp(p, "keys", 4) == 0) {
            return val_native_func(NATIVE_OBJ_KEYS);
        }
        if (n == 4 && memcmp(p, "seal", 4) == 0) {
            return val_native_func(NATIVE_OBJ_SEAL);
        }
        if (n == 8 && memcmp(p, "isSealed", 8) == 0) {
            return val_native_func(NATIVE_OBJ_IS_SEALED);
        }
        if (n == 6 && memcmp(p, "freeze", 6) == 0) {
            return val_native_func(NATIVE_OBJ_FREEZE);
        }
        if (n == 8 && memcmp(p, "isFrozen", 8) == 0) {
            return val_native_func(NATIVE_OBJ_IS_FROZEN);
        }
        if (n == 12 && memcmp(p, "isExtensible", 12) == 0) {
            return val_native_func(NATIVE_OBJ_EXTENSIBLE);
        }
        if (n == 17 && memcmp(p, "preventExtensions", 17) == 0) {
            return val_native_func(NATIVE_OBJ_PREVENT);
        }
    }
    if (val_is_bigint(obj_v) && (atom_id & ATOM_SYM_BIT) == 0) {
        const uint8_t *p = NULL;
        uint32_t n = 0;
        heap_resolve_atom(&self->heap, m, atom_id, &p, &n);
        if (n == 8 && memcmp(p, "toString", 8) == 0) {
            return val_native_func(NATIVE_BIGINT_STR);
        }
        return JS_UNDEFINED;
    }
    if (val_is_func(obj_v)) {
        uint32_t po = vm_function_props(self, obj_v, atom_id, false);
        if (po != NO_PROTO) {
            if (heap_obj_has_prop(&self->heap, po, atom_id)) {
                return vm_get_prop_with_recv(self, val_obj(po), recv_v, atom_id, scratch_base);
            }
        }
        if (self->function_proto_obj == NO_PROTO) {
            const uint8_t *p = NULL;
            uint32_t l = 0;
            heap_resolve_atom(&self->heap, m, atom_id, &p, &l);
            if (l == 4 && memcmp(p, "call", 4) == 0) {
                return val_native_func(NATIVE_CALL);
            }
            if (l == 5 && memcmp(p, "apply", 5) == 0) {
                return val_native_func(NATIVE_APPLY);
            }
        } else {
            return vm_get_prop_with_recv(self, val_obj(vm_function_parent(self, obj_v)), recv_v, atom_id,
                                         scratch_base);
        }
        return JS_UNDEFINED;
    }
    if (val_is_arr(obj_v)) {
        uint32_t aid = val_as_u32(obj_v);
        if (aid < self->heap.arrs_len) {
            const uint8_t *p = NULL;
            uint32_t l = 0;
            heap_resolve_atom(&self->heap, m, atom_id, &p, &l);
            if (l == 6 && p != NULL && memcmp(p, STR("length").ptr, 6) == 0) {
                return val_u32(self->heap.arrs[aid].len);
            }
            if (p != NULL) {
                uint32_t idx = array_index(p, l);
                if (idx != UTF_END && array_has(&self->heap.arrs[aid], idx)) {
                    return vm_array_element(self, aid, idx, atom_id);
                }
            }
            uint32_t props = self->heap.arrs[aid].prop_obj;
            if (props != NO_PROTO && heap_obj_has_own_prop(&self->heap, props, atom_id)) {
                return vm_get_prop_with_recv(self, val_obj(props), recv_v, atom_id, scratch_base);
            }
            if (l == 2 && self->array_proto_obj == NO_PROTO && memcmp(p, "at", 2) == 0) {
                return val_native_func(NATIVE_AT);
            }
        }
        if (aid < self->heap.arrs_len && self->heap.arrs[aid].arguments_object != 0) {
            if (atom_id == (ATOM_SYM_BIT | SYM_ITERATOR)) {
                return val_native_func(NATIVE_ITER_VALUES);
            }
            return self->object_proto_obj != NO_PROTO
                       ? vm_get_prop_with_recv(self, val_obj(self->object_proto_obj), recv_v, atom_id,
                                               scratch_base)
                       : JS_UNDEFINED;
        }
        JsVal inherited = vm_prototype_of(self, obj_v);
        if (inherited != JS_NULL) {
            return vm_get_prop_with_recv(self, inherited, recv_v, atom_id, scratch_base);
        }
        return JS_UNDEFINED;
    }
    if (val_is_str(obj_v)) {
        const uint8_t *kp = NULL;
        uint32_t kl = 0;
        heap_resolve_atom(&self->heap, m, atom_id, &kp, &kl);
        if (kl == 6 && kp != NULL && memcmp(kp, STR("length").ptr, 6) == 0) {
            return val_u32(vm_text_units(self, obj_v));
        }
        if (kp != NULL) {
            uint32_t idx = array_index(kp, kl);
            if (idx != UTF_END) {
                return vm_unit_string(self, vm_text_at(self, obj_v, idx, false));
            }
            if (self->string_proto_obj == NO_PROTO) {
                return string_builtin(kp, kl);
            }
        }
        if (self->string_proto_obj != NO_PROTO) {
            return vm_get_prop_with_recv(self, val_obj(self->string_proto_obj), recv_v, atom_id, scratch_base);
        }
        return JS_UNDEFINED;
    }
    if (val_is_num(obj_v) && self->number_proto_obj != NO_PROTO) {
        return vm_get_prop_with_recv(self, val_obj(self->number_proto_obj), recv_v, atom_id, scratch_base);
    }
    if ((obj_v == JS_TRUE || obj_v == JS_FALSE) && self->boolean_proto_obj != NO_PROTO) {
        return vm_get_prop_with_recv(self, val_obj(self->boolean_proto_obj), recv_v, atom_id, scratch_base);
    }
    if (val_is_typed(obj_v)) {
        JsTypedArray *t = &self->heap.typeds[val_as_u32(obj_v)];
        const uint8_t *p = NULL;
        uint32_t l = 0;
        heap_resolve_atom(&self->heap, m, atom_id, &p, &l);
        if (typed_elements(t->kind) && p != NULL) {
            uint32_t index = array_index(p, l);
            if (index != UTF_END) {
                return heap_typed_get(&self->heap, val_as_u32(obj_v), index);
            }
            if (vm_invalid_typed_index(self, atom_id)) {
                return JS_UNDEFINED;
            }
        }
        if (self->typed_proto_obj != NO_PROTO) {
            uint32_t parent =
                t->props_or_next == NO_PROTO ? vm_typed_prototype(self, t->kind) : t->props_or_next;
            if (parent == NO_PROTO) {
                return JS_UNDEFINED;
            }
            return vm_get_prop_with_recv(self, val_obj(parent), recv_v, atom_id, scratch_base);
        }
        if (l == 6 && p != NULL && memcmp(p, STR("length").ptr, 6) == 0) {
            return val_i32((int32_t)t->len);
        }
        if (l == 10 && p != NULL && memcmp(p, STR("byteLength").ptr, 10) == 0) {
            return val_i32((int32_t)t->byte_len);
        }
        if (l == 10 && p != NULL && memcmp(p, STR("byteOffset").ptr, 10) == 0) {
            return val_u32((t->flags & VIEW_INVALID) != 0 ? 0 : t->byte_offset);
        }
        if (l == 6 && p != NULL && memcmp(p, STR("buffer").ptr, 6) == 0) {
            if (typed_buffer_kind(t->kind)) {
                return JS_UNDEFINED;
            }
            uint32_t buffer = heap_typed_buffer(&self->heap, val_as_u32(obj_v));
            return buffer == FREE_NONE ? JS_UNDEFINED : val_typed(buffer);
        }
        if (l == 17 && p != NULL && memcmp(p, STR("BYTES_PER_ELEMENT").ptr, 17) == 0) {
            return val_i32((int32_t)heap_typed_elem_size(t->kind));
        }
        if (typed_elements(t->kind) && l == 2 && memcmp(p, "at", 2) == 0) {
            return val_native_func(NATIVE_AT);
        }
        uint32_t proto = t->props_or_next;
        if (proto != NO_PROTO) {
            return vm_get_prop_with_recv(self, val_obj(proto), recv_v, atom_id, scratch_base);
        }
    }
    if (val_is_promise(obj_v)) {
        uint32_t props = vm_property_object(self, obj_v, false);
        if (props == NO_PROTO) {
            props = self->promise_proto_obj;
        }
        if (props != NO_PROTO) {
            return vm_get_prop_with_recv(self, val_obj(props), recv_v, atom_id, scratch_base);
        }
    }
    return JS_UNDEFINED;
}

// Property writes on globalThis also update var/function bindings. A
// top-level lexical binding is independent of the same-named property.
XJS_LOCAL void vm_sync_global_property(VmIsolate *self, uint32_t oid, uint32_t atom, JsVal value) {
    if (oid != self->global_obj || (atom & (ATOM_LOCAL_BIT | ATOM_SYM_BIT)) != 0) {
        return;
    }
    int32_t idx = module_find_global((SharedModule *)self->mod, atom);
    if (idx >= 0 && (uint32_t)idx < self->globals_len && self->global_flags[idx] <= BIND_VAR) {
        self->globals[idx] = value;
    }
}

// A host can define global data before the script allocates a binding.
// Populate the same slot that later writes, redefinitions and deletes
// maintain. An accessor or inherited property must be resolved each time.
static JsVal vm_read_global_property(VmIsolate *self, uint32_t idx, uint32_t atom, uint32_t scratch) {
    uint32_t oid = self->global_obj;
    JsObject *o = &self->heap.objs[oid];
    if (o->special_kind == OBJ_KIND_NORMAL && vm_can_read_slot(self, oid, atom, NULL)) {
        int32_t slot = heap_shape_lookup(&self->heap, o->shape_id, atom);
        if (slot >= 0) {
            JsVal value = heap_obj_read_slot(o, (uint16_t)slot);
            self->globals[idx] = value;
            return value;
        }
    }
    return vm_get_prop_full(self, val_obj(oid), atom, scratch);
}

XJS_LOCAL void vm_set_prop_full(VmIsolate *self, JsVal obj_v, uint32_t atom_id, JsVal vv, uint32_t scratch_base,
                                bool strict) {
    vm_set_prop_with_recv(self, obj_v, obj_v, atom_id, vv, scratch_base, strict);
}

static void vm_set_prop_with_recv(VmIsolate *self, JsVal obj_v, JsVal recv_v, uint32_t atom_id, JsVal vv,
                                  uint32_t scratch_base, bool strict) {
    if (obj_v == JS_NULL || obj_v == JS_UNDEFINED ||
        (strict && (val_is_num(obj_v) || val_is_str(obj_v) || val_is_bigint(obj_v) || val_is_symbol(obj_v) ||
                    obj_v == JS_TRUE || obj_v == JS_FALSE))) {
        vm_throw_type_error(self, STR("Cannot write property"));
        return;
    }
    const SharedModule *m = self->mod;
    if (val_is_obj(obj_v)) {
        uint32_t oid = val_as_u32(obj_v);
        if (oid >= self->heap.objs_len) {
            return;
        }
        JsObject *recv = &self->heap.objs[oid];
        // Host exotic object `set` trap
        if (xjs_runtime_only() == 0 && recv->special_kind == OBJ_KIND_EXOTIC && recv->native_class_id != 0) {
            uint16_t hidx = recv->native_class_id - 1;
            if (hidx < self->heap.host_class_count && self->heap.host_classes[hidx].exotic != NULL) {
                HostClassEntry *hc = &self->heap.host_classes[hidx];
                const HostExoticOps *ex = hc->exotic;
                JsVal kv = vm_key_atom_to_val(self, atom_id);
                if (ex->exotic_set_ext != NULL) {
                    int sr = ex->exotic_set_ext(self->host_vm, hc->opaque, obj_v, kv, vv, recv_v, strict);
                    if (self->has_exception) return;
                    if (sr >= 0) {
                        if (sr == 0 && strict) vm_throw_type_error(self, STR("Property is read-only"));
                        return;
                    }
                } else if (ex->exotic_set != NULL) {
                    if (ex->exotic_set(self->host_vm, hc->opaque, obj_v, kv, vv)) {
                        return;
                    }
                }
            }
        }
        if (vm_is_proxy(self, obj_v)) {
            if (!vm_proxy_set(self, obj_v, atom_id, vv, recv_v) && strict && !self->has_exception) {
                vm_throw_type_error(self, STR("Proxy set rejected"));
            }
            return;
        }
        if (recv->aux != NULL && (val_is_typed(recv->aux->aux_val2) || val_is_arr(recv->aux->aux_val2)) &&
            vm_stores_parent(recv->special_kind)) {
            if (!vm_reflect_set(self, obj_v, atom_id, vv, recv_v) && strict && !self->has_exception) {
                vm_throw_type_error(self, STR("Cannot write property"));
            }
            return;
        }
        // Accessors can remain writable after Object.freeze. A data
        // descriptor on the prototype can also block an own write.
        uint32_t cur = oid;
        uint32_t guard = 0;
        bool own = false;
        while (cur != NO_PROTO && cur < self->heap.objs_len && guard < 32) {
            JsObject *o = &self->heap.objs[cur];
            bool deleted = false;
            if (cur != oid && xjs_runtime_only() == 0 && o->special_kind == OBJ_KIND_EXOTIC &&
                o->native_class_id != 0) {
                uint16_t hidx = o->native_class_id - 1;
                if (hidx < self->heap.host_class_count && self->heap.host_classes[hidx].exotic != NULL) {
                    HostClassEntry *hc = &self->heap.host_classes[hidx];
                    const HostExoticOps *ex = hc->exotic;
                    JsVal kv = vm_key_atom_to_val(self, atom_id);
                    if (ex->exotic_set_ext != NULL) {
                        int sr =
                            ex->exotic_set_ext(self->host_vm, hc->opaque, val_obj(cur), kv, vv, recv_v, strict);
                        if (self->has_exception) return;
                        if (sr >= 0) {
                            if (sr == 0 && strict) vm_throw_type_error(self, STR("Property is read-only"));
                            return;
                        }
                    }
                }
            }
            if (o->special_kind == OBJ_KIND_BOXED_STRING &&
                vm_string_index(self, val_obj(cur), atom_id) != UTF_END) {
                if (strict) {
                    vm_throw_type_error(self, STR("String index is read-only"));
                }
                return;
            }
            if (cur != oid && vm_is_proxy(self, val_obj(cur))) {
                if (!vm_proxy_set(self, val_obj(cur), atom_id, vv, recv_v) && strict && !self->has_exception) {
                    vm_throw_type_error(self, STR("Proxy set rejected"));
                }
                return;
            }
            if (o->aux != NULL) {
                JsPropDesc *d = heap_obj_find_desc(&self->heap, cur, atom_id);
                if (d) {
                    deleted = (d->flags & PROP_DELETED) != 0;
                    if (!deleted && (d->flags & PROP_ACCESSOR) != 0) {
                        vm_call_setter(self, d->setter, recv_v, vv, scratch_base, strict);
                        return;
                    }
                    if (!deleted && (d->flags & PROP_WRITABLE) == 0) {
                        if (strict) {
                            vm_throw_type_error(self, STR("Property is read-only"));
                        }
                        return;
                    }
                }
            }
            if (!deleted && heap_shape_lookup(&self->heap, o->shape_id, atom_id) >= 0) {
                if (o->integrity == INTEGRITY_FROZEN) {
                    if (strict) {
                        vm_throw_type_error(self, STR("Property is frozen"));
                    }
                    return;
                }
                own = cur == oid;
                break;
            }
            if (o->aux != NULL && o->aux->null_proto != 0) {
                break;
            }
            cur = (o->proto_obj == NO_PROTO && cur != self->object_proto_obj) ? self->object_proto_obj
                                                                              : o->proto_obj;
            guard += 1;
        }
        if (!own && recv->integrity != INTEGRITY_OPEN) {
            if (strict) {
                vm_throw_type_error(self, STR("Object is not extensible"));
            }
            return;
        }
        heap_obj_set_prop_direct(&self->heap, oid, atom_id, vv);
        vm_sync_global_property(self, oid, atom_id, vv);
        return;
    }
    if (val_is_arr(obj_v)) {
        uint32_t aid = val_as_u32(obj_v);
        if (aid < self->heap.arrs_len) {
            if ((atom_id & ATOM_SYM_BIT) == 0) {
                const uint8_t *key = NULL;
                uint32_t size = 0;
                heap_resolve_atom(&self->heap, m, atom_id, &key, &size);
                uint32_t idx = array_index(key, size);
                if (idx != UTF_END) {
                    vm_write_element(self, aid, atom_id, idx, vv, strict);
                    return;
                }
                if (size == 6 && memcmp(key, "length", 6) == 0) {
                    if ((self->heap.arrs[aid].fixed_length != 0 || !vm_set_array_length(self, aid, vv)) &&
                        strict && !self->has_exception) {
                        vm_throw_type_error(self, STR("Cannot set array length"));
                    }
                    return;
                }
            }
            if (self->heap.arrs[aid].prop_obj == NO_PROTO) {
                self->heap.arrs[aid].prop_obj = heap_new_object_with_proto(&self->heap, NO_PROTO);
            }
            vm_set_prop_with_recv(self, val_obj(self->heap.arrs[aid].prop_obj), recv_v, atom_id, vv,
                                  scratch_base, strict);
        }
        return;
    }
    if (val_is_typed(obj_v) && typed_elements(self->heap.typeds[val_as_u32(obj_v)].kind)) {
        uint32_t index = vm_index_atom(self, atom_id);
        if (index != UTF_END || vm_invalid_typed_index(self, atom_id)) {
            if (!vm_typed_write(self, val_as_u32(obj_v), index, vv) && strict && !self->has_exception) {
                vm_throw_type_error(self, STR("Immutable typed array"));
            }
            return;
        }
    }
    if (val_is_promise(obj_v) || val_is_typed(obj_v)) {
        uint32_t po = vm_property_object(self, obj_v, true);
        if (!self->heap.mem.oom) {
            vm_set_prop_with_recv(self, val_obj(po), recv_v, atom_id, vv, scratch_base, strict);
        }
        return;
    }
    if (val_is_func(obj_v)) {
        uint32_t po = vm_function_props(self, obj_v, atom_id, true);
        if (po != NO_PROTO) {
            vm_set_prop_with_recv(self, val_obj(po), recv_v, atom_id, vv, scratch_base, strict);
        }
    }
}

// Private access deliberately looks only at the receiver's own slots.
// A proxy or an inheritor cannot borrow the target's private identity.
static JsVal vm_private_access(VmIsolate *self, uint8_t op, JsVal recv, uint32_t key, JsVal value,
                               uint32_t scratch) {
    bool init = op == OP_PRIV_INIT || op == OP_PRIV_GETTER || op == OP_PRIV_SETTER;
    uint32_t oid = vm_property_object(self, recv, init);
    if (op == OP_PRIV_HAS && !vm_object_like(recv)) {
        vm_throw_type_error(self, STR("Private brand check requires an object"));
        return JS_UNDEFINED;
    }
    int32_t slot =
        oid < self->heap.objs_len ? heap_shape_lookup(&self->heap, self->heap.objs[oid].shape_id, key) : -1;
    if (op == OP_PRIV_HAS) {
        return val_bool(slot >= 0);
    }
    if (oid >= self->heap.objs_len || (!init && slot < 0)) {
        vm_throw_type_error(self, STR("Receiver has no matching private member"));
        return JS_UNDEFINED;
    }
    if (op == OP_PRIV_GETTER || op == OP_PRIV_SETTER) {
        bool setter = op == OP_PRIV_SETTER;
        {
            JsPropDesc *d = heap_obj_find_desc(&self->heap, oid, key);
            if (d) {
                if ((setter ? d->setter : d->getter) != JS_UNDEFINED) {
                    vm_throw_type_error(self, STR("Duplicate private accessor"));
                    return JS_UNDEFINED;
                }
            }
        }
        heap_obj_define_accessor(&self->heap, oid, key, setter, value, true);
        return JS_UNDEFINED;
    }
    if (op == OP_PRIV_INIT) {
        if (slot >= 0) {
            vm_throw_type_error(self, STR("Duplicate private member"));
            return JS_UNDEFINED;
        }
        // Sealing and freezing only affect ordinary properties.
        ShapeSlot resolved = heap_shape_transition(&self->heap, self->heap.objs[oid].shape_id, key);
        uint32_t shape = resolved.shape;
        uint16_t index = resolved.slot;
        if (!self->heap.mem.oom) {
            self->heap.objs[oid].shape_id = shape;
            heap_obj_write_slot(&self->heap, &self->heap.objs[oid], index, value);
        }
        return JS_UNDEFINED;
    }
    {
        JsPropDesc *d = heap_obj_find_desc(&self->heap, oid, key);
        if (d) {
            if ((d->flags & PROP_ACCESSOR) != 0) {
                JsVal fn_v = op == OP_PRIV_READ ? d->getter : d->setter;
                if (val_is_func(fn_v)) {
                    JsVal arg = value;
                    return vm_call_value_at(self, fn_v, recv, &arg, op == OP_PRIV_READ ? 0 : 1, scratch,
                                            JS_UNDEFINED);
                }
                vm_throw_type_error(self, STR("Missing private accessor"));
                return JS_UNDEFINED;
            }
        }
    }
    if (op == OP_PRIV_READ) {
        return heap_obj_read_slot(&self->heap.objs[oid], (uint16_t)slot);
    }
    if ((key & PRIVATE_METHOD_BIT) != 0) {
        vm_throw_type_error(self, STR("Private method is read-only"));
    } else {
        heap_obj_write_slot(&self->heap, &self->heap.objs[oid], (uint16_t)slot, value);
    }
    return JS_UNDEFINED;
}

// Fields use DefineOwnProperty. Inherited setters must not run, and
// an own configurable accessor becomes a normal data property.
static void vm_define_class_field(VmIsolate *self, JsVal recv, uint32_t atom, JsVal value) {
    if (val_is_obj(recv) && !self->heap.mem.oom) {
        uint32_t receiver_id = val_as_u32(recv);
        if (receiver_id >= self->heap.objs_len) {
            vm_throw_type_error(self, STR("Cannot define class field"));
            return;
        }
        JsObject *o = &self->heap.objs[receiver_id];
        if (o->aux == NULL && o->special_kind == OBJ_KIND_NORMAL && o->integrity == INTEGRITY_OPEN &&
            o->hidden_slots == 0) {
            uint32_t id = heap_lookup_edge(&self->heap, o->shape_id, atom);
            if (id != 0) {
                // A transition exists only if the key is absent. This is
                // a definition, so inherited setters do not participate.
                o->shape_id = id;
                heap_obj_write_slot(&self->heap, o, self->heap.shapes[id].prop_count - 1, value);
                return;
            }
        }
    }
    if (val_is_arr(recv) || val_is_typed(recv) || vm_is_proxy(self, recv)) {
        uint64_t v[6] = {0};
        v[0] = JS_TRUE;
        v[1] = JS_TRUE;
        v[2] = value;
        v[3] = JS_TRUE;
        v[4] = JS_UNDEFINED;
        v[5] = JS_UNDEFINED;
        vm_define_fields(self, recv, atom, 15, v, false);
        return;
    }
    uint32_t oid = vm_property_object(self, recv, true);
    if (oid >= self->heap.objs_len || self->heap.objs[oid].integrity >= INTEGRITY_SEALED ||
        (self->heap.objs[oid].integrity != INTEGRITY_OPEN && !heap_obj_has_own_prop(&self->heap, oid, atom))) {
        vm_throw_type_error(self, STR("Cannot define class field"));
        return;
    }
    if (self->heap.objs[oid].aux != NULL) {
        JsPropDesc *d = heap_obj_find_desc(&self->heap, oid, atom);
        if (d) {
            if ((d->flags & (PROP_CONFIGURABLE | PROP_DELETED)) == 0) {
                vm_throw_type_error(self, STR("Cannot redefine property"));
                return;
            }
            d->flags = PROP_DEFAULT;
            d->getter = JS_UNDEFINED;
            d->setter = JS_UNDEFINED;
        }
    }
    heap_obj_set_prop_direct(&self->heap, oid, atom, value);
    if (self->heap.objs[oid].hidden_slots != 0) {
        int32_t slot = heap_shape_lookup(&self->heap, self->heap.objs[oid].shape_id, atom);
        self->heap.objs[oid].hidden_slots &= ~hidden_slot_bit(slot);
    }
}

// Object literals often repeat (load value, load key, define). Only
// follow existing shape edges. A duplicate key, computed expression or
// unusual receiver falls back before any part of that field executes.
XJS_IRAM_ATTR static uint32_t vm_literal_fields(VmIsolate *self, uint32_t pc, uint32_t proto,
                                                uint32_t cur_closure, uint8_t dst, JsVal *regs) {
    JsVal recv = regs[dst];
    if (!val_is_obj(recv) || val_as_u32(recv) >= self->heap.objs_len) {
        return pc;
    }
    JsObject *o = &self->heap.objs[val_as_u32(recv)];
    if (o->aux != NULL || o->special_kind != OBJ_KIND_NORMAL || o->integrity != INTEGRITY_OPEN ||
        o->hidden_slots != 0) {
        return pc;
    }
    const SharedModule *m = self->mod;
    XjbImage *image = XJS_LIKELY(m->proto_images_len == 0) ? NULL : module_image_at(m, proto);
    const uint32_t *code = image != NULL ? image->code : m->code;
    uint32_t end = m->protos[proto].code_off + m->protos[proto].code_len;
    while (pc + 2 < end) {
        uint32_t load = code[pc];
        uint32_t key = code[pc + 1];
        uint32_t def = code[pc + 2];
        uint8_t v = dec_a(load);
        uint8_t k = dec_a(key);
        if (dec_op(key) != OP_LOADK || dec_op(def) != OP_DEF_FIELD || dec_a(def) != dst || dec_b(def) != v ||
            dec_c(def) != k || v == k || v == dst || k == dst) {
            break;
        }
        JsVal value = JS_UNDEFINED;
        uint8_t lop = dec_op(load);
        if (lop == OP_MOV) {
            value = regs[dec_b(load)];
        } else if (lop == OP_LOAD_PRIM) {
            value = VAL_TAG_PRIM | (uint64_t)dec_b(load);
        } else if (lop == OP_LOADI) {
            value = val_i32(dec_sbx(load));
        } else if (lop == OP_LOADK) {
            value = XJS_LIKELY(image == NULL) ? m->consts[load >> 16] : image_constant(image, load >> 16);
            if (XJS_UNLIKELY(val_is_func(value))) {
                break;
            }
        } else if (lop == OP_GET_UPVAL) {
            if (XJS_UNLIKELY(cur_closure == NO_CLOSURE)) {
                break;
            }
            value = vm_read_capture(self, cur_closure, dec_b(load));
        } else if (lop == OP_GET_GLOBAL || lop == OP_GET_GLOBAL_SAFE) {
            uint16_t gidx = dec_bx(load);
            if (XJS_UNLIKELY(image != NULL)) {
                gidx = image->globals[gidx];
            }
            uint8_t gflags = self->global_flags[gidx];
            JsVal gv = self->globals[gidx];
            if (XJS_UNLIKELY((gflags & BIND_PENDING) != 0 || (gv == JS_UNDEFINED && gflags <= BIND_VAR))) {
                break;
            }
            value = gv;
        } else {
            break;
        }
        JsVal name = XJS_LIKELY(image == NULL) ? m->consts[key >> 16] : image_constant(image, key >> 16);
        if (!val_is_str(name) || (val_as_u32(name) & STR_SHARED_BIT) == 0) {
            break;
        }
        uint32_t atom = val_as_u32(name) & ~STR_SHARED_BIT;
        uint32_t next = o->shape_id + 1;
        if (next >= self->heap.shapes_len || self->heap.shapes[next].parent_id != o->shape_id ||
            self->heap.shapes[next].atom_id != atom) {
            next = heap_lookup_edge(&self->heap, o->shape_id, atom);
            if (next == 0) {
                break;
            }
        }
        regs[v] = value;
        regs[k] = name;
        o->shape_id = next;
        uint16_t slot = self->heap.shapes[next].prop_count - 1;
        if (slot < OBJ_INLINE_SLOTS) {
            o->inline_slots[slot] = value;
        } else if (!heap_obj_write_slot(&self->heap, o, slot, value)) {
            pc += 3;
            break;
        }
        pc += 3;
        if (self->heap.mem.oom) {
            break;
        }
    }
    return pc;
}

// CopyDataProperties snapshots keys first. A getter may change the
// enumerability or existence of any subsequent property.
static void vm_copy_data_properties(VmIsolate *self, JsVal dst, JsVal src, JsVal excluded) {
    if (!val_is_obj(dst) ||
        (!val_is_str(src) && !val_is_obj(src) && !val_is_arr(src) && !val_is_typed(src) && !val_is_func(src))) {
        return;
    }
    if (excluded == JS_UNDEFINED && val_is_obj(src) && self->heap.objs[val_as_u32(src)].aux == NULL &&
        self->heap.objs[val_as_u32(dst)].aux == NULL && self->heap.objs[val_as_u32(dst)].hidden_slots == 0) {
        heap_obj_spread_from(&self->heap, self->mod, val_as_u32(dst), val_as_u32(src));
        return;
    }
    JsVal keys = vm_own_property_names(self, src, val_is_str(src) ? NATIVE_OBJECT_NAMES : NATIVE_OWN_KEYS);
    if (!val_is_arr(keys) || self->heap.mem.oom || self->has_exception) {
        return;
    }
    heap_pin_val(&self->heap, keys);
    uint64_t saved_keys = keys;
    uint32_t list = val_as_u32(keys);
    uint32_t count = self->heap.arrs[list].len;
    uint32_t n = val_is_arr(excluded) ? self->heap.arrs[val_as_u32(excluded)].len : 0;
    for (uint32_t i = 0; i < count && !self->heap.mem.oom; i++) {
        JsVal key = array_get(&self->heap.arrs[list], i);
        uint32_t j = 0;
        while (j < n && !vm_val_equals(self, key, array_get(&self->heap.arrs[val_as_u32(excluded)], j))) {
            j += 1;
        }
        if (j < n) {
            continue;
        }
        uint32_t atom = vm_val_to_key_atom(self, key);
        if (val_is_str(src)) {
            if (vm_index_atom(self, atom) == UTF_END) {
                continue;
            }
        } else {
            JsPropDesc attr = {.flags = 7};
            JsVal data = JS_UNDEFINED;
            bool exists =
                vm_read_own_descriptor(self, src, vm_property_object(self, src, false), atom, &attr, &data);
            if (self->has_exception || self->heap.mem.oom) {
                heap_unpin_val(&self->heap, saved_keys);
                return;
            }
            if (!exists || (attr.flags & PROP_ENUMERABLE) == 0) {
                continue;
            }
        }
        JsVal v = vm_get_prop_full(self, src, atom, self->reg_sp + 8);
        if (self->has_exception || self->heap.mem.oom) {
            heap_unpin_val(&self->heap, saved_keys);
            return;
        }
        vm_define_class_field(self, dst, atom, v);
        if (self->has_exception) {
            heap_unpin_val(&self->heap, saved_keys);
            return;
        }
    }
    heap_unpin_val(&self->heap, saved_keys);
}

XJS_LOCAL void vm_append_own_keys(VmIsolate *self, uint32_t out_id, uint32_t oid, bool non_enum,
                                  uint8_t symbols) {
    if (oid < self->heap.objs_len && symbols != 2 &&
        self->heap.objs[oid].special_kind == OBJ_KIND_BOXED_STRING && self->heap.objs[oid].aux != NULL) {
        vm_index_keys(self, out_id, self->heap.objs[oid].aux->aux_val0, false);
    }
    OwnKeys keys = {0};
    heap_own_keys(&self->heap, self->mod, oid, non_enum, symbols, &keys);
    for (uint32_t i = 0; i < keys.count && !self->heap.mem.oom; i++) {
        uint32_t atom = self->heap.shapes[keys.ids[i]].atom_id;
        if (!non_enum && self->heap.objs[oid].special_kind == OBJ_KIND_NAMESPACE) {
            JsPropDesc attr = {.flags = 7};
            JsVal data = JS_UNDEFINED;
            heap_pin_val(&self->heap, val_arr(out_id));
            vm_read_own_descriptor(self, val_obj(oid), oid, atom, &attr, &data);
            heap_unpin_val(&self->heap, val_arr(out_id));
            if (self->has_exception) {
                own_keys_release(&keys, &self->heap.mem);
                return;
            }
        }
        heap_arr_push(&self->heap, out_id, vm_key_atom_to_val(self, atom));
    }
    own_keys_release(&keys, &self->heap.mem);
}

static bool vm_delete_array_prop(VmIsolate *self, uint32_t aid, uint32_t atom) {
    if ((atom & ATOM_SYM_BIT) == 0) {
        const uint8_t *key = NULL;
        uint32_t size = 0;
        heap_resolve_atom(&self->heap, self->mod, atom, &key, &size);
        if (size == 6 && memcmp(key, "length", 6) == 0) {
            return false;
        }
        uint32_t idx = array_index(key, size);
        if (idx != UTF_END) {
            if (array_has(&self->heap.arrs[aid], idx)) {
                uint32_t oid = self->heap.arrs[aid].prop_obj;
                if (oid < self->heap.objs_len && self->heap.objs[oid].integrity >= INTEGRITY_SEALED) {
                    return false;
                }
                {
                    JsPropDesc *d = heap_obj_find_desc(&self->heap, self->heap.arrs[aid].prop_obj, atom);
                    if (d) {
                        if ((d->flags & PROP_CONFIGURABLE) == 0) {
                            return false;
                        }
                        d->flags = PROP_DEFAULT;
                        d->getter = JS_UNDEFINED;
                        d->setter = JS_UNDEFINED;
                    }
                }
                heap_arr_set(&self->heap, aid, idx, JS_HOLE_V);
            }
            return true;
        }
    }
    uint32_t props = self->heap.arrs[aid].prop_obj;
    return props == NO_PROTO || heap_obj_delete_prop(&self->heap, props, atom);
}

XJS_LOCAL bool vm_has_own(VmIsolate *self, JsVal obj, JsVal key) {
    uint32_t ka = vm_property_key(self, key, NULL);
    if (self->has_exception || self->heap.mem.oom) {
        return false;
    }
    if (vm_module_namespace(self, obj)) {
        JsPropDesc attr = {.flags = 7};
        JsVal data = JS_UNDEFINED;
        return vm_read_own_descriptor(self, obj, val_as_u32(obj), ka, &attr, &data);
    }
    if (vm_is_proxy(self, obj)) {
        JsPropDesc attr = {.flags = 7};
        JsVal data = JS_UNDEFINED;
        return vm_proxy_descriptor(self, obj, ka, &attr, &data);
    }
    if (val_is_arr(obj) || val_is_typed(obj) || val_is_str(obj)) {
        if ((ka & ATOM_SYM_BIT) != 0) {
            return heap_obj_has_own_prop(&self->heap, vm_property_object(self, obj, false), ka);
        }
        const uint8_t *p = NULL;
        uint32_t n = 0;
        heap_resolve_atom(&self->heap, self->mod, ka, &p, &n);
        if (!val_is_typed(obj) && n == 6 && memcmp(p, "length", 6) == 0) {
            return true;
        }
        uint32_t idx = array_index(p, n);
        if (val_is_arr(obj)) {
            uint32_t id = val_as_u32(obj);
            if (idx != UTF_END) {
                return array_has(&self->heap.arrs[id], idx);
            }
            return heap_obj_has_own_prop(&self->heap, self->heap.arrs[id].prop_obj, ka);
        }
        if (val_is_typed(obj)) {
            if (idx != UTF_END && typed_elements(self->heap.typeds[val_as_u32(obj)].kind)) {
                return idx < self->heap.typeds[val_as_u32(obj)].len;
            }
            return heap_obj_has_own_prop(&self->heap, vm_property_object(self, obj, false), ka);
        }
        return idx < vm_text_units(self, obj);
    }
    if (val_is_obj(obj)) {
        uint32_t oid = val_as_u32(obj);
        if (vm_string_index(self, obj, ka) != UTF_END) {
            return true;
        }
        if (heap_obj_has_own_prop(&self->heap, oid, ka)) {
            return true;
        }
        if (xjs_runtime_only() == 0 && oid < self->heap.objs_len &&
            self->heap.objs[oid].special_kind == OBJ_KIND_EXOTIC && self->heap.objs[oid].native_class_id != 0) {
            uint16_t hidx = self->heap.objs[oid].native_class_id - 1;
            if (hidx < self->heap.host_class_count && self->heap.host_classes[hidx].exotic != NULL) {
                HostClassEntry *hc = &self->heap.host_classes[hidx];
                const HostExoticOps *ex = hc->exotic;
                JsVal kv = vm_key_atom_to_val(self, ka);
                if (ex->exotic_desc != NULL) {
                    int dr = ex->exotic_desc(self->host_vm, hc->opaque, obj, kv, NULL, NULL, NULL, NULL);
                    if (self->has_exception) {
                        return false;
                    }
                    if (dr > 0) {
                        return true;
                    }
                } else if (ex->exotic_has != NULL) {
                    int32_t hr = ex->exotic_has(self->host_vm, hc->opaque, obj, kv);
                    if (hr >= 0) {
                        return hr != 0;
                    }
                }
            }
        }
        return false;
    }
    if (val_is_promise(obj)) {
        uint32_t props = vm_property_object(self, obj, false);
        return props != NO_PROTO && heap_obj_has_own_prop(&self->heap, props, ka);
    }
    if (val_is_func(obj)) {
        return heap_obj_has_own_prop(&self->heap, vm_function_props(self, obj, ka, false), ka);
    }
    return false;
}

XJS_LOCAL void vm_index_keys(VmIsolate *self, uint32_t out_id, JsVal obj_v, bool non_enum) {
    uint32_t n = 0;
    if (val_is_str(obj_v)) {
        const uint8_t *p = NULL;
        uint32_t bytes = 0;
        vm_get_str_slice(self, obj_v, &p, &bytes);
        n = utf16_length(p, bytes);
    } else if (val_is_typed(obj_v)) {
        if (!typed_elements(self->heap.typeds[val_as_u32(obj_v)].kind)) {
            return;
        }
        n = self->heap.typeds[val_as_u32(obj_v)].len;
    } else {
        n = self->heap.arrs[val_as_u32(obj_v)].len;
    }
    char nb[16] = {0};
    bool sparse = val_is_arr(obj_v) && self->heap.arrs[val_as_u32(obj_v)].sparse != 0;
    if (sparse) {
        n = (uint32_t)self->heap.arrs[val_as_u32(obj_v)].data[0];
    }
    for (uint32_t j = 0; j < n && !self->heap.mem.oom; j++) {
        uint32_t i = sparse ? (uint32_t)self->heap.arrs[val_as_u32(obj_v)].data[2 * j + 1] : j;
        if (!sparse && val_is_arr(obj_v) && !array_has(&self->heap.arrs[val_as_u32(obj_v)], i)) {
            continue;
        }
        if (!non_enum && val_is_arr(obj_v) && self->heap.arrs[val_as_u32(obj_v)].indexed_props != 0) {
            uint32_t obj = self->heap.arrs[val_as_u32(obj_v)].prop_obj;
            {
                JsPropDesc *d = heap_obj_find_desc(&self->heap, obj, vm_val_to_key_atom(self, val_u32(i)));
                if (d) {
                    if ((d->flags & PROP_ENUMERABLE) == 0) {
                        continue;
                    }
                }
            }
        }
        uint32_t tmp_i = i;
        uint32_t ri = 15u;
        nb[ri] = '\0';
        do {
            nb[--ri] = (char)('0' + (tmp_i % 10u));
            tmp_i /= 10u;
        } while (tmp_i != 0);
        heap_arr_push(&self->heap, out_id,
                      val_local_str(heap_new_local_str(&self->heap, (const uint8_t *)&nb[ri], 15u - ri)));
    }
}

static bool vm_obj_proto_has_no_enum(const VmIsolate *self) {
    if (!self->stdlib_fast_ready || self->object_proto_obj >= self->heap.objs_len) {
        return false;
    }
    const JsObject *op = &self->heap.objs[self->object_proto_obj];
    if (op->shape_id != self->stdlib_obj_proto_shape || op->special_kind != OBJ_KIND_NORMAL ||
        op->aux == NULL || op->aux->null_proto == 0 || op->shape_id >= self->heap.shapes_len) {
        return false;
    }
    uint32_t covered = (uint32_t)__builtin_popcount((unsigned)op->hidden_slots);
    for (uint32_t i = 0; i < op->aux->descs_len; i++) {
        if ((op->aux->descs[i].flags & (PROP_DELETED | PROP_ENUMERABLE)) == PROP_ENUMERABLE) {
            return false;
        }
        covered += 1u;
    }
    return covered == (uint32_t)self->heap.shapes[op->shape_id].prop_count;
}

static JsVal vm_collect_keys(VmIsolate *self, JsVal obj_v, bool inherited) {
    if (vm_is_proxy(self, obj_v)) {
        return vm_filtered_proxy_keys(self, obj_v, false, 0);
    }
    bool obj_proto_empty = inherited && vm_obj_proto_has_no_enum(self);
    if (val_is_obj(obj_v)) {
        uint32_t oid = val_as_u32(obj_v);
        if (oid < self->heap.objs_len) {
            const JsObject *o = &self->heap.objs[oid];
            if (o->aux == NULL && o->hidden_slots == 0 && o->special_kind == OBJ_KIND_NORMAL &&
                (!inherited || o->proto_obj == NO_PROTO ||
                 (o->proto_obj == self->object_proto_obj && obj_proto_empty))) {
                if (o->shape_id == 0) {
                    return val_arr(heap_new_array(&self->heap, 0));
                }
                if (o->shape_id < self->heap.shapes_len) {
                    uint32_t count = (uint32_t)self->heap.shapes[o->shape_id].prop_count;
                    if (count <= 32u && (self->heap.shapes[o->shape_id].run_flags & SHAPE_SYMBOL) == 0) {
                        uint32_t atoms[32];
                        uint32_t pos = count;
                        uint32_t sh = o->shape_id;
                        bool fast_ok = true;
                        const SharedModule *m = self->mod;
                        while (sh != 0 && pos > 0) {
                            uint32_t atom = self->heap.shapes[sh].atom_id;
                            if ((atom & (ATOM_SYM_BIT | ATOM_PRIVATE_BIT)) != 0) {
                                fast_ok = false;
                                break;
                            }
                            uint8_t c0 = 0;
                            uint32_t alen = 0;
                            if ((atom & ATOM_LOCAL_BIT) == 0) {
                                if (m == NULL || atom >= m->atoms_len) {
                                    fast_ok = false;
                                    break;
                                }
                                alen = m->atoms[atom].len;
                                if (alen > 0) c0 = m->str_pool[m->atoms[atom].off];
                            } else {
                                uint32_t lid = atom & ~ATOM_LOCAL_BIT;
                                if (lid >= self->heap.latoms_len) {
                                    fast_ok = false;
                                    break;
                                }
                                alen = self->heap.latoms[lid].len;
                                if (alen > 0) c0 = self->heap.latom_pool[self->heap.latoms[lid].off];
                            }
                            if (alen > 0 && alen <= 10u && c0 >= (uint8_t)'0' && c0 <= (uint8_t)'9') {
                                fast_ok = false;
                                break;
                            }
                            atoms[--pos] = atom;
                            sh = self->heap.shapes[sh].parent_id;
                        }
                        if (fast_ok && sh == 0 && pos == 0) {
                            uint32_t out_id = heap_new_array(&self->heap, count);
                            if (self->heap.mem.oom) {
                                return JS_UNDEFINED;
                            }
                            if (self->heap.arrs[out_id].cap >= count) {
                                for (uint32_t i = 0; i < count; i++) {
                                    uint32_t atom = atoms[i];
                                    JsVal kv = (atom & ATOM_LOCAL_BIT) == 0
                                                   ? val_shared_str(atom)
                                                   : vm_key_atom_to_val(self, atom);
                                    self->heap.arrs[out_id].data[i] = kv;
                                    self->heap.arrs[out_id].len = i + 1u;
                                }
                                return val_arr(out_id);
                            }
                        }
                    }
                }
            }
        }
    }
    uint32_t out_id = heap_new_array(&self->heap, 8);
    if (val_is_arr(obj_v) || val_is_typed(obj_v) || val_is_str(obj_v)) {
        vm_index_keys(self, out_id, obj_v, false);
        if (val_is_arr(obj_v) || val_is_typed(obj_v)) {
            uint32_t extra = vm_property_object(self, obj_v, false);
            if (extra != NO_PROTO) {
                vm_append_own_keys(self, out_id, extra, false, 0);
            }
        }
        return val_arr(out_id);
    }
    if (val_is_promise(obj_v) || val_is_func(obj_v)) {
        uint32_t props = val_is_func(obj_v) ? vm_function_props(self, obj_v, FREE_NONE, false)
                                            : vm_property_object(self, obj_v, false);
        if (props == NO_PROTO) {
            return val_arr(out_id);
        }
        obj_v = val_obj(props);
    }
    if (!val_is_obj(obj_v)) {
        return val_arr(out_id);
    }
    uint32_t cur = val_as_u32(obj_v);
    uint32_t guard = 0;
    while (cur != NO_PROTO && cur < self->heap.objs_len && guard < 32) {
        if (cur == self->object_proto_obj && obj_proto_empty) {
            break;
        }
        const HostClassEntry *ex = vm_exotic_entry(self, val_obj(cur));
        if (ex != NULL && ex->exotic != NULL &&
            (ex->exotic->exotic_keys_ext != NULL || ex->exotic->exotic_keys != NULL)) {
            JsVal ek = ex->exotic->exotic_keys_ext != NULL
                           ? ex->exotic->exotic_keys_ext(self->host_vm, ex->opaque, val_obj(cur), true, 0)
                           : ex->exotic->exotic_keys(self->host_vm, ex->opaque, val_obj(cur));
            if (self->has_exception || self->heap.mem.oom) {
                return JS_UNDEFINED;
            }
            vm_append_unique_keys(self, out_id, ek);
            uint32_t exp_arr = heap_new_array(&self->heap, 4);
            vm_append_own_keys(self, exp_arr, cur, false, 0);
            vm_append_unique_keys(self, out_id, val_arr(exp_arr));
        } else {
            vm_append_own_keys(self, out_id, cur, false, 0);
        }
        if (!inherited) {
            break;
        }
        cur = self->heap.objs[cur].proto_obj;
        guard += 1;
    }
    return val_arr(out_id);
}

XJS_LOCAL JsVal vm_run(VmIsolate *self) {
    const SharedModule *m = self->mod;
    const FnProto *fp = &m->protos[m->entry_proto];
    uint32_t run_base = self->reg_sp == 0 ? 0u : self->reg_sp + 16u;
    if (run_base + (uint32_t)fp->max_regs + 16u >= self->reg_cap) {
        self->has_error = true;
        vm_finish_job(self);
        return JS_UNDEFINED;
    }
    JsVal *regs = self->regs;
    for (uint8_t k = 0; k < fp->max_regs; k++) {
        regs[run_base + (uint32_t)k] = JS_UNDEFINED;
    }
    uint32_t stop_d = self->frame_depth;
    uint32_t stop_try = self->try_depth;
    self->has_exception = false;
    self->exception_val = JS_UNDEFINED;
    JsVal top_this = self->global_obj != NO_PROTO ? val_obj(self->global_obj) : JS_UNDEFINED;
    bool module_entry = (fp->flags & FN_FLAG_MODULE) != 0;
    self->module_pending = false;
    JsVal result = vm_exec_loop(self, m->entry_proto, NO_CLOSURE, top_this, run_base, stop_d, stop_try,
                                fp->code_off, FREE_NONE);
    if (!module_entry) {
        uint64_t result2 = result;
        vm_finish_job(self);
        return result2;
    }
    if (!self->has_exception && !self->has_error && val_is_promise(result)) {
        // Keep the root evaluation alive even when only dependency jobs
        // remain. Bytecode-only execution has the same completion rules.
        uint32_t root = self->reg_sp;
        regs[root] = result;
        self->reg_sp = root + 1;
        bool drained = vm_drain_microtasks(self);
        self->reg_sp = root;
        if (drained) {
            JsPromise *p = &self->heap.promises[val_as_u32(result)];
            if (p->state == PROMISE_REJECTED) {
                self->has_exception = true;
                self->exception_val = p->result;
            } else if (p->state == PROMISE_PENDING) {
                self->module_pending = true;
            }
        }
    }
    vm_finish_job(self);
    return JS_UNDEFINED;
}

static JsVal vm_exec_loop(VmIsolate *self, uint32_t init_proto, uint32_t init_closure, JsVal init_this,
                          uint32_t init_base, uint32_t stop_depth, uint32_t stop_try_depth, uint32_t init_pc,
                          uint32_t cur_async_frame) {
    // Iterative bytecode calls can use more frames on desktop hosts. A
    // re-entry through a native or accessor still consumes the C stack.
    if (self->exec_depth >= VM_MAX_REENTRIES) {
        self->exception_val = vm_named_error(self, STR("RangeError"), STR("Maximum call stack size exceeded"));
        self->has_exception = true;
        return JS_UNDEFINED;
    }
    self->exec_depth++;
    uint32_t prev_reg_sp = self->reg_sp;
    uint32_t init_sp = init_base + (uint32_t)self->mod->protos[init_proto].max_regs + 8u;
    if (init_sp > self->reg_sp) {
        self->reg_sp = init_sp;
    }
    uint32_t previous = self->active_proto;
    uint32_t prev_pc = self->active_pc;
    self->active_proto = init_proto;
    self->active_pc = init_pc;
    JsVal res = vm_exec_loop_inner(self, init_proto, init_closure, init_this, init_base, stop_depth,
                                   stop_try_depth, init_pc, cur_async_frame);
    self->exec_depth--;
    self->active_proto = previous;
    self->active_pc = prev_pc;
    // Interrupts and OOM leave the dispatch loop directly. Discard only the
    // frames owned by this invocation, including resumed native calls.
    if (self->has_error || self->heap.mem.oom) {
        vm_close_upvals(self, init_base);
        self->frame_depth = stop_depth;
        self->try_depth = stop_try_depth;
    }
    self->reg_sp = prev_reg_sp;
    return res;
}

// Re-entering JS from an accessor or native call can append functions and
// move the main code buffer. An existing function keeps its image and numeric
// IC offset. An exception instead resumes in the frame selected by the handler.
static inline const uint32_t *vm_resume_code(VmIsolate *self, uint32_t proto, const XjbImage *image) {
    self->active_proto = proto;
    return image ? image->code : self->mod->code;
}

XJS_NOINLINE static JsVal vm_exec_new_class(VmIsolate *self, const SharedModule *m, uint32_t ins, JsVal *R) {
    JsVal ctor_v = R[ins >> 16 & 0xFFu];
    uint8_t sup_r = (uint8_t)(ins >> 24 & 0xFFu);
    uint32_t parent_cid = NO_CLASS;
    uint32_t extra_parent_proto = NO_PROTO;
    if (sup_r != 0xFF) {
        JsVal sv = R[sup_r];
        if (val_is_class(sv)) {
            parent_cid = val_as_u32(sv) & ~FUNC_CLASS_BIT;
        } else if (val_is_func(sv)) {
            uint32_t po = heap_func_prop_obj(&self->heap, sv, false, self->function_proto_obj);
            if (po != NO_PROTO) {
                uint32_t pa = vm_intern_key_bytes(self, STR("prototype").ptr, 9);
                JsVal pv = heap_obj_get_prop_no_ic(&self->heap, po, pa);
                if (val_is_obj(pv)) {
                    extra_parent_proto = val_as_u32(pv);
                }
            }
        }
    }
    uint32_t cname = 0;
    if (val_is_func(ctor_v)) {
        uint32_t raw = val_as_u32(ctor_v);
        uint32_t cp =
            (raw & FUNC_CLOSURE_BIT) != 0 ? self->heap.closures[raw & ~FUNC_CLOSURE_BIT].proto_idx : raw;
        cname = m->protos[cp].name_atom;
    }
    uint32_t cid = heap_new_class(&self->heap, ctor_v, parent_cid, cname, 0);
    if (extra_parent_proto != NO_PROTO && cid < self->heap.classes_len) {
        self->heap.objs[self->heap.classes[cid].proto_obj].proto_obj = extra_parent_proto;
    }
    if (!self->heap.mem.oom) {
        uint32_t proto = self->heap.classes[cid].proto_obj;
        if (sup_r == 0xFF) {
            self->heap.objs[proto].proto_obj = self->object_proto_obj;
        }
        if (parent_cid == NO_CLASS) {
            self->heap.objs[self->heap.classes[cid].static_obj].proto_obj = self->function_proto_obj;
        }
        heap_define_hidden(&self->heap, proto, vm_intern_key_bytes(self, STR("constructor").ptr, 11),
                           val_class(cid));
    }
    return val_class(cid);
}

static void vm_set_computed_fn_name(VmIsolate *self, JsVal fn_v, uint32_t ka, const char *prefix,
                                    uint32_t plen, bool anonymous_or_method_only) {
    if (!val_is_func(fn_v) || val_is_class(fn_v)) {
        return;
    }
    uint32_t raw = val_as_u32(fn_v);
    if ((raw & (FUNC_NATIVE_BIT | FUNC_RESOLVER_BIT)) != 0) {
        return;
    }
    uint32_t idx = (raw & FUNC_CLOSURE_BIT) != 0 ? self->heap.closures[raw & ~FUNC_CLOSURE_BIT].proto_idx : raw;
    if (idx >= self->mod->protos_len) {
        return;
    }
    if (anonymous_or_method_only) {
        const uint8_t *cur_p = NULL;
        uint32_t cur_n = 0;
        heap_resolve_atom(&self->heap, self->mod, self->mod->protos[idx].name_atom, &cur_p, &cur_n);
        bool is_anon = (cur_n == 0) || (cur_n == 8 && memcmp(cur_p, "<method>", 8) == 0);
        if (!is_anon) {
            return;
        }
    }
    uint32_t name_atom = vm_intern_key_bytes(self, STR("name").ptr, 4);
    uint32_t existing = heap_func_prop_obj(&self->heap, fn_v, false, self->function_proto_obj);
    if (existing != NO_PROTO && heap_shape_lookup(&self->heap, self->heap.objs[existing].shape_id, name_atom) >= 0) {
        return;
    }
    const uint8_t *kp = NULL;
    uint32_t klen = 0;
    bool bracket_sym = false;
    bool empty_sym = false;
    if ((ka & ATOM_SYM_BIT) != 0) {
        uint32_t sid = ka & ~ATOM_SYM_BIT;
        JsVal desc = JS_UNDEFINED;
        if (sid < 16) {
            static const char *const wk[15] = {
                "Symbol.iterator", "Symbol.asyncIterator", "Symbol.toStringTag", "Symbol.hasInstance",
                "Symbol.toPrimitive", "Symbol.species", "Symbol.match", "Symbol.replace", "Symbol.search",
                "Symbol.split", "Symbol.isConcatSpreadable", "Symbol.unscopables", "Symbol.matchAll",
                "Symbol.dispose", "Symbol.asyncDispose"};
            if (sid < 15) {
                kp = (const uint8_t *)wk[sid];
                klen = (uint32_t)strlen(wk[sid]);
                bracket_sym = true;
            } else {
                empty_sym = true;
            }
        } else if (sid - 16 < self->heap.symbols_len) {
            desc = self->heap.symbols[sid - 16].desc;
            if (val_is_str(desc)) {
                vm_get_str_slice(self, desc, &kp, &klen);
                bracket_sym = true;
            } else {
                empty_sym = true;
            }
        } else {
            empty_sym = true;
        }
    } else {
        heap_resolve_atom(&self->heap, self->mod, ka, &kp, &klen);
    }
    uint32_t out_len = plen + (empty_sym ? 0u : (klen + (bracket_sym ? 2u : 0u)));
    uint8_t stack_buf[128];
    uint8_t *buf = out_len <= sizeof(stack_buf) ? stack_buf : (uint8_t *)mem_alloc(&self->heap.mem, out_len);
    if (buf == NULL) {
        return;
    }
    uint32_t pos = 0;
    if (plen > 0) {
        memcpy(buf, prefix, plen);
        pos += plen;
    }
    if (!empty_sym) {
        if (bracket_sym) buf[pos++] = '[';
        if (klen > 0 && kp != NULL) {
            memcpy(buf + pos, kp, klen);
            pos += klen;
        }
        if (bracket_sym) buf[pos++] = ']';
    }
    JsVal nstr = val_local_str(heap_new_local_str(&self->heap, buf, pos));
    if (buf != stack_buf) {
        mem_free_sized(&self->heap.mem, buf, out_len);
    }
    if (self->heap.mem.oom) {
        return;
    }
    uint32_t poid = vm_function_props(self, fn_v, FREE_NONE, false);
    if (poid != NO_PROTO && !self->heap.mem.oom) {
        int32_t nsl = heap_shape_lookup(&self->heap, self->heap.objs[poid].shape_id, name_atom);
        if (nsl >= 0) {
            heap_obj_write_slot(&self->heap, &self->heap.objs[poid], (uint16_t)nsl, nstr);
        } else {
            vm_builtin_slot(self, poid, name_atom, nstr, PROP_CONFIGURABLE);
        }
    }
}

XJS_NOINLINE static void vm_exec_def_member(VmIsolate *self, const SharedModule *m, uint8_t op, uint8_t a,
                                            uint32_t ins, uint32_t cache_start, JsVal *R) {
    switch (op) {
        case OP_DEF_STATIC: {
            if (val_is_class(R[a])) {
                uint32_t cid = val_as_u32(R[a]) & ~FUNC_CLASS_BIT;
                heap_define_hidden(&self->heap, self->heap.classes[cid].static_obj,
                                   m->ic_atoms[cache_start + (ins >> 24 & 0xFFu)], R[ins >> 16 & 0xFFu]);
            }
            return;
        }
        case OP_DEF_GETTER:
        case OP_DEF_SETTER: {
            if (val_is_obj(R[a])) {
                heap_obj_define_accessor(&self->heap, val_as_u32(R[a]),
                                         m->ic_atoms[cache_start + (ins >> 24)], op == OP_DEF_SETTER,
                                         R[ins >> 16 & 0xFFu], true);
            }
            return;
        }
        case OP_DEF_CLASS_GET:
        case OP_DEF_CLASS_SET:
        case OP_DEF_STATIC_GET:
        case OP_DEF_STATIC_SET: {
            if (val_is_class(R[a])) {
                uint32_t cid = val_as_u32(R[a]) & ~FUNC_CLASS_BIT;
                uint32_t oid = (op == OP_DEF_STATIC_GET || op == OP_DEF_STATIC_SET)
                                   ? self->heap.classes[cid].static_obj
                                   : self->heap.classes[cid].proto_obj;
                bool is_set = (op == OP_DEF_CLASS_SET || op == OP_DEF_STATIC_SET);
                heap_obj_define_accessor(&self->heap, oid, m->ic_atoms[cache_start + (ins >> 24)], is_set,
                                         R[ins >> 16 & 0xFFu], false);
            }
            return;
        }
        case OP_DEF_COMP_METHOD:
        case OP_DEF_STATIC_COMP: {
            if (val_is_class(R[a])) {
                uint32_t cid = val_as_u32(R[a]) & ~FUNC_CLASS_BIT;
                uint32_t ka = vm_property_key(self, R[ins >> 16 & 0xFFu], NULL);
                if (!self->has_exception && !self->heap.mem.oom) {
                    JsVal fn_v = R[ins >> 24 & 0xFFu];
                    vm_set_computed_fn_name(self, fn_v, ka, NULL, 0, true);
                    uint32_t oid = op == OP_DEF_STATIC_COMP ? self->heap.classes[cid].static_obj
                                                            : self->heap.classes[cid].proto_obj;
                    heap_define_hidden(&self->heap, oid, ka, fn_v);
                }
            }
            return;
        }
        case OP_DEF_COMP_GET:
        case OP_DEF_COMP_SET: {
            if (val_is_obj(R[a])) {
                uint32_t ka = vm_property_key(self, R[ins >> 16 & 0xFFu], NULL);
                if (!self->has_exception && !self->heap.mem.oom) {
                    bool is_set = (op == OP_DEF_COMP_SET);
                    JsVal fn_v = R[ins >> 24 & 0xFFu];
                    vm_set_computed_fn_name(self, fn_v, ka, is_set ? "set " : "get ", 4, false);
                    heap_obj_define_accessor(&self->heap, val_as_u32(R[a]), ka, is_set, fn_v, true);
                }
            }
            return;
        }
        default: {
            if (val_is_class(R[a])) {
                uint32_t cid = val_as_u32(R[a]) & ~FUNC_CLASS_BIT;
                uint32_t ka = vm_property_key(self, R[ins >> 16 & 0xFFu], NULL);
                if (!self->has_exception && !self->heap.mem.oom) {
                    uint32_t oid = (op == OP_DEF_STATIC_CGET || op == OP_DEF_STATIC_CSET)
                                       ? self->heap.classes[cid].static_obj
                                       : self->heap.classes[cid].proto_obj;
                    bool is_set = (op == OP_DEF_CLASS_CSET || op == OP_DEF_STATIC_CSET);
                    JsVal fn_v = R[ins >> 24 & 0xFFu];
                    vm_set_computed_fn_name(self, fn_v, ka, is_set ? "set " : "get ", 4, false);
                    heap_obj_define_accessor(&self->heap, oid, ka, is_set, fn_v, false);
                }
            }
            return;
        }
    }
}

XJS_NOINLINE static void vm_exec_global_slow(VmIsolate *self, const SharedModule *m, uint8_t op, uint8_t a,
                                             uint16_t gidx, uint32_t cur_proto, uint32_t base, JsVal *R) {
    if (op == OP_DECLARE_GLOBAL) {
        if (a == BIND_CHECK_FN) {
            if (self->global_obj == NO_PROTO) {
                return;
            }
            JsPropDesc attr = {.flags = 7};
            JsVal old = JS_UNDEFINED;
            bool exists = vm_read_own_descriptor(self, val_obj(self->global_obj), self->global_obj,
                                                 m->global_atoms[gidx], &attr, &old);
            if (exists ? ((attr.flags & PROP_CONFIGURABLE) == 0 &&
                          (attr.flags & ((PROP_WRITABLE | PROP_ENUMERABLE) | PROP_ACCESSOR)) !=
                              (PROP_WRITABLE | PROP_ENUMERABLE))
                       : self->heap.objs[self->global_obj].integrity != INTEGRITY_OPEN) {
                vm_throw_type_error(self, STR("Cannot declare global function"));
            }
        } else if (a == BIND_VAR || a == BIND_EVAL_VAR) {
            uint32_t atom = m->global_atoms[gidx];
            if (self->global_obj != NO_PROTO && !heap_obj_has_own_prop(&self->heap, self->global_obj, atom)) {
                heap_obj_set_prop_direct(&self->heap, self->global_obj, atom, JS_UNDEFINED);
                if (a == BIND_VAR) {
                    JsPropDesc *desc = heap_obj_upsert_desc(&self->heap, self->global_obj, atom);
                    if (desc) {
                        desc->flags = PROP_WRITABLE | PROP_ENUMERABLE;
                    }
                }
            }
            if (self->global_flags[gidx] == 0 && a == BIND_VAR) {
                self->global_flags[gidx] = BIND_VAR;
            }
        } else {
            self->global_flags[gidx] = a | BIND_PENDING;
            self->globals[gidx] = JS_UNDEFINED;
        }
        return;
    }
    if (op == OP_DEL_GLOBAL) {
        bool ok = self->global_flags[gidx] == 0 || self->global_flags[gidx] == BIND_EVAL_VAR ||
                  (self->global_flags[gidx] == BIND_VAR && self->global_obj != NO_PROTO);
        if (ok && self->global_obj != NO_PROTO) {
            ok = vm_delete_property(self, val_obj(self->global_obj), m->global_atoms[gidx]);
        }
        if (ok) {
            self->globals[gidx] = JS_UNDEFINED;
            self->global_flags[gidx] = 0;
        }
        R[a] = val_bool(ok);
        return;
    }
    uint8_t flags = self->global_flags[gidx];
    uint32_t atom = m->global_atoms[gidx];
    if ((flags & BIND_PENDING) != 0) {
        self->exception_val = vm_named_error(self, STR("ReferenceError"), STR("Binding is not initialized"));
        self->has_exception = true;
    } else if (op == OP_SET_GLOBAL) {
        if (flags == BIND_READONLY) {
            if ((m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0) {
                vm_throw_type_error(self, STR("Property is read-only"));
            }
        } else if (flags == BIND_CONST) {
            vm_throw_type_error(self, STR("Assignment to constant variable"));
        } else if (flags == 0 && (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0 &&
                   (self->global_obj == NO_PROTO || !heap_obj_has_prop(&self->heap, self->global_obj, atom))) {
            self->exception_val =
                vm_named_error(self, STR("ReferenceError"), STR("Assignment to undeclared variable"));
            self->has_exception = true;
        } else if (flags <= BIND_VAR && self->global_obj != NO_PROTO) {
            vm_set_prop_full(self, val_obj(self->global_obj), atom, R[a], self->reg_sp + 8,
                             (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0);
        } else {
            self->globals[gidx] = R[a];
            if (flags == 0) {
                self->global_flags[gidx] = BIND_EVAL_VAR;
            }
        }
    } else {
        JsVal gv = self->globals[gidx];
        if (self->global_obj != NO_PROTO) {
            gv = vm_read_global_property(self, gidx, atom, base + (uint32_t)m->protos[cur_proto].max_regs + 8);
        }
        if (gv == JS_UNDEFINED && flags == 0 && atom != ATOM_TY_UNDEFINED && !self->has_exception &&
            (self->global_obj == NO_PROTO || !heap_obj_has_prop(&self->heap, self->global_obj, atom))) {
            uint32_t len = module_atom_len((SharedModule *)m, atom);
            const uint8_t *aptr = module_atom_ptr((SharedModule *)m, atom);
            if (len == 3 && memcmp(aptr, "NaN", 3) == 0) {
                gv = VAL_CANON_NAN;
            } else if (len == 8 && memcmp(aptr, "Infinity", 8) == 0) {
                gv = val_f64(1.0 / 0.0);
            } else if (len == 5 && memcmp(aptr, "Array", 5) == 0) {
                gv = val_native_func(NATIVE_ARRAY);
            } else if (len == 6 && memcmp(aptr, "Object", 6) == 0) {
                gv = val_native_func(NATIVE_OBJECT);
            } else if (len == 6 && memcmp(aptr, "Symbol", 6) == 0) {
                gv = val_native_func(NATIVE_SYMBOL);
            } else if (len == 7 && memcmp(aptr, "Reflect", 7) == 0) {
                gv = vm_ensure_reflect(self);
            } else if (len == 7 && memcmp(aptr, "console", 7) == 0 && self->host_vm == NULL) {
                uint32_t oid = heap_new_object_with_proto(&self->heap, self->object_proto_obj);
                if (!self->heap.mem.oom) {
                    heap_define_hidden(&self->heap, oid, vm_intern_key_bytes(self, STR("log").ptr, 3),
                                       val_native_func(NATIVE_PRINT));
                    gv = val_obj(oid);
                    self->globals[gidx] = gv;
                }
            } else if (len == 13 && memcmp(aptr, "BigInt64Array", 13) == 0) {
                gv = val_native_func(NATIVE_BIGINT64_ARRAY);
            } else if (len == 14 && memcmp(aptr, "BigUint64Array", 14) == 0) {
                gv = val_native_func(NATIVE_BIGUINT64_ARRAY);
            } else if (len == 6 && memcmp(aptr, "RegExp", 6) == 0) {
                gv = vm_ensure_regexp(self);
            } else if (len == 6 && memcmp(aptr, "BigInt", 6) == 0) {
                gv = val_native_func(NATIVE_BIGINT);
            } else if (len == 6 && memcmp(aptr, "String", 6) == 0) {
                gv = val_native_func(NATIVE_STRING);
            } else if (len == 6 && memcmp(aptr, "Number", 6) == 0) {
                gv = val_native_func(NATIVE_NUMBER);
            } else if (len == 7 && memcmp(aptr, "Boolean", 7) == 0) {
                gv = val_native_func(NATIVE_BOOLEAN);
            } else if (len >= 5 && memcmp(&aptr[len - 5], "Error", 5) == 0) {
                gv = vm_error_constructor(self, atom);
            }
            if (gv == JS_UNDEFINED && op == OP_GET_GLOBAL &&
                (self->global_obj == NO_PROTO || !heap_obj_has_prop(&self->heap, self->global_obj, atom))) {
                self->exception_val =
                    vm_named_error(self, STR("ReferenceError"), STR("Variable is not defined"));
                self->has_exception = true;
            }
        }
        R[a] = gv;
    }
}

XJS_NOINLINE static void vm_exec_spread_call(VmIsolate *self, uint8_t op, uint8_t a, uint32_t ins,
                                             uint32_t base, JsVal *regs, JsVal *R) {
    uint32_t first = base + (uint32_t)a + 1;
    if (op == OP_CALL_SPREAD && vm_code_builder(R[a]) && val_is_arr(R[dec_b(ins)])) {
        JsVal list = R[dec_b(ins)];
        uint32_t count = self->heap.arrs[val_as_u32(list)].len;
        if (count > 255 && count <= 0x1FFFFFFFu) {
            R[a] = vm_build_characters(self, R[a], list, count, true);
            return;
        }
    }
    uint8_t argc = vm_unpack_arguments(self, first, R[dec_b(ins)]);
    if (!self->has_exception) {
        uint32_t root = self->reg_sp;
        if (first + (uint32_t)argc > root) {
            self->reg_sp = first + (uint32_t)argc;
        }
        uint32_t scratch = first + (uint32_t)argc + 4;
        if (op == OP_CONSTRUCT_SPREAD) {
            R[a] = vm_construct_value_at(self, R[a], &regs[first], argc, scratch, JS_UNDEFINED);
        } else {
            uint8_t recv_idx = (uint8_t)(ins >> 24);
            JsVal receiver = recv_idx == 255 ? JS_UNDEFINED : R[recv_idx];
            R[a] = vm_call_value_at(self, R[a], receiver, &regs[first], argc, scratch, JS_UNDEFINED);
        }
        self->reg_sp = root;
    }
}

XJS_NOINLINE static void vm_exec_construct_or_super(VmIsolate *self, const SharedModule *m, uint8_t op,
                                                    uint8_t a, uint32_t ins, uint32_t *p_cur_proto,
                                                    uint32_t *p_cur_closure, JsVal *p_cur_this,
                                                    uint32_t *p_base, uint32_t *p_pc, JsVal *regs,
                                                    JsVal **p_R) {
    uint32_t cur_proto = *p_cur_proto;
    uint32_t cur_closure = *p_cur_closure;
    JsVal cur_this = *p_cur_this;
    uint32_t base = *p_base;
    uint32_t pc = *p_pc;
    JsVal *R = *p_R;
    if (op == OP_CONSTRUCT) {
        JsVal cv = R[a];
        uint8_t argc = (uint8_t)(ins >> 16 & 0xFFu);
        self->active_pc = pc > 0 ? pc - 1u : 0u;
        if (val_is_class(cv)) {
            uint32_t cid = val_as_u32(cv) & ~FUNC_CLASS_BIT;
            JsClass *cls = &self->heap.classes[cid];
            if (cls->is_builtin_error != 0) {
                R[a] = vm_make_builtin_error(self, cid, &R[(uint32_t)a + 1], argc);
            } else if (val_is_func(cls->ctor_fn) && (val_as_u32(cls->ctor_fn) & FUNC_NATIVE_BIT) != 0) {
                R[a] = vm_call_native(self, val_as_u32(cls->ctor_fn) & ~FUNC_NATIVE_BIT, cv,
                                      &R[(uint32_t)a + 1], argc, cv);
            } else {
                uint32_t new_oid = heap_new_object_with_proto(&self->heap, cls->proto_obj);
                JsVal inst = val_obj(new_oid);
                if (!vm_can_enter_frame(self, base + (uint32_t)a + 1)) {
                    return;
                }
                CallFrame record = {.closure_id = 0xFFFFFFFFu};
                record.proto_idx = cur_proto;
                record.closure_id = cur_closure;
                record.pc = pc;
                record.base = base;
                record.ret_slot = base + (uint32_t)a;
                record.this_val = cur_this;
                record.constructed_obj = inst;
                record.new_target = cv;
                record.argc = argc;
                record.call_flags = CALL_FLAG_CONSTRUCT | CALL_FLAG_NEW_TARGET;
                self->frames[checked_index(self->frame_depth, self->frame_limit)] = record;
                self->frame_depth += 1;
                uint32_t craw = val_as_u32(cls->ctor_fn);
                if ((craw & FUNC_CLOSURE_BIT) != 0) {
                    cur_closure = craw & ~FUNC_CLOSURE_BIT;
                    cur_proto = self->heap.closures[cur_closure].proto_idx;
                } else {
                    cur_closure = NO_CLOSURE;
                    cur_proto = craw;
                }
                if ((m->protos[cur_proto].flags & FN_FLAG_HAS_ARGS) != 0) {
                    CallFrame *af = &self->frames[checked_index((self->frame_depth - 1), self->frame_limit)];
                    af->args_val = vm_copy_arguments(self, &R[(uint32_t)a + 1], argc);
                    af->call_flags |= CALL_FLAG_HAS_ARGS;
                }
                cur_this = inst;
                base = base + (uint32_t)a + 1;
                R = &regs[base];
                uint32_t nsp = base + (uint32_t)m->protos[cur_proto].max_regs + 8u;
                if (nsp > self->reg_sp) self->reg_sp = nsp;
                for (uint8_t k = argc; k < m->protos[cur_proto].max_regs; k++) R[k] = JS_UNDEFINED;
                if ((m->protos[cur_proto].flags & FN_FLAG_HAS_REST) != 0) {
                    vm_pack_rest_args(self, R, m->protos[cur_proto].arity, argc);
                }
                pc = m->protos[cur_proto].code_off;
            }
        } else if (val_is_func(cv)) {
            uint32_t raw = val_as_u32(cv);
            if ((raw & FUNC_NATIVE_BIT) != 0) {
                if (!vm_is_constructor(self, cv)) {
                    vm_throw_type_error(self, STR("Function is not a constructor"));
                    return;
                }
                R[a] = vm_call_native(self, raw & ~FUNC_NATIVE_BIT, cv, &R[(uint32_t)a + 1], argc, cv);
            } else {
                uint32_t target_proto = (raw & FUNC_CLOSURE_BIT) != 0
                                            ? self->heap.closures[raw & ~FUNC_CLOSURE_BIT].proto_idx
                                            : raw;
                if (target_proto >= m->protos_len ||
                    (m->protos[target_proto].flags &
                     (((FN_FLAG_ASYNC | FN_FLAG_GENERATOR) | FN_FLAG_ARROW) | FN_FLAG_METHOD)) != 0) {
                    vm_throw_type_error(self, STR("Function is not a constructor"));
                    return;
                }
                JsVal inst = vm_function_instance(self, cv);
                if (!vm_can_enter_frame(self, base + (uint32_t)a + 1)) {
                    return;
                }
                CallFrame record = {.closure_id = 0xFFFFFFFFu};
                record.proto_idx = cur_proto;
                record.closure_id = cur_closure;
                record.pc = pc;
                record.base = base;
                record.ret_slot = base + (uint32_t)a;
                record.this_val = cur_this;
                record.constructed_obj = inst;
                record.new_target = cv;
                record.argc = argc;
                record.call_flags = CALL_FLAG_CONSTRUCT | CALL_FLAG_NEW_TARGET;
                self->frames[checked_index(self->frame_depth, self->frame_limit)] = record;
                self->frame_depth += 1;
                if ((raw & FUNC_CLOSURE_BIT) != 0) {
                    cur_closure = raw & ~FUNC_CLOSURE_BIT;
                    cur_proto = self->heap.closures[cur_closure].proto_idx;
                } else {
                    cur_closure = NO_CLOSURE;
                    cur_proto = raw;
                }
                if ((m->protos[cur_proto].flags & FN_FLAG_HAS_ARGS) != 0) {
                    CallFrame *af = &self->frames[checked_index((self->frame_depth - 1), self->frame_limit)];
                    af->args_val = vm_copy_arguments(self, &R[(uint32_t)a + 1], argc);
                    af->call_flags |= CALL_FLAG_HAS_ARGS;
                }
                cur_this = inst;
                base = base + (uint32_t)a + 1;
                R = &regs[base];
                uint32_t nsp = base + (uint32_t)m->protos[cur_proto].max_regs + 8u;
                if (nsp > self->reg_sp) self->reg_sp = nsp;
                for (uint8_t k = argc; k < m->protos[cur_proto].max_regs; k++) R[k] = JS_UNDEFINED;
                if ((m->protos[cur_proto].flags & FN_FLAG_HAS_REST) != 0) {
                    vm_pack_rest_args(self, R, m->protos[cur_proto].arity, argc);
                }
                pc = m->protos[cur_proto].code_off;
            }
        } else {
            R[a] = vm_construct_value_at(self, cv, &R[(uint32_t)a + 1], argc,
                                         base + (uint32_t)a + (uint32_t)argc + 4, JS_UNDEFINED);
        }
    } else {
        if (self->frame_depth == 0) {
            vm_throw_type_error(self, STR("Invalid super call"));
            return;
        }
        CallFrame *derived = &self->frames[checked_index((self->frame_depth - 1), self->frame_limit)];
        uint8_t argc = dec_b(ins);
        uint8_t source = (uint8_t)(ins >> 24);
        uint32_t first = (uint32_t)a + 1;
        JsVal sv = JS_UNDEFINED;
        if (op == OP_SUPER_APPLY && argc == 255) {
            first = 0;
            argc = derived->argc;
            sv = vm_read_capture(self, cur_closure, source);
        } else {
            sv = R[source];
            if (op == OP_SUPER_APPLY) {
                argc = vm_unpack_arguments(self, base + first, R[argc]);
            } else if (argc == 255) {
                argc = derived->argc < 8 ? derived->argc : 8;
                for (uint8_t i = 0; i < argc; i++) R[first + i] = R[i];
            }
        }
        if (!self->has_exception && (m->protos[cur_proto].flags & FN_FLAG_ARROW)) {
            JsVal target = vm_arrow_new_target(self, cur_closure);
            uint32_t root = self->reg_sp;
            uint32_t end = base + first + (uint32_t)argc;
            if (end > root) self->reg_sp = end;
            if (vm_is_constructor(self, target)) {
                R[a] = vm_construct_value_at(self, sv, &R[first], argc, end + 4, target);
            } else {
                vm_throw_type_error(self, STR("Invalid super target"));
            }
            self->reg_sp = root;
        } else if (!self->has_exception && val_is_class(sv)) {
            uint32_t scid = val_as_u32(sv) & ~FUNC_CLASS_BIT;
            JsClass *scls = &self->heap.classes[scid];
            if (scls->is_builtin_error != 0) {
                if (val_is_obj(cur_this)) {
                    vm_init_error(self, scid, val_as_u32(cur_this), &R[first], argc);
                }
                R[a] = cur_this;
            } else if (val_is_func(scls->ctor_fn) && (val_as_u32(scls->ctor_fn) & FUNC_NATIVE_BIT) != 0) {
                JsVal nr = vm_call_native(self, val_as_u32(scls->ctor_fn) & ~FUNC_NATIVE_BIT, cur_this,
                                          &R[first], argc, derived->new_target);
                if (vm_object_like(nr)) {
                    cur_this = nr;
                    derived->constructed_obj = nr;
                }
                R[a] = cur_this;
            } else {
                if (!vm_can_enter_frame(self, base + first)) {
                    return;
                }
                CallFrame record = {.closure_id = 0xFFFFFFFFu};
                record.proto_idx = cur_proto;
                record.closure_id = cur_closure;
                record.pc = pc;
                record.base = base;
                record.ret_slot = base + (uint32_t)a;
                record.this_val = cur_this;
                record.constructed_obj = cur_this;
                record.new_target = derived->new_target;
                record.argc = argc;
                record.call_flags = CALL_FLAG_SUPER | CALL_FLAG_NEW_TARGET;
                self->frames[checked_index(self->frame_depth, self->frame_limit)] = record;
                self->frame_depth += 1;
                uint32_t craw = val_as_u32(scls->ctor_fn);
                if ((craw & FUNC_CLOSURE_BIT) != 0) {
                    cur_closure = craw & ~FUNC_CLOSURE_BIT;
                    cur_proto = self->heap.closures[cur_closure].proto_idx;
                } else {
                    cur_closure = NO_CLOSURE;
                    cur_proto = craw;
                }
                if ((m->protos[cur_proto].flags & FN_FLAG_HAS_ARGS) != 0) {
                    CallFrame *af = &self->frames[checked_index((self->frame_depth - 1), self->frame_limit)];
                    af->args_val = vm_copy_arguments(self, &R[first], argc);
                    af->call_flags |= CALL_FLAG_HAS_ARGS;
                }
                base = base + first;
                R = &regs[base];
                uint32_t nsp = base + (uint32_t)m->protos[cur_proto].max_regs + 8u;
                if (nsp > self->reg_sp) self->reg_sp = nsp;
                for (uint8_t k = argc; k < m->protos[cur_proto].max_regs; k++) R[k] = JS_UNDEFINED;
                if ((m->protos[cur_proto].flags & FN_FLAG_HAS_REST) != 0) {
                    vm_pack_rest_args(self, R, m->protos[cur_proto].arity, argc);
                }
                pc = m->protos[cur_proto].code_off;
            }
        }
    }
    *p_cur_proto = cur_proto;
    *p_cur_closure = cur_closure;
    *p_cur_this = cur_this;
    *p_base = base;
    *p_pc = pc;
    *p_R = R;
}

XJS_NOINLINE static bool vm_exec_cold_op(VmIsolate *self, const SharedModule *m, XjbImage *image,
                                         uint8_t op, uint8_t a, uint32_t ins, uint32_t cache_start,
                                         uint32_t cur_proto, uint32_t cur_closure, JsVal cur_this,
                                         uint32_t cur_async_frame, uint32_t stop_depth, uint32_t base,
                                         JsVal *R) {
    uint32_t scratch = base + (uint32_t)m->protos[cur_proto].max_regs + 8u;
    switch (op) {
        case OP_SUPER_READ:
        case OP_SUPER_STATIC: {
            JsVal parent = R[dec_b(ins)];
            uint32_t atom = vm_property_key(self, R[ins >> 24], NULL);
            if (self->has_exception || self->heap.mem.oom) return true;
            if (val_is_class(parent)) {
                JsClass *cls = &self->heap.classes[val_as_u32(parent) & ~FUNC_CLASS_BIT];
                uint32_t oid = op == OP_SUPER_STATIC ? cls->static_obj : cls->proto_obj;
                R[a] = vm_get_prop_with_recv(self, val_obj(oid), R[a], atom, scratch);
            } else {
                R[a] = JS_UNDEFINED;
            }
            return true;
        }
        case OP_SUPER_METHOD: {
            JsVal sv = R[ins >> 16 & 0xFFu];
            uint8_t ic_idx = (uint8_t)(ins >> 24 & 0xFFu);
            if (val_is_class(sv)) {
                uint32_t scid = val_as_u32(sv) & ~FUNC_CLASS_BIT;
                uint32_t oid = self->heap.classes[scid].proto_obj;
                JsObject *proto = &self->heap.objs[oid];
                IcEntry *ic = &self->ic_cache[cache_start + ic_idx];
                if (proto->aux == NULL && proto->shape_id == ic->shape_id) {
                    R[a] = heap_obj_read_slot(proto, ic->slot_idx);
                } else {
                    uint32_t atom = m->ic_atoms[cache_start + ic_idx];
                    int32_t slot = proto->aux == NULL ? heap_shape_lookup(&self->heap, proto->shape_id, atom) : -1;
                    if (slot >= 0) {
                        ic->shape_id = proto->shape_id;
                        ic->slot_idx = (uint16_t)slot;
                        R[a] = heap_obj_read_slot(proto, ic->slot_idx);
                    } else {
                        R[a] = vm_get_prop_with_recv(self, val_obj(oid), cur_this, atom, scratch);
                    }
                }
            } else {
                R[a] = JS_UNDEFINED;
            }
            return true;
        }
        case OP_NEW_PROMISE: {
            JsVal exec_v = R[ins >> 16 & 0xFFu];
            uint32_t pid = heap_new_promise(&self->heap);
            if (self->heap.mem.oom) {
                R[a] = JS_UNDEFINED;
                return true;
            }
            R[a] = val_promise(pid);
            if (val_is_func(exec_v)) {
                uint64_t eargs[2] = {val_promise_resolver(pid, false), val_promise_resolver(pid, true)};
                self->has_exception = false;
                self->exception_val = JS_UNDEFINED;
                vm_call_value_at(self, exec_v, JS_UNDEFINED, eargs, 2,
                                 base + (uint32_t)m->protos[cur_proto].max_regs + 2u, JS_UNDEFINED);
                if (self->has_exception) {
                    JsVal err_v = self->exception_val;
                    self->has_exception = false;
                    self->exception_val = JS_UNDEFINED;
                    vm_promise_reject_val(self, pid, err_v);
                }
            }
            return true;
        }
        case OP_TEMPLATE:
            R[a] = vm_template_object(self, dec_bx(ins), image);
            return true;
        case OP_ARR_HOLE:
            if (val_is_arr(R[a])) heap_arr_push(&self->heap, val_as_u32(R[a]), JS_HOLE_V);
            return true;
        case OP_ARR_SPREAD:
            if (val_is_arr(R[a])) {
                vm_spread_into_array(self, val_as_u32(R[a]), R[ins >> 16 & 0xFFu], false, JS_UNDEFINED,
                                     JS_UNDEFINED, JS_UNDEFINED);
            }
            return true;
        case OP_USING:
            vm_acquire_resource(self, &R[a], R[dec_b(ins)], dec_c(ins) == 2);
            return true;
        case OP_DISPOSE: {
            JsVal *resource = &R[dec_b(ins)];
            JsVal result = JS_UNDEFINED;
            if (resource[1] != JS_UNDEFINED) {
                JsVal dummy = JS_UNDEFINED;
                result = vm_call_value_at(self, resource[1], resource[0], &dummy, 0, self->reg_sp + 8, JS_UNDEFINED);
            }
            R[a] = resource[2] == JS_TRUE ? result : JS_UNDEFINED;
            return true;
        }
        case OP_SUPPRESS: {
            JsVal error = R[dec_b(ins)];
            R[a] = R[a + 1] == val_i32(1) ? vm_suppressed_error(self, error, R[a]) : error;
            R[a + 1] = val_i32(1);
            return true;
        }
        case OP_TO_OBJECT:
            R[a] = vm_to_object(self, R[a]);
            return true;
        case OP_WITH_BASE: {
            JsVal env = R[ins >> 16 & 0xFFu];
            uint32_t atom = vm_val_to_key_atom(self, R[ins >> 24 & 0xFFu]);
            R[a] = JS_UNDEFINED;
            if (vm_has_property(self, env, atom) && !self->has_exception) {
                JsVal excluded = vm_get_prop_full(self, env, ATOM_SYM_BIT | SYM_UNSCOPABLES, self->reg_sp + 8);
                if (!self->has_exception &&
                    (!vm_object_like(excluded) ||
                     !vm_truthy(self, vm_get_prop_full(self, excluded, atom, self->reg_sp + 8)))) {
                    R[a] = env;
                }
            }
            return true;
        }
        case OP_WITH_GET:
        case OP_WITH_SET: {
            JsVal env = R[dec_b(ins)];
            uint32_t atom = vm_val_to_key_atom(self, R[dec_c(ins)]);
            bool found = vm_has_property(self, env, atom);
            bool strict = (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0;
            if (self->has_exception || self->heap.mem.oom) return true;
            if (!found && strict) {
                self->exception_val = vm_named_error(self, STR("ReferenceError"), STR("Binding no longer exists"));
                self->has_exception = true;
            } else if (op == OP_WITH_GET) {
                R[a] = found ? vm_get_prop_full(self, env, atom, self->reg_sp + 8) : JS_UNDEFINED;
            } else if (!vm_reflect_set(self, env, atom, R[a], env) && strict && !self->has_exception) {
                vm_throw_type_error(self, STR("Cannot assign property"));
            }
            return true;
        }
        case OP_REQUIRE_OBJECT:
            if (R[a] == JS_NULL || R[a] == JS_UNDEFINED) {
                vm_throw_type_error(self, STR("Cannot destructure null or undefined"));
            }
            return true;
        case OP_TO_KEY: {
            uint32_t key = vm_property_key(self, R[ins >> 16 & 0xFFu], NULL);
            if (!self->has_exception && !self->heap.mem.oom) R[a] = vm_key_atom_to_val(self, key);
            return true;
        }
        case OP_OBJ_REST:
            R[a] = val_obj(heap_new_object_with_proto(&self->heap, self->object_proto_obj));
            if (!self->heap.mem.oom) vm_copy_data_properties(self, R[a], R[ins >> 16 & 0xFFu], R[ins >> 24]);
            return true;
        case OP_OBJ_SPREAD:
            vm_copy_data_properties(self, R[a], R[ins >> 16 & 0xFFu], JS_UNDEFINED);
            return true;
        case OP_ARR_SLICE_FROM: {
            JsVal src_a = R[ins >> 16 & 0xFFu];
            uint32_t start_i = ins >> 24 & 0xFFu;
            uint32_t out_id = heap_new_array(&self->heap, 4);
            if (val_is_arr(src_a)) {
                uint32_t sid = val_as_u32(src_a);
                uint32_t n = self->heap.arrs[sid].len;
                for (uint32_t i = start_i; i < n; i++) {
                    heap_arr_push(&self->heap, out_id, array_get(&self->heap.arrs[sid], i));
                }
            }
            R[a] = val_arr(out_id);
            return true;
        }
        case OP_ITER_TO_ARR: {
            JsVal src_it = R[ins >> 16 & 0xFFu];
            if (val_is_arr(src_it)) {
                R[a] = src_it;
            } else {
                uint32_t out_id = heap_new_array(&self->heap, 4);
                vm_spread_into_array(self, out_id, src_it, false, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED);
                R[a] = val_arr(out_id);
            }
            return true;
        }
        case OP_NEW_MAP:
        case OP_NEW_SET: {
            bool is_map = op == OP_NEW_MAP;
            uint32_t proto = vm_ensure_collection_proto(self, is_map);
            JsVal src = (ins >> 24 & 0xFFu) != 0 ? R[ins >> 16 & 0xFFu] : JS_UNDEFINED;
            uint32_t oid = heap_new_map_obj(&self->heap, !is_map);
            if (!self->heap.mem.oom) {
                self->heap.objs[oid].proto_obj = proto;
                R[a] = val_obj(oid);
                if (src != JS_NULL && src != JS_UNDEFINED) {
                    uint32_t atom = vm_intern_key_bytes(self, is_map ? STR("set").ptr : STR("add").ptr, 3);
                    JsVal adder = vm_get_prop_full(self, R[a], atom, self->reg_sp + 8);
                    if (!self->has_exception && !self->heap.mem.oom) {
                        if (!vm_callable(self, adder)) {
                            vm_throw_type_error(self, STR("Invalid collection adder"));
                        } else {
                            vm_collect_items(self, R[a], src, adder, is_map, false);
                        }
                    }
                }
            }
            return true;
        }
        case OP_BIN_COUNT: {
            TransferBin *tb = self->active_bin;
            R[a] = val_i32(tb ? (int32_t)tb->count : 0);
            return true;
        }
        case OP_BIN_FIELD: {
            uint8_t idx_r = (uint8_t)(ins >> 16 & 0xFFu);
            uint8_t col = (uint8_t)(ins >> 24 & 0xFFu);
            TransferBin *tb = self->active_bin;
            if (tb) {
                int32_t idx = val_as_i32(R[idx_r]);
                if (idx >= 0 && (uint32_t)idx < tb->count) {
                    TransferRecord *rec = &tb->records[(uint32_t)idx];
                    R[a] = col == 0 ? val_i32(rec->id)
                                    : (col == 1 ? val_f64(rec->x) : (col == 2 ? val_f64(rec->y) : val_f64(rec->weight)));
                } else {
                    R[a] = JS_UNDEFINED;
                }
            } else {
                R[a] = JS_UNDEFINED;
            }
            return true;
        }
        case OP_POW: {
            JsVal vb = R[ins >> 16 & 0xFFu];
            JsVal vc = R[ins >> 24 & 0xFFu];
            if ((!val_is_num(vb) || !val_is_num(vc)) && !vm_primitive_pair(self, op, &vb, &vc)) return true;
            if (val_is_bigint(vb) || val_is_bigint(vc)) {
                R[a] = vm_big_binary(self, op, vb, vc);
            } else {
                double x = val_as_f64(vb), y = val_as_f64(vc);
                R[a] = (y != y || (fabs(x) == 1.0 && fabs(y) > 1.7976931348623157e308)) ? VAL_CANON_NAN : val_num(pow(x, y));
            }
            return true;
        }
        case OP_DEL_PROP:
        case OP_DEL_ELEM: {
            JsVal ov = R[ins >> 16 & 0xFFu];
            if (ov == JS_NULL || ov == JS_UNDEFINED) {
                vm_throw_type_error(self, STR("Cannot delete property of null or undefined"));
                return true;
            }
            uint32_t ka = op == OP_DEL_PROP ? m->ic_atoms[cache_start + (ins >> 24)]
                                            : vm_property_key(self, R[ins >> 24 & 0xFFu], NULL);
            if (self->has_exception || self->heap.mem.oom) return true;
            bool ok = vm_delete_property(self, ov, ka);
            if (self->has_exception || self->heap.mem.oom) return true;
            if (!ok && (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0) {
                vm_throw_type_error(self, STR("Cannot delete property"));
            }
            R[a] = val_bool(ok);
            return true;
        }
        case OP_NEW_TARGET:
        case OP_ARGUMENTS:
            R[a] = vm_read_context(self, op, cur_this, cur_async_frame, stop_depth);
            return true;
        case OP_NEW_REGEX:
            R[a] = vm_regex_create(self, R[dec_b(ins)], R[ins >> 24]);
            return true;
        case OP_PRIVATE_KEY: {
            uint32_t cid = val_as_u32(R[ins >> 16 & 255u]) & ~FUNC_CLASS_BIT;
            uint32_t ordinal = ins >> 24;
            if (cid >= 1u << 21) {
                self->heap.mem.oom = true;
                return false;
            }
            uint32_t key = (ATOM_PRIVATE_BIT | cid << 7) | (ordinal & 127u);
            if (ordinal >= 128) key |= PRIVATE_METHOD_BIT;
            R[a] = val_i32((int32_t)key);
            return true;
        }
        case OP_PRIV_READ:
        case OP_PRIV_WRITE:
        case OP_PRIV_INIT:
        case OP_PRIV_HAS:
        case OP_PRIV_GETTER:
        case OP_PRIV_SETTER:
        case OP_GET_PRIV:
        case OP_SET_PRIV:
        case OP_INIT_PRIV:
        case OP_HAS_PRIV: {
            uint8_t action = op;
            uint32_t key = 0;
            if (op < OP_PRIVATE_KEY) {
                key = m->ic_atoms[cache_start + (ins >> 24)] |
                      ((image != NULL ? image->version < XJB5_MAGIC : m->legacy_private_keys) ? 0 : ATOM_PRIVATE_BIT);
                action = OP_PRIV_READ + (op - OP_GET_PRIV);
            } else {
                key = val_as_u32(R[ins >> 24]);
            }
            JsVal vb = R[ins >> 16 & 255u];
            if (action == OP_PRIV_READ || action == OP_PRIV_HAS) {
                R[a] = vm_private_access(self, action, vb, key, JS_UNDEFINED, scratch);
            } else {
                vm_private_access(self, action, R[a], key, vb, scratch);
            }
            return true;
        }
        case OP_FOR_IN_KEYS:
            R[a] = vm_collect_keys(self, R[ins >> 16 & 0xFFu], true);
            return true;
        case OP_CLASS_PROTO: {
            JsVal cv = R[ins >> 16 & 0xFFu];
            R[a] = val_is_class(cv) ? val_obj(self->heap.classes[val_as_u32(cv) & ~FUNC_CLASS_BIT].proto_obj)
                                    : JS_UNDEFINED;
            return true;
        }
        case OP_WITH_PUSH:
            if (self->with_depth < 16) {
                self->with_stack[checked_index(self->with_depth, 16)] = R[a];
                self->with_depth += 1;
            }
            return true;
        case OP_WITH_POP:
            if (self->with_depth > 0) self->with_depth -= 1;
            return true;
        case OP_RETHROW:
            if (vm_truthy(self, R[a])) {
                self->exception_val = R[ins >> 16 & 0xFFu];
                self->has_exception = true;
            }
            return true;
        case OP_SUPER_GET_ELEM: {
            JsVal kv = R[ins >> 16 & 0xFFu];
            JsVal sv = R[ins >> 24 & 0xFFu];
            if (val_is_class(sv)) {
                uint32_t scid = val_as_u32(sv) & ~FUNC_CLASS_BIT;
                uint32_t ka = vm_property_key(self, kv, NULL);
                if (self->has_exception || self->heap.mem.oom) return true;
                R[a] = vm_get_prop_full(self, val_obj(self->heap.classes[scid].proto_obj), ka, scratch);
            } else {
                R[a] = JS_UNDEFINED;
            }
            return true;
        }
        case OP_CLOSE_UPVALS:
            vm_close_upvals(self, base + (uint32_t)a);
            return true;
        case OP_CALLEE:
            R[a] = cur_closure != NO_CLOSURE ? val_closure(cur_closure) : val_func(cur_proto);
            return true;
        default:
            return true;
    }
}

XJS_IRAM_ATTR static JsVal vm_exec_loop_inner(VmIsolate *self, uint32_t init_proto, uint32_t init_closure,
                                              JsVal init_this, uint32_t init_base, uint32_t stop_depth,
                                              uint32_t stop_try_depth, uint32_t init_pc,
                                              uint32_t cur_async_frame) {
    const SharedModule *m = self->mod;
    // Cache the instruction pointer and the numeric IC offset between
    // fast opcodes. Any path that can run JS or a native callback must
    // reach the refresh below or reload code before continuing. Never
    // keep pointers into the prototype or IC arrays across a callback.
    uint32_t cur_proto = init_proto;
    XjbImage *image = module_image_at(m, cur_proto);
    const uint32_t *code = image ? image->code : m->code;
    uint32_t cache_start = m->protos[cur_proto].ic_base;
    uint32_t cur_closure = init_closure;
    JsVal cur_this = init_this;
    uint32_t pc = init_pc;
    uint32_t base = init_base;
#ifndef XJS_NO_JIT
    // The first slot records the number of child frames to resume.
    uint32_t child_pc[65] = {0};
#endif
    JsVal *regs = self->regs;
    JsVal *R = &regs[base];
    {
        uint32_t need_sp = base + (uint32_t)m->protos[cur_proto].max_regs + 8u;
        if (need_sp > self->reg_sp) {
            self->reg_sp = need_sp;
        }
    }
    if (self->interrupt_fn != NULL) {
        if (!vm_poll_interrupt(self, true)) {
            return JS_UNDEFINED;
        }
        code = module_code_for(m, cur_proto);
    }
#if defined(__GNUC__) || defined(__clang__)
#define XJS_THREADED_VM 1
#endif
#ifdef XJS_THREADED_VM
    static XJS_DRAM_ATTR const void *const dispatch_table[256] = {
        &&L_OP_NOP, &&L_OP_MOV, &&L_OP_LOADK, &&L_OP_LOADI, &&L_OP_LOAD_PRIM, &&L_OP_ADD, &&L_OP_SUB, &&L_OP_MUL,
        &&L_OP_DIV, &&L_OP_MOD, &&L_OP_ADDI, &&L_OP_NEG, &&L_OP_NOT, &&L_OP_BIT_AND, &&L_OP_BIT_OR, &&L_OP_BIT_XOR,
        &&L_OP_SHL, &&L_OP_SHR, &&L_OP_LT, &&L_OP_LE, &&L_OP_EQ, &&L_OP_NE, &&L_OP_JMP, &&L_OP_JMP_FALSE,
        &&L_OP_JMP_TRUE, &&L_OP_FOR_LT_INC, &&L_OP_NEW_OBJ, &&L_OP_GET_PROP, &&L_OP_SET_PROP, &&L_OP_NEW_ARR, &&L_OP_NEW_ARR_LEN, &&L_OP_GET_ELEM,
        &&L_OP_SET_ELEM, &&L_OP_ARR_PUSH, &&L_OP_LEN, &&L_OP_GET_GLOBAL, &&L_OP_SET_GLOBAL, &&L_OP_CALL, &&L_OP_CALL_DIRECT, &&L_OP_CALL_METHOD,
        &&L_OP_RET, &&L_OP_RET_UNDEF, &&L_OP_CLOSURE, &&L_OP_GET_UPVAL, &&L_OP_SET_UPVAL, &&L_OP_THIS, &&L_OP_NEW_CLASS, &&L_OP_DEF_METHOD,
        &&L_OP_CONSTRUCT, &&L_OP_SUPER_CALL, &&L_OP_SUPER_METHOD, &&L_OP_INSTANCEOF, &&L_OP_TRY_PUSH, &&L_OP_TRY_POP, &&L_OP_THROW, &&L_OP_NEW_TYPED,
        &&L_OP_CALL_BUILTIN, &&L_OP_TYPEOF, &&L_OP_IS_ARRAY, &&L_OP_SQRT, &&L_OP_ROUND, &&L_OP_FLOOR, &&L_OP_ABS, &&L_OP_BIN_COUNT,
        &&L_OP_BIN_FIELD, &&L_OP_AWAIT, &&L_OP_NEW_PROMISE, &&L_OP_JMP_NOT_NULLISH, &&L_OP_JMP_NOT_UNDEF, &&L_OP_ARR_SPREAD, &&L_OP_OBJ_SPREAD, &&L_OP_ARR_SLICE_FROM,
        &&L_OP_ITER_TO_ARR, &&L_OP_NEW_MAP, &&L_OP_NEW_SET, &&L_OP_TO_STR, &&L_OP_USHR, &&L_OP_BIT_NOT, &&L_OP_POW, &&L_OP_TO_NUM,
        &&L_OP_LOOSE_EQ, &&L_OP_LOOSE_NE, &&L_OP_IN, &&L_OP_DEL_PROP, &&L_OP_DEL_ELEM, &&L_OP_NEW_TARGET, &&L_OP_NEW_REGEX, &&L_OP_DEF_STATIC,
        &&L_OP_DEF_GETTER, &&L_OP_DEF_SETTER, &&L_OP_DEF_STATIC_GET, &&L_OP_DEF_STATIC_SET, &&L_OP_DEF_COMP_METHOD, &&L_OP_DEF_COMP_GET, &&L_OP_DEF_COMP_SET, &&L_OP_GET_PRIV,
        &&L_OP_SET_PRIV, &&L_OP_INIT_PRIV, &&L_OP_HAS_PRIV, &&L_OP_ARGUMENTS, &&L_OP_CALL_SPREAD, &&L_OP_CONSTRUCT_SPREAD, &&L_OP_FOR_IN_KEYS, &&L_OP_YIELD,
        &&L_OP_GET_GLOBAL_SAFE, &&L_OP_CLASS_PROTO, &&L_OP_DEF_STATIC_COMP, &&L_OP_WITH_PUSH, &&L_OP_WITH_POP, &&L_OP_INVALID, &&L_OP_RETHROW, &&L_OP_DEF_CLASS_GET,
        &&L_OP_DEF_CLASS_SET, &&L_OP_DEF_CLASS_CGET, &&L_OP_DEF_CLASS_CSET, &&L_OP_DEF_STATIC_CGET, &&L_OP_DEF_STATIC_CSET, &&L_OP_SUPER_GET_ELEM, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_CLOSE_UPVALS, &&L_OP_CALLEE, &&L_OP_JS_ADDI, &&L_OP_CHECK_BINDING, &&L_OP_DECLARE_GLOBAL, &&L_OP_INIT_GLOBAL, &&L_OP_LOAD_BIGINT,
        &&L_OP_SUBI, &&L_OP_ARR_HOLE, &&L_OP_PRIVATE_KEY, &&L_OP_PRIV_READ, &&L_OP_PRIV_WRITE, &&L_OP_PRIV_INIT, &&L_OP_PRIV_HAS, &&L_OP_PRIV_GETTER,
        &&L_OP_PRIV_SETTER, &&L_OP_DEF_FIELD, &&L_OP_FRESH_CLOSURE, &&L_OP_SUPER_READ, &&L_OP_SUPER_STATIC, &&L_OP_SUPER_APPLY, &&L_OP_GEN_START, &&L_OP_FINALLY_PUSH,
        &&L_OP_FINALLY_END, &&L_OP_LEAVE, &&L_OP_ITER_OPEN, &&L_OP_ITER_STEP, &&L_OP_ITER_READ, &&L_OP_ITER_CLOSE, &&L_OP_YIELD_DELEGATE, &&L_OP_DELEGATE_END,
        &&L_OP_ITER_TAKE, &&L_OP_REQUIRE_OBJECT, &&L_OP_TO_KEY, &&L_OP_OBJ_REST, &&L_OP_USING, &&L_OP_DISPOSE, &&L_OP_SUPPRESS, &&L_OP_TO_OBJECT,
        &&L_OP_WITH_BASE, &&L_OP_WITH_GET, &&L_OP_WITH_SET, &&L_OP_STRICT_EVAL, &&L_OP_TEMPLATE, &&L_OP_CONST_HIGH, &&L_OP_DEL_GLOBAL, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
        &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID, &&L_OP_INVALID,
    };
    uint32_t ins = 0;
    uint8_t op = 0;
    uint8_t a = 0;
#define VM_CASE(name) L_##name:
#define VM_NEXT() do { \
    ins = code[pc++]; \
    op = (uint8_t)(ins & 0xFFu); \
    a = (uint8_t)(ins >> 8); \
    goto *dispatch_table[op]; \
} while (0)
#define VM_SLOW_BREAK() goto dispatch_done
    VM_NEXT();
    {
        {
#else
#define VM_CASE(name) case name:
#define VM_NEXT() continue
#define VM_SLOW_BREAK() break
    while (true) {
        uint32_t ins = code[pc];
        pc += 1;
        uint8_t op = (uint8_t)(ins & 0xFFu);
        uint8_t a = (uint8_t)(ins >> 8 & 0xFFu);
        {
            switch (op) {
#endif
                VM_CASE(OP_GET_PROP) {
                    JsVal vo = R[ins >> 16 & 0xFFu];
                    uint8_t ic_idx = (uint8_t)(ins >> 24 & 0xFFu);
                    if (XJS_LIKELY(val_is_obj(vo))) {
                        uint32_t oid = val_as_u32(vo);
                        JsObject *o = &self->heap.objs[oid];
                        IcEntry *ic = &self->ic_cache[cache_start + ic_idx];
                        if (XJS_LIKELY(o->shape_id == ic->shape_id && ic->holder_obj == NO_PROTO &&
                                       o->aux == NULL && o->special_kind == OBJ_KIND_NORMAL)) {
                            uint16_t slot = ic->slot_idx;
                            R[a] = XJS_LIKELY(slot < OBJ_INLINE_SLOTS) ? o->inline_slots[slot]
                                                                       : heap_obj_read_slot(o, slot);
                            if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                            VM_NEXT();
                        }
                        if (o->aux == NULL && o->special_kind != OBJ_KIND_PROXY &&
                            o->special_kind != OBJ_KIND_EXOTIC) {
                            // An own data slot is determined by shape alone.
                            if (o->shape_id == ic->shape_id && ic->holder_obj == NO_PROTO) {
                                R[a] = heap_obj_read_slot(o, ic->slot_idx);
                                if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                                VM_NEXT();
                            }
                            if ((o->shape_id | IC_SECOND_SHAPE) == ic->trans_from &&
                                o->proto_obj == ic->trans_to && ic->holder_obj == NO_PROTO) {
                                R[a] = heap_obj_read_slot(o, ic->trans_slot);
                                if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                                VM_NEXT();
                            }
                            if (o->special_kind == OBJ_KIND_NORMAL && ic->holder_obj == NO_PROTO &&
                                ic->trans_slot == IC_ABSENT_SLOT &&
                                (ic->trans_from & IC_ABSENT_TAG) == IC_ABSENT_TAG &&
                                (o->proto_obj == NO_PROTO || o->proto_obj == self->object_proto_obj) &&
                                self->object_proto_obj < self->heap.objs_len &&
                                self->heap.objs[self->object_proto_obj].shape_id ==
                                    self->stdlib_obj_proto_shape &&
                                self->heap.objs[self->object_proto_obj].proto_obj == NO_PROTO) {
                                uint32_t atom = m->ic_atoms[cache_start + ic_idx];
                                if (((o->shape_id & 0x3FFFFFFFu) | IC_ABSENT_TAG) == ic->trans_from ||
                                    (self->heap.shapes[o->shape_id].keys & (1u << (atom & 31u))) == 0) {
                                    R[a] = JS_UNDEFINED;
                                    if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                                    VM_NEXT();
                                }
                            }
                            if (o->shape_id == ic->shape_id && o->proto_obj == ic->proto_guard &&
                                ic->proto_guard == ic->holder_obj && (ic->slot_idx & 0x8000u) == 0 &&
                                ic->holder_obj < self->heap.objs_len) {
                                JsObject *ho = &self->heap.objs[ic->holder_obj];
                                uint32_t atom = m->ic_atoms[cache_start + ic_idx];
                                JsObjectAux *haux = ho->aux;
                                uint16_t hint = ic->trans_slot;
                                if (ho->shape_id == ic->trans_to && ho->special_kind == OBJ_KIND_NORMAL &&
                                    (haux == NULL || (haux->desc_keys & (1u << (atom & 31u))) == 0 ||
                                     (hint < 0x7FFFu && hint < haux->descs_len &&
                                      haux->descs[hint].atom_id == atom &&
                                      (haux->descs[hint].flags & (PROP_DELETED | PROP_ACCESSOR)) == 0) ||
                                     (hint >= 0x8000u && hint != 0xFFFFu &&
                                      (hint & 0x7FFFu) == haux->descs_len))) {
                                    R[a] = heap_obj_read_slot(ho, ic->slot_idx);
                                    if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                                    VM_NEXT();
                                }
                            }
                            if (o->shape_id == ic->shape_id && o->proto_obj == ic->proto_guard &&
                                ic->proto_guard == ic->holder_obj && (ic->slot_idx & 0x8000u) != 0 &&
                                ic->holder_obj < self->heap.objs_len) {
                                JsObject *ho = &self->heap.objs[ic->holder_obj];
                                uint32_t di = ic->slot_idx & 0x7FFFu;
                                uint32_t atom = m->ic_atoms[cache_start + ic_idx];
                                if (ho->special_kind == OBJ_KIND_NORMAL && ho->aux != NULL &&
                                    di < ho->aux->descs_len && ho->aux->descs[di].atom_id == atom &&
                                    (ho->aux->descs[di].flags & (PROP_DELETED | PROP_ACCESSOR)) ==
                                        PROP_ACCESSOR) {
                                    if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                                    JsVal gfn = ho->aux->descs[di].getter;
                                    if (!xjs_runtime_only() && val_is_func(gfn) &&
                                        val_as_u32(gfn) >= (FUNC_NATIVE_BIT | HOST_NATIVE_BASE)) {
                                        uint32_t hidx =
                                            (val_as_u32(gfn) & ~FUNC_NATIVE_BIT) - HOST_NATIVE_BASE;
                                        if (XJS_LIKELY(hidx < self->heap.host_native_count &&
                                                       self->heap.host_natives[hidx].fn_ptr != NULL)) {
                                            XjsNativeFn fn_ptr = self->heap.host_natives[hidx].fn_ptr;
                                            void *ud = self->heap.host_natives[hidx].user_data;
                                            JsVal dummy = JS_UNDEFINED;
                                            JsVal prev_nt = self->cur_new_target;
                                            self->cur_new_target = JS_UNDEFINED;
                                            self->active_pc = pc > 0 ? pc - 1u : 0u;
                                            R[a] = fn_ptr(self->host_vm, ud, vo, 0, &dummy);
                                            self->cur_new_target = prev_nt;
                                            if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom ||
                                                             self->has_error))
                                                VM_SLOW_BREAK();
                                            if (XJS_UNLIKELY(self->heap.alloc_since_gc >=
                                                             self->heap.gc_threshold)) {
                                                vm_run_gc(self,
                                                          base + (uint32_t)m->protos[cur_proto].max_regs + 8u,
                                                          cur_closure, cur_this);
                                            }
                                            code = vm_resume_code(self, cur_proto, image);
                                            VM_NEXT();
                                        }
                                    }
                                    R[a] = vm_call_getter(
                                        self, gfn, vo,
                                        base + (uint32_t)m->protos[cur_proto].max_regs + 8);
                                    if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom ||
                                                     self->has_error))
                                        VM_SLOW_BREAK();
                                    code = vm_resume_code(self, cur_proto, image);
                                    VM_NEXT();
                                }
                            }
                            R[a] =
                                vm_read_inherited_or_miss(self, oid, vo, m->ic_atoms[cache_start + ic_idx], ic,
                                                          base + (uint32_t)m->protos[cur_proto].max_regs + 8);
                        } else {
                            uint32_t atom = m->ic_atoms[cache_start + ic_idx];
                            if (o->special_kind == OBJ_KIND_PROXY) {
                                self->active_pc = pc > 0 ? pc - 1u : 0u;
                                R[a] = vm_proxy_get(self, vo, vo, atom,
                                                    base + (uint32_t)m->protos[cur_proto].max_regs + 8u);
                            } else {
                                uint32_t di = ic->proto_guard;
                                if (XJS_LIKELY(
                                        (o->special_kind == OBJ_KIND_NORMAL ||
                                         o->special_kind == OBJ_KIND_BOXED_PRIMITIVE) &&
                                        ic->holder_obj == NO_PROTO &&
                                        (o->shape_id | IC_SECOND_SHAPE) == ic->trans_from &&
                                        ic->trans_to == o->proto_obj &&
                                        ((o->aux->desc_keys & (1u << (atom & 31u))) == 0 ||
                                         (di < o->aux->descs_len && o->aux->descs[di].atom_id == atom &&
                                          (o->aux->descs[di].flags & (PROP_DELETED | PROP_ACCESSOR)) == 0)))) {
                                    uint16_t slot = ic->trans_slot;
                                    R[a] = XJS_LIKELY(slot < OBJ_INLINE_SLOTS) ? o->inline_slots[slot]
                                                                               : heap_obj_read_slot(o, slot);
                                    if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                                    VM_NEXT();
                                }
                                R[a] = vm_get_aux_prop_ic(self, vo, atom, ic,
                                                          base + (uint32_t)m->protos[cur_proto].max_regs + 8);
                            }
                        }
                    } else {
                        uint32_t atom = m->ic_atoms[cache_start + ic_idx];
                        uint32_t poid = vm_non_obj_proto_for_ic(self, vo, atom);
                        if (XJS_LIKELY(poid < self->heap.objs_len)) {
                            JsObject *no = &self->heap.objs[poid];
                            IcEntry *nic = &self->ic_cache[cache_start + ic_idx];
                            uint32_t ndi = nic->proto_guard;
                            if (XJS_LIKELY(nic->holder_obj == NO_PROTO &&
                                           (no->shape_id | IC_SECOND_SHAPE) == nic->trans_from &&
                                           nic->trans_to == no->proto_obj &&
                                           (no->aux == NULL ||
                                            (no->aux->desc_keys & (1u << (atom & 31u))) == 0 ||
                                            (ndi < no->aux->descs_len &&
                                             no->aux->descs[ndi].atom_id == atom &&
                                             (no->aux->descs[ndi].flags & (PROP_DELETED | PROP_ACCESSOR)) == 0)))) {
                                uint16_t nslot = nic->trans_slot;
                                R[a] = XJS_LIKELY(nslot < OBJ_INLINE_SLOTS) ? no->inline_slots[nslot]
                                                                            : heap_obj_read_slot(no, nslot);
                                if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                                VM_NEXT();
                            }
                            R[a] = vm_get_aux_prop_ic(self, vo, atom, nic,
                                                      base + (uint32_t)m->protos[cur_proto].max_regs + 8);
                        } else {
                            R[a] = vm_get_prop_full(self, vo, atom,
                                                    base + (uint32_t)m->protos[cur_proto].max_regs + 8);
                        }
                    }
                    if (self->has_exception) VM_SLOW_BREAK();
                    code = vm_resume_code(self, cur_proto, image);
                    VM_NEXT();
                }
                VM_CASE(OP_SET_PROP) {
                    JsVal vo = R[a];
                    JsVal vv = R[ins >> 16 & 0xFFu];
                    uint8_t ic_idx = (uint8_t)(ins >> 24 & 0xFFu);
                    if (XJS_LIKELY(val_is_obj(vo))) {
                        uint32_t oid = val_as_u32(vo);
                        JsObject *o = &self->heap.objs[oid];
                        IcEntry *ic = &self->ic_cache[cache_start + ic_idx];
                        if (XJS_LIKELY(o->shape_id == ic->shape_id && ic->holder_obj == NO_PROTO &&
                                       o->aux == NULL && (o->integrity | o->special_kind) == 0 &&
                                       oid != self->global_obj)) {
                            uint16_t slot = ic->slot_idx;
                            if (XJS_LIKELY(slot < OBJ_INLINE_SLOTS)) {
                                o->inline_slots[slot] = vv;
                            } else if (XJS_UNLIKELY(!heap_obj_write_slot(&self->heap, o, slot, vv))) {
                                VM_SLOW_BREAK();
                            }
                            if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                            VM_NEXT();
                        }
                        if (o->shape_id == ic->shape_id && o->proto_obj == ic->proto_guard &&
                            ic->proto_guard == ic->holder_obj && (ic->slot_idx & 0x8000u) != 0 &&
                            o->aux == NULL && (o->integrity | o->special_kind) == 0 &&
                            oid != self->global_obj && ic->holder_obj < self->heap.objs_len) {
                            JsObject *ho = &self->heap.objs[ic->holder_obj];
                            uint32_t di = ic->slot_idx & 0x7FFFu;
                            uint32_t atom = m->ic_atoms[cache_start + ic_idx];
                            if (ho->special_kind == OBJ_KIND_NORMAL && ho->aux != NULL &&
                                di < ho->aux->descs_len && ho->aux->descs[di].atom_id == atom &&
                                (ho->aux->descs[di].flags & (PROP_DELETED | PROP_ACCESSOR)) ==
                                    PROP_ACCESSOR) {
                                if (XJS_UNLIKELY(self->track_ic)) self->ic_hits += 1;
                                JsVal sfn = ho->aux->descs[di].setter;
                                if (!xjs_runtime_only() && val_is_func(sfn) &&
                                    val_as_u32(sfn) >= (FUNC_NATIVE_BIT | HOST_NATIVE_BASE)) {
                                    uint32_t hidx =
                                        (val_as_u32(sfn) & ~FUNC_NATIVE_BIT) - HOST_NATIVE_BASE;
                                    if (XJS_LIKELY(hidx < self->heap.host_native_count &&
                                                   self->heap.host_natives[hidx].fn_ptr != NULL)) {
                                        XjsNativeFn fn_ptr = self->heap.host_natives[hidx].fn_ptr;
                                        void *ud = self->heap.host_natives[hidx].user_data;
                                        JsVal prev_nt = self->cur_new_target;
                                        self->cur_new_target = JS_UNDEFINED;
                                        (void)fn_ptr(self->host_vm, ud, vo, 1, &vv);
                                        self->cur_new_target = prev_nt;
                                        if (XJS_UNLIKELY(self->has_exception)) VM_SLOW_BREAK();
                                        code = vm_resume_code(self, cur_proto, image);
                                        VM_NEXT();
                                    }
                                }
                                vm_call_setter(self, sfn, vo, vv,
                                               base + (uint32_t)m->protos[cur_proto].max_regs + 8,
                                               (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0);
                                if (XJS_UNLIKELY(self->has_exception)) VM_SLOW_BREAK();
                                code = vm_resume_code(self, cur_proto, image);
                                VM_NEXT();
                            }
                        }
                        if (o->aux == NULL && o->special_kind != OBJ_KIND_PROXY &&
                            o->special_kind != OBJ_KIND_EXOTIC && o->integrity == INTEGRITY_OPEN &&
                            oid != self->global_obj) {
                            if (o->shape_id == ic->shape_id && ic->holder_obj == NO_PROTO) {
                                if (!heap_obj_write_slot(&self->heap, o, ic->slot_idx, vv)) VM_SLOW_BREAK();
                                if (XJS_UNLIKELY(self->track_ic)) {
                                    self->ic_hits += 1;
                                }
                                VM_NEXT();
                            } else if (ic->holder_obj == NO_PROTO && o->shape_id == ic->trans_from &&
                                       vm_plain_store_path(self, o->proto_obj,
                                                           m->ic_atoms[cache_start + ic_idx])) {
                                o->shape_id = ic->trans_to;
                                heap_obj_write_slot(&self->heap, o, ic->trans_slot, vv);
                                if (self->heap.mem.oom) {
                                    VM_SLOW_BREAK();
                                }
                                if (self->track_ic) {
                                    self->ic_hits += 1;
                                }
                                VM_NEXT();
                            } else if (o->shape_id == ic->shape_id && o->proto_obj == ic->proto_guard &&
                                       (ic->slot_idx & 0x8000u) != 0 &&
                                       vm_cached_holder(self, ic, m->ic_atoms[cache_start + ic_idx])) {
                                JsVal sfn =
                                    self->heap.objs[ic->holder_obj].aux->descs[ic->slot_idx & 0x7FFFu].setter;
                                vm_call_setter(self, sfn, vo, vv,
                                               base + (uint32_t)m->protos[cur_proto].max_regs + 8,
                                               (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0);
                                if (self->track_ic) {
                                    self->ic_hits += 1;
                                }
                            } else {
                                if (self->track_ic) {
                                    self->ic_misses += 1;
                                }
                                uint32_t scratch = base + (uint32_t)m->protos[cur_proto].max_regs + 8;
                                bool strict = (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0;
                                vm_set_prop_obj_ic(self, oid, vo, m->ic_atoms[cache_start + ic_idx], vv, ic,
                                                   scratch, strict);
                            }
                        } else {
                            uint32_t scratch = base + (uint32_t)m->protos[cur_proto].max_regs + 8;
                            uint32_t atom = m->ic_atoms[cache_start + ic_idx];
                            bool strict = (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0;
                            if (o->special_kind != OBJ_KIND_EXOTIC ||
                                !vm_indexed_host_setter(self, o, vo, atom, vv,
                                                        &self->ic_cache[cache_start + ic_idx], scratch,
                                                        strict)) {
                                vm_set_prop_full(self, vo, atom, vv, scratch, strict);
                            }
                        }
                    } else {
                        vm_set_prop_full(self, vo, m->ic_atoms[cache_start + ic_idx], vv,
                                         base + (uint32_t)m->protos[cur_proto].max_regs + 8,
                                         (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0);
                    }
                    if (self->has_exception) VM_SLOW_BREAK();
                    code = vm_resume_code(self, cur_proto, image);
                    VM_NEXT();
                }
                VM_CASE(OP_ADD) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_i32(vb, vc)) {
                        int32_t sum;
                        if (XJS_LIKELY(!__builtin_add_overflow((int32_t)vb, (int32_t)vc, &sum))) {
                            R[a] = VAL_TAG_INT32 | (uint32_t)sum;
                        } else {
                            R[a] = val_f64((double)(int32_t)vb + (double)(int32_t)vc);
                        }
                        VM_NEXT();
                    }
                    if (val_both_f64(vb, vc)) {
                        R[a] = val_f64(val_raw_f64(vb) + val_raw_f64(vc));
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        R[a] = val_f64(val_number_f64(vb) + val_number_f64(vc));
                        VM_NEXT();
                    }
                    if ((val_is_str(vb) && (val_is_str(vc) || vc < VAL_TAG_PRIM)) ||
                        (val_is_str(vc) && vb < VAL_TAG_PRIM)) {
                        R[a] = vm_concat_strings(self, vb, vc);
                        if (XJS_UNLIKELY(self->heap.mem.oom || self->has_exception ||
                                         self->heap.alloc_since_gc >= self->heap.gc_threshold))
                            VM_SLOW_BREAK();
                        VM_NEXT();
                    }
                    if (!vm_primitive_pair(self, OP_ADD, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_both_i32(vb, vc)) {
                        int64_t s = (int64_t)val_as_i32(vb) + (int64_t)val_as_i32(vc);
                        R[a] = (s >= -2147483648 && s <= 2147483647) ? val_i32((int32_t)s) : val_f64((double)s);
                    } else if (val_is_str(vb) || val_is_str(vc)) {
                        R[a] = vm_concat_strings(self, vb, vc);
                    } else if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, OP_ADD, vb, vc);
                    } else {
                        R[a] = val_f64(val_as_f64(vb) + val_as_f64(vc));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_SUB) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_i32(vb, vc)) {
                        int32_t diff;
                        if (XJS_LIKELY(!__builtin_sub_overflow((int32_t)vb, (int32_t)vc, &diff))) {
                            R[a] = VAL_TAG_INT32 | (uint32_t)diff;
                        } else {
                            R[a] = val_f64((double)(int32_t)vb - (double)(int32_t)vc);
                        }
                        VM_NEXT();
                    }
                    if (val_both_f64(vb, vc)) {
                        R[a] = val_f64(val_raw_f64(vb) - val_raw_f64(vc));
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        R[a] = val_f64(val_number_f64(vb) - val_number_f64(vc));
                        VM_NEXT();
                    }
                    if (!vm_primitive_pair(self, OP_SUB, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_both_i32(vb, vc)) {
                        int64_t s = (int64_t)val_as_i32(vb) - (int64_t)val_as_i32(vc);
                        R[a] = (s >= -2147483648 && s <= 2147483647) ? val_i32((int32_t)s) : val_f64((double)s);
                    } else if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, OP_SUB, vb, vc);
                    } else {
                        R[a] = val_f64(vm_val_to_f64(self, vb) - vm_val_to_f64(self, vc));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_MUL) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_f64(vb, vc)) {
                        R[a] = val_f64(val_raw_f64(vb) * val_raw_f64(vc));
                        VM_NEXT();
                    }
                    if (val_both_i32(vb, vc)) {
                        int32_t ib = (int32_t)vb, ic = (int32_t)vc, prod;
                        if (XJS_LIKELY(!__builtin_mul_overflow(ib, ic, &prod))) {
                            R[a] = XJS_UNLIKELY(prod == 0 && (ib | ic) < 0)
                                       ? UINT64_C(0x8000000000000000)
                                       : (VAL_TAG_INT32 | (uint32_t)prod);
                        } else {
                            R[a] = val_f64((double)ib * (double)ic);
                        }
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        R[a] = val_f64(val_number_f64(vb) * val_number_f64(vc));
                        VM_NEXT();
                    }
                    if (!vm_primitive_pair(self, OP_MUL, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_both_i32(vb, vc)) {
                        int64_t p = (int64_t)val_as_i32(vb) * (int64_t)val_as_i32(vc);
                        if (p == 0 && (val_as_i32(vb) | val_as_i32(vc)) < 0) {
                            R[a] = UINT64_C(0x8000000000000000);
                        } else {
                            R[a] = (p >= -2147483648 && p <= 2147483647) ? val_i32((int32_t)p)
                                                                         : val_f64((double)p);
                        }
                    } else if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, OP_MUL, vb, vc);
                    } else {
                        R[a] = val_f64(vm_val_to_f64(self, vb) * vm_val_to_f64(self, vc));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_FOR_LT_INC) {
                    if (XJS_UNLIKELY(self->open_upval_head != FREE_NONE)) {
                        vm_close_upvals(self, base + (uint32_t)a);
                    }
                    JsVal vi = R[a];
                    JsVal vl = R[(uint32_t)a + 1];
                    if (XJS_LIKELY(val_both_i32(vi, vl) && (int32_t)vi < 2147483647)) {
                        int32_t next_i = (int32_t)vi + 1;
                        R[a] = VAL_TAG_INT32 | (uint32_t)next_i;
                        if (next_i >= (int32_t)vl) {
                            VM_NEXT();
                        }
                    } else {
                        if (!val_is_num(vi)) {
                            vi = vm_numeric_primitive(self, vi, false);
                            if (self->has_exception || self->heap.mem.oom) {
                                VM_SLOW_BREAK();
                            }
                        }
                        JsVal next = val_is_bigint(vi) ? vm_big_binary(self, OP_ADD, vi, val_bigint(1))
                                                       : val_num(vm_val_to_f64(self, vi) + 1.0);
                        if (self->has_exception || self->heap.mem.oom) {
                            VM_SLOW_BREAK();
                        }
                        R[a] = next;
                        if (!val_is_num(vl) && !vm_primitive_pair(self, OP_LT, &next, &vl)) {
                            VM_SLOW_BREAK();
                        }
                        code = vm_resume_code(self, cur_proto, image);
                        bool repeat = (val_is_bigint(next) || val_is_bigint(vl))
                                          ? (vm_big_compare(self, next, vl) < 0)
                                          : (vm_val_to_f64(self, next) < vm_val_to_f64(self, vl));
                        if (!repeat) {
                            VM_NEXT();
                        }
                    }
                    int32_t off = dec_sbx(ins);
                    pc = (uint32_t)((int32_t)pc + off);
                    if (off >= 0) VM_NEXT();
                    goto L_BACK_EDGE;
                }
                VM_CASE(OP_JMP_FALSE) {
                    if (vm_truthy_inline(self, m, R[a])) {
                        VM_NEXT();
                    }
                    int32_t off = dec_sbx(ins);
                    pc = (uint32_t)((int32_t)pc + off);
                    if (off >= 0) VM_NEXT();
                    goto L_BACK_EDGE;
                }
                VM_CASE(OP_JMP_TRUE) {
                    if (!vm_truthy_inline(self, m, R[a])) {
                        VM_NEXT();
                    }
                    int32_t off = dec_sbx(ins);
                    pc = (uint32_t)((int32_t)pc + off);
                    if (off >= 0) VM_NEXT();
                    goto L_BACK_EDGE;
                }
                VM_CASE(OP_JMP) {
                    int32_t off = dec_sbx(ins);
                    pc = (uint32_t)((int32_t)pc + off);
                    if (off >= 0) VM_NEXT();
                L_BACK_EDGE:;
                    {
                        if (self->heap.mem.oom) {
                            self->has_error = true;
                            return JS_UNDEFINED;
                        }
                        if (self->interrupt_fn != NULL) {
                            self->interrupt_tick += 1;
                            if (self->interrupt_tick >= 4096) {
                                if (!vm_poll_interrupt(self, false)) {
                                    return JS_UNDEFINED;
                                }
                                code = module_code_for(m, cur_proto);
                            }
                        }
                        if (self->heap.alloc_since_gc >= self->heap.gc_threshold) {
                            vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs, cur_closure,
                                      cur_this);
                            code = module_code_for(m, cur_proto);
                        }
#ifndef XJS_NO_JIT
                        {
                            JitDispatchFn jfn = vm_active_jit(self);
                            if (jfn) {
                                if ((pc != self->skipped_loop || cur_proto != self->skipped_loop_proto) &&
                                    cur_async_frame == FREE_NONE && !self->track_ic &&
                                    (op != OP_FOR_LT_INC || !vm_has_open_upval_ge(self, base + (uint32_t)a))) {
                                    JsVal jret = JS_UNDEFINED;
                                    uint32_t rel = pc - m->protos[cur_proto].code_off;
                                    uint32_t budget = vm_jit_budget(self, base);
                                    int32_t jrc = jfn(self->jit_ctx, self, cur_proto, rel, R, cur_closure,
                                                      cur_this, &jret, budget, child_pc);
                                    if (jrc == 0) {
                                        vm_close_upvals(self, base);
                                        if (self->frame_depth <= stop_depth) {
                                            return jret;
                                        }
                                        self->frame_depth -= 1;
                                        CallFrame *cf = &self->frames[checked_index(self->frame_depth, self->frame_limit)];
                                        cur_this = vm_finish_call(self, cf, jret, cur_this);
                                        cur_proto = cf->proto_idx;
                                        cur_closure = cf->closure_id;
                                        self->active_proto = cur_proto;
                                        image = module_image_at(m, cur_proto);
                                        code = image ? image->code : m->code;
                                        cache_start = m->protos[cur_proto].ic_base;
                                        pc = cf->pc;
                                        base = cf->base;
                                        R = &regs[base];
                                    } else if (jrc == JIT_SKIP_SITE) {
                                        self->skipped_loop = pc;
                                        self->skipped_loop_proto = cur_proto;
                                    } else if (jrc > 0) {
                                        // An ARM32 loop can call the host, which may
                                        // throw, load a new image or grow the code table.
                                        if (self->has_exception) {
                                            VM_SLOW_BREAK();
                                        }
                                        if (self->has_error || self->heap.mem.oom) {
                                            self->has_error = true;
                                            return JS_UNDEFINED;
                                        }
                                        image = module_image_at(m, cur_proto);
                                        code = image ? image->code : m->code;
                                        pc = m->protos[cur_proto].code_off + (uint32_t)(jrc - 1);
                                        if (self->interrupt_tick >= 4096 && child_pc[0] == 0) {
                                            if (!vm_poll_interrupt(self, false)) {
                                                return JS_UNDEFINED;
                                            }
                                            code = module_code_for(m, cur_proto);
                                        }
                                    }
                                }
                            }
                        }
#endif
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_NOP) {
                    VM_NEXT();
                }
                VM_CASE(OP_MOV) {
                    R[a] = R[ins >> 16 & 0xFFu];
                    VM_NEXT();
                }
                VM_CASE(OP_THIS) {
                    R[a] = cur_this;
                    VM_NEXT();
                }
                VM_CASE(OP_CALL_DIRECT) {
                    uint32_t callee = (uint8_t)(ins >> 16);
                    if (XJS_UNLIKELY(image != NULL)) callee += image->proto_base;
                    uint8_t argc = (uint8_t)(ins >> 24);
                    uint32_t closure = NO_CLOSURE;
                    JsVal receiver = JS_UNDEFINED;
                    JsVal *args = R + a + 1;
                    uint32_t first = base + a + 1;
                    goto L_ENTER_JS_CALL;
                VM_CASE(OP_CALL)
                VM_CASE(OP_CALL_METHOD)
                    argc = op == OP_CALL ? (uint8_t)(ins >> 16) : (uint8_t)(ins >> 24);
                    receiver = op == OP_CALL_METHOD ? R[(uint8_t)(ins >> 16)] : JS_UNDEFINED;
                    args = R + a + 1;
                    first = base + a + 1;
                    {
                        JsVal fn_v = R[a];
                        uint32_t raw = val_as_u32(fn_v);
                        self->active_pc = pc > 0 ? pc - 1u : 0u;
                        for (int uw = 0;
                             XJS_UNLIKELY(uw < 4 && fn_v == self->stdlib_func_call_val && val_is_func(receiver) &&
                                          (val_as_u32(receiver) & FUNC_CLASS_BIT) == 0);
                             uw++) {
                            fn_v = receiver;
                            raw = val_as_u32(fn_v);
                            if (argc > 0) {
                                receiver = args[0];
                                args += 1;
                                first += 1;
                                argc -= 1;
                            } else {
                                receiver = JS_UNDEFINED;
                            }
                        }
                        if (XJS_UNLIKELY(fn_v == self->stdlib_func_apply_val && val_is_func(receiver) &&
                                         (val_as_u32(receiver) & FUNC_CLASS_BIT) == 0)) {
                            if (argc <= 1 || args[1] == JS_UNDEFINED || args[1] == JS_NULL) {
                                fn_v = receiver;
                                raw = val_as_u32(fn_v);
                                receiver = argc > 0 ? args[0] : JS_UNDEFINED;
                                argc = 0;
                            } else if (val_is_arr(args[1])) {
                                uint32_t aid = val_as_u32(args[1]);
                                JsArray *arr = &self->heap.arrs[aid];
                                uint32_t alen = arr->len;
                                uint32_t afirst = base + (uint32_t)m->protos[cur_proto].max_regs + 2u;
                                if (first + 1u > afirst) afirst = first + 1u;
                                if (XJS_LIKELY(arr->indexed_props == 0 && !arr->sparse && alen <= 64u &&
                                               afirst + alen + 264u < self->reg_cap &&
                                               !vm_indexed_parent(self, aid))) {
                                    JsVal new_recv = args[0];
                                    JsVal *nargs = &regs[afirst];
                                    for (uint32_t k = 0; k < alen; k++) {
                                        nargs[k] = array_has(arr, k) ? arr->data[k] : JS_UNDEFINED;
                                    }
                                    uint32_t asp = afirst + alen + 4u;
                                    if (asp > self->reg_sp) self->reg_sp = asp;
                                    fn_v = receiver;
                                    raw = val_as_u32(fn_v);
                                    receiver = new_recv;
                                    first = afirst;
                                    args = nargs;
                                    argc = (uint8_t)alen;
                                }
                            }
                        }
                        if (XJS_UNLIKELY(!val_is_func(fn_v))) {
                            R[a] = vm_call_value_at(self, fn_v, receiver, args, argc, first + argc + 1,
                                                    JS_UNDEFINED);
                            VM_SLOW_BREAK();
                        }
                        if (raw & FUNC_NATIVE_BIT) {
                            uint32_t nid = raw & ~FUNC_NATIVE_BIT;
                            if (nid == NATIVE_MATH_SQRT && XJS_LIKELY(argc >= 1 && args[0] < VAL_TAG_PRIM)) {
                                R[a] = val_f64(sqrt(val_number_f64(args[0])));
                                VM_NEXT();
                            }
                            if ((uint32_t)(nid - NATIVE_COLLECTION) < 48u && XJS_LIKELY(val_is_obj(receiver))) {
                                uint32_t cid_op = nid - NATIVE_COLLECTION;
                                uint8_t ckind = (uint8_t)(cid_op >> 4);
                                uint32_t cmeth = cid_op & 15u;
                                JsObject *co = &self->heap.objs[val_as_u32(receiver)];
                                if (XJS_LIKELY(cmeth <= 3u && (ckind == OBJ_KIND_MAP || ckind == OBJ_KIND_SET) &&
                                               co->special_kind == ckind)) {
                                    uint32_t mid = (uint32_t)(size_t)co->native_ptr;
                                    JsVal ckey = argc > 0 ? args[0] : JS_UNDEFINED;
                                    if (XJS_UNLIKELY(val_is_f64(ckey) && val_raw_f64(ckey) == 0.0)) {
                                        ckey = val_i32(0);
                                    }
                                    if (cmeth == 0u) {
                                        R[a] = heap_map_get(&self->heap, m, mid, ckey);
                                    } else if (cmeth == 1u) {
                                        JsVal cval = ckind == OBJ_KIND_SET ? JS_TRUE : (argc > 1 ? args[1] : JS_UNDEFINED);
                                        heap_map_set(&self->heap, m, mid, ckey, cval);
                                        R[a] = receiver;
                                    } else if (cmeth == 2u) {
                                        R[a] = val_bool(heap_map_has(&self->heap, m, mid, ckey));
                                    } else {
                                        R[a] = val_bool(heap_map_delete(&self->heap, m, mid, ckey));
                                    }
                                    if (XJS_UNLIKELY(self->heap.mem.oom)) VM_SLOW_BREAK();
                                    VM_NEXT();
                                }
                            }
                            if (!xjs_runtime_only() && nid >= HOST_NATIVE_BASE) {
                                uint32_t hidx = nid - HOST_NATIVE_BASE;
                                if (XJS_LIKELY(hidx < self->heap.host_native_count &&
                                               self->heap.host_natives[hidx].fn_ptr != NULL)) {
                                    XjsNativeFn fn_ptr = self->heap.host_natives[hidx].fn_ptr;
                                    void *ud = self->heap.host_natives[hidx].user_data;
                                    JsVal prev_nt = self->cur_new_target;
                                    self->cur_new_target = JS_UNDEFINED;
                                    R[a] = fn_ptr(self->host_vm, ud, receiver, argc, args);
                                    self->cur_new_target = prev_nt;
                                    if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom ||
                                                     self->has_error))
                                        VM_SLOW_BREAK();
                                    if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
                                        vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u,
                                                  cur_closure, cur_this);
                                    }
                                    code = vm_resume_code(self, cur_proto, image);
                                    VM_NEXT();
                                }
                            }
                            if (XJS_UNLIKELY(nid == NATIVE_JSON_PARSE && self->heap.mem.limit != 0 &&
                                             self->heap.mem.live_bytes >= (self->heap.mem.limit >> 1) &&
                                             argc > 0 && val_is_str(args[0]) &&
                                             (val_as_u32(args[0]) & STR_SHARED_BIT) == 0 &&
                                             self->heap.strs[val_as_u32(args[0])].len >= 16384u)) {
                                R[a] = receiver;
                                uint32_t gc_top = base + (uint32_t)m->protos[cur_proto].max_regs + 8u;
                                if (first + (uint32_t)argc + 4u > gc_top) gc_top = first + (uint32_t)argc + 4u;
                                vm_run_gc(self, gc_top, cur_closure, cur_this);
                            }
                            R[a] = vm_call_native(self, nid, receiver, args, argc, JS_UNDEFINED);
                            if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom || self->has_error))
                                VM_SLOW_BREAK();
                            if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
                                vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u,
                                          cur_closure, cur_this);
                            }
                            code = vm_resume_code(self, cur_proto, image);
                            VM_NEXT();
                        }
                        if (XJS_UNLIKELY((raw & (FUNC_RESOLVER_BIT | FUNC_CLASS_BIT)) != 0)) {
                            if (raw & FUNC_RESOLVER_BIT) {
                                vm_call_resolver_fn(self, raw, args, argc);
                                R[a] = JS_UNDEFINED;
                            } else {
                                JsClass *cls = &self->heap.classes[raw & ~FUNC_CLASS_BIT];
                                if (cls->is_builtin_error) {
                                    R[a] = vm_make_builtin_error(self, raw & ~FUNC_CLASS_BIT, args, argc);
                                } else if (val_is_func(cls->ctor_fn)) {
                                    R[a] = vm_call_value_at(self, cls->ctor_fn, receiver, args, argc,
                                                            first + argc + 1, JS_UNDEFINED);
                                } else {
                                    R[a] = JS_UNDEFINED;
                                }
                            }
                            VM_SLOW_BREAK();
                        }
                        if (raw & FUNC_CLOSURE_BIT) {
                            closure = raw & ~FUNC_CLOSURE_BIT;
                            callee = self->heap.closures[closure].proto_idx;
                        } else {
                            closure = NO_CLOSURE;
                            callee = raw;
                        }
                    }
                L_ENTER_JS_CALL:;
                    const FnProto *fn = &m->protos[callee];
                    uint16_t fn_flags = fn->flags;
                    if (!(fn_flags & FN_FLAG_STRICT)) {
                        if (receiver == JS_UNDEFINED || receiver == JS_NULL) {
                            receiver = self->global_obj != NO_PROTO ? val_obj(self->global_obj) : receiver;
                        } else if (XJS_UNLIKELY(!vm_object_like(receiver))) {
                            receiver = vm_to_object(self, receiver);
                        }
                    }
                    if (XJS_UNLIKELY((fn_flags & (FN_FLAG_ASYNC | FN_FLAG_GENERATOR)) != 0)) {
                        R[a] =
                            vm_start_async_call(self, callee, closure, receiver, args, argc, first + argc + 1);
                        VM_SLOW_BREAK();
                    }
                    if (XJS_UNLIKELY(self->frame_depth >= self->frame_limit ||
                                     first + 264 >= self->reg_cap)) {
                        vm_can_enter_frame(self, first);
                        VM_SLOW_BREAK();
                    }

                    int32_t resume = 0;
                    bool pending = false;
#ifndef XJS_NO_JIT
                    if (child_pc[0]) {
                        resume = (int32_t)child_pc[checked_index(child_pc[0], 65)];
                        --child_pc[0];
                    }
#endif
                    if (!resume) {
                        uint32_t mr = fn->max_regs;
                        for (uint32_t i = argc; i < mr; ++i)
                            args[i] = JS_UNDEFINED;
#ifndef XJS_NO_JIT
                        JitDispatchFn dispatch = vm_active_jit(self);
                        unsigned allowed = FN_FLAG_STRICT | FN_METADATA;
                        if (op != OP_CALL_DIRECT) allowed |= FN_FLAG_ARROW;
                        if (dispatch && self->skipped_entry != callee && !self->track_ic &&
                            !(fn_flags & ~allowed) && argc == fn->arity &&
                            first + mr + 64 < self->reg_cap) {
                            JsVal result = JS_UNDEFINED;
                            resume = dispatch(self->jit_ctx, self, callee, 0, args, closure, receiver, &result,
                                              vm_jit_budget(self, first), child_pc);
                            if (resume == JIT_SKIP_SITE) self->skipped_entry = callee;
                            if (!resume) {
                                R[a] = result;
                                VM_NEXT();
                            }
                            fn = &m->protos[callee];
                            fn_flags = fn->flags;
                        }
#endif
                    }
#ifndef XJS_NO_JIT
                    pending = child_pc[0] != 0;
#endif
                    CallFrame *caller = &self->frames[self->frame_depth];
                    caller->proto_idx = cur_proto;
                    caller->closure_id = cur_closure;
                    caller->pc = pc;
                    caller->base = base;
                    caller->ret_slot = base + a;
                    caller->argc = argc;
                    caller->this_val = cur_this;
                    if (XJS_UNLIKELY((fn_flags & FN_FLAG_HAS_ARGS) != 0)) {
                        caller->call_flags = CALL_FLAG_HAS_ARGS;
                        caller->args_val = vm_copy_arguments(self, args, argc);
                    } else {
                        caller->call_flags = 0;
                    }
                    ++self->frame_depth;
                    uint32_t prev_proto = cur_proto;
                    cur_proto = callee;
                    cur_closure = closure;
                    cur_this = receiver;
                    base = first;
                    R = args;
                    uint32_t sp = first + (uint32_t)fn->max_regs + 8u;
                    if (sp > self->reg_sp) self->reg_sp = sp;
                    if (self->interrupt_fn != NULL && !pending &&
                        XJS_UNLIKELY((resume <= 0 ? ++self->interrupt_tick : self->interrupt_tick) >= 4096)) {
                        if (!vm_poll_interrupt(self, false)) return JS_UNDEFINED;
                        fn = &m->protos[callee];
                        fn_flags = fn->flags;
                        code = image ? image->code : m->code;
                    }
                    if (XJS_UNLIKELY(resume > 0)) {
                        pc = fn->code_off + (uint32_t)(resume - 1);
                    } else {
                        if (XJS_UNLIKELY((fn_flags & FN_FLAG_HAS_REST) != 0))
                            vm_pack_rest_args(self, R, fn->arity, argc);
                        pc = fn->code_off;
                    }
                    if (callee != prev_proto) {
                        self->active_proto = callee;
                        cache_start = fn->ic_base;
                        if (XJS_UNLIKELY((callee < m->proto_images_len) | (image != NULL))) {
                            XjbImage *next_img = callee < m->proto_images_len ? m->proto_images[callee] : NULL;
                            if (next_img != image) {
                                image = next_img;
                                code = image ? image->code : m->code;
                            }
                        }
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_RET_UNDEF) {
                    ins = 0;
                    goto L_RET_UNDEF_ENTRY;
                }
                VM_CASE(OP_RET) {
                    JsVal ret_v;
                    if (false) {
                    L_RET_UNDEF_ENTRY:
                        ret_v = JS_UNDEFINED;
                    } else {
                        ret_v = R[a];
                    }
                    if (XJS_UNLIKELY(self->try_depth > stop_try_depth)) {
                        uint32_t handler = vm_enter_cleanup(self, base, stop_try_depth, ret_v, 2);
                        if (handler != FREE_NONE) {
                            pc = handler;
                            VM_NEXT();
                        }
                    }
                    if (XJS_UNLIKELY(self->open_upval_head != FREE_NONE)) {
                        vm_close_upvals(self, base);
                    }
                    if (XJS_UNLIKELY(self->frame_depth <= stop_depth)) {
                        return ret_v;
                    }
                    self->frame_depth -= 1;
                    CallFrame *cf = &self->frames[self->frame_depth];
                    if (XJS_LIKELY((cf->call_flags & (CALL_FLAG_CONSTRUCT | CALL_FLAG_SUPER)) == 0)) {
                        regs[cf->ret_slot] = ret_v;
                        cur_this = cf->this_val;
                    } else {
                        cur_this = vm_finish_call(self, cf, ret_v, cur_this);
                    }
                    uint32_t next_proto = cf->proto_idx;
                    cur_closure = cf->closure_id;
                    pc = cf->pc;
                    base = cf->base;
                    R = &regs[base];
                    if (next_proto != cur_proto) {
                        cur_proto = next_proto;
                        self->active_proto = cur_proto;
                        cache_start = m->protos[cur_proto].ic_base;
                        if (XJS_UNLIKELY((cur_proto < m->proto_images_len) | (image != NULL))) {
                            XjbImage *next_img =
                                cur_proto < m->proto_images_len ? m->proto_images[cur_proto] : NULL;
                            if (next_img != image) {
                                image = next_img;
                                code = image ? image->code : m->code;
                            }
                        }
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_FINALLY_END)
                VM_CASE(OP_LEAVE)
                VM_CASE(OP_DELEGATE_END) {
                    uint32_t completion = 2;
                    JsVal fin_v = JS_UNDEFINED;
                    if (op == OP_LEAVE) {
                        completion = 3 + (uint32_t)a;
                        fin_v = val_i32((int32_t)pc + dec_sbx(ins));
                    } else if (op == OP_FINALLY_END) {
                        completion = val_as_u32(R[(uint32_t)a + 1]);
                        if (completion == 0) {
                            VM_NEXT();
                        }
                        fin_v = R[a];
                        if (completion == 1) {
                            self->exception_val = fin_v;
                            self->has_exception = true;
                            VM_SLOW_BREAK();
                        }
                    } else {
                        if (val_as_u32(R[dec_b(ins)]) != RESUME_RETURN) {
                            VM_NEXT();
                        }
                        fin_v = R[a];
                    }
                    if (self->try_depth > stop_try_depth) {
                        uint32_t handler = vm_enter_cleanup(self, base, stop_try_depth, fin_v, completion);
                        if (handler != FREE_NONE) {
                            pc = handler;
                            VM_NEXT();
                        }
                    }
                    if (completion >= 3) {
                        pc = val_as_u32(fin_v);
                        VM_NEXT();
                    }
                    R[0] = fin_v;
                    a = 0;
                    goto L_OP_RET;
                }
                VM_CASE(OP_LOADK) {
                    R[a] = XJS_LIKELY(image == NULL) ? m->consts[ins >> 16] : image_constant(image, ins >> 16);
                    VM_NEXT();
                }
                VM_CASE(OP_CONST_HIGH) {
                    if (pc >= (image != NULL ? image->code_len : m->code_len)) {
                        vm_throw_type_error(self, STR("Missing constant operand"));
                        return JS_UNDEFINED;
                    }
                    uint32_t low = code[pc];
                    pc += 1;
                    uint32_t k = (ins & 0xFFFF0000u) | low >> 16;
                    if (k >= (image != NULL ? image->constants_len : m->consts_len)) {
                        vm_throw_type_error(self, STR("Invalid constant operand"));
                        return JS_UNDEFINED;
                    }
                    uint8_t target = dec_a(low);
                    if (dec_op(low) == OP_LOADK) {
                        R[target] = image != NULL ? image_constant(image, k) : m->consts[k];
                        VM_NEXT();
                    }
                    if (dec_op(low) == OP_LOAD_BIGINT) {
                        R[target] =
                            vm_to_bigint(self, image != NULL ? image_constant(image, k) : m->consts[k], true);
                    } else if (dec_op(low) == OP_TEMPLATE) {
                        R[target] = vm_template_object(self, k, image);
                    } else {
                        vm_throw_type_error(self, STR("Invalid constant opcode"));
                        return JS_UNDEFINED;
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_LOAD_BIGINT) {
                    R[a] = vm_to_bigint(
                        self, image != NULL ? image_constant(image, ins >> 16) : m->consts[dec_bx(ins)], true);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_LOADI) {
                    R[a] = val_i32((int32_t)(ins >> 16 & 0xFFFFu) - SBX_BIAS);
                    VM_NEXT();
                }
                VM_CASE(OP_ADDI)
                VM_CASE(OP_JS_ADDI)
                VM_CASE(OP_SUBI) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    int8_t imm = (int8_t)(ins >> 24);
                    if (val_is_i32(vb)) {
                        int32_t res;
                        if (XJS_LIKELY(!__builtin_add_overflow((int32_t)vb, (int32_t)imm, &res))) {
                            R[a] = VAL_TAG_INT32 | (uint32_t)res;
                        } else {
                            R[a] = val_f64((double)(int32_t)vb + (double)imm);
                        }
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_INT32) {
                        R[a] = val_f64(val_raw_f64(vb) + (double)imm);
                        VM_NEXT();
                    }
                    vb = vm_numeric_primitive(self, vb, op == OP_JS_ADDI);
                    if (self->has_exception || self->heap.mem.oom) {
                        VM_SLOW_BREAK();
                    }
                    if (op == OP_ADDI && a != (ins >> 16 & 0xFFu)) {
                        if (!val_is_bigint(vb)) {
                            vb = vm_val_to_num(self, vb);
                        }
                        R[ins >> 16 & 0xFFu] = vb;
                    }
                    if (val_is_i32(vb)) {
                        int64_t s = (int64_t)val_as_i32(vb) + (int64_t)imm;
                        R[a] = (s >= -2147483648 && s <= 2147483647) ? val_i32((int32_t)s) : val_f64((double)s);
                    } else if (op == OP_JS_ADDI && val_is_str(vb)) {
                        R[a] = vm_concat_strings(self, vb, val_i32((int32_t)imm));
                    } else if (val_is_bigint(vb)) {
                        if (op != OP_ADDI) {
                            vm_throw_type_error(self, STR("Cannot mix BigInt and Number"));
                        } else {
                            R[a] = vm_big_binary(self, imm < 0 ? OP_SUB : OP_ADD, vb, val_bigint(1));
                        }
                    } else {
                        R[a] = val_f64(vm_val_to_f64(self, vb) + (double)imm);
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_DIV) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_f64(vb, vc)) {
                        R[a] = val_f64(val_raw_f64(vb) / val_raw_f64(vc));
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        R[a] = val_f64(val_number_f64(vb) / val_number_f64(vc));
                        VM_NEXT();
                    }
                    if (!vm_primitive_pair(self, OP_DIV, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, OP_DIV, vb, vc);
                    } else {
                        R[a] = val_f64(vm_val_to_f64(self, vb) / vm_val_to_f64(self, vc));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_LT) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    bool cmp;
                    if (val_both_i32(vb, vc)) {
                        cmp = (int32_t)vb < (int32_t)vc;
                    } else if (val_both_f64(vb, vc)) {
                        cmp = val_raw_f64(vb) < val_raw_f64(vc);
                    } else if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        cmp = val_number_f64(vb) < val_number_f64(vc);
                    } else {
                        if (!vm_relational_pair(self, ins, &vb, &vc)) {
                            VM_SLOW_BREAK();
                        }
                        code = vm_resume_code(self, cur_proto, image);
                        if (val_both_i32(vb, vc)) {
                            cmp = (int32_t)vb < (int32_t)vc;
                        } else if (val_is_str(vb) && val_is_str(vc)) {
                            cmp = vm_str_compare(self, vb, vc) < 0;
                        } else if (val_is_bigint(vb) || val_is_bigint(vc)) {
                            cmp = vm_big_compare(self, vb, vc) < 0;
                        } else {
                            cmp = vm_val_to_f64(self, vb) < vm_val_to_f64(self, vc);
                        }
                    }
                    R[a] = val_bool(cmp);
                    uint32_t nins = code[pc];
                    uint8_t nop = (uint8_t)(nins & 0xFFu);
                    if ((nop == OP_JMP_FALSE || nop == OP_JMP_TRUE) && (uint8_t)(nins >> 8) == a) {
                        if (cmp != (nop == OP_JMP_TRUE)) {
                            pc += 1;
                            VM_NEXT();
                        }
                        int32_t off = dec_sbx(nins);
                        if (off >= 0) {
                            pc = (uint32_t)((int32_t)(pc + 1) + off);
                            VM_NEXT();
                        }
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_GET_ELEM) {
                    JsVal va = R[ins >> 16 & 0xFFu];
                    JsVal vi = R[ins >> 24 & 0xFFu];
                    if (val_is_i32(vi)) {
                        uint32_t idx = val_as_u32(vi);
                        if (val_is_arr(va)) {
                            JsArray *arr = &self->heap.arrs[val_as_u32(va)];
                            if (val_as_i32(vi) >= 0 && arr->indexed_props == 0 && array_has(arr, idx)) {
                                R[a] = arr->data[idx];
                                VM_NEXT();
                            }
                            if (val_as_i32(vi) >= 0) {
                                R[a] = vm_array_element(self, val_as_u32(va), idx, FREE_NONE);
                            } else {
                                R[a] =
                                    vm_get_prop_full(self, va, vm_val_to_key_atom(self, vi), self->reg_sp + 8);
                            }
                            VM_SLOW_BREAK();
                        }
                        if (val_is_typed(va)) {
                            JsTypedArray *t = &self->heap.typeds[val_as_u32(va)];
                            if (typed_elements(t->kind)) {
                                if (idx >= t->len) {
                                    R[a] = JS_UNDEFINED;
                                } else if (t->kind == TYPED_UINT8) {
                                    R[a] = val_i32((int32_t)t->data[idx]);
                                } else if (t->kind == TYPED_FLOAT32) {
                                    R[a] = val_f64((double)((float *)t->data)[idx]);
                                } else {
                                    R[a] = heap_typed_get(&self->heap, val_as_u32(va), idx);
                                }
                                VM_NEXT();
                            }
                        }
                        if (val_is_str(va)) {
                            R[a] = vm_unit_string(self, vm_text_at(self, va, idx, false));
                            VM_SLOW_BREAK();
                        }
                    }
                    if (va == JS_NULL || va == JS_UNDEFINED) {
                        vm_throw_type_error(self, STR("Cannot read property of null or undefined"));
                        VM_SLOW_BREAK();
                    }
                    uint32_t ka = vm_property_key(self, vi, &R[ins >> 24]);
                    if (self->has_exception || self->heap.mem.oom) {
                        VM_SLOW_BREAK();
                    }
                    if (val_is_obj(va)) {
                        JsObject *o = &self->heap.objs[val_as_u32(va)];
                        if (o->aux == NULL && o->special_kind == OBJ_KIND_NORMAL) {
                            int32_t slot = heap_shape_lookup(&self->heap, o->shape_id, ka);
                            if (slot >= 0) {
                                R[a] = heap_obj_read_slot(o, (uint16_t)slot);
                                VM_NEXT();
                            }
                        }
                    }
                    R[a] = vm_get_prop_full(self, va, ka, base + (uint32_t)m->protos[cur_proto].max_regs + 8);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_SET_ELEM) {
                    JsVal va = R[a];
                    JsVal vi = R[ins >> 16 & 0xFFu];
                    JsVal vv = R[ins >> 24 & 0xFFu];
                    if (val_is_i32(vi) && val_as_i32(vi) >= 0) {
                        uint32_t idx = val_as_u32(vi);
                        if (val_is_arr(va)) {
                            JsArray *arr = &self->heap.arrs[val_as_u32(va)];
                            if (arr->indexed_props != 0 || arr->fixed_length != 0 ||
                                (self->array_proto_obj != NO_PROTO && !array_has(arr, idx) &&
                                 vm_indexed_parent(self, val_as_u32(va)))) {
                                vm_write_element(self, val_as_u32(va), vm_val_to_key_atom(self, vi), idx, vv,
                                                 (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0);
                                VM_SLOW_BREAK();
                            }
                            if (idx < arr->len) {
                                arr->data[idx] = vv;
                            } else {
                                heap_arr_set(&self->heap, val_as_u32(va), idx, vv);
                            }
                            VM_NEXT();
                        }
                        if (val_is_typed(va)) {
                            JsTypedArray *t = &self->heap.typeds[val_as_u32(va)];
                            if (typed_elements(t->kind)) {
                                if ((t->flags & BUF_IMMUTABLE) != 0) {
                                    if ((m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0) {
                                        vm_throw_type_error(self, STR("Immutable typed array"));
                                    }
                                    VM_SLOW_BREAK();
                                }
                                if (idx < t->len) {
                                    if (t->kind == TYPED_UINT8 && val_is_i32(vv)) {
                                        t->data[idx] = (uint8_t)val_as_u32(vv);
                                        VM_NEXT();
                                    }
                                    if (t->kind == TYPED_FLOAT32 && val_is_num(vv)) {
                                        ((float *)t->data)[idx] = (float)val_as_f64(vv);
                                        VM_NEXT();
                                    }
                                }
                                vm_typed_write(self, val_as_u32(va), idx, vv);
                                VM_SLOW_BREAK();
                            }
                        }
                    }
                    if (va == JS_NULL || va == JS_UNDEFINED) {
                        vm_throw_type_error(self, STR("Cannot write property"));
                        VM_SLOW_BREAK();
                    }
                    uint32_t ka = vm_property_key(self, vi, NULL);
                    if (self->has_exception || self->heap.mem.oom) {
                        VM_SLOW_BREAK();
                    }
                    vm_set_prop_full(self, va, ka, vv, base + (uint32_t)m->protos[cur_proto].max_regs + 8,
                                     (m->protos[cur_proto].flags & FN_FLAG_STRICT) != 0);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_NEW_OBJ) {
                    uint32_t oid = heap_new_object(&self->heap);
                    R[a] = val_obj(oid);
                    if (XJS_UNLIKELY(self->heap.mem.oom)) {
                        VM_SLOW_BREAK();
                    }
                    uint8_t ob_mode = dec_b(ins);
                    if (XJS_UNLIKELY(ob_mode == 1)) {
                        self->heap.objs[oid].special_kind = OBJ_KIND_NAMESPACE;
                    } else {
                        uint8_t fhint = dec_c(ins);
                        if (fhint > OBJ_INLINE_SLOTS) {
                            heap_grow_slots(&self->heap, &self->heap.objs[oid],
                                            (uint16_t)((uint32_t)fhint - OBJ_INLINE_SLOTS - 1u));
                            if (XJS_UNLIKELY(self->heap.mem.oom)) {
                                VM_SLOW_BREAK();
                            }
                        }
                        pc = vm_literal_fields(self, pc, cur_proto, cur_closure, a, R);
                        if (XJS_UNLIKELY(self->heap.mem.oom)) {
                            VM_SLOW_BREAK();
                        }
                    }
                    if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
                        vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u, cur_closure,
                                  cur_this);
                        code = vm_resume_code(self, cur_proto, image);
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_EQ)
                VM_CASE(OP_NE) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24 & 0xFFu];
                    bool eq;
                    if (vb == vc) {
                        eq = XJS_LIKELY(vb >= VAL_TAG_INT32) || val_raw_f64(vb) == val_raw_f64(vc);
                    } else if (vb >= VAL_TAG_PRIM || vc >= VAL_TAG_PRIM) {
                        if (XJS_LIKELY(((vb ^ vc) & VAL_TAG_MASK) != 0)) {
                            eq = false;
                        } else if (val_is_str(vb)) {
                            eq = ((vb & vc) & (uint64_t)STR_SHARED_BIT) == 0 && vm_str_equals(self, vb, vc);
                        } else {
                            eq = XJS_UNLIKELY(val_is_heap_bigint(vb)) && heap_big_equal(&self->heap, vb, vc);
                        }
                    } else if (val_both_i32(vb, vc)) {
                        eq = false;
                    } else {
                        eq = val_number_f64(vb) == val_number_f64(vc);
                    }
                    bool res = (op == OP_EQ) ? eq : !eq;
                    R[a] = val_bool(res);
                    uint32_t nins = code[pc];
                    uint8_t nop = (uint8_t)(nins & 0xFFu);
                    if ((nop == OP_JMP_FALSE || nop == OP_JMP_TRUE) && (uint8_t)(nins >> 8) == a) {
                        if (res != (nop == OP_JMP_TRUE)) {
                            pc += 1;
                            VM_NEXT();
                        }
                        int32_t off = dec_sbx(nins);
                        if (off >= 0) {
                            pc = (uint32_t)((int32_t)(pc + 1) + off);
                            VM_NEXT();
                        }
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_GET_UPVAL) {
                    R[a] = vm_read_capture(self, cur_closure, dec_b(ins));
                    VM_NEXT();
                }
                VM_CASE(OP_SET_UPVAL) {
                    JsClosure *scl = &self->heap.closures[cur_closure];
                    uint32_t uid = closure_upval_ptr(scl)[a];
                    JsUpval *u = &self->heap.upvals[uid];
                    JsVal vv = R[ins >> 16 & 0xFFu];
                    if (u->is_open) {
                        regs[u->stack_slot] = vv;
                    } else {
                        u->closed_val = vv;
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_SQRT) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    if (XJS_LIKELY(vb < VAL_TAG_PRIM)) {
                        R[a] = val_f64(sqrt(val_number_f64(vb)));
                        VM_NEXT();
                    }
                    R[a] = val_f64(sqrt(vm_coerce_number(self, vb)));
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_BIT_AND) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_i32(vb, vc)) {
                        R[a] = vb & vc;
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        R[a] = val_i32(val_to_i32(vb) & val_to_i32(vc));
                        VM_NEXT();
                    }
                    if (!vm_primitive_pair(self, OP_BIT_AND, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, OP_BIT_AND, vb, vc);
                    } else {
                        R[a] = val_i32(val_to_i32(vb) & val_to_i32(vc));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_SHR) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_i32(vb, vc)) {
                        R[a] = VAL_TAG_INT32 | (uint32_t)((int32_t)vb >> ((uint32_t)vc & 31u));
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        R[a] = val_i32(val_to_i32(vb) >> ((uint32_t)val_to_i32(vc) & 31u));
                        VM_NEXT();
                    }
                    if (!vm_primitive_pair(self, OP_SHR, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, OP_SHR, vb, vc);
                    } else {
                        R[a] = val_i32(val_to_i32(vb) >> ((uint32_t)val_to_i32(vc) & 31u));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_SHL) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_i32(vb, vc)) {
                        R[a] = VAL_TAG_INT32 | ((uint32_t)vb << ((uint32_t)vc & 31u));
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        R[a] = val_i32((int32_t)((uint32_t)val_to_i32(vb) << ((uint32_t)val_to_i32(vc) & 31u)));
                        VM_NEXT();
                    }
                    if (!vm_primitive_pair(self, OP_SHL, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, OP_SHL, vb, vc);
                    } else {
                        R[a] = val_i32((int32_t)((uint32_t)val_to_i32(vb) << ((uint32_t)val_to_i32(vc) & 31u)));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_BIT_OR) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_i32(vb, vc)) {
                        R[a] = vb | vc;
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        R[a] = val_i32(val_to_i32(vb) | val_to_i32(vc));
                        VM_NEXT();
                    }
                    if (!vm_primitive_pair(self, OP_BIT_OR, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, OP_BIT_OR, vb, vc);
                    } else {
                        R[a] = val_i32(val_to_i32(vb) | val_to_i32(vc));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_BIT_XOR)
                VM_CASE(OP_USHR) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_i32(vb, vc)) {
                        if (op == OP_BIT_XOR) {
                            R[a] = VAL_TAG_INT32 | ((uint32_t)vb ^ (uint32_t)vc);
                        } else {
                            R[a] = val_u32((uint32_t)vb >> ((uint32_t)vc & 31u));
                        }
                        VM_NEXT();
                    }
                    if ((!val_is_num(vb) || !val_is_num(vc)) && !vm_primitive_pair(self, op, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, op, vb, vc);
                    } else {
                        int32_t x = val_to_i32(vb);
                        int32_t y = val_to_i32(vc);
                        if (op == OP_BIT_XOR) {
                            R[a] = val_i32(x ^ y);
                        } else {
                            R[a] = val_u32((uint32_t)x >> (y & 31));
                        }
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_NEW_CLASS) {
                    R[a] = vm_exec_new_class(self, m, ins, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_DEF_METHOD) {
                    JsVal cv = R[a];
                    JsVal mv = R[ins >> 16 & 0xFFu];
                    uint8_t ic_idx = (uint8_t)(ins >> 24 & 0xFFu);
                    if (val_is_class(cv)) {
                        uint32_t cid = val_as_u32(cv) & ~FUNC_CLASS_BIT;
                        heap_define_hidden(&self->heap, self->heap.classes[cid].proto_obj,
                                           m->ic_atoms[cache_start + ic_idx], mv);
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_CONSTRUCT)
                VM_CASE(OP_SUPER_CALL)
                VM_CASE(OP_SUPER_APPLY) {
                    uint32_t t_proto = cur_proto;
                    uint32_t t_closure = cur_closure;
                    JsVal t_this = cur_this;
                    uint32_t t_base = base;
                    uint32_t t_pc = pc;
                    JsVal *t_R = R;
                    vm_exec_construct_or_super(self, m, op, a, ins, &t_proto, &t_closure, &t_this,
                                               &t_base, &t_pc, regs, &t_R);
                    cur_proto = t_proto;
                    cur_closure = t_closure;
                    cur_this = t_this;
                    base = t_base;
                    pc = t_pc;
                    R = t_R;
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_SUPER_READ)
                VM_CASE(OP_SUPER_STATIC)
                VM_CASE(OP_SUPER_METHOD) {
                    vm_exec_cold_op(self, m, image, op, a, ins, cache_start, cur_proto, cur_closure,
                                    cur_this, cur_async_frame, stop_depth, base, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_INSTANCEOF) {
                    R[a] = val_bool(vm_is_instanceof_full(self, R[ins >> 16 & 0xFFu], R[ins >> 24 & 0xFFu]));
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_TRY_PUSH)
                VM_CASE(OP_FINALLY_PUSH) {
                    if (self->try_depth < VM_MAX_TRY) {
                        TryHandler record = {.closure_id = 0xFFFFFFFFu};
                        record.frame_depth = self->frame_depth;
                        record.base = base;
                        record.proto_idx = cur_proto;
                        record.closure_id = cur_closure;
                        record.this_val = cur_this;
                        record.catch_pc = (uint32_t)((int32_t)pc + dec_sbx(ins));
                        record.err_reg = a;
                        record.cleanup = op == OP_FINALLY_PUSH ? 1 : 0;
                        self->try_stack[checked_index(self->try_depth, 64)] = record;
                        self->try_depth += 1;
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_TRY_POP) {
                    if (self->try_depth > stop_try_depth) {
                        self->try_depth -= 1;
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_THROW)
                VM_CASE(OP_NEW_ARR_LEN)
                VM_CASE(OP_CHECK_BINDING) {
                    JsVal err_v = R[a];
                    if (op == OP_CHECK_BINDING) {
                        if (dec_b(ins) == 0) {
                            if (R[a] != JS_UNINIT_V) {
                                VM_NEXT();
                            }
                            err_v =
                                vm_named_error(self, STR("ReferenceError"), STR("Binding is not initialized"));
                        } else if (dec_b(ins) == 2) {
                            err_v = vm_named_error(self, STR("ReferenceError"),
                                                   STR("Cannot delete a super property"));
                        } else {
                            vm_throw_type_error(self, STR("Assignment to constant variable"));
                            err_v = self->exception_val;
                            self->has_exception = false;
                        }
                    }
                    if (op == OP_NEW_ARR_LEN) {
                        JsVal arg = R[ins >> 16 & 0xFFu];
                        if (!val_is_num(arg)) {
                            uint32_t id = heap_new_array(&self->heap, 1);
                            heap_arr_push(&self->heap, id, arg);
                            R[a] = val_arr(id);
                            VM_NEXT();
                        }
                        double n = val_as_f64(arg);
                        if (n >= 0.0 && n <= 4294967295.0 && (double)(uint32_t)n == n) {
                            uint32_t len = (uint32_t)n;
                            R[a] = val_arr(heap_new_array_len(&self->heap, len));
                            VM_NEXT();
                        }
                        JsVal msg = val_local_str(
                            heap_new_local_str(&self->heap, (const uint8_t *)"Invalid array length", 20));
                        err_v = vm_make_builtin_error(self, CLASS_ID_RANGEERROR, &msg, 1);
                    }
                    self->exception_val = err_v;
                    self->has_exception = true;
                    self->uncaught_captured = false;
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_NEW_TYPED) {
                    uint8_t tkind = (uint8_t)(ins >> 16 & 0xFFu);
                    int32_t n = val_to_i32(R[ins >> 24 & 0xFFu]);
                    R[a] = val_typed(heap_new_typed_array(&self->heap, tkind, n > 0 ? (uint32_t)n : 0u));
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_CALL_BUILTIN) {
                    uint8_t bm_id = (uint8_t)(ins >> 16 & 0xFFu);
                    uint8_t argc = (uint8_t)(ins >> 24 & 0xFFu);
                    uint32_t scratch = base + (uint32_t)a + (uint32_t)argc + 2;
                    JsVal res = vm_call_builtin_method(self, R[a], bm_id, &R[(uint32_t)a + 1], argc, scratch);
                    if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom || self->has_error)) {
                        VM_SLOW_BREAK();
                    }
                    R[a] = res;
                    if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
                        vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u, cur_closure,
                                  cur_this);
                    }
                    code = vm_resume_code(self, cur_proto, image);
                    VM_NEXT();
                }
                VM_CASE(OP_NEW_PROMISE) {
                    vm_exec_cold_op(self, m, image, op, a, ins, cache_start, cur_proto, cur_closure,
                                    cur_this, cur_async_frame, stop_depth, base, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_AWAIT) {
                    JsVal av = R[ins >> 16 & 0xFFu];
                    if (cur_async_frame == FREE_NONE) {
                        R[a] = av;
                    } else {
                        if (!vm_suspend_frame(self, cur_async_frame, base, pc, a, m->protos[cur_proto].max_regs,
                                              stop_try_depth, FRAME_AWAIT)) {
                            return JS_UNDEFINED;
                        }
                        vm_await_value(self, cur_async_frame, av);
                        return JS_UNDEFINED;
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_LOAD_PRIM) {
                    uint8_t p = (uint8_t)(ins >> 16 & 0xFFu);
                    R[a] = VAL_TAG_PRIM | (uint64_t)p;
                    VM_NEXT();
                }
                VM_CASE(OP_MOD) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    if (val_both_i32(vb, vc)) {
                        int32_t d = (int32_t)vc;
                        int32_t x = (int32_t)vb;
                        if (XJS_UNLIKELY(d == 0)) {
                            R[a] = VAL_CANON_NAN;
                        } else {
                            int32_t rem = XJS_UNLIKELY(d == -1) ? 0 : x % d;
                            R[a] = XJS_UNLIKELY(rem == 0 && x < 0)
                                       ? UINT64_C(0x8000000000000000)
                                       : (VAL_TAG_INT32 | (uint32_t)rem);
                        }
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        R[a] = val_f64(fmod(val_number_f64(vb), val_number_f64(vc)));
                        VM_NEXT();
                    }
                    if (!vm_primitive_pair(self, OP_MOD, &vb, &vc)) {
                        VM_SLOW_BREAK();
                    }
                    if (val_is_bigint(vb) || val_is_bigint(vc)) {
                        R[a] = vm_big_binary(self, OP_MOD, vb, vc);
                    } else {
                        R[a] = val_f64(fmod(val_as_f64(vb), val_as_f64(vc)));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_NEG) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    if (val_is_i32(vb)) {
                        int32_t iv = (int32_t)vb;
                        R[a] = XJS_LIKELY(iv != 0 && iv != -2147483648) ? val_i32(-iv) : val_f64(-((double)iv));
                        VM_NEXT();
                    }
                    if (vb < VAL_TAG_INT32) {
                        R[a] = val_f64(-val_raw_f64(vb));
                        VM_NEXT();
                    }
                    vb = vm_numeric_primitive(self, vb, false);
                    if (self->has_exception || self->heap.mem.oom) {
                        VM_SLOW_BREAK();
                    }
                    if (val_is_i32(vb)) {
                        int32_t iv = val_as_i32(vb);
                        R[a] = (iv != 0 && iv != -2147483648) ? val_i32(-iv) : val_f64(-((double)iv));
                    } else if (val_is_bigint(vb)) {
                        R[a] = val_big_negate(vb);
                    } else {
                        R[a] = val_f64(-val_as_f64(vb));
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_NOT) {
                    R[a] = val_bool(!vm_truthy_inline(self, m, R[ins >> 16 & 0xFFu]));
                    VM_NEXT();
                }
                VM_CASE(OP_LE) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24];
                    bool cmp;
                    if (val_both_i32(vb, vc)) {
                        cmp = (int32_t)vb <= (int32_t)vc;
                    } else if (val_both_f64(vb, vc)) {
                        cmp = val_raw_f64(vb) <= val_raw_f64(vc);
                    } else if (vb < VAL_TAG_PRIM && vc < VAL_TAG_PRIM) {
                        cmp = val_number_f64(vb) <= val_number_f64(vc);
                    } else {
                        if (!vm_relational_pair(self, ins, &vb, &vc)) {
                            VM_SLOW_BREAK();
                        }
                        code = vm_resume_code(self, cur_proto, image);
                        if (val_both_i32(vb, vc)) {
                            cmp = (int32_t)vb <= (int32_t)vc;
                        } else if (val_is_str(vb) && val_is_str(vc)) {
                            cmp = vm_str_compare(self, vb, vc) <= 0;
                        } else if (val_is_bigint(vb) || val_is_bigint(vc)) {
                            cmp = vm_big_compare(self, vb, vc) <= 0;
                        } else {
                            cmp = vm_val_to_f64(self, vb) <= vm_val_to_f64(self, vc);
                        }
                    }
                    R[a] = val_bool(cmp);
                    uint32_t nins = code[pc];
                    uint8_t nop = (uint8_t)(nins & 0xFFu);
                    if ((nop == OP_JMP_FALSE || nop == OP_JMP_TRUE) && (uint8_t)(nins >> 8) == a) {
                        if (cmp != (nop == OP_JMP_TRUE)) {
                            pc += 1;
                            VM_NEXT();
                        }
                        int32_t off = dec_sbx(nins);
                        if (off >= 0) {
                            pc = (uint32_t)((int32_t)(pc + 1) + off);
                            VM_NEXT();
                        }
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_NEW_ARR) {
                    R[a] = val_arr(heap_new_array(&self->heap, ins >> 16 & 0xFFu));
                    if (XJS_UNLIKELY(self->heap.mem.oom)) VM_SLOW_BREAK();
                    if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
                        vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u, cur_closure,
                                  cur_this);
                        code = vm_resume_code(self, cur_proto, image);
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_TEMPLATE)
                VM_CASE(OP_ARR_HOLE) {
                    vm_exec_cold_op(self, m, image, op, a, ins, cache_start, cur_proto, cur_closure,
                                    cur_this, cur_async_frame, stop_depth, base, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_ARR_PUSH) {
                    JsVal va = R[a];
                    JsVal vv = R[ins >> 16 & 0xFFu];
                    if (XJS_LIKELY(val_is_arr(va))) {
                        heap_arr_push(&self->heap, val_as_u32(va), vv);
                        if (XJS_UNLIKELY(self->heap.mem.oom)) VM_SLOW_BREAK();
                        if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
                            vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u, cur_closure,
                                      cur_this);
                            code = vm_resume_code(self, cur_proto, image);
                        }
                        VM_NEXT();
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_LEN) {
                    JsVal va = R[ins >> 16 & 0xFFu];
                    uint8_t mode = (uint8_t)(ins >> 24 & 0xFFu);
                    if (mode == 2) {
                        uint32_t size = vm_intern_key_bytes(self, STR("size").ptr, 4);
                        R[a] = vm_get_prop_full(self, va, size,
                                                base + (uint32_t)m->protos[cur_proto].max_regs + 8);
                    } else if (mode == 1) {
                        if (val_is_typed(va) && self->typed_proto_obj == NO_PROTO) {
                            JsTypedArray *t = &self->heap.typeds[val_as_u32(va)];
                            R[a] = val_i32((int32_t)t->byte_len);
                        } else {
                            uint32_t batom = vm_intern_key_bytes(self, STR("byteLength").ptr, 10);
                            R[a] = vm_get_prop_full(self, va, batom,
                                                    base + (uint32_t)m->protos[cur_proto].max_regs + 8);
                        }
                    } else if (val_is_arr(va)) {
                        R[a] = val_u32(self->heap.arrs[val_as_u32(va)].len);
                        VM_NEXT();
                    } else if (val_is_typed(va) && self->heap.typed_length_custom == 0 &&
                               typed_elements(self->heap.typeds[val_as_u32(va)].kind)) {
                        R[a] = val_u32(self->heap.typeds[val_as_u32(va)].len);
                        VM_NEXT();
                    } else if (val_is_str(va)) {
                        R[a] = val_u32(vm_text_units(self, va));
                        VM_NEXT();
                    } else {
                        uint32_t latom = vm_intern_key_bytes(self, STR("length").ptr, 6);
                        R[a] = vm_get_prop_full(self, va, latom,
                                                base + (uint32_t)m->protos[cur_proto].max_regs + 8);
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_JMP_NOT_NULLISH) {
                    if ((uint64_t)(R[a] - JS_UNDEFINED) > 1ull) {
                        int32_t off = dec_sbx(ins);
                        pc = (uint32_t)((int32_t)pc + off);
                        if (off < 0) goto L_BACK_EDGE;
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_JMP_NOT_UNDEF) {
                    if (R[a] != JS_UNDEFINED) {
                        int32_t off = dec_sbx(ins);
                        pc = (uint32_t)((int32_t)pc + off);
                        if (off < 0) goto L_BACK_EDGE;
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_STRICT_EVAL) {
                    if (R[a] == self->eval_builtin) {
                        R[a] = self->strict_eval_builtin;
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_ARR_SPREAD)
                VM_CASE(OP_USING)
                VM_CASE(OP_DISPOSE)
                VM_CASE(OP_SUPPRESS)
                VM_CASE(OP_TO_OBJECT)
                VM_CASE(OP_WITH_BASE)
                VM_CASE(OP_WITH_GET)
                VM_CASE(OP_WITH_SET)
                VM_CASE(OP_REQUIRE_OBJECT)
                VM_CASE(OP_TO_KEY)
                VM_CASE(OP_OBJ_REST)
                VM_CASE(OP_OBJ_SPREAD)
                VM_CASE(OP_ARR_SLICE_FROM) {
                    vm_exec_cold_op(self, m, image, op, a, ins, cache_start, cur_proto, cur_closure,
                                    cur_this, cur_async_frame, stop_depth, base, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_ITER_OPEN) {
                    JsVal *it = &R[a];
                    JsVal src = R[dec_b(ins)];
                    if (XJS_LIKELY((ins >> 24) == 0 && vm_fast_sync_iter_open(self, it, src))) {
                        VM_NEXT();
                    }
                    vm_open_iterator(self, it, src, ins >> 24 != 0, false, JS_UNINIT_V);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_ITER_TAKE) {
                    JsVal *it = &R[dec_b(ins)];
                    uint8_t mode = dec_c(ins);
                    if (XJS_LIKELY(mode == 0 && val_is_arr(it[0]) && val_is_i32(it[1]) && it[3] != JS_TRUE)) {
                        uint32_t aid = val_as_u32(it[0]);
                        uint32_t pos = val_as_u32(it[1]);
                        JsArray *arr = &self->heap.arrs[aid];
                        if (XJS_LIKELY(arr->indexed_props == 0 && pos < arr->len && array_has(arr, pos))) {
                            JsVal elem = arr->data[pos];
                            it[1] = val_i32((int32_t)(pos + 1));
                            it[4] = elem;
                            it[5] = JS_FALSE;
                            R[a] = elem;
                            VM_NEXT();
                        }
                    }
                    vm_iterator_take(self, it, &R[a], mode);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_ITER_STEP) {
                    JsVal *it = &R[dec_b(ins)];
                    if (XJS_LIKELY((ins >> 24) == 0 && val_is_i32(it[1]))) {
                        vm_indexed_step(self, it, &R[a], 0, NULL);
                        if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom)) VM_SLOW_BREAK();
                        VM_NEXT();
                    }
                    vm_iterator_step(self, it, &R[a], ins >> 24 != 0);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_ITER_READ) {
                    JsVal *it = &R[dec_b(ins)];
                    if (XJS_LIKELY(val_is_i32(it[1]))) {
                        VM_NEXT();
                    }
                    vm_iterator_read(self, it, &R[a], ins >> 24 != 0, false);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_ITER_CLOSE) {
                    if (XJS_LIKELY((ins >> 24) < 2 && val_is_i32(R[(uint32_t)a + 1u]) &&
                                   val_as_u32(R[dec_b(ins)]) != 1)) {
                        R[a] = JS_UNDEFINED;
                        R[(uint32_t)a + 1u] = JS_FALSE;
                        VM_NEXT();
                    }
                    bool throwing = val_as_u32(R[dec_b(ins)]) == 1;
                    if (ins >> 24 == 2) {
                        if (!throwing && !vm_object_like(R[a])) {
                            vm_throw_type_error(self, STR("Invalid iterator return result"));
                        }
                    } else {
                        vm_iterator_close(self, &R[a], throwing, ins >> 24 == 1);
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_ITER_TO_ARR)
                VM_CASE(OP_NEW_MAP)
                VM_CASE(OP_NEW_SET) {
                    vm_exec_cold_op(self, m, image, op, a, ins, cache_start, cur_proto, cur_closure,
                                    cur_this, cur_async_frame, stop_depth, base, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_TO_STR) {
                    R[a] = vm_coerce_string(self, R[ins >> 16 & 0xFFu]);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_TYPEOF) {
                    R[a] = vm_type_of(self, R[ins >> 16 & 0xFFu]);
                    if (XJS_UNLIKELY(self->heap.mem.oom)) VM_SLOW_BREAK();
                    VM_NEXT();
                }
                VM_CASE(OP_IS_ARRAY) {
                    R[a] = val_bool(vm_is_array(self, R[ins >> 16 & 0xFFu]));
                    if (XJS_UNLIKELY(self->has_exception)) VM_SLOW_BREAK();
                    VM_NEXT();
                }
                VM_CASE(OP_ROUND)
                VM_CASE(OP_FLOOR)
                VM_CASE(OP_ABS) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    if (val_is_i32(vb)) {
                        int32_t iv = val_as_i32(vb);
                        R[a] = (op != OP_ABS || iv >= 0)
                                   ? vb
                                   : (iv != -2147483648 ? val_i32(-iv) : val_f64(2147483648.0));
                        VM_NEXT();
                    }
                    if (XJS_LIKELY(vb < VAL_TAG_INT32)) {
                        double d = val_raw_f64(vb);
                        if (op == OP_ABS) {
                            R[a] = val_f64(fabs(d));
                        } else if (op == OP_FLOOR) {
                            R[a] = val_num(floor(d));
                        } else if (d == 0.0 || (d < 0.0 && d >= -0.5)) {
                            R[a] = val_f64(d == 0.0 ? d : -0.0);
                        } else {
                            double lo = floor(d);
                            R[a] = val_num(d - lo >= 0.5 ? lo + 1.0 : lo);
                        }
                        VM_NEXT();
                    }
                    if (val_is_bigint(vb) || val_is_symbol(vb)) {
                        vm_throw_type_error(self, STR("Cannot convert to Number"));
                    } else {
                        double d = vm_val_to_f64(self, vb);
                        if (op == OP_ABS) {
                            R[a] = val_f64(fabs(d));
                        } else if (op == OP_FLOOR) {
                            R[a] = val_num(floor(d));
                        } else if (d == 0.0 || (d < 0.0 && d >= -0.5)) {
                            R[a] = val_f64(d == 0.0 ? d : -0.0);
                        } else {
                            double lo = floor(d);
                            R[a] = val_num(d - lo >= 0.5 ? lo + 1.0 : lo);
                        }
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_CLOSURE)
                VM_CASE(OP_FRESH_CLOSURE) {
                    uint32_t pidx = ins >> 16;
                    if (XJS_UNLIKELY(image != NULL)) {
                        pidx += image->proto_base;
                    }
                    const FnProto *cp = &m->protos[pidx];
                    if (cp->upval_count == 0 && op != OP_FRESH_CLOSURE) {
                        R[a] = val_func(pidx);
                        VM_NEXT();
                    }
                    uint32_t cid = heap_new_closure(&self->heap, pidx, cp->upval_count);
                    if (XJS_UNLIKELY(self->heap.mem.oom)) {
                        self->has_error = true;
                        return JS_UNDEFINED;
                    }
                    JsClosure *cl = &self->heap.closures[cid];
                    uint32_t *dst_uv = closure_upval_ptr(cl);
                    for (uint16_t k = 0; k < cp->upval_count; k++) {
                        const UpvalDesc *ud = &m->upvals[cp->upval_base + (uint32_t)k];
                        if (ud->is_local == CAPTURE_CONTEXT) {
                            uint32_t uid = heap_new_upval(&self->heap, 0);
                            if (self->heap.mem.oom) {
                                return JS_UNDEFINED;
                            }
                            self->heap.upvals[uid].is_open = false;
                            self->heap.upvals[uid].context_op = ud->index;
                            self->heap.upvals[uid].closed_val =
                                vm_read_context(self, ud->index, cur_this, cur_async_frame, stop_depth);
                            dst_uv[k] = uid;
                        } else if (ud->is_local != 0) {
                            dst_uv[k] = vm_capture_upval(self, base + (uint32_t)ud->index);
                            if (dst_uv[k] == FREE_NONE) {
                                self->has_error = true;
                                return JS_UNDEFINED;
                            }
                        } else {
                            dst_uv[k] = closure_upval_ptr(&self->heap.closures[cur_closure])[ud->index];
                        }
                    }
                    R[a] = val_closure(cid);
                    if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
                        vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u, cur_closure,
                                  cur_this);
                        code = vm_resume_code(self, cur_proto, image);
                    }
                    VM_NEXT();
                }
                VM_CASE(OP_DECLARE_GLOBAL)
                VM_CASE(OP_DEL_GLOBAL) {
                    uint16_t gidx = dec_bx(ins);
                    if (XJS_UNLIKELY(image != NULL)) {
                        gidx = image->globals[gidx];
                    }
                    vm_exec_global_slow(self, m, op, a, gidx, cur_proto, base, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_INIT_GLOBAL) {
                    uint16_t gidx = dec_bx(ins);
                    if (XJS_UNLIKELY(image != NULL)) {
                        gidx = image->globals[gidx];
                    }
                    self->globals[gidx] = R[a];
                    self->global_flags[gidx] &= ~BIND_PENDING;
                    VM_NEXT();
                }
                VM_CASE(OP_GET_GLOBAL)
                VM_CASE(OP_GET_GLOBAL_SAFE) {
                    uint16_t gidx = dec_bx(ins);
                    if (XJS_UNLIKELY(image != NULL)) {
                        gidx = image->globals[gidx];
                    }
                    uint8_t flags = self->global_flags[gidx];
                    JsVal gv = self->globals[gidx];
                    if (XJS_LIKELY((flags & BIND_PENDING) == 0 && (gv != JS_UNDEFINED || flags > BIND_VAR))) {
                        R[a] = gv;
                        VM_NEXT();
                    }
                    vm_exec_global_slow(self, m, op, a, gidx, cur_proto, base, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_SET_GLOBAL) {
                    uint16_t gidx = dec_bx(ins);
                    if (XJS_UNLIKELY(image != NULL)) {
                        gidx = image->globals[gidx];
                    }
                    vm_exec_global_slow(self, m, op, a, gidx, cur_proto, base, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_BIT_NOT) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    if (!val_is_num(vb)) {
                        vb = vm_numeric_primitive(self, vb, false);
                        if (self->has_exception || self->heap.mem.oom) {
                            VM_SLOW_BREAK();
                        }
                    }
                    R[a] = val_is_bigint(vb) ? vm_big_binary(self, OP_SUB, val_big_negate(vb), val_bigint(1))
                                             : val_i32(~val_to_i32(vb));
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_TO_NUM) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    if (!val_is_num(vb)) {
                        vb = vm_numeric_primitive(self, vb, false);
                        if (self->has_exception || self->heap.mem.oom) {
                            VM_SLOW_BREAK();
                        }
                    }
                    if (val_is_bigint(vb)) {
                        vm_throw_type_error(self, STR("Cannot convert BigInt to Number"));
                    } else {
                        R[a] = vm_val_to_num(self, vb);
                    }
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_LOOSE_EQ) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24 & 0xFFu];
                    R[a] = (val_is_i32(vb) && val_is_i32(vc)) ? val_bool(val_as_i32(vb) == val_as_i32(vc))
                                                              : val_bool(vm_val_loose_equals(self, vb, vc));
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_LOOSE_NE) {
                    JsVal vb = R[ins >> 16 & 0xFFu];
                    JsVal vc = R[ins >> 24 & 0xFFu];
                    R[a] = (val_is_i32(vb) && val_is_i32(vc)) ? val_bool(val_as_i32(vb) != val_as_i32(vc))
                                                              : val_bool(!vm_val_loose_equals(self, vb, vc));
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_IN) {
                    JsVal kv = R[ins >> 16 & 0xFFu];
                    JsVal ov = R[ins >> 24 & 0xFFu];
                    if (!vm_object_like(ov)) {
                        vm_throw_type_error(self, STR("Expected object on right of in"));
                        VM_SLOW_BREAK();
                    }
                    uint32_t ka = vm_property_key(self, kv, NULL);
                    if (self->has_exception || self->heap.mem.oom) {
                        VM_SLOW_BREAK();
                    }
                    R[a] = val_bool(vm_has_property(self, ov, ka));
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_DEF_STATIC)
                VM_CASE(OP_DEF_GETTER)
                VM_CASE(OP_DEF_SETTER)
                VM_CASE(OP_DEF_CLASS_GET)
                VM_CASE(OP_DEF_CLASS_SET)
                VM_CASE(OP_DEF_STATIC_GET)
                VM_CASE(OP_DEF_STATIC_SET)
                VM_CASE(OP_DEF_COMP_METHOD)
                VM_CASE(OP_DEF_STATIC_COMP)
                VM_CASE(OP_DEF_COMP_GET)
                VM_CASE(OP_DEF_COMP_SET)
                VM_CASE(OP_DEF_CLASS_CGET)
                VM_CASE(OP_DEF_CLASS_CSET)
                VM_CASE(OP_DEF_STATIC_CGET)
                VM_CASE(OP_DEF_STATIC_CSET) {
                    vm_exec_def_member(self, m, op, a, ins, cache_start, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_DEF_FIELD) {
                    JsVal kv = R[ins >> 24];
                    uint32_t atom = (val_is_str(kv) && (val_as_u32(kv) & STR_SHARED_BIT) != 0)
                                        ? (val_as_u32(kv) & ~STR_SHARED_BIT)
                                        : vm_property_key(self, kv, NULL);
                    if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom)) {
                        VM_SLOW_BREAK();
                    }
                    JsVal fv = R[ins >> 16 & 255u];
                    if (XJS_UNLIKELY(val_is_func(fv))) {
                        vm_set_computed_fn_name(self, fv, atom, NULL, 0, true);
                    }
                    vm_define_class_field(self, R[a], atom, fv);
                    if (XJS_UNLIKELY(self->has_exception || self->has_error || self->heap.mem.oom)) {
                        VM_SLOW_BREAK();
                    }
                    pc = vm_literal_fields(self, pc, cur_proto, cur_closure, a, R);
                    if (XJS_UNLIKELY(self->heap.mem.oom)) {
                        VM_SLOW_BREAK();
                    }
                    if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
                        vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u, cur_closure,
                                  cur_this);
                    }
                    code = vm_resume_code(self, cur_proto, image);
                    VM_NEXT();
                }
                VM_CASE(OP_CALL_SPREAD)
                VM_CASE(OP_CONSTRUCT_SPREAD) {
                    vm_exec_spread_call(self, op, a, ins, base, regs, R);
                    VM_SLOW_BREAK();
                }
                VM_CASE(OP_GEN_START)
                VM_CASE(OP_YIELD)
                VM_CASE(OP_YIELD_DELEGATE) {
                    if (cur_async_frame == FREE_NONE ||
                        self->heap.async_frames[cur_async_frame].generator == 0) {
                        vm_throw_type_error(self, STR("Invalid generator suspension"));
                        VM_SLOW_BREAK();
                    }
                    uint8_t state =
                        op == OP_GEN_START ? FRAME_START : (op == OP_YIELD ? FRAME_YIELD : FRAME_DELEGATE);
                    JsVal yielded = op == OP_GEN_START ? JS_UNDEFINED : R[dec_b(ins)];
                    vm_suspend_frame(self, cur_async_frame, base, pc, a, m->protos[cur_proto].max_regs,
                                     stop_try_depth, state);
                    return yielded;
                }
                VM_CASE(OP_FOR_IN_KEYS) {
                    R[a] = vm_collect_keys(self, R[ins >> 16 & 0xFFu], true);
                    if (XJS_UNLIKELY(self->has_exception || self->heap.mem.oom || self->has_error)) {
                        VM_SLOW_BREAK();
                    }
                    if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
                        vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u, cur_closure,
                                  cur_this);
                    }
                    code = vm_resume_code(self, cur_proto, image);
                    VM_NEXT();
                }
                VM_CASE(OP_BIN_COUNT)
                VM_CASE(OP_BIN_FIELD)
                VM_CASE(OP_POW)
                VM_CASE(OP_DEL_PROP)
                VM_CASE(OP_DEL_ELEM)
                VM_CASE(OP_NEW_TARGET)
                VM_CASE(OP_NEW_REGEX)
                VM_CASE(OP_PRIVATE_KEY)
                VM_CASE(OP_PRIV_READ)
                VM_CASE(OP_PRIV_WRITE)
                VM_CASE(OP_PRIV_INIT)
                VM_CASE(OP_PRIV_HAS)
                VM_CASE(OP_PRIV_GETTER)
                VM_CASE(OP_PRIV_SETTER)
                VM_CASE(OP_GET_PRIV)
                VM_CASE(OP_SET_PRIV)
                VM_CASE(OP_INIT_PRIV)
                VM_CASE(OP_HAS_PRIV)
                VM_CASE(OP_ARGUMENTS)
                VM_CASE(OP_CLASS_PROTO)
                VM_CASE(OP_WITH_PUSH)
                VM_CASE(OP_WITH_POP)
                VM_CASE(OP_RETHROW)
                VM_CASE(OP_SUPER_GET_ELEM)
                VM_CASE(OP_CLOSE_UPVALS)
                VM_CASE(OP_CALLEE) {
                    if (!vm_exec_cold_op(self, m, image, op, a, ins, cache_start, cur_proto, cur_closure,
                                         cur_this, cur_async_frame, stop_depth, base, R)) {
                        return JS_UNDEFINED;
                    }
                    VM_SLOW_BREAK();
                }
#ifdef XJS_THREADED_VM
                L_OP_INVALID: {
                    return JS_UNDEFINED;
                }
        }
    dispatch_done:;
#else
                default: {
                    return JS_UNDEFINED;
                }
            }
        dispatch_done:;
        }
#endif
        // All throwing bytecodes, host callbacks and slow paths unwind
        // through one handler. Captures below the try scope stay open.
        if (XJS_UNLIKELY(self->heap.mem.oom || self->has_error)) {
            return JS_UNDEFINED;
        }
        if (self->has_exception) {
            if (self->try_depth <= stop_try_depth ||
                self->try_stack[checked_index((self->try_depth - 1), 64)].frame_depth < stop_depth) {
                if (!self->uncaught_captured && m != NULL) {
                    uint32_t cap_proto = cur_proto;
                    uint32_t cap_pc = pc > 0 ? pc - 1u : 0u;
                    if (m->proto_muted != NULL && cap_proto < m->proto_muted_cap &&
                        (m->proto_muted[cap_proto] & PROTO_META_STDLIB) != 0) {
                        cap_proto = FREE_NONE;
                        for (uint32_t fd = self->frame_depth; fd > stop_depth; fd--) {
                            const CallFrame *cf = &self->frames[checked_index(fd - 1u, self->frame_limit)];
                            if (cf->proto_idx < m->protos_len &&
                                !(cf->proto_idx < m->proto_muted_cap &&
                                  (m->proto_muted[cf->proto_idx] & PROTO_META_STDLIB) != 0)) {
                                cap_proto = cf->proto_idx;
                                cap_pc = cf->pc > 0 ? cf->pc - 1u : 0u;
                                break;
                            }
                        }
                    }
                    if (cap_proto < m->protos_len) {
                        uint32_t ufile = FREE_NONE;
                        uint32_t uline = 0;
                        vm_resolve_proto_location(m, cap_proto, cap_pc, &ufile, &uline);
                        self->uncaught_file_atom = ufile;
                        self->uncaught_line = uline;
                        uint32_t base_col = (m->proto_base_cols != NULL && cap_proto < m->proto_base_cols_cap)
                                                ? (uint32_t)m->proto_base_cols[cap_proto]
                                                : 0u;
                        self->uncaught_col = uline != 0 ? (1u + (uline == 1u ? base_col : 0u)) : 0u;
                        self->uncaught_muted = (m->proto_muted != NULL && cap_proto < m->proto_muted_cap &&
                                                (m->proto_muted[cap_proto] & PROTO_META_MUTED) != 0);
                        self->uncaught_captured = true;
                    }
                }
                vm_close_upvals(self, init_base);
                self->frame_depth = stop_depth;
                return JS_UNDEFINED;
            }
            self->try_depth -= 1;
            TryHandler *th = &self->try_stack[checked_index(self->try_depth, 64)];
            vm_close_upvals(self, th->base + (uint32_t)th->err_reg);
            self->frame_depth = th->frame_depth;
            base = th->base;
            cur_proto = th->proto_idx;
            cur_closure = th->closure_id;
            cur_this = th->this_val;
            pc = th->catch_pc;
            R = &regs[base];
            R[th->err_reg] = self->exception_val;
            if (th->cleanup != 0) {
                R[(uint32_t)th->err_reg + 1] = val_i32(1);
            } else {
                self->uncaught_captured = false;
            }
            self->has_exception = false;
            self->exception_val = JS_UNDEFINED;
        } else if (XJS_UNLIKELY(self->heap.alloc_since_gc >= self->heap.gc_threshold)) {
            vm_run_gc(self, base + (uint32_t)m->protos[cur_proto].max_regs + 8u, cur_closure, cur_this);
        }
        // Slow instructions may grow the module through nested eval or
        // Function, enter a different frame, or unwind to a handler.
        self->active_proto = cur_proto;
        image = XJS_LIKELY(m->proto_images_len == 0) ? NULL : module_image_at(m, cur_proto);
        code = image ? image->code : m->code;
        cache_start = m->protos[cur_proto].ic_base;
#ifdef XJS_THREADED_VM
        VM_NEXT();
    }
#else
    }
#endif
#undef VM_CASE
#undef VM_NEXT
#undef VM_SLOW_BREAK
#undef XJS_THREADED_VM
    return JS_UNDEFINED;
}

// Standalone interpreters can publish their address to the JIT, module
// loader and callbacks. Give them stable storage until all hooks detach.
// Embedded hosts already own the isolate as part of XjsVm.
XJS_LOCAL VmIsolate *standalone_isolate(const SharedModule *m) {
    XjsMem mem_cfg = {0};
    {
        void *raw = mem_zalloc(&mem_cfg, sizeof(VmIsolate));
        if (raw) {
            VmIsolate *iso = raw;
            vm_init_with_mem(iso, m, &mem_cfg, NULL, XJS_DEFAULT_FRAMES);
            if (!iso->heap.mem.oom && iso->regs != NULL) {
                return iso;
            }
            vm_destroy(iso);
            mem_free_sized(&mem_cfg, raw, sizeof(VmIsolate));
        }
    }
    return NULL;
}

XJS_LOCAL void destroy_standalone(VmIsolate *iso) {
    vm_destroy(iso);
    XjsMem owner = {0};
    owner = iso->heap.mem;
    mem_free_sized(&owner, iso, sizeof(VmIsolate));
}
