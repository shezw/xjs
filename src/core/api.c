/*
 * XJS Engine
 * src/core/api.c    2026-12-30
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

#if defined(XJS_EMBED)
static XjsStatus capi_eval_source(XjsVm *vm, const char *src_opt, size_t len, const char *filename,
                                  uint32_t base_line, XjsVal *out_opt, bool strict, bool eval_code);
static uint32_t capi_scratch_base(XjsVm *vm);
static bool capi_map_kind(uint8_t kind);

XjsVm *xjs_vm_create(const XjsConfig *cfg) {
    return xjs_vm_create_with_frames(cfg, XJS_DEFAULT_FRAMES);
}

XjsVm *xjs_vm_create_with_frames(const XjsConfig *cfg, uint32_t frame_limit) {
    if (frame_limit == 0 || frame_limit > XJS_MAX_FRAMES) return NULL;
    XjsMem m = {0};
    if (cfg) {
        m.ops = cfg->allocator;
        m.limit = cfg->memory_limit;
    }

    // Charge the isolate itself to the same budget as the objects it owns.
    XjsVm *vm = mem_alloc(&m, sizeof(*vm));
    if (!vm) return NULL;
    memset(vm, 0, sizeof(*vm));
    vm->host_mem = m;
    vm->date_cache = NULL;
    vm->date_cache_size = 0;
    vm->wait_head = NULL;
    vm->wait_tail = NULL;
    vm->earliest_wait = -1.0;
    vm->debug_lines = false;
    vm->debug_source = false;
    vm->compile_muted = false;
    vm->compile_host_classic = false;
    vm->installing_stdlib = true;
    vm->compile_col_offset = 0;
    vm->eval_cps_len = 0;
    memset(&vm->primary_realm, 0, sizeof(vm->primary_realm));
    vm->active_realm = &vm->primary_realm;
    vm->realms_head = &vm->primary_realm;
    vm->roots_trace_fn = NULL;
    vm->roots_trace_opaque = NULL;
    module_init(&vm->mod);
    module_intern_cstr(&vm->mod, STR("constructor"));
    module_intern_cstr(&vm->mod, STR("toString"));
    vm_init_with_mem(&vm->iso, &vm->mod, &m, vm, frame_limit);
    vm->iso.mut_mod = &vm->mod;
    vm->iso.quiet_print = cfg && cfg->quiet_print;
    if (xjs_interpreter_only() == 0) {
        vm_attach_backend(&vm->iso, false);
    }
    vm->last_err[0] = '\0';
    vm->iso.global_obj = heap_new_object(&vm->iso.heap);
    if (vm->iso.heap.mem.oom || vm->iso.regs == NULL) {
        vm_destroy(&vm->iso);
        module_destroy(&vm->mod);
        XjsMem hm = vm->host_mem;
        mem_free_sized(&hm, vm, sizeof(XjsVm));
        return NULL;
    }
    return vm;
}

void xjs_jit_stats(const XjsVm *vm, XjsJitStats *out) {
    if (vm == NULL || out == NULL) {
        return;
    }
    out->entries = vm->iso.jit_entries;
    out->loops = vm->iso.jit_loops;
    out->bailouts = vm->iso.jit_bailouts;
    out->poll_exits = vm->iso.jit_poll_exits;
}

bool xjs_jit_enabled(const XjsVm *vm) {
    if (vm == NULL) {
        return false;
    }
    return vm_active_jit((VmIsolate *)&vm->iso) != NULL;
}

void xjs_set_jit_enabled(XjsVm *vm, bool enabled) {
    if (vm == NULL) {
        return;
    }
    vm->iso.jit_disabled = !enabled;
}

void xjs_arm32_enable_jit(XjsVm *vm) {
    if (xjs_interpreter_only() != 0 || vm == NULL) {
        return;
    }
    if (vm->iso.jit_ctx == NULL) {
        vm_attach_backend(&vm->iso, true);
    }
    vm->iso.jit_disabled = false;
}

void xjs_vm_destroy(XjsVm *vm) {
    if (!vm) return;
    if (vm->active_realm && vm->active_realm != &vm->primary_realm) {
        xjs_realm_activate(vm, &vm->primary_realm);
    }
    XjsRealm *r = vm->realms_head;
    while (r != NULL) {
        XjsRealm *next = r->next;
        if (r != &vm->primary_realm) {
            if (r->globals != NULL) {
                mem_free_sized(&vm->iso.heap.mem, r->globals, (size_t)r->globals_cap * (sizeof(JsVal) + 1u));
            }
            mem_free_sized(&vm->iso.heap.mem, r, sizeof(*r));
        }
        r = next;
    }
    vm->realms_head = NULL;
    vm->active_realm = NULL;
    while (vm->wait_head) {
        BufferWaiter *waiter = vm->wait_head;
        vm->wait_head = waiter->next;
        mem_free_sized(&vm->iso.heap.mem, waiter, sizeof(*waiter));
    }
    mem_free_sized(&vm->iso.heap.mem, vm->date_cache, vm->date_cache_size);
    vm_destroy(&vm->iso);
    module_destroy(&vm->mod);
    // The allocator must outlive its last free.
    XjsMem memory = vm->host_mem;
    mem_free_sized(&memory, vm, sizeof(*vm));
}

void xjs_gc_collect(XjsVm *vm) {
    if (vm != NULL) {
        vm_run_gc(&vm->iso, 0, NO_CLOSURE, JS_UNDEFINED);
        // Never move the tables underneath an active JS/native call.
        if (vm->iso.reg_sp == 0 && !vm->iso.heap.mem.oom) {
            if (vm->iso.frame_depth == 0 && vm->iso.exec_depth == 0 && !vm->iso.has_exception &&
                !vm->iso.has_error) {
                while (vm->eval_cps_len > 0) {
                    EvalCheckpoint cp = vm->eval_cps[vm->eval_cps_len - 1];
                    if (vm->iso.heap.max_live_proto >= cp.protos) {
                        break;
                    }
                    bool has_prop_obj = false;
                    if (vm->iso.heap.proto_props != NULL) {
                        uint32_t lim = vm->mod.protos_len < vm->iso.heap.proto_props_cap
                                           ? vm->mod.protos_len
                                           : vm->iso.heap.proto_props_cap;
                        for (uint32_t p = cp.protos; p < lim; p++) {
                            if (vm->iso.heap.proto_props[p] != NO_PROTO) {
                                has_prop_obj = true;
                                break;
                            }
                        }
                    }
                    if (has_prop_obj) {
                        break;
                    }
                    uint32_t used_ics = vm->mod.ic_total <= vm->iso.ic_count ? vm->mod.ic_total : vm->iso.ic_count;
                    IcEntry empty_ic = {.shape_id = NO_PROTO,
                                        .proto_guard = NO_PROTO,
                                        .holder_obj = NO_PROTO,
                                        .trans_from = NO_PROTO};
                    for (uint32_t i = cp.ics; i < used_ics; i++) {
                        vm->iso.ic_cache[i] = empty_ic;
                    }
                    vm->mod.protos_len = cp.protos;
                    vm->mod.entry_proto = cp.entry;
                    vm->mod.code_len = cp.code;
                    vm->mod.consts_len = cp.consts;
                    vm->mod.ic_total = cp.ics;
                    vm->mod.upvals_len = cp.upvals;
                    if (cp.iso_ic_count > 0 && vm->iso.ic_count > cp.iso_ic_count) {
                        void *shrunk = mem_try_shrink(&vm->iso.heap.mem, vm->iso.ic_cache, vm->iso.ic_count,
                                                      cp.iso_ic_count, sizeof(IcEntry));
                        if (shrunk != NULL) {
                            vm->iso.ic_cache = (IcEntry *)shrunk;
                            vm->iso.ic_count = cp.iso_ic_count;
                        }
                    }
                    vm->eval_cps_len -= 1;
                }
            }
            heap_trim_idle_pools(&vm->iso.heap);
        }
    }
}

void xjs_set_gc_byte_threshold(XjsVm *vm, size_t bytes) {
    if (vm != NULL) {
        vm->iso.heap.gc_byte_threshold = bytes;
    }
}

void xjs_clear_oom(XjsVm *vm) {
    if (vm != NULL) {
        vm->iso.heap.mem.oom = false;
        vm->mod.oom = false;
        if (vm->iso.frame_depth == 0 && vm->iso.exec_depth == 0) {
            vm->iso.has_error = false;
            vm->iso.try_depth = 0;
            vm->iso.proxy_depth = 0;
            vm->iso.with_depth = 0;
            vm->iso.conversion_depth = 0;
            vm->iso.uncaught_captured = false;
        }
    }
}

void xjs_stats(const XjsVm *vm, XjsStats *out_opt) {
    if (vm != NULL) {
        XjsStats *out = out_opt;
        if (out) {
            out->live_bytes = vm->iso.heap.mem.live_bytes;
            out->peak_bytes = vm->iso.heap.mem.peak_bytes;
            out->memory_limit = vm->iso.heap.mem.limit;
            out->gc_runs = vm->iso.heap.gc_runs;
            out->live_objects = vm->iso.heap.live_objects;
            out->oom_triggered = vm->iso.heap.mem.oom || vm->mod.oom;
        }
    }
}

static void capi_stamp_protos_meta(SharedModule *m, uint32_t from_proto, uint32_t to_proto, uint8_t meta_flags,
                                   uint32_t col_offset) {
    if (to_proto <= from_proto) {
        return;
    }
    if (to_proto > m->proto_muted_cap) {
        uint32_t ncap = m->proto_muted_cap == 0 ? 64u : m->proto_muted_cap;
        while (ncap < to_proto) {
            ncap *= 2u;
        }
        uint8_t *nm = (uint8_t *)realloc(m->proto_muted, (size_t)ncap);
        if (nm != NULL) {
            memset(&nm[m->proto_muted_cap], 0, (size_t)(ncap - m->proto_muted_cap));
            m->proto_muted = nm;
            m->proto_muted_cap = ncap;
        }
    }
    if (m->proto_muted != NULL && to_proto <= m->proto_muted_cap) {
        for (uint32_t p = from_proto; p < to_proto; p++) {
            m->proto_muted[p] = meta_flags;
        }
    }
    if (col_offset > 0) {
        if (to_proto > m->proto_base_cols_cap) {
            uint32_t ncap = m->proto_base_cols_cap == 0 ? 64u : m->proto_base_cols_cap;
            while (ncap < to_proto) {
                ncap *= 2u;
            }
            uint16_t *nc = (uint16_t *)realloc(m->proto_base_cols, (size_t)ncap * sizeof(uint16_t));
            if (nc != NULL) {
                memset(&nc[m->proto_base_cols_cap], 0,
                       (size_t)(ncap - m->proto_base_cols_cap) * sizeof(uint16_t));
                m->proto_base_cols = nc;
                m->proto_base_cols_cap = ncap;
            }
        }
        if (m->proto_base_cols != NULL && to_proto <= m->proto_base_cols_cap) {
            uint16_t clamped = col_offset > 0xFFFFu ? 0xFFFFu : (uint16_t)col_offset;
            for (uint32_t p = from_proto; p < to_proto; p++) {
                m->proto_base_cols[p] = clamped;
            }
        }
    }
}

static void capi_maybe_gc(XjsVm *vm, JsVal keep) {
    if (vm == NULL || vm->installing_stdlib || vm->iso.frame_depth != 0 || vm->iso.exec_depth != 0 ||
        vm->iso.reg_sp != 0 || vm->iso.heap.mem.oom) {
        return;
    }
    IsolateHeap *h = &vm->iso.heap;
    bool pool_near_grow = (h->free_obj == FREE_NONE && h->objs_cap >= 8192u && h->objs_len + 32u >= h->objs_cap) ||
                          (h->free_arr == FREE_NONE && h->arrs_cap >= 2048u && h->arrs_len + 32u >= h->arrs_cap) ||
                          (h->free_str == FREE_NONE && h->strs_cap >= 4096u && h->strs_len + 32u >= h->strs_cap);
    bool arr_pool_low = h->gc_byte_threshold != 0 && h->arr_buf8_count <= 2u && h->alloc_since_gc >= 64u;
    if (h->alloc_since_gc >= h->gc_threshold || arr_pool_low ||
        (pool_near_grow && h->alloc_since_gc >= (h->gc_threshold >> 1))) {
        vm->iso.regs[0] = keep;
        vm_run_gc(&vm->iso, 1u, NO_CLOSURE, JS_UNDEFINED);
        vm->iso.regs[0] = JS_UNDEFINED;
    }
}

void xjs_set_compile_context(XjsVm *vm, bool muted, bool host_classic, uint32_t col_offset) {
    if (vm != NULL) {
        vm->compile_muted = muted;
        vm->compile_host_classic = host_classic;
        vm->compile_col_offset = col_offset;
    }
}

bool xjs_running_script_muted(const XjsVm *vm) {
    if (vm == NULL) {
        return false;
    }
    const VmIsolate *iso = &vm->iso;
    const SharedModule *m = &vm->mod;
    if (iso->has_fallback_muted && iso->exec_depth == iso->muted_boundary_exec &&
        iso->frame_depth == iso->muted_boundary_depth) {
        return iso->fallback_muted;
    }
    uint32_t bound_depth = (iso->has_fallback_muted && iso->muted_boundary_depth <= iso->frame_depth)
                               ? iso->muted_boundary_depth
                               : 0u;
    uint32_t span = iso->frame_depth - bound_depth;
    for (uint32_t k = 0; k <= span; k++) {
        uint32_t pidx = k == 0 ? iso->active_proto
                               : iso->frames[checked_index((iso->frame_depth - k), iso->frame_limit)].proto_idx;
        if (pidx >= m->protos_len) {
            continue;
        }
        if (m->proto_muted != NULL && pidx < m->proto_muted_cap &&
            (m->proto_muted[pidx] & PROTO_META_STDLIB) != 0) {
            continue;
        }
        return m->proto_muted != NULL && pidx < m->proto_muted_cap &&
               (m->proto_muted[pidx] & PROTO_META_MUTED) != 0;
    }
    return iso->has_fallback_muted ? iso->fallback_muted : false;
}

bool xjs_take_uncaught_site(XjsVm *vm, const char **out_file, size_t *out_file_len, int *out_line,
                            int *out_col, bool *out_muted) {
    if (out_file != NULL) *out_file = NULL;
    if (out_file_len != NULL) *out_file_len = 0;
    if (out_line != NULL) *out_line = 0;
    if (out_col != NULL) *out_col = 0;
    if (out_muted != NULL) *out_muted = false;
    if (vm == NULL || !vm->iso.uncaught_captured) {
        return false;
    }
    vm->iso.uncaught_captured = false;
    uint32_t fa = vm->iso.uncaught_file_atom;
    if (fa < vm->mod.atoms_len) {
        if (out_file != NULL) *out_file = (const char *)module_atom_ptr(&vm->mod, fa);
        if (out_file_len != NULL) *out_file_len = (size_t)module_atom_len(&vm->mod, fa);
    }
    if (out_line != NULL) *out_line = (int)vm->iso.uncaught_line;
    if (out_col != NULL) *out_col = (int)vm->iso.uncaught_col;
    if (out_muted != NULL) *out_muted = vm->iso.uncaught_muted;
    return true;
}

void xjs_restore_uncaught_site(XjsVm *vm, const char *file, size_t file_len, int line, int col, bool muted) {
    if (vm == NULL) {
        return;
    }
    vm->iso.uncaught_file_atom =
        (file != NULL && file_len > 0) ? module_intern_atom(&vm->mod, (const uint8_t *)file, (uint32_t)file_len)
                                       : FREE_NONE;
    vm->iso.uncaught_line = line > 0 ? (uint32_t)line : 0u;
    vm->iso.uncaught_col = col > 0 ? (uint32_t)col : 0u;
    vm->iso.uncaught_muted = muted;
    vm->iso.uncaught_captured = true;
}

bool xjs_current_script_site(const XjsVm *vm, const char **out_file, size_t *out_file_len, int *out_line,
                             int *out_col, bool *out_muted) {
    if (out_file != NULL) *out_file = NULL;
    if (out_file_len != NULL) *out_file_len = 0;
    if (out_line != NULL) *out_line = 0;
    if (out_col != NULL) *out_col = 0;
    if (out_muted != NULL) *out_muted = false;
    if (vm == NULL) {
        return false;
    }
    const SharedModule *m = &vm->mod;
    for (uint32_t i = 0; i <= vm->iso.frame_depth; i++) {
        uint32_t pidx =
            i == 0 ? vm->iso.active_proto
                   : vm->iso.frames[checked_index((vm->iso.frame_depth - i), vm->iso.frame_limit)].proto_idx;
        uint32_t fpc =
            i == 0 ? vm->iso.active_pc
                   : (vm->iso.frames[checked_index((vm->iso.frame_depth - i), vm->iso.frame_limit)].pc > 0
                          ? vm->iso.frames[checked_index((vm->iso.frame_depth - i), vm->iso.frame_limit)].pc - 1u
                          : 0u);
        if (pidx >= m->protos_len) {
            continue;
        }
        if (m->proto_muted != NULL && pidx < m->proto_muted_cap &&
            (m->proto_muted[pidx] & PROTO_META_STDLIB) != 0) {
            continue;
        }
        uint32_t file = FREE_NONE;
        uint32_t line = 0;
        vm_resolve_proto_location(m, pidx, fpc, &file, &line);
        if (file < m->atoms_len) {
            if (out_file != NULL) *out_file = (const char *)module_atom_ptr((SharedModule *)m, file);
            if (out_file_len != NULL) *out_file_len = (size_t)module_atom_len((SharedModule *)m, file);
        }
        uint32_t base_col =
            (m->proto_base_cols != NULL && pidx < m->proto_base_cols_cap) ? m->proto_base_cols[pidx] : 0u;
        if (out_line != NULL) *out_line = (int)line;
        if (out_col != NULL) *out_col = line != 0 ? (int)(1u + (line == 1u ? base_col : 0u)) : 0;
        if (out_muted != NULL) {
            *out_muted = (m->proto_muted != NULL && pidx < m->proto_muted_cap &&
                          (m->proto_muted[pidx] & PROTO_META_MUTED) != 0);
        }
        return true;
    }
    return false;
}

void *xjs_vm_allocator_opaque(const XjsVm *vm) {
    return vm != NULL ? vm->host_mem.ops.opaque : NULL;
}

const char *xjs_active_script_name(const XjsVm *vm, int *out_line) {
    if (out_line != NULL) {
        *out_line = 0;
    }
    if (vm == NULL) {
        return NULL;
    }
    const SharedModule *m = &vm->mod;
    for (uint32_t i = 0; i <= vm->iso.frame_depth; i++) {
        uint32_t pidx = i == 0 ? vm->iso.active_proto
                               : vm->iso.frames[checked_index((vm->iso.frame_depth - i), vm->iso.frame_limit)].proto_idx;
        uint32_t fpc = i == 0
                           ? vm->iso.active_pc
                           : (vm->iso.frames[checked_index((vm->iso.frame_depth - i), vm->iso.frame_limit)].pc > 0
                                  ? vm->iso.frames[checked_index((vm->iso.frame_depth - i), vm->iso.frame_limit)].pc - 1u
                                  : 0u);
        if (pidx >= m->protos_len) {
            continue;
        }
        if (m->proto_muted != NULL && pidx < m->proto_muted_cap &&
            (m->proto_muted[pidx] & PROTO_META_STDLIB) != 0) {
            continue;
        }
        uint32_t file = 0xFFFFFFFFu;
        uint32_t line = 0;
        if (vm_resolve_proto_location(m, pidx, fpc, &file, &line) && file < m->atoms_len) {
            uint32_t flen = module_atom_len((SharedModule *)m, file);
            if (flen > 0) {
                if (out_line != NULL) {
                    *out_line = (int)line;
                }
                return (const char *)module_atom_ptr((SharedModule *)m, file);
            }
        }
    }
    return NULL;
}

XjsStatus xjs_eval(XjsVm *vm, const char *src_opt, size_t len, XjsVal *out_opt) {
    return capi_eval_source(vm, src_opt, len, NULL, 1, out_opt, false, false);
}

XjsStatus xjs_eval_at(XjsVm *vm, const char *src_opt, size_t len, const char *filename, uint32_t base_line,
                      XjsVal *out_opt) {
    return capi_eval_source(vm, src_opt, len, filename, base_line, out_opt, false, false);
}

XjsVal xjs_register_eval(XjsVm *vm, XjsNativeFn fn_ptr) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    vm->iso.eval_builtin = xjs_new_native_function(vm, fn_ptr, NULL);
    vm->iso.strict_eval_builtin = xjs_new_native_function(vm, fn_ptr, (void *)vm);
    return vm->iso.eval_builtin;
}

XjsStatus xjs_eval_source(XjsVm *vm, const char *src_opt, size_t len, XjsVal *out_opt, bool strict) {
    return capi_eval_source(vm, src_opt, len, vm && vm->debug_lines ? "<input>" : NULL, 1, out_opt, strict,
                            true);
}

XjsStatus xjs_eval_source_at(XjsVm *vm, const char *src_opt, size_t len, const char *filename, XjsVal *out_opt,
                             bool strict) {
    const char *eff_fn = (filename != NULL && filename[0] != '\0')
                             ? filename
                             : (vm && vm->debug_lines ? "<input>" : NULL);
    return capi_eval_source(vm, src_opt, len, eff_fn, 1, out_opt, strict, true);
}

static XjsStatus capi_eval_source(XjsVm *vm, const char *src_opt, size_t len, const char *filename,
                                  uint32_t base_line, XjsVal *out_opt, bool strict, bool eval_code) {
    if (vm == NULL || src_opt == NULL) {
        return XJS_ERR_INVALID;
    }
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    bool eff_muted = vm->compile_muted || (!vm->compile_host_classic && xjs_running_script_muted(vm));
    uint32_t col_off = vm->compile_col_offset;
    uint8_t meta_flags = (eff_muted ? PROTO_META_MUTED : 0u) | (vm->installing_stdlib ? PROTO_META_STDLIB : 0u);
    Compiler comp = {0};
    compiler_set_defaults(&comp);
    comp.regexp_driver = vm->iso.regexp_driver;
    comp.debug_lines = vm->debug_lines;
    comp.debug_source = vm->debug_source;
    uint32_t eff_base_line = base_line > 0 ? base_line : 1u;
    if (eff_base_line > 1u) {
        comp.base_line = eff_base_line - 1u;
    }
    if (filename != NULL && filename[0] != '\0') {
        comp.file_atom = module_intern_atom(&vm->mod, (const uint8_t *)filename, (uint32_t)strlen(filename));
        if (vm->mod.oom) {
            vm->mod.oom = false;
            return XJS_ERR_OOM;
        }
    }
    uint32_t entry = vm->mod.entry_proto;
    uint32_t protos = vm->mod.protos_len;
    uint32_t code = vm->mod.code_len;
    uint32_t consts = vm->mod.consts_len;
    uint32_t ics = vm->mod.ic_total;
    uint32_t upvals = vm->mod.upvals_len;
    uint32_t prev_proto_images = vm->mod.proto_images_len;
    uint32_t prev_image_constants = vm->mod.image_constants;
    uint32_t prev_iso_ics = vm->iso.ic_count;
    uint32_t prev_templates = vm->iso.templates;
    bool top_level_eval = vm->iso.frame_depth == 0 && vm->iso.exec_depth == 0 && vm->iso.reg_sp == 0;
    comp.inherited_strict = strict;
    comp.eval_code = eval_code;
    bool ok = compiler_compile_eval(&comp, &vm->mod, (const uint8_t *)src_opt, (uint32_t)len);
    if (!ok) {
        if (comp.oom || vm->mod.oom) {
            vm->mod.oom = false;
            return XJS_ERR_OOM;
        }
        uint32_t epos = comp.error_pos <= (uint32_t)len ? comp.error_pos : (uint32_t)len;
        uint32_t rel_line = 0;
        uint32_t col_in_line = 1u;
        for (uint32_t i = 0; i < epos; i++) {
            if (src_opt[i] == '\n') {
                rel_line += 1u;
                col_in_line = 1u;
            } else if (src_opt[i] != '\r') {
                col_in_line += 1u;
            }
        }
        vm->iso.uncaught_file_atom = comp.file_atom;
        vm->iso.uncaught_line = eff_base_line + rel_line;
        vm->iso.uncaught_col = col_in_line + (rel_line == 0 ? col_off : 0u);
        vm->iso.uncaught_muted = eff_muted;
        vm->iso.uncaught_captured = true;
        memcpy(&vm->last_err[0], &comp.err_msg[0], 256);
        return XJS_ERR_SYNTAX;
    }
    capi_stamp_protos_meta(&vm->mod, protos, vm->mod.protos_len, meta_flags, eff_base_line == 1u ? col_off : 0u);
    vm_sync_module(&vm->iso, &vm->mod);
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    JsVal res = vm_run(&vm->iso);
    bool images_unchanged =
        vm->mod.proto_images_len == prev_proto_images && vm->mod.image_constants == prev_image_constants;
    // Childless top-level eval has no escaping function or template site.
    // Reclaim its entry prototype, instructions, constants, and ICs once run.
    if (!vm->iso.has_exception && !vm->iso.heap.mem.oom && !vm->iso.has_error &&
        vm->iso.templates == prev_templates && images_unchanged) {
        if (vm->mod.protos_len == protos + 1 && vm->mod.upvals_len == upvals) {
            uint32_t used_ics = vm->mod.ic_total <= vm->iso.ic_count ? vm->mod.ic_total : vm->iso.ic_count;
            IcEntry empty_ic = {.shape_id = NO_PROTO,
                                .proto_guard = NO_PROTO,
                                .holder_obj = NO_PROTO,
                                .trans_from = NO_PROTO};
            for (uint32_t i = ics; i < used_ics; i++) {
                vm->iso.ic_cache[i] = empty_ic;
            }
            vm->mod.protos_len = protos;
            vm->mod.entry_proto = entry;
            vm->mod.code_len = code;
            vm->mod.consts_len = consts;
            vm->mod.ic_total = ics;
        } else if (top_level_eval && vm->mod.protos_len > protos && (!vm_object_like(res) || val_is_promise(res))) {
            EvalCheckpoint cp = {.entry = entry,
                                 .protos = protos,
                                 .code = code,
                                 .consts = consts,
                                 .ics = ics,
                                 .upvals = upvals,
                                 .iso_ic_count = prev_iso_ics};
            if (vm->eval_cps_len == 32) {
                memmove(&vm->eval_cps[0], &vm->eval_cps[1], 31 * sizeof(EvalCheckpoint));
                vm->eval_cps_len = 31;
            }
            vm->eval_cps[vm->eval_cps_len++] = cp;
        }
    } else if (vm->iso.templates != prev_templates || !images_unchanged) {
        vm->eval_cps_len = 0;
    }
    vm_finish_job(&vm->iso);
    capi_maybe_gc(vm, res);
    {
        XjsVal *out = out_opt;
        if (out) {
            *out = res;
        }
    }
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    if (vm->iso.has_exception) {
        return XJS_ERR_EXCEPTION;
    }
    return XJS_OK;
}

// Keep native arguments in the VM's traced register stack. A re-entrant
// callback can collect before returning to its C caller.
static XjsStatus capi_invoke(XjsVm *vm, XjsVal fn_val, XjsVal this_val, int32_t argc, const XjsVal *argv_opt,
                             XjsVal *out_opt, bool construct, XjsVal new_target) {
    if (vm == NULL || argc < 0 || argc > 255 || (argc > 0 && argv_opt == NULL)) {
        return XJS_ERR_INVALID;
    }
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    uint32_t root = vm->iso.reg_sp;
    uint32_t first = root + 2;
    uint32_t call_base = first + (uint32_t)argc + 16;
    if (call_base + 256 >= vm->iso.reg_cap) {
        return XJS_ERR_OOM;
    }
    JsVal *regs = vm->iso.regs;
    if (argc > 0) {
        memmove(&regs[first], argv_opt, (size_t)argc * sizeof(uint64_t));
    }
    regs[root] = fn_val;
    regs[root + 1] = construct ? new_target : this_val;
    vm->iso.reg_sp = first + (uint32_t)argc;
    vm->iso.has_exception = false;
    vm->iso.exception_val = JS_UNDEFINED;
    JsVal res = construct ? vm_construct_value_at(&vm->iso, fn_val, &regs[first], (uint8_t)argc, call_base,
                                                  new_target)
                          : vm_call_value_at(&vm->iso, fn_val, this_val, &regs[first], (uint8_t)argc, call_base,
                                             JS_UNDEFINED);
    vm->iso.reg_sp = root;
    vm_finish_job(&vm->iso);
    capi_maybe_gc(vm, res);
    {
        XjsVal *out = out_opt;
        if (out) {
            *out = res;
        }
    }
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    if (vm->iso.has_exception) {
        return XJS_ERR_EXCEPTION;
    }
    if (vm->iso.has_error) {
        return XJS_ERR_OOM;
    }
    return XJS_OK;
}

XjsStatus xjs_call(XjsVm *vm, XjsVal fn_val, XjsVal this_val, int argc, const XjsVal *argv_opt,
                   XjsVal *out_opt) {
    return capi_invoke(vm, fn_val, this_val, argc, argv_opt, out_opt, false, JS_UNDEFINED);
}

bool xjs_has_exception(const XjsVm *vm) {
    if (vm != NULL) {
        return vm->iso.has_exception;
    }
    return false;
}

XjsVal xjs_get_exception(const XjsVm *vm) {
    if (vm != NULL) {
        return vm->iso.exception_val;
    }
    return JS_UNDEFINED;
}

void xjs_clear_exception(XjsVm *vm) {
    if (vm != NULL) {
        // A host interrupt or OOM stops the current execution.
        // Once it unwinds to C the caller may clear it and reuse the VM.
        if (vm->iso.frame_depth == 0 && vm->iso.exec_depth == 0) {
            vm->iso.has_error = false;
            vm->iso.try_depth = 0;
            vm->iso.proxy_depth = 0;
            vm->iso.with_depth = 0;
            vm->iso.conversion_depth = 0;
        }
        vm->iso.heap.mem.oom = false;
        vm->mod.oom = false;
        vm->iso.has_exception = false;
        vm->iso.uncaught_captured = false;
        vm->iso.exception_val = JS_UNDEFINED;
    }
}

void xjs_throw(XjsVm *vm, XjsVal err_val) {
    if (vm != NULL) {
        vm->iso.has_exception = true;
        vm->iso.exception_val = err_val;
        vm->iso.uncaught_captured = false;
    }
}

XjsVal xjs_undefined(void) {
    return JS_UNDEFINED;
}

XjsVal xjs_null(void) {
    return JS_NULL;
}

XjsVal xjs_bool(bool b) {
    return val_bool(b);
}

XjsVal xjs_i32(int32_t n) {
    return val_i32(n);
}

XjsVal xjs_f64(double d) {
    return val_f64(d);
}

XjsVal xjs_string(XjsVm *vm, const char *utf8, size_t len) {
    if (vm == NULL || utf8 == NULL) {
        return JS_UNDEFINED;
    }
    if (len >= 0xFFFFFFFFu) {
        vm->iso.heap.mem.oom = true;
        return JS_UNDEFINED;
    }
    uint32_t sid = (xjs_runtime_only() == 0 && len < 32)
                       ? heap_new_short_str(&vm->iso.heap, (const uint8_t *)utf8, (uint32_t)len, NULL, 0)
                       : heap_new_local_str(&vm->iso.heap, (const uint8_t *)utf8, (uint32_t)len);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    LocalStr *s = &vm->iso.heap.strs[sid];
    s->len = utf8_pair_surrogates(s->data, s->len);
    return val_local_str(sid);
}

XjsVal xjs_intern_key(XjsVm *vm, const char *utf8, size_t len) {
    if (vm == NULL || utf8 == NULL) {
        return JS_UNDEFINED;
    }
    if (len >= 0x20000000u || len + vm->mod.str_len >= 0x20000000u) {
        vm->iso.heap.mem.oom = true;
        return JS_UNDEFINED;
    }
    // Normalize adjacent WTF-8 surrogates exactly as xjs_string does.
    if (len >= 6 && memchr(utf8, 0xED, len) != NULL) {
        JsVal s = xjs_string(vm, utf8, len);
        if (!val_is_str(s)) {
            return JS_UNDEFINED;
        }
        return val_shared_str(vm_val_to_key_atom(&vm->iso, s));
    }
    return val_shared_str(module_intern_atom(&vm->mod, (const uint8_t *)utf8, (uint32_t)len));
}

XjsVal xjs_json_builtin(bool stringify) {
    return val_native_func(stringify ? NATIVE_JSON_STRINGIFY : NATIVE_JSON_PARSE);
}

XjsVal xjs_bigint_builtin(void) {
    return val_native_func(NATIVE_BIGINT);
}

XjsVal xjs_string_builtin(const char *name) {
    if (name == NULL) {
        return JS_UNDEFINED;
    }
    return string_builtin((const uint8_t *)name, (uint32_t)strlen(name));
}

XjsVal xjs_string_chars(XjsVm *vm, XjsVal text, bool by_point, uint32_t limit) {
    if (vm == NULL || !val_is_str(text)) {
        return JS_UNDEFINED;
    }
    uint32_t out = heap_new_array(&vm->iso.heap, 4);
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_get_str_slice(&vm->iso, text, &p, &n);
    Utf16Cursor cur = {0};
    utf16_init(&cur, p, n);
    for (uint32_t i = 0; i < limit && !vm->iso.heap.mem.oom; i++) {
        uint32_t cp = by_point ? utf8_next(p, n, &cur.pos) : utf16_next(&cur);
        if (cp == UTF_END) {
            break;
        }
        heap_arr_push(&vm->iso.heap, out, vm_unit_string(&vm->iso, cp));
    }
    return val_arr(out);
}

bool xjs_is_undefined(XjsVal v) {
    return v == JS_UNDEFINED;
}

bool xjs_is_null(XjsVal v) {
    return v == JS_NULL;
}

bool xjs_is_bool(XjsVal v) {
    return v == JS_TRUE || v == JS_FALSE;
}

bool xjs_is_i32(XjsVal v) {
    return val_is_i32(v);
}

bool xjs_is_number(XjsVal v) {
    return val_is_num(v);
}

bool xjs_is_bigint(XjsVal v) {
    return val_is_bigint(v);
}

bool xjs_is_string(XjsVal v) {
    return val_is_str(v);
}

bool xjs_is_object(XjsVal v) {
    return val_is_obj(v);
}

bool xjs_is_array(XjsVal v) {
    return val_is_arr(v);
}

bool xjs_is_typed_array(XjsVal v) {
    return val_is_typed(v);
}

bool xjs_is_function(XjsVal v) {
    return val_is_func(v);
}

bool xjs_is_closure(XjsVal v) {
    return val_is_closure(v);
}

bool xjs_is_promise(XjsVal v) {
    return val_is_promise(v);
}

bool xjs_as_bool(XjsVal v) {
    return val_truthy(v);
}

int32_t xjs_as_i32(XjsVal v) {
    return val_to_i32(v);
}

double xjs_as_f64(XjsVal v) {
    return val_as_f64(v);
}

const char *xjs_as_cstr(XjsVm *vm, XjsVal v, size_t *out_len) {
    if (vm == NULL || !val_is_str(v)) {
        return NULL;
    }
    const uint8_t *p = NULL;
    uint32_t sl = 0;
    vm_get_str_slice(&vm->iso, v, &p, &sl);
    {
        size_t *ol = out_len;
        if (ol) {
            *ol = (size_t)sl;
        }
    }
    if (vm->iso.heap.mem.oom && vm_wide_text(&vm->iso, v) != NULL) {
        return NULL;
    }
    return (const char *)p;
}

uint8_t *xjs_typed_data(XjsVm *vm, XjsVal v, size_t *out_byte_len) {
    if (vm == NULL || !val_is_typed(v)) {
        return NULL;
    }
    uint32_t tid = val_as_u32(v);
    if (tid >= vm->iso.heap.typeds_len) {
        return NULL;
    }
    JsTypedArray *t = &vm->iso.heap.typeds[tid];
    {
        size_t *ol = out_byte_len;
        if (ol) {
            *ol = (size_t)t->byte_len;
        }
    }
    return t->data;
}

int xjs_typed_kind(const XjsVm *vm, XjsVal v) {
    if (vm == NULL || !val_is_typed(v)) {
        return -1;
    }
    uint32_t tid = val_as_u32(v);
    if (tid >= vm->iso.heap.typeds_len) {
        return -1;
    }
    return (int)vm->iso.heap.typeds[tid].kind;
}

XjsVal xjs_new_array(XjsVm *vm) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    uint32_t aid = heap_new_array(&vm->iso.heap, 4);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return val_arr(aid);
}

uint32_t xjs_arr_len(const XjsVm *vm, XjsVal arr) {
    if (vm == NULL || !val_is_arr(arr)) {
        return 0;
    }
    uint32_t aid = val_as_u32(arr);
    if (aid >= vm->iso.heap.arrs_len) {
        return 0;
    }
    return vm->iso.heap.arrs[aid].len;
}

XjsVal xjs_arr_get(const XjsVm *vm, XjsVal arr, uint32_t idx) {
    if (vm == NULL || !val_is_arr(arr)) {
        return JS_UNDEFINED;
    }
    uint32_t aid = val_as_u32(arr);
    if (aid >= vm->iso.heap.arrs_len) {
        return JS_UNDEFINED;
    }
    const JsArray *a = &vm->iso.heap.arrs[aid];
    return array_get((JsArray *)a, idx);
}

bool xjs_arr_push(XjsVm *vm, XjsVal arr, XjsVal val) {
    if (vm == NULL || !val_is_arr(arr)) {
        return false;
    }
    uint32_t aid = val_as_u32(arr);
    if (aid >= vm->iso.heap.arrs_len) {
        return false;
    }
    if (vm->iso.heap.arrs[aid].len == FREE_NONE) {
        return false;
    }
    if (vm->iso.heap.arrs[aid].indexed_props != 0 || vm->iso.heap.arrs[aid].fixed_length != 0) {
        return xjs_arr_set(vm, arr, vm->iso.heap.arrs[aid].len, val);
    }
    heap_arr_push(&vm->iso.heap, aid, val);
    return !vm->iso.heap.mem.oom;
}

bool xjs_arr_fast_push(XjsVm *vm, XjsVal arr, int argc, const XjsVal *argv, XjsVal *out_len) {
    if (vm == NULL || !val_is_arr(arr) || argc < 0 || (argc > 0 && argv == NULL)) {
        return false;
    }
    VmIsolate *iso = &vm->iso;
    uint32_t aid = val_as_u32(arr);
    if (aid >= iso->heap.arrs_len) {
        return false;
    }
    JsArray *a = &iso->heap.arrs[aid];
    if (a->len == FREE_NONE || a->fixed_length != 0 || a->indexed_props != 0 || a->sparse != 0) {
        return false;
    }
    if (a->prop_obj < iso->heap.objs_len && iso->heap.objs[a->prop_obj].integrity != INTEGRITY_OPEN) {
        return false;
    }
    if ((uint64_t)a->len + (uint64_t)argc >= (uint64_t)FREE_NONE) {
        return false;
    }
    if (vm_indexed_parent(iso, aid)) {
        return false;
    }
    for (int i = 0; i < argc; i++) {
        heap_arr_push(&iso->heap, aid, argv[i]);
        if (iso->heap.mem.oom) {
            *out_len = JS_UNDEFINED;
            return true;
        }
    }
    uint32_t n = iso->heap.arrs[aid].len;
    *out_len = (n <= 0x7FFFFFFFu) ? val_i32((int32_t)n) : val_f64((double)n);
    return true;
}

XjsVal xjs_new_object(XjsVm *vm) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    uint32_t oid = heap_new_object(&vm->iso.heap);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return val_obj(oid);
}

bool xjs_obj_set(XjsVm *vm, XjsVal obj, const char *key, XjsVal val) {
    if (vm == NULL || key == NULL) {
        return false;
    }
    size_t klen = strlen(key);
    uint32_t atom = module_intern_atom(&vm->mod, (const uint8_t *)key, (uint32_t)klen);
    vm_set_prop_full(&vm->iso, obj, atom, val, capi_scratch_base(vm), false);
    return !vm->iso.heap.mem.oom;
}

XjsVal xjs_obj_get(XjsVm *vm, XjsVal obj, const char *key) {
    if (vm == NULL || key == NULL) {
        return JS_UNDEFINED;
    }
    size_t klen = strlen(key);
    uint32_t atom = module_intern_atom(&vm->mod, (const uint8_t *)key, (uint32_t)klen);
    return vm_get_prop_full(&vm->iso, obj, atom, capi_scratch_base(vm));
}

static uint32_t capi_find_existing_atom(const IsolateHeap *h, const SharedModule *m, const uint8_t *s, uint32_t len) {
    uint32_t hash = fnv1a_32(s, len);
    if (m != NULL && m->atom_ht != NULL && m->atom_ht_cap > 0) {
        uint32_t mask = m->atom_ht_cap - 1u;
        uint32_t slot = hash & mask;
        while (m->atom_ht[slot] != 0xFFFFFFFFu) {
            uint32_t id = m->atom_ht[slot];
            const AtomEntry *a = &m->atoms[id];
            if (a->hash == hash && a->len == len && (len == 0 || memcmp(&m->str_pool[a->off], s, (size_t)len) == 0)) {
                return id;
            }
            slot = (slot + 1u) & mask;
        }
    } else if (m != NULL) {
        for (uint32_t i = 0; i < m->atoms_len; i++) {
            const AtomEntry *a = &m->atoms[i];
            if (a->hash == hash && a->len == len && (len == 0 || memcmp(&m->str_pool[a->off], s, (size_t)len) == 0)) {
                return i;
            }
        }
    }
    if (h != NULL && h->latom_ht != NULL && h->latom_ht_cap > 0) {
        uint32_t mask = h->latom_ht_cap - 1u;
        uint32_t slot = hash & mask;
        while (h->latom_ht[slot] != 0xFFFFFFFFu) {
            uint32_t id = h->latom_ht[slot];
            const AtomEntry *a = &h->latoms[id];
            if (a->hash == hash && a->len == len &&
                (len == 0 || memcmp(&h->latom_pool[a->off], s, (size_t)len) == 0)) {
                return id | ATOM_LOCAL_BIT;
            }
            slot = (slot + 1u) & mask;
        }
    }
    return FREE_NONE;
}

const char *xjs_find_rom_atom_cstr(const XjsVm *vm, const char *key, size_t klen) {
    if (vm == NULL || key == NULL || klen > 0x3FFFFFFFu || vm->mod.rom_ptrs == NULL) {
        return NULL;
    }
    uint32_t id = capi_find_existing_atom(NULL, &vm->mod, (const uint8_t *)key, (uint32_t)klen);
    if (id != FREE_NONE && (id & ATOM_LOCAL_BIT) == 0 && id < vm->mod.rom_ptrs_cap) {
        return vm->mod.rom_ptrs[id];
    }
    return NULL;
}

bool xjs_obj_try_get_data(XjsVm *vm, XjsVal obj, const char *key, size_t klen, XjsVal *out) {
    if (vm == NULL || key == NULL || out == NULL || klen > 0x3FFFFFFFu || vm->iso.has_exception ||
        vm->iso.has_error || vm->iso.heap.mem.oom || vm->mod.oom) {
        return false;
    }
    IsolateHeap *h = &vm->iso.heap;
    if (val_is_arr(obj)) {
        uint32_t aid = val_as_u32(obj);
        if (aid >= h->arrs_len) return false;
        const JsArray *a = &h->arrs[aid];
        if (!a->sparse && !a->indexed_props && klen == 6u && memcmp(key, "length", 6u) == 0) {
            *out = (a->len <= 0x7FFFFFFFu) ? val_i32((int32_t)a->len) : val_f64((double)a->len);
            return true;
        }
        return false;
    }
    if (!val_is_obj(obj)) {
        return false;
    }
    if (array_index((const uint8_t *)key, (uint32_t)klen) != 0xFFFFFFFFu) {
        return false;
    }
    uint32_t atom = capi_find_existing_atom(h, &vm->mod, (const uint8_t *)key, (uint32_t)klen);
    uint32_t cur = val_as_u32(obj);
    uint32_t guard = 0;
    while (cur != NO_PROTO && cur < h->objs_len && guard < 32u) {
        JsObject *o = &h->objs[cur];
        if (o->special_kind != 0) {
            return false;
        }
        if (o->native_class_id > 0 && o->native_class_id <= h->host_class_count &&
            h->host_classes[o->native_class_id - 1u].exotic != NULL) {
            return false;
        }
        if (atom != FREE_NONE) {
            bool is_del = false;
            if (o->aux != NULL) {
                JsPropDesc *d = heap_obj_find_desc(h, cur, atom);
                if (d != NULL) {
                    if ((d->flags & PROP_ACCESSOR) != 0) {
                        return false;
                    }
                    if ((d->flags & PROP_DELETED) != 0) {
                        is_del = true;
                    }
                }
            }
            if (!is_del) {
                int32_t slot = heap_shape_lookup(h, o->shape_id, atom);
                if (slot >= 0) {
                    *out = heap_obj_read_slot(o, (uint16_t)slot);
                    return true;
                }
            }
        }
        cur = o->proto_obj;
        guard += 1u;
    }
    if (cur == NO_PROTO) {
        *out = JS_UNDEFINED;
        return true;
    }
    return false;
}

bool xjs_arr_try_get_elem(XjsVm *vm, XjsVal obj, uint32_t idx, XjsVal *out) {
    if (vm == NULL || out == NULL || !val_is_arr(obj) || vm->iso.has_exception || vm->iso.has_error ||
        vm->iso.heap.mem.oom || vm->mod.oom) {
        return false;
    }
    IsolateHeap *h = &vm->iso.heap;
    uint32_t aid = val_as_u32(obj);
    if (aid >= h->arrs_len) {
        return false;
    }
    const JsArray *a = &h->arrs[aid];
    if (a->sparse || a->indexed_props || idx >= a->len || a->data == NULL) {
        return false;
    }
    JsVal v = a->data[idx];
    if (v == JS_HOLE_V) {
        return false;
    }
    *out = v;
    return true;
}

bool xjs_set_global(XjsVm *vm, const char *name, XjsVal val) {
    if (vm == NULL || name == NULL) {
        return false;
    }
    size_t nlen = strlen(name);
    uint32_t atom = module_intern_atom(&vm->mod, (const uint8_t *)name, (uint32_t)nlen);
    uint16_t gidx = module_intern_global(&vm->mod, atom);
    vm_sync_module(&vm->iso, &vm->mod);
    if (vm->iso.heap.mem.oom || (uint32_t)gidx >= vm->iso.globals_len) {
        return false;
    }
    vm->iso.globals[gidx] = val;
    if (vm->iso.global_obj != NO_PROTO) {
        heap_obj_set_prop_direct(&vm->iso.heap, vm->iso.global_obj, atom, val);
    }
    return true;
}

void xjs_set_builtin_global(XjsVm *vm, const char *name, XjsVal val) {
    if (!xjs_set_global(vm, name, val)) {
        return;
    }
    if (vm->iso.global_obj == NO_PROTO) {
        return;
    }
    const char *s = name;
    uint32_t atom = module_intern_atom(&vm->mod, (const uint8_t *)s, (uint32_t)strlen(s));
    uint8_t flags = PROP_WRITABLE | PROP_CONFIGURABLE;
    if (strcmp(s, "NaN") == 0 || strcmp(s, "Infinity") == 0 || strcmp(s, "undefined") == 0) {
        flags = 0;
    }
    xjs_obj_define_prop(vm, val_obj(vm->iso.global_obj), val_shared_str(atom), flags, val, JS_UNDEFINED,
                        JS_UNDEFINED);
}

XjsVal xjs_get_global(XjsVm *vm, const char *name) {
    if (vm == NULL || name == NULL) {
        return JS_UNDEFINED;
    }
    size_t nlen = strlen(name);
    uint32_t atom = module_intern_atom(&vm->mod, (const uint8_t *)name, (uint32_t)nlen);
    int32_t gidx = module_find_global(&vm->mod, atom);
    if (gidx >= 0 && (uint32_t)gidx < vm->iso.globals_len && vm->iso.globals[(uint32_t)gidx] != JS_UNDEFINED) {
        return vm->iso.globals[(uint32_t)gidx];
    }
    if (vm->iso.global_obj != NO_PROTO) {
        return heap_obj_get_prop_no_ic(&vm->iso.heap, vm->iso.global_obj, atom);
    }
    return JS_UNDEFINED;
}

uint16_t xjs_register_host_class(XjsVm *vm, void *opaque, XjsTraceFn trace_fn, XjsFinalizerFn finalizer_fn) {
    if (vm == NULL) {
        return 0;
    }
    return heap_register_host_class(&vm->iso.heap, opaque, trace_fn, finalizer_fn);
}

void xjs_set_host_class_exotic(XjsVm *vm, uint16_t host_class_id, XjsExoticGetFn get_fn, XjsExoticSetFn set_fn,
                               XjsExoticHasFn has_fn, XjsExoticDelFn del_fn, XjsExoticKeysFn keys_fn) {
    if (vm == NULL || host_class_id == 0) {
        return;
    }
    uint16_t hidx = host_class_id - 1;
    if (hidx < vm->iso.heap.host_class_count) {
        HostExoticOps *ex = heap_ensure_host_exotic(&vm->iso.heap, hidx);
        if (ex != NULL) {
            ex->exotic_get = get_fn;
            ex->exotic_set = set_fn;
            ex->exotic_has = has_fn;
            ex->exotic_del = del_fn;
            ex->exotic_keys = keys_fn;
        }
        vm->iso.heap.host_classes[hidx].index_only = false;
    }
}

void xjs_set_host_class_exotic_ext(XjsVm *vm, uint16_t host_class_id, XjsExoticGetRecvFn get_recv_fn,
                                   XjsExoticSetExtFn set_ext_fn, XjsExoticDescFn desc_fn,
                                   XjsExoticDefineFn define_fn, XjsExoticPreventFn prevent_fn,
                                   XjsExoticExtensibleFn extensible_fn, XjsExoticKeysExtFn keys_ext_fn) {
    if (vm == NULL || host_class_id == 0) {
        return;
    }
    uint16_t hidx = host_class_id - 1;
    if (hidx < vm->iso.heap.host_class_count) {
        HostExoticOps *ex = heap_ensure_host_exotic(&vm->iso.heap, hidx);
        if (ex != NULL) {
            ex->exotic_get_recv = get_recv_fn;
            ex->exotic_set_ext = set_ext_fn;
            ex->exotic_desc = desc_fn;
            ex->exotic_define = define_fn;
            ex->exotic_prevent = prevent_fn;
            ex->exotic_extensible = extensible_fn;
            ex->exotic_keys_ext = keys_ext_fn;
        }
    }
}

// A host may explicitly restrict its property hooks to array indices.
// Replacing the callbacks above always resets that promise.
void xjs_host_exotic_indices_only(XjsVm *vm, uint16_t class_id) {
    if (vm == NULL || class_id == 0) {
        return;
    }
    if (class_id <= vm->iso.heap.host_class_count) {
        vm->iso.heap.host_classes[class_id - 1].index_only = true;
    }
}

XjsVal xjs_new_host_object(XjsVm *vm, uint16_t native_class_id, void *native_ptr) {
    if (vm == NULL || native_class_id == 0) {
        return JS_UNDEFINED;
    }
    uint32_t oid = heap_new_host_object(&vm->iso.heap, native_class_id, native_ptr);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return val_obj(oid);
}

void *xjs_get_native_ptr(XjsVm *vm, XjsVal obj, uint16_t expected_class_id) {
    if (vm == NULL || !val_is_obj(obj)) {
        return NULL;
    }
    uint32_t oid = val_as_u32(obj);
    if (oid >= vm->iso.heap.objs_len) {
        return NULL;
    }
    JsObject *o = &vm->iso.heap.objs[oid];
    if (expected_class_id != 0 && o->native_class_id != expected_class_id) {
        return NULL;
    }
    return o->native_ptr;
}

XjsVal xjs_new_native_function(XjsVm *vm, XjsNativeFn fn_ptr, void *user_data) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    uint32_t nid = heap_register_host_native(&vm->iso.heap, fn_ptr, user_data);
    if (nid == 0xFFFFFFFFu) {
        return JS_UNDEFINED;
    }
    return val_native_func(nid);
}

// Only the standard library's numeric Math callbacks have this contract.
// Never infer it from a property key or a mutable function name.
XjsVal xjs_new_math_function(XjsVm *vm, XjsNativeFn fn_ptr, void *user_data) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    uint32_t nid = heap_register_host_native(&vm->iso.heap, fn_ptr, user_data);
    if (nid == 0xFFFFFFFFu) {
        return JS_UNDEFINED;
    }
    vm->iso.heap.host_natives[nid - HOST_NATIVE_BASE].kind = HOST_MATH;
    return val_native_func(nid);
}

XjsVal xjs_native_info(XjsVm *vm, XjsVal value, const char *name, uint8_t length) {
    if (vm == NULL || !val_is_func(value)) {
        return value;
    }
    JsVal fn_v = value;
    if (val_is_class(value)) {
        fn_v = vm->iso.heap.classes[val_as_u32(value) & ~FUNC_CLASS_BIT].ctor_fn;
    }
    if (!val_is_func(fn_v) || (val_as_u32(fn_v) & FUNC_NATIVE_BIT) == 0) {
        return value;
    }
    uint32_t nid = val_as_u32(fn_v) & ~FUNC_NATIVE_BIT;
    uint32_t atom = name != NULL ? module_intern_atom(&vm->mod, (const uint8_t *)name, (uint32_t)strlen(name))
                                 : module_intern_cstr(&vm->mod, STR(""));
    if (nid < HOST_NATIVE_BASE) {
        {
            BuiltinEntry *info = heap_builtin_entry(&vm->iso.heap, nid, true);
            if (info) {
                info->name_atom = atom;
                info->length = length;
            }
        }
        if (nid == NATIVE_SYMBOL || nid == NATIVE_BIGINT) {
            vm_install_primitive_proto(&vm->iso, fn_v);
        }
    } else if (nid - HOST_NATIVE_BASE < vm->iso.heap.host_native_count) {
        HostNativeEntry *native = &vm->iso.heap.host_natives[nid - HOST_NATIVE_BASE];
        native->length = length;
        if (atom < 65535) {
            native->name_atom = (uint16_t)atom;
        } else if (!val_is_class(value)) {
            uint32_t po = vm_property_object(&vm->iso, value, true);
            vm_builtin_slot(&vm->iso, po, module_intern_cstr(&vm->mod, STR("name")), val_shared_str(atom),
                            PROP_CONFIGURABLE);
        }
    }
    return value;
}

XjsVal xjs_new_promise(XjsVm *vm) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    uint32_t pid = heap_new_promise(&vm->iso.heap);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return val_promise(pid);
}

XjsVal xjs_promise_resolver(XjsVal promise, bool reject) {
    return val_is_promise(promise) ? val_promise_resolver(val_as_u32(promise), reject) : JS_UNDEFINED;
}

void xjs_promise_mark_handled(XjsVm *vm, XjsVal promise) {
    if (vm != NULL && val_is_promise(promise)) {
        uint32_t pid = val_as_u32(promise);
        if (pid < vm->iso.heap.promises_len) {
            vm->iso.heap.promises[pid].flags |= PROMISE_HANDLED;
        }
    }
}

bool xjs_promise_resolve(XjsVm *vm, XjsVal promise, XjsVal value) {
    if (vm == NULL || !val_is_promise(promise)) {
        return false;
    }
    vm_promise_resolve_val(&vm->iso, val_as_u32(promise), value);
    return !vm->iso.heap.mem.oom;
}

bool xjs_promise_reject(XjsVm *vm, XjsVal promise, XjsVal reason) {
    if (vm == NULL || !val_is_promise(promise)) {
        return false;
    }
    vm_promise_reject_val(&vm->iso, val_as_u32(promise), reason);
    return !vm->iso.heap.mem.oom;
}

int xjs_promise_state(const XjsVm *vm, XjsVal promise) {
    if (vm == NULL || !val_is_promise(promise)) {
        return -1;
    }
    uint32_t pid = val_as_u32(promise);
    if (pid >= vm->iso.heap.promises_len) {
        return -1;
    }
    return (int)vm->iso.heap.promises[pid].state;
}

XjsVal xjs_promise_result(const XjsVm *vm, XjsVal promise) {
    if (vm == NULL || !val_is_promise(promise)) {
        return JS_UNDEFINED;
    }
    uint32_t pid = val_as_u32(promise);
    if (pid >= vm->iso.heap.promises_len) {
        return JS_UNDEFINED;
    }
    return vm->iso.heap.promises[pid].result;
}

// This host runs one JS agent per VM. Wait records are FIFO by buffer
// identity and byte position, including aliases with different widths.
double xjs_next_wait_ms(const XjsVm *vm) {
    if (vm == NULL) {
        return -1.0;
    }
    if (vm->earliest_wait < 0.0) {
        return -1.0;
    }
    double left = vm->earliest_wait - xjs_wait_clock_ms();
    return left < 0.0 ? 0.0 : left;
}

XjsVal xjs_wait_async(XjsVm *vm, XjsVal buffer, uint32_t pos, double delay) {
    JsVal promise = xjs_new_promise(vm);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    void *raw = mem_alloc(&vm->iso.heap.mem, sizeof(BufferWaiter));
    if (raw == NULL) {
        return JS_UNDEFINED;
    }
    BufferWaiter *w = (BufferWaiter *)raw;
    w->next = NULL;
    w->buffer = buffer;
    w->pos = pos;
    w->promise = promise;
    w->deadline = -1.0;
    if (delay >= 0.0) {
        w->deadline = xjs_wait_clock_ms() + delay;
        if (vm->earliest_wait < 0.0 || w->deadline < vm->earliest_wait) {
            vm->earliest_wait = w->deadline;
        }
    }
    heap_pin_val(&vm->iso.heap, buffer);
    heap_pin_val(&vm->iso.heap, promise);
    {
        BufferWaiter *last = vm->wait_tail;
        if (last) {
            last->next = w;
        } else {
            vm->wait_head = w;
        }
    }
    vm->wait_tail = w;
    return promise;
}

uint32_t xjs_notify_waiters(XjsVm *vm, XjsVal buffer, uint32_t pos, uint32_t count) {
    if (vm->wait_head == NULL) {
        return 0;
    }
    double now = vm->earliest_wait < 0.0 ? 0.0 : xjs_wait_clock_ms();
    vm->earliest_wait = -1.0;
    uint32_t woke = 0;
    BufferWaiter *kept = NULL;
    BufferWaiter *current = vm->wait_head;
    while (current != NULL) {
        BufferWaiter *w = current;
        current = w->next;
        bool expired = w->deadline >= 0.0 && w->deadline <= now;
        if (expired || (woke < count && w->buffer == buffer && w->pos == pos)) {
            {
                BufferWaiter *prior = kept;
                if (prior) {
                    prior->next = current;
                } else {
                    vm->wait_head = current;
                }
            }
            if (!expired) {
                woke += 1;
            }
            JsVal status = val_shared_str(module_intern_cstr(&vm->mod, expired ? STR("timed-out") : STR("ok")));
            vm_promise_resolve_val(&vm->iso, val_as_u32(w->promise), status);
            heap_unpin_val(&vm->iso.heap, w->promise);
            heap_unpin_val(&vm->iso.heap, w->buffer);
            mem_free_sized(&vm->iso.heap.mem, w, sizeof(BufferWaiter));
        } else {
            if (w->deadline >= 0.0 && (vm->earliest_wait < 0.0 || w->deadline < vm->earliest_wait)) {
                vm->earliest_wait = w->deadline;
            }
            kept = w;
        }
    }
    vm->wait_tail = kept;
    return woke;
}

bool xjs_has_pending_jobs(const XjsVm *vm) {
    if (vm == NULL) {
        return false;
    }
    return heap_has_pending_jobs((IsolateHeap *)&vm->iso.heap) || xjs_next_wait_ms(vm) == 0.0;
}

int xjs_step_microtask(XjsVm *vm) {
    if (vm == NULL) {
        return -1;
    }
    if (vm->iso.heap.mem.oom) {
        return -1;
    }
    if (xjs_next_wait_ms(vm) == 0.0) {
        xjs_notify_waiters(vm, JS_UNDEFINED, 0, 0);
        return vm->iso.heap.mem.oom ? -1 : 1;
    }
    int rc = vm_step_microtask(&vm->iso);
    capi_maybe_gc(vm, JS_UNDEFINED);
    return rc;
}

void xjs_set_rejection_tracker(XjsVm *vm, XjsRejectionFn cb, void *opaque) {
    if (vm == NULL) {
        return;
    }
    vm->iso.rejection_fn = cb;
    vm->iso.rejection_opaque = opaque;
}

bool xjs_promise_exchange_reported(XjsVm *vm, XjsVal promise, bool reported) {
    if (vm == NULL || !val_is_promise(promise)) {
        return false;
    }
    uint32_t pid = val_as_u32(promise);
    if (pid >= vm->iso.heap.promises_len) {
        return false;
    }
    JsPromise *p = &vm->iso.heap.promises[pid];
    bool old = (p->flags & PROMISE_REPORTED) != 0;
    if (reported) {
        p->flags |= PROMISE_REPORTED;
    } else {
        p->flags &= ~PROMISE_REPORTED;
    }
    return old;
}

void xjs_set_interrupt_handler(XjsVm *vm, XjsInterruptFn cb, void *opaque) {
    if (vm == NULL) {
        return;
    }
    if ((vm->iso.interrupt_fn == NULL) != (cb == NULL)) {
        vm->iso.interrupt_tick = 0;
        vm->iso.skipped_entry = 0xFFFFFFFFu;
        vm->iso.skipped_loop = 0xFFFFFFFFu;
    }
    vm->iso.interrupt_fn = cb;
    vm->iso.interrupt_opaque = opaque;
}

XjsStatus xjs_drain_microtasks(XjsVm *vm) {
    if (vm == NULL) {
        return XJS_ERR_INVALID;
    }
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    if (xjs_next_wait_ms(vm) == 0.0) {
        xjs_notify_waiters(vm, JS_UNDEFINED, 0, 0);
    }
    bool ok = vm_drain_microtasks(&vm->iso);
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    if (vm->iso.has_exception) {
        return XJS_ERR_EXCEPTION;
    }
    return ok ? XJS_OK : XJS_ERR_OOM;
}

void xjs_pin(XjsVm *vm, XjsVal val) {
    if (vm != NULL) {
        heap_pin_val(&vm->iso.heap, val);
    }
}

void xjs_unpin(XjsVm *vm, XjsVal val) {
    if (vm != NULL) {
        heap_unpin_val(&vm->iso.heap, val);
    }
}

XjsVal xjs_alloc_latin1_buffer(XjsVm *vm, size_t len, uint8_t **out_buf) {
    if (out_buf != NULL) {
        *out_buf = NULL;
    }
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    if (len >= 0x7FFFFFFFu) {
        vm->iso.heap.mem.oom = true;
        return JS_UNDEFINED;
    }
    size_t cap = len * 2u + 1u;
    uint8_t *buf = (uint8_t *)mem_alloc(&vm->iso.heap.mem, cap);
    if (buf == NULL) {
        return JS_UNDEFINED;
    }
    memset(buf, 0, len + 1u);
    uint32_t sid = heap_adopt_local_str(&vm->iso.heap, buf, (uint32_t)len, (uint32_t)cap);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    if (out_buf != NULL) {
        *out_buf = buf;
    }
    return val_local_str(sid);
}

void xjs_finalize_latin1_buffer(XjsVm *vm, XjsVal str_val, size_t latin1_len) {
    if (vm == NULL || !val_is_str(str_val)) {
        return;
    }
    uint32_t raw = val_as_u32(str_val);
    if ((raw & STR_SHARED_BIT) != 0 || raw >= vm->iso.heap.strs_len) {
        return;
    }
    LocalStr *ls = &vm->iso.heap.strs[raw];
    if (ls->gc_alive == 0 || ls->data == NULL) {
        return;
    }
    uint8_t *buf = ls->data;
    size_t non_ascii = 0;
    for (size_t i = 0; i < latin1_len; i++) {
        if (buf[i] >= 0x80u) {
            non_ascii += 1;
        }
    }
    size_t out_len = latin1_len + non_ascii;
    if (out_len >= ls->cap) {
        return;
    }
    buf[out_len] = 0;
    if (non_ascii > 0) {
        size_t w = out_len;
        for (size_t i = latin1_len; i > 0; i--) {
            uint8_t c = buf[i - 1u];
            if (c < 0x80u) {
                buf[--w] = c;
            } else {
                buf[--w] = (uint8_t)(0x80u | (c & 0x3Fu));
                buf[--w] = (uint8_t)(0xC0u | (c >> 6));
            }
        }
    }
    ls->len = (uint32_t)out_len;
    ls->hash_or_next = 0;
}

bool xjs_finreg_register(XjsVm *vm, XjsVal finreg, XjsVal target, XjsVal held, XjsVal token) {
    if (vm == NULL || !val_is_obj(finreg)) {
        return false;
    }
    uint32_t oid = val_as_u32(finreg);
    if (oid >= vm->iso.heap.objs_len || vm->iso.heap.objs[oid].special_kind != OBJ_KIND_FINREG) {
        vm_throw_type_error(&vm->iso, STR("Invalid FinalizationRegistry receiver"));
        return false;
    }
    if (!heap_can_hold_weakly(&vm->iso.heap, target)) {
        vm_throw_type_error(&vm->iso, STR("FinalizationRegistry target must be an object or non-registered symbol"));
        return false;
    }
    if (vm_val_equals(&vm->iso, target, held)) {
        vm_throw_type_error(&vm->iso, STR("FinalizationRegistry target and heldValue must not be the same"));
        return false;
    }
    if (token != JS_UNDEFINED && !heap_can_hold_weakly(&vm->iso.heap, token)) {
        vm_throw_type_error(&vm->iso, STR("Invalid FinalizationRegistry unregisterToken"));
        return false;
    }
    FinRegCell *cell = (FinRegCell *)mem_alloc(&vm->iso.heap.mem, sizeof(FinRegCell));
    if (cell == NULL) {
        return false;
    }
    cell->next = NULL;
    cell->finreg_oid = oid;
    cell->target = target;
    cell->held_value = held;
    cell->unreg_token = token;
    FinRegCell **pp = &vm->iso.heap.fin_cells;
    while (*pp != NULL) {
        pp = &(*pp)->next;
    }
    *pp = cell;
    return true;
}

bool xjs_finreg_unregister(XjsVm *vm, XjsVal finreg, XjsVal token) {
    if (vm == NULL || !val_is_obj(finreg)) {
        return false;
    }
    uint32_t oid = val_as_u32(finreg);
    if (oid >= vm->iso.heap.objs_len || vm->iso.heap.objs[oid].special_kind != OBJ_KIND_FINREG) {
        vm_throw_type_error(&vm->iso, STR("Invalid FinalizationRegistry receiver"));
        return false;
    }
    if (!heap_can_hold_weakly(&vm->iso.heap, token)) {
        vm_throw_type_error(&vm->iso, STR("Invalid FinalizationRegistry unregisterToken"));
        return false;
    }
    bool removed = false;
    FinRegCell **pp = &vm->iso.heap.fin_cells;
    while (*pp != NULL) {
        FinRegCell *fc = *pp;
        if (fc->finreg_oid == oid && fc->unreg_token != JS_UNDEFINED &&
            vm_val_equals(&vm->iso, fc->unreg_token, token)) {
            *pp = fc->next;
            mem_free_sized(&vm->iso.heap.mem, fc, sizeof(FinRegCell));
            removed = true;
        } else {
            pp = &fc->next;
        }
    }
    return removed;
}

XjsVal xjs_global_object(XjsVm *vm) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    if (vm->iso.global_obj == NO_PROTO) {
        vm->iso.global_obj = heap_new_object(&vm->iso.heap);
    }
    return val_obj(vm->iso.global_obj);
}

XjsVal xjs_new_object_proto(XjsVm *vm, XjsVal proto) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_new_with_parent(&vm->iso, proto);
}

bool xjs_is_arguments(XjsVm *vm, XjsVal obj) {
    if (vm == NULL || !val_is_arr(obj)) {
        return false;
    }
    return vm->iso.heap.arrs[val_as_u32(obj)].arguments_object != 0;
}

XjsVal xjs_get_proto(XjsVm *vm, XjsVal obj) {
    if (vm == NULL) {
        return JS_NULL;
    }
    return vm_prototype_of(&vm->iso, obj);
}

bool xjs_set_proto(XjsVm *vm, XjsVal obj, XjsVal proto) {
    if (vm == NULL) {
        return false;
    }
    return vm_set_prototype(&vm->iso, obj, proto);
}

static uint32_t capi_scratch_base(XjsVm *vm) {
    uint32_t b = vm->iso.reg_sp + 16u;
    if (b + 256u >= vm->iso.reg_cap) {
        b = vm->iso.reg_cap > 256u ? vm->iso.reg_cap - 256u : 0u;
    }
    return b;
}

static void capi_sync_global_if_needed(XjsVm *vm, XjsVal obj, uint32_t atom_id, JsVal val) {
    if (val_is_obj(obj)) {
        vm_sync_global_property(&vm->iso, val_as_u32(obj), atom_id, val);
    }
}

XjsVal xjs_obj_get_val(XjsVm *vm, XjsVal obj, XjsVal key) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    if (val_is_arr(obj) && val_is_i32(key)) {
        int32_t idx = val_as_i32(key);
        uint32_t aid = val_as_u32(obj);
        if (idx >= 0) {
            return vm_array_element(&vm->iso, aid, (uint32_t)idx, FREE_NONE);
        }
    }
    if (val_is_typed(obj) && val_is_i32(key) && typed_elements(vm->iso.heap.typeds[val_as_u32(obj)].kind)) {
        int32_t idx = val_as_i32(key);
        return idx >= 0 ? heap_typed_get(&vm->iso.heap, val_as_u32(obj), (uint32_t)idx) : JS_UNDEFINED;
    }
    uint32_t ka = vm_property_key(&vm->iso, key, NULL);
    if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return vm_get_prop_full(&vm->iso, obj, ka, capi_scratch_base(vm));
}

bool xjs_obj_set_val(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal val) {
    if (vm == NULL) {
        return false;
    }
    if (val_is_arr(obj) && val_is_i32(key)) {
        int32_t idx = val_as_i32(key);
        if (idx >= 0) {
            return xjs_arr_set(vm, obj, (uint32_t)idx, val);
        }
    }
    if (val_is_typed(obj) && val_is_i32(key) && typed_elements(vm->iso.heap.typeds[val_as_u32(obj)].kind)) {
        int32_t idx = val_as_i32(key);
        if (idx >= 0) {
            return vm_typed_write(&vm->iso, val_as_u32(obj), (uint32_t)idx, val);
        }
        return false;
    }
    uint32_t ka = vm_property_key(&vm->iso, key, NULL);
    if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
        return false;
    }
    vm_set_prop_full(&vm->iso, obj, ka, val, capi_scratch_base(vm), false);
    return !vm->iso.heap.mem.oom;
}

XjsVal xjs_reflect_get(XjsVm *vm, XjsVal target, XjsVal key, XjsVal receiver) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    if (XJS_LIKELY(val_is_obj(target))) {
        uint32_t oid = val_as_u32(target);
        const JsObject *o = &vm->iso.heap.objs[oid];
        if (XJS_LIKELY(o->aux == NULL && o->special_kind == OBJ_KIND_NORMAL &&
                       val_is_str(key) && (val_as_u32(key) & STR_SHARED_BIT) != 0)) {
            uint32_t atom = val_as_u32(key) & ~STR_SHARED_BIT;
            int32_t slot = heap_shape_lookup(&vm->iso.heap, o->shape_id, atom);
            if (XJS_LIKELY(slot >= 0)) {
                return heap_obj_read_slot(o, (uint16_t)slot);
            }
        }
    } else if (!vm_object_like(target)) {
        vm_throw_type_error(&vm->iso, STR("Expected an object"));
        return JS_UNDEFINED;
    }
    uint32_t atom = vm_property_key(&vm->iso, key, NULL);
    if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return vm_get_prop_with_recv(&vm->iso, target, receiver, atom, capi_scratch_base(vm));
}

bool xjs_reflect_set(XjsVm *vm, XjsVal target, XjsVal key, XjsVal value, XjsVal receiver) {
    if (vm == NULL) {
        return false;
    }
    VmIsolate *iso = &vm->iso;
    if (XJS_LIKELY(val_is_obj(target))) {
        if (target == receiver && val_is_str(key) && (val_as_u32(key) & STR_SHARED_BIT) != 0) {
            uint32_t oid = val_as_u32(target);
            JsObject *o = &iso->heap.objs[oid];
            if (XJS_LIKELY(o->aux == NULL && o->special_kind == OBJ_KIND_NORMAL)) {
                uint32_t atom = val_as_u32(key) & ~STR_SHARED_BIT;
                int32_t slot = heap_shape_lookup(&iso->heap, o->shape_id, atom);
                if (XJS_LIKELY(slot >= 0)) {
                    heap_obj_write_slot(&iso->heap, o, (uint16_t)slot, value);
                    vm_sync_global_property(iso, oid, atom, value);
                    return true;
                }
            }
        }
    } else if (!vm_object_like(target)) {
        vm_throw_type_error(iso, STR("Expected an object"));
        return false;
    }
    if (target == receiver && val_is_arr(target) && val_is_i32(key) && val_as_i32(key) >= 0) {
        uint32_t aid = val_as_u32(target);
        JsArray *a = &iso->heap.arrs[aid];
        uint32_t i = val_as_u32(key);
        if (a->indexed_props == 0 && (a->fixed_length == 0 || i < a->len) &&
            (array_has(a, i) || !vm_indexed_parent(iso, aid))) {
            heap_arr_set(&iso->heap, aid, i, value);
            return !iso->heap.mem.oom;
        }
    }
    uint32_t atom = vm_property_key(iso, key, NULL);
    if (iso->has_exception || iso->heap.mem.oom) {
        return false;
    }
    return vm_reflect_set(&vm->iso, target, atom, value, receiver);
}

bool xjs_obj_has_own(XjsVm *vm, XjsVal obj, XjsVal key) {
    if (vm == NULL) {
        return false;
    }
    return vm_has_own(&vm->iso, obj, key);
}

XjsVal xjs_typed_value(XjsVm *vm, uint8_t kind, XjsVal value) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_typed_value(&vm->iso, kind, value);
}

int32_t xjs_compare_keys(XjsVm *vm, XjsVal a, XjsVal b) {
    if (vm == NULL) {
        return 0;
    }
    if (val_is_bigint(a) && val_is_bigint(b)) {
        return vm_big_compare(&vm->iso, a, b);
    }
    if (val_is_str(a) && val_is_str(b)) {
        return vm_str_compare(&vm->iso, a, b);
    }
    return 0;
}

// Methods in the optional library share the VM's fast indexed path and
// descriptor operations. Skipping a missing key is unobservable only on
// an ordinary sparse array without an indexed or exotic prototype.
uint32_t xjs_next_index(XjsVm *vm, XjsVal obj, uint32_t index, bool reverse) {
    if (vm == NULL || !val_is_arr(obj) || index == FREE_NONE) {
        return index;
    }
    uint32_t aid = val_as_u32(obj);
    JsArray *a = &vm->iso.heap.arrs[aid];
    if (a->sparse == 0 || vm_indexed_parent(&vm->iso, aid)) {
        return index;
    }
    if (!reverse) {
        return array_next_index(a, index);
    }
    uint32_t pos = array_lower_bound(a, index + 1);
    return pos == 0 ? FREE_NONE : (uint32_t)a->data[2 * pos - 1];
}

bool xjs_create_data(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal value) {
    if (vm == NULL) {
        return false;
    }
    VmIsolate *iso = &vm->iso;
    if (val_is_arr(obj) && val_is_i32(key) && val_as_i32(key) >= 0) {
        uint32_t aid = val_as_u32(obj);
        JsArray *a = &iso->heap.arrs[aid];
        if (a->indexed_props == 0 && (a->fixed_length == 0 || val_as_u32(key) < a->len)) {
            heap_arr_set(&iso->heap, aid, val_as_u32(key), value);
            return !iso->heap.mem.oom;
        }
    }
    uint32_t atom = vm_property_key(iso, key, NULL);
    if (iso->has_exception || iso->heap.mem.oom) {
        return false;
    }
    uint64_t fields[6] = {0};
    fields[0] = JS_TRUE;
    fields[1] = JS_TRUE;
    fields[2] = value;
    fields[3] = JS_TRUE;
    fields[4] = JS_UNDEFINED;
    fields[5] = JS_UNDEFINED;
    heap_pin_val(&iso->heap, value);
    vm_define_fields(iso, obj, atom, 15, fields, false);
    heap_unpin_val(&iso->heap, value);
    return !iso->has_exception && !iso->heap.mem.oom;
}

bool xjs_obj_has(XjsVm *vm, XjsVal obj, XjsVal key) {
    if (vm == NULL) {
        return false;
    }
    if (val_is_arr(obj) && val_is_i32(key) && val_as_i32(key) >= 0) {
        return vm_array_has_element(&vm->iso, val_as_u32(obj), val_as_u32(key));
    }
    uint32_t ka = vm_property_key(&vm->iso, key, NULL);
    if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
        return false;
    }
    return vm_has_property(&vm->iso, obj, ka);
}

bool xjs_obj_delete(XjsVm *vm, XjsVal obj, XjsVal key) {
    if (vm == NULL) {
        return false;
    }
    uint32_t ka = vm_property_key(&vm->iso, key, NULL);
    if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
        return false;
    }
    return vm_delete_property(&vm->iso, obj, ka);
}

bool xjs_obj_define_prop(XjsVm *vm, XjsVal obj, XjsVal key, uint8_t flags, XjsVal val, XjsVal getter,
                         XjsVal setter) {
    if (vm == NULL) {
        return false;
    }
    uint32_t oid = NO_PROTO;
    if (val_is_obj(obj)) {
        oid = val_as_u32(obj);
    } else if (val_is_class(obj)) {
        oid = vm->iso.heap.classes[val_as_u32(obj) & ~FUNC_CLASS_BIT].static_obj;
    } else if (vm_object_like(obj)) {
        oid = vm_property_object(&vm->iso, obj, true);
    }
    if (oid == NO_PROTO || oid >= vm->iso.heap.objs_len) {
        return false;
    }
    uint32_t ka = vm_property_key(&vm->iso, key, NULL);
    if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
        return false;
    }
    if (val_is_arr(obj) || val_is_typed(obj) || vm->iso.heap.objs[oid].integrity != INTEGRITY_OPEN ||
        vm_is_proxy(&vm->iso, obj) || vm->iso.heap.objs[oid].special_kind == OBJ_KIND_EXOTIC) {
        uint64_t fields[6] = {0};
        fields[0] = val_bool((flags & PROP_ENUMERABLE) != 0);
        fields[1] = val_bool((flags & PROP_CONFIGURABLE) != 0);
        fields[2] = val;
        fields[3] = val_bool((flags & PROP_WRITABLE) != 0);
        fields[4] = getter;
        fields[5] = setter;
        return vm_define_fields(&vm->iso, obj, ka, (flags & PROP_ACCESSOR) != 0 ? 51 : 15, fields, true) ==
               JS_TRUE;
    }
    // Ensure shape slot exists
    JsObject *o = &vm->iso.heap.objs[oid];
    int32_t sl = heap_shape_lookup(&vm->iso.heap, o->shape_id, ka);
    if (sl < 0) {
        ShapeSlot resolved = heap_shape_transition(&vm->iso.heap, o->shape_id, ka);
        uint32_t ns = resolved.shape;
        uint16_t nsl = resolved.slot;
        if (vm->iso.heap.mem.oom) {
            return false;
        }
        o = &vm->iso.heap.objs[oid];
        o->shape_id = ns;
        sl = (int32_t)nsl;
    }
    if ((flags & PROP_ACCESSOR) != 0) {
        heap_obj_write_slot(&vm->iso.heap, o, (uint16_t)sl, JS_UNDEFINED);
        {
            JsPropDesc *d = heap_obj_upsert_desc(&vm->iso.heap, oid, ka);
            if (d) {
                d->flags = flags & ~PROP_DELETED;
                d->getter = getter;
                d->setter = setter;
                {
                    JsObjectAux *ax = vm->iso.heap.objs[oid].aux;
                    if (ax) {
                        aux_note_accessor(ax, getter, setter);
                    }
                }
                capi_sync_global_if_needed(vm, obj, ka, JS_UNDEFINED);
            }
        }
    } else {
        heap_obj_write_slot(&vm->iso.heap, o, (uint16_t)sl, val);
        if (val_is_class(obj) && val_is_obj(val)) {
            const uint8_t *kp = NULL;
            uint32_t kl = 0;
            heap_resolve_atom(&vm->iso.heap, vm->iso.mod, ka, &kp, &kl);
            if (kl == 9 && kp != NULL && memcmp(kp, STR("prototype").ptr, 9) == 0) {
                uint32_t cid = val_as_u32(obj) & ~FUNC_CLASS_BIT;
                if (cid < vm->iso.heap.classes_len) {
                    vm->iso.heap.classes[cid].proto_obj = val_as_u32(val);
                }
            }
        }
        bool compact =
            flags == (PROP_WRITABLE | PROP_CONFIGURABLE) && heap_hide_inline(&vm->iso.heap, oid, ka, sl);
        if (!compact && (flags != PROP_DEFAULT || vm->iso.heap.objs[oid].aux != NULL ||
                         vm->iso.heap.objs[oid].hidden_slots != 0)) {
            JsPropDesc *d = heap_obj_upsert_desc(&vm->iso.heap, oid, ka);
            if (d) {
                d->flags = flags & ~PROP_DELETED;
                d->getter = JS_UNDEFINED;
                d->setter = JS_UNDEFINED;
            }
        }
        capi_sync_global_if_needed(vm, obj, ka, val);
    }
    return true;
}

bool xjs_obj_get_desc(XjsVm *vm, XjsVal obj, XjsVal key, uint8_t *out_flags, XjsVal *out_val, XjsVal *out_get,
                      XjsVal *out_set) {
    if (vm == NULL) {
        return false;
    }
    uint32_t ka = vm_property_key(&vm->iso, key, NULL);
    if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
        return false;
    }
    uint32_t oid = NO_PROTO;
    if (val_is_obj(obj)) {
        oid = val_as_u32(obj);
    } else if (val_is_promise(obj) || val_is_typed(obj)) {
        oid = vm_property_object(&vm->iso, obj, false);
    } else if (val_is_func(obj)) {
        oid = vm_function_props(&vm->iso, obj, ka, false);
    } else if (val_is_arr(obj)) {
        uint32_t aid = val_as_u32(obj);
        if (aid >= vm->iso.heap.arrs_len) {
            return false;
        }
        oid = vm->iso.heap.arrs[aid].prop_obj;
    }
    if (!val_is_arr(obj) && !val_is_typed(obj) && !val_is_str(obj) && oid >= vm->iso.heap.objs_len) {
        return false;
    }
    JsPropDesc attr = {.flags = 7};
    JsVal value = JS_UNDEFINED;
    if (!vm_read_own_descriptor(&vm->iso, obj, oid, ka, &attr, &value)) {
        return false;
    }
    {
        uint8_t *of = out_flags;
        if (of) {
            *of = attr.flags;
        }
    }
    {
        XjsVal *ov = out_val;
        if (ov) {
            *ov = value;
        }
    }
    {
        XjsVal *og = out_get;
        if (og) {
            *og = attr.getter;
        }
    }
    {
        XjsVal *os = out_set;
        if (os) {
            *os = attr.setter;
        }
    }
    return true;
}

XjsVal xjs_obj_own_keys(XjsVm *vm, XjsVal obj, uint8_t include_non_enum, uint8_t include_symbols) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    if (vm_is_proxy(&vm->iso, obj)) {
        return vm_filtered_proxy_keys(&vm->iso, obj, include_non_enum != 0, include_symbols);
    }
    uint32_t out_id = heap_new_array(&vm->iso.heap, 8);
    if (val_is_obj(obj)) {
        uint32_t oid = val_as_u32(obj);
        if (oid < vm->iso.heap.objs_len && vm->iso.heap.objs[oid].special_kind == OBJ_KIND_EXOTIC &&
            vm->iso.heap.objs[oid].native_class_id != 0) {
            uint16_t hidx = vm->iso.heap.objs[oid].native_class_id - 1;
            if (hidx < vm->iso.heap.host_class_count) {
                HostClassEntry *hc = &vm->iso.heap.host_classes[hidx];
                const HostExoticOps *ex = hc->exotic;
                JsVal ek = (ex != NULL && ex->exotic_keys_ext != NULL)
                               ? ex->exotic_keys_ext(vm->iso.host_vm, hc->opaque, obj,
                                                     include_non_enum == 0, include_symbols)
                               : (ex != NULL && ex->exotic_keys != NULL && include_symbols != 2
                                      ? ex->exotic_keys(vm->iso.host_vm, hc->opaque, obj)
                                      : JS_UNDEFINED);
                if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
                    return JS_UNDEFINED;
                }
                if (val_is_arr(ek)) {
                    uint32_t ea = val_as_u32(ek);
                    uint32_t en = vm->iso.heap.arrs[ea].len;
                    for (uint32_t ei = 0; ei < en; ei++) {
                        heap_arr_push(&vm->iso.heap, out_id, array_get(&vm->iso.heap.arrs[ea], ei));
                    }
                }
                uint32_t exp_id = heap_new_array(&vm->iso.heap, 4);
                vm_append_own_keys(&vm->iso, exp_id, oid, include_non_enum != 0, include_symbols);
                uint32_t xn = vm->iso.heap.arrs[exp_id].len;
                for (uint32_t xi = 0; xi < xn; xi++) {
                    JsVal k = array_get(&vm->iso.heap.arrs[exp_id], xi);
                    bool dup = false;
                    uint32_t cur_n = vm->iso.heap.arrs[out_id].len;
                    for (uint32_t j = 0; j < cur_n; j++) {
                        if (vm_val_equals(&vm->iso, array_get(&vm->iso.heap.arrs[out_id], j), k)) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        heap_arr_push(&vm->iso.heap, out_id, k);
                    }
                }
                return val_arr(out_id);
            }
        }
    }
    if (val_is_str(obj) || val_is_typed(obj)) {
        if (include_symbols != 2) {
            vm_index_keys(&vm->iso, out_id, obj, include_non_enum != 0);
        }
        if (val_is_typed(obj)) {
            uint32_t extra = vm_property_object(&vm->iso, obj, false);
            if (extra != NO_PROTO) {
                vm_append_own_keys(&vm->iso, out_id, extra, include_non_enum != 0, include_symbols);
            }
        }
        if (val_is_str(obj) && include_symbols != 2 && include_non_enum != 0) {
            heap_arr_push(&vm->iso.heap, out_id, val_shared_str(module_intern_cstr(&vm->mod, STR("length"))));
        }
        return val_arr(out_id);
    }
    if (val_is_arr(obj)) {
        if (include_symbols != 2) {
            vm_index_keys(&vm->iso, out_id, obj, include_non_enum != 0);
        }
        if (include_non_enum != 0 && include_symbols != 2) {
            heap_arr_push(&vm->iso.heap, out_id, val_shared_str(module_intern_cstr(&vm->mod, STR("length"))));
        }
        uint32_t extra = vm->iso.heap.arrs[val_as_u32(obj)].prop_obj;
        if (extra != NO_PROTO) {
            vm_append_own_keys(&vm->iso, out_id, extra, include_non_enum != 0, include_symbols);
        }
        return val_arr(out_id);
    }
    uint32_t oid = NO_PROTO;
    if (val_is_obj(obj)) {
        oid = val_as_u32(obj);
    } else if (val_is_promise(obj)) {
        oid = vm_property_object(&vm->iso, obj, false);
    } else if (val_is_func(obj)) {
        oid = (include_non_enum != 0 && include_symbols != 2)
                  ? vm_function_props(&vm->iso, obj, FREE_NONE, false)
                  : heap_func_prop_obj(&vm->iso.heap, obj, false, vm->iso.function_proto_obj);
    }
    if (oid == NO_PROTO || oid >= vm->iso.heap.objs_len) {
        return val_arr(out_id);
    }
    vm_append_own_keys(&vm->iso, out_id, oid, include_non_enum != 0, include_symbols);
    return val_arr(out_id);
}

void xjs_obj_seal(XjsVm *vm, XjsVal obj) {
    if (vm == NULL) {
        return;
    }
    vm_restrict_object(&vm->iso, obj, false, true);
}

bool xjs_obj_is_sealed(XjsVm *vm, XjsVal obj) {
    if (vm == NULL) {
        return false;
    }
    return vm_is_frozen(&vm->iso, obj, true);
}

void xjs_obj_freeze(XjsVm *vm, XjsVal obj) {
    if (vm == NULL) {
        return;
    }
    vm_restrict_object(&vm->iso, obj, true, false);
}

bool xjs_obj_is_frozen(XjsVm *vm, XjsVal obj) {
    if (vm == NULL) {
        return false;
    }
    return vm_is_frozen(&vm->iso, obj, false);
}

void xjs_obj_prevent_extensions(XjsVm *vm, XjsVal obj) {
    if (vm == NULL) {
        return;
    }
    if (!vm_prevent_extensions(&vm->iso, obj) && !vm->iso.has_exception) {
        vm_throw_type_error(&vm->iso, STR("Cannot prevent extensions"));
    }
}

bool xjs_reflect_prevent(XjsVm *vm, XjsVal obj) {
    if (vm == NULL) {
        return false;
    }
    return vm_prevent_extensions(&vm->iso, obj);
}

bool xjs_obj_is_extensible(XjsVm *vm, XjsVal obj) {
    if (vm == NULL) {
        return false;
    }
    return vm_is_extensible(&vm->iso, obj);
}

void xjs_obj_set_special(XjsVm *vm, XjsVal obj, uint8_t kind, XjsVal a0, XjsVal a1, XjsVal a2, double f0) {
    if (vm == NULL || !val_is_obj(obj)) {
        return;
    }
    uint32_t oid = val_as_u32(obj);
    if (oid >= vm->iso.heap.objs_len) {
        return;
    }
    vm->iso.heap.objs[oid].special_kind = kind;
    {
        JsObjectAux *ax = heap_ensure_obj_aux(&vm->iso.heap, oid);
        if (ax) {
            ax->aux_val0 = a0;
            ax->aux_val1 = a1;
            ax->aux_val2 = a2;
            ax->aux_f64 = f0;
        }
    }
}

bool xjs_obj_get_special(XjsVm *vm, XjsVal obj, uint8_t *out_kind, XjsVal *a0, XjsVal *a1, XjsVal *a2,
                         double *f0) {
    if (vm == NULL || !val_is_obj(obj)) {
        return false;
    }
    uint32_t oid = val_as_u32(obj);
    if (oid >= vm->iso.heap.objs_len) {
        return false;
    }
    {
        uint8_t *ok = out_kind;
        if (ok) {
            *ok = vm->iso.heap.objs[oid].special_kind;
        }
    }
    {
        JsObjectAux *ax = vm->iso.heap.objs[oid].aux;
        if (ax) {
            {
                XjsVal *p = a0;
                if (p) {
                    *p = ax->aux_val0;
                }
            }
            {
                XjsVal *p = a1;
                if (p) {
                    *p = ax->aux_val1;
                }
            }
            {
                XjsVal *p = a2;
                if (p) {
                    *p = ax->aux_val2;
                }
            }
            {
                double *p = f0;
                if (p) {
                    *p = ax->aux_f64;
                }
            }
            return true;
        }
    }
    return false;
}

void xjs_obj_set_native(XjsVm *vm, XjsVal obj, uint16_t class_id, void *native_ptr) {
    if (vm == NULL || !val_is_obj(obj)) {
        return;
    }
    uint32_t oid = val_as_u32(obj);
    if (oid >= vm->iso.heap.objs_len) {
        return;
    }
    if (class_id != 0) {
        vm->iso.heap.objs[oid].native_class_id = class_id;
    }
    vm->iso.heap.objs[oid].native_ptr = native_ptr;
}

uint16_t xjs_obj_get_class_id(XjsVm *vm, XjsVal obj) {
    if (vm == NULL || !val_is_obj(obj)) {
        return 0;
    }
    uint32_t oid = val_as_u32(obj);
    if (oid >= vm->iso.heap.objs_len) {
        return 0;
    }
    return vm->iso.heap.objs[oid].native_class_id;
}

XjsVal xjs_new_native_ctor(XjsVm *vm, XjsNativeFn fn_ptr, void *user_data, const char *name_opt) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    uint32_t nid = heap_register_host_native(&vm->iso.heap, fn_ptr, user_data);
    if (nid == 0xFFFFFFFFu) {
        return JS_UNDEFINED;
    }
    vm->iso.heap.host_natives[nid - HOST_NATIVE_BASE].kind = HOST_CTOR;
    uint32_t natom = name_opt != NULL
                         ? module_intern_atom(&vm->mod, (const uint8_t *)name_opt, (uint32_t)strlen(name_opt))
                         : module_intern_cstr(&vm->mod, STR(""));
    uint32_t cid = heap_new_class(&vm->iso.heap, val_native_func(nid), NO_CLASS, natom, 0);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t proto = vm->iso.heap.classes[cid].proto_obj;
    heap_define_hidden(&vm->iso.heap, proto, module_intern_cstr(&vm->mod, STR("constructor")), val_class(cid));
    return val_class(cid);
}

// Reflect.construct validates both target and newTarget without invoking
// either one. Bound functions and proxies forward the target's capability.
XjsVal xjs_apply_list(XjsVm *vm, XjsVal fn_v, XjsVal receiver, XjsVal src, bool construct) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_apply_list(&vm->iso, fn_v, receiver, src, construct);
}

XjsVal xjs_proxy_create(XjsVm *vm, XjsVal target, XjsVal handler, bool revocable) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    VmIsolate *iso = &vm->iso;
    if (!vm_object_like(target) || !vm_object_like(handler)) {
        vm_throw_type_error(iso, STR("Proxy target and handler must be objects"));
        return JS_UNDEFINED;
    }
    uint32_t oid = heap_new_object(&iso->heap);
    if (iso->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    JsVal proxy = val_obj(oid);
    iso->heap.objs[oid].special_kind = OBJ_KIND_PROXY;
    {
        JsObjectAux *ax = heap_ensure_obj_aux(&iso->heap, oid);
        if (ax) {
            ax->aux_val0 = target;
            ax->aux_val1 = handler;
            // A revoked proxy keeps its internal call/construct capabilities.
            ax->aux_val2 = val_i32(vm_is_constructor(iso, target) ? 2 : (vm_callable(iso, target) ? 1 : 0));
        }
    }
    if (!revocable || iso->heap.mem.oom) {
        return proxy;
    }
    uint32_t revoke = heap_new_object_with_proto(&iso->heap, iso->function_proto_obj);
    if (iso->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    iso->heap.objs[revoke].special_kind = OBJ_KIND_REVOKER;
    {
        JsObjectAux *ax = heap_ensure_obj_aux(&iso->heap, revoke);
        if (ax) {
            ax->aux_val0 = proxy;
        }
    }
    vm_builtin_slot(iso, revoke, module_intern_cstr(&vm->mod, STR("length")), val_i32(0), PROP_CONFIGURABLE);
    vm_builtin_slot(iso, revoke, module_intern_cstr(&vm->mod, STR("name")),
                    val_shared_str(module_intern_cstr(&vm->mod, STR(""))), PROP_CONFIGURABLE);
    uint32_t result = heap_new_object_with_proto(&iso->heap, iso->object_proto_obj);
    if (iso->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_obj_set_prop_direct(&iso->heap, result, module_intern_cstr(&vm->mod, STR("proxy")), proxy);
    heap_obj_set_prop_direct(&iso->heap, result, module_intern_cstr(&vm->mod, STR("revoke")), val_obj(revoke));
    return val_obj(result);
}

bool xjs_array_is_array(XjsVm *vm, XjsVal value) {
    if (vm == NULL) {
        return false;
    }
    return vm_is_array(&vm->iso, value);
}

bool xjs_is_callable(XjsVm *vm, XjsVal value) {
    if (vm == NULL) {
        return false;
    }
    return vm_callable(&vm->iso, value);
}

void xjs_set_script_debug(XjsVm *vm, bool lines, bool source) {
    if (vm == NULL) {
        return;
    }
    vm->debug_lines = lines || source;
    vm->debug_source = source;
}

XjsVal xjs_function_source(XjsVm *vm, XjsVal fn_val) {
    if (vm == NULL || !val_is_func(fn_val)) {
        return JS_UNDEFINED;
    }
    uint32_t idx = val_as_u32(fn_val);
    if (val_is_closure(fn_val)) {
        uint32_t id = idx & ~FUNC_CLOSURE_BIT;
        if (id >= vm->iso.heap.closures_len) {
            return JS_UNDEFINED;
        }
        idx = vm->iso.heap.closures[id].proto_idx;
    }
    SharedModule *m = &vm->mod;
    if (idx >= m->protos_len || m->protos[idx].code_off < 4) {
        return JS_UNDEFINED;
    }
    const uint32_t *meta = &module_code_for(m, idx)[m->protos[idx].code_off - 4];
    if ((meta[3] & 0x800000FFu) != 0x80000000u || (((meta[0] | meta[1]) | meta[2]) & 255) != 0) {
        return JS_UNDEFINED;
    }
    uint32_t atom = meta[0] >> 8;
    {
        XjbImage *img = module_image_at(m, idx);
        if (img) {
            if (atom >= img->atoms_len) {
                return JS_UNDEFINED;
            }
            atom = img->atoms[atom];
        }
    }
    uint32_t begin = meta[1] >> 8;
    uint32_t end = meta[2] >> 8;
    if (atom >= m->atoms_len || begin >= end || end > module_atom_len(m, atom)) {
        return JS_UNDEFINED;
    }
    return xjs_string(vm, (const char *)&m->str_pool[m->atoms[atom].off + begin], (size_t)(end - begin));
}

// Use the original built-in name without invoking an observable name getter.
XjsVal xjs_builtin_name(XjsVm *vm, XjsVal fn_v) {
    if (vm == NULL || !val_is_func(fn_v)) {
        return JS_UNDEFINED;
    }
    uint32_t raw = val_as_u32(fn_v);
    uint32_t name = FREE_NONE;
    if (val_is_class(fn_v)) {
        name = vm->iso.heap.classes[raw & ~FUNC_CLASS_BIT].name_atom;
    } else if ((raw & FUNC_NATIVE_BIT) != 0) {
        uint32_t nid = raw & ~FUNC_NATIVE_BIT;
        if (nid >= HOST_NATIVE_BASE && nid - HOST_NATIVE_BASE < vm->iso.heap.host_native_count) {
            uint16_t atom = vm->iso.heap.host_natives[nid - HOST_NATIVE_BASE].name_atom;
            if (atom != 65535) {
                name = atom;
            }
        } else {
            BuiltinEntry *entry = heap_builtin_entry(&vm->iso.heap, nid, false);
            if (entry) {
                name = entry->name_atom;
            }
        }
    }
    return name == FREE_NONE ? JS_UNDEFINED : vm_key_atom_to_val(&vm->iso, name);
}

bool xjs_is_constructor(XjsVm *vm, XjsVal value) {
    if (vm == NULL) {
        return false;
    }
    return vm_is_constructor(&vm->iso, value);
}

void xjs_class_set_proto(XjsVm *vm, XjsVal cls_val, XjsVal proto_obj) {
    if (vm == NULL || !val_is_class(cls_val)) {
        return;
    }
    uint32_t cid = val_as_u32(cls_val) & ~FUNC_CLASS_BIT;
    if (cid >= vm->iso.heap.classes_len) {
        return;
    }
    if (proto_obj == JS_UNDEFINED) {
        vm->iso.heap.classes[cid].no_prototype = 1;
        return;
    }
    if (!val_is_obj(proto_obj)) {
        return;
    }
    vm->iso.heap.classes[cid].no_prototype = 0;
    vm->iso.heap.classes[cid].proto_obj = val_as_u32(proto_obj);
    uint32_t oid = vm->iso.heap.classes[cid].static_obj;
    int32_t slot = heap_shape_lookup(&vm->iso.heap, vm->iso.heap.objs[oid].shape_id,
                                     module_intern_cstr(&vm->mod, STR("prototype")));
    if (slot >= 0) {
        heap_obj_write_slot(&vm->iso.heap, &vm->iso.heap.objs[oid], (uint16_t)slot, proto_obj);
    }
}

XjsVal xjs_class_get_proto(XjsVm *vm, XjsVal cls_val) {
    if (vm == NULL || !val_is_class(cls_val)) {
        return JS_UNDEFINED;
    }
    uint32_t cid = val_as_u32(cls_val) & ~FUNC_CLASS_BIT;
    if (cid < vm->iso.heap.classes_len) {
        return val_obj(vm->iso.heap.classes[cid].proto_obj);
    }
    return JS_UNDEFINED;
}

void xjs_set_builtin_proto(XjsVm *vm, int which, XjsVal proto_obj) {
    if (vm == NULL || !val_is_obj(proto_obj)) {
        return;
    }
    uint32_t oid = val_as_u32(proto_obj);
    switch (which) {
        case 0: {
            vm->iso.object_proto_obj = oid;
            break;
        }
        case 1: {
            vm->iso.array_proto_obj = oid;
            break;
        }
        case 2: {
            vm->iso.string_proto_obj = oid;
            break;
        }
        case 3: {
            vm->iso.number_proto_obj = oid;
            break;
        }
        case 4: {
            vm->iso.function_proto_obj = oid;
            break;
        }
        case 5: {
            vm->iso.typed_proto_obj = oid;
            break;
        }
        case 6: {
            vm->iso.regexp_proto_obj = oid;
            break;
        }
        case 7: {
            vm->iso.date_proto_obj = oid;
            break;
        }
        case 8: {
            vm->iso.promise_proto_obj = oid;
            break;
        }
        case 9: {
            vm->iso.map_proto_obj = oid;
            break;
        }
        case 10: {
            vm->iso.set_proto_obj = oid;
            break;
        }
        case 27: {
            vm->iso.boolean_proto_obj = oid;
            break;
        }
        case 28: {
            vm->iso.weakmap_proto_obj = oid;
            break;
        }
        case 29: {
            vm->iso.weakset_proto_obj = oid;
            break;
        }
        case 30: {
            vm->iso.typed_kind_protos[checked_index(TYPED_FLOAT16, 15)] = oid;
            break;
        }
        case 31: {
            vm->iso.typed_kind_protos[checked_index(TYPED_SHARED, 15)] = oid;
            break;
        }
        default: {
            if (which >= 11 && which < 24) {
                vm->iso.typed_kind_protos[checked_index((which - 11), 15)] = oid;
            } else if (which >= 24 && which <= 26) {
                vm->iso.function_kinds[checked_index((which - 24), 3)] = oid;
                if (which >= 25) {
                    uint32_t it = vm_iterator_proto(&vm->iso, (uint32_t)(which - 25));
                    vm_builtin_slot(&vm->iso, oid, module_intern_cstr(&vm->mod, STR("prototype")), val_obj(it),
                                    PROP_CONFIGURABLE);
                    vm_builtin_slot(&vm->iso, it, module_intern_cstr(&vm->mod, STR("constructor")), proto_obj,
                                    PROP_CONFIGURABLE);
                    uint32_t tag = which == 25 ? module_intern_cstr(&vm->mod, STR("Generator"))
                                               : module_intern_cstr(&vm->mod, STR("AsyncGenerator"));
                    vm_builtin_slot(&vm->iso, it, ATOM_SYM_BIT | SYM_TO_STRING_TAG, val_shared_str(tag),
                                    PROP_CONFIGURABLE);
                }
            }
        }
    }
}

XjsStatus xjs_construct(XjsVm *vm, XjsVal ctor, int argc, const XjsVal *argv_opt, XjsVal *out_opt) {
    return capi_invoke(vm, ctor, JS_UNDEFINED, argc, argv_opt, out_opt, true, JS_UNDEFINED);
}

XjsStatus xjs_construct_target(XjsVm *vm, XjsVal ctor, XjsVal new_target, int argc, const XjsVal *argv_opt,
                               XjsVal *out_opt) {
    return capi_invoke(vm, ctor, JS_UNDEFINED, argc, argv_opt, out_opt, true, new_target);
}

bool xjs_instanceof(XjsVm *vm, XjsVal obj, XjsVal ctor) {
    if (vm == NULL) {
        return false;
    }
    if (heap_is_instanceof(&vm->iso.heap, obj, ctor)) {
        return true;
    }
    // Also check `.prototype` property on ctor against obj's prototype chain!
    JsVal proto_v =
        vm_get_prop_full(&vm->iso, ctor, module_intern_cstr(&vm->mod, STR("prototype")), capi_scratch_base(vm));
    if (!val_is_obj(proto_v)) {
        return false;
    }
    uint32_t target_p = val_as_u32(proto_v);
    JsVal cur_p = xjs_get_proto(vm, obj);
    uint32_t guard = 0;
    while (val_is_obj(cur_p) && guard < 64) {
        if (val_as_u32(cur_p) == target_p) {
            return true;
        }
        cur_p = xjs_get_proto(vm, cur_p);
        guard += 1;
    }
    return false;
}

XjsVal xjs_array_from_builtin(void) {
    return val_native_func(NATIVE_ARRAY_FROM);
}

XjsVal xjs_array_is_array_builtin(void) {
    return val_native_func(NATIVE_ARRAY_IS_ARRAY);
}

XjsVal xjs_math_sqrt_builtin(void) {
    return val_native_func(NATIVE_MATH_SQRT);
}

bool xjs_iteration_poll(XjsVm *vm) {
    if (vm == NULL) {
        return false;
    }
    return vm_iteration_poll(&vm->iso);
}

XjsVal xjs_iterator_result(XjsVm *vm, XjsVal value, bool done) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_iterator_result(&vm->iso, value, done);
}

XjsVal xjs_iterator_prototype(XjsVm *vm, uint8_t kind) {
    if (vm == NULL || (kind != 4 && kind != 5 && kind != 9 && kind != 10)) {
        return JS_UNDEFINED;
    }
    uint32_t oid = vm_iterator_proto(&vm->iso, (uint32_t)kind);
    return vm->iso.heap.mem.oom ? JS_UNDEFINED : val_obj(oid);
}

XjsVal xjs_iterator_builtin(uint8_t mode) {
    if (mode <= 3) {
        return val_native_func(NATIVE_ITER_VALUES + (uint32_t)mode);
    }
    return mode < 13 ? val_native_func(NATIVE_MAP_ITER + (uint32_t)mode - 4) : JS_UNDEFINED;
}

XjsVal xjs_symbol_builtin(void) {
    return val_native_func(NATIVE_SYMBOL);
}

XjsVal xjs_to_property_key(XjsVm *vm, XjsVal key) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    uint32_t atom = vm_property_key(&vm->iso, key, NULL);
    if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return vm_key_atom_to_val(&vm->iso, atom);
}

// ObjectDefineProperties must convert every descriptor before defining
// the first property. A getter on a later entry can invalidate the list.
XjsVal xjs_define_properties(XjsVm *vm, XjsVal obj, XjsVal props) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    VmIsolate *iso = &vm->iso;
    if (!vm_object_like(obj) || props == JS_NULL || props == JS_UNDEFINED) {
        vm_throw_type_error(iso, STR("Expected a target and property descriptors"));
        return JS_UNDEFINED;
    }
    uint32_t root = iso->reg_sp;
    if (root + 32 >= iso->reg_cap) {
        iso->has_error = true;
        return JS_UNDEFINED;
    }
    VmIsolate *saved_iso = iso;
    uint32_t saved_root = root;
    JsVal *r = &iso->regs[root];
    r[0] = obj;
    r[1] = props;
    iso->reg_sp = root + 2;
    r[2] = xjs_obj_own_keys(vm, props, 1, 1);
    if (iso->has_exception || iso->heap.mem.oom || !val_is_arr(r[2])) {
        vm_restore_reg_sp(saved_iso, saved_root);
        return JS_UNDEFINED;
    }
    uint32_t keys = val_as_u32(r[2]);
    uint32_t list = heap_new_array(&iso->heap, 8);
    if (iso->heap.mem.oom) {
        vm_restore_reg_sp(saved_iso, saved_root);
        return JS_UNDEFINED;
    }
    r[3] = val_arr(list);
    iso->reg_sp = root + 4;
    for (uint32_t i = 0; i < iso->heap.arrs[keys].len; i++) {
        JsVal key = array_get(&iso->heap.arrs[keys], i);
        uint8_t flags = 0;
        bool own = xjs_obj_get_desc(vm, props, key, &flags, NULL, NULL, NULL);
        if (iso->has_exception || iso->heap.mem.oom) {
            vm_restore_reg_sp(saved_iso, saved_root);
            return JS_UNDEFINED;
        }
        if (!own || (flags & PROP_ENUMERABLE) == 0) {
            continue;
        }
        r[4] = xjs_obj_get_val(vm, props, key);
        if (iso->has_exception || iso->heap.mem.oom) {
            vm_restore_reg_sp(saved_iso, saved_root);
            return JS_UNDEFINED;
        }
        if (!vm_object_like(r[4])) {
            vm_throw_type_error(iso, STR("Expected a property descriptor"));
            vm_restore_reg_sp(saved_iso, saved_root);
            return JS_UNDEFINED;
        }
        iso->reg_sp = root + 5;
        uint32_t present = vm_descriptor_fields(iso, r[4]);
        if (iso->has_exception || iso->has_error || iso->heap.mem.oom) {
            vm_restore_reg_sp(saved_iso, saved_root);
            return JS_UNDEFINED;
        }
        heap_arr_push(&iso->heap, list, key);
        heap_arr_push(&iso->heap, list, val_i32((int32_t)present));
        for (uint32_t j = 0; j < 6; j++) {
            heap_arr_push(&iso->heap, list, r[5 + j]);
        }
        iso->reg_sp = root + 4;
        if (iso->heap.mem.oom) {
            vm_restore_reg_sp(saved_iso, saved_root);
            return JS_UNDEFINED;
        }
    }
    for (uint32_t i = 0; i < iso->heap.arrs[list].len; i += 8) {
        JsArray *data = &iso->heap.arrs[list];
        uint32_t atom = vm_val_to_key_atom(iso, array_get(data, i));
        uint32_t present = val_as_u32(array_get(data, i + 1));
        for (uint32_t j = 0; j < 6; j++) {
            r[4 + j] = array_get(data, i + 2 + j);
        }
        iso->reg_sp = root + 10;
        vm_define_fields(iso, obj, atom, present, &r[4], false);
        if (iso->has_exception || iso->heap.mem.oom) {
            vm_restore_reg_sp(saved_iso, saved_root);
            return JS_UNDEFINED;
        }
    }
    XjsVal result = obj;
    vm_restore_reg_sp(saved_iso, saved_root);
    return result;
}

XjsVal xjs_define_property(XjsVm *vm, XjsVal obj, XjsVal key, XjsVal desc, bool reflect) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_define_property(&vm->iso, obj, key, desc, reflect);
}

XjsVal xjs_new_symbol(XjsVm *vm, XjsVal desc, bool is_global) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    if (is_global && val_is_str(desc)) {
        for (uint32_t i = 0; i < vm->iso.heap.symbols_len; i++) {
            if (vm->iso.heap.symbols[i].is_global != 0 &&
                vm_val_equals(&vm->iso, vm->iso.heap.symbols[i].desc, desc)) {
                return val_symbol(i);
            }
        }
    }
    return val_symbol(heap_new_symbol(&vm->iso.heap, desc, is_global));
}

XjsVal xjs_well_known_symbol(uint32_t sym_id) {
    return val_symbol(sym_id);
}

bool xjs_is_symbol(XjsVal v) {
    return val_is_symbol(v);
}

uint32_t xjs_symbol_id(XjsVal v) {
    return val_is_symbol(v) ? val_symbol_id(v) : 0;
}

XjsVal xjs_symbol_desc(XjsVm *vm, XjsVal sym) {
    if (vm == NULL || !val_is_symbol(sym)) {
        return JS_UNDEFINED;
    }
    uint32_t id = val_symbol_id(sym);
    return id < vm->iso.heap.symbols_len ? vm->iso.heap.symbols[id].desc : JS_UNDEFINED;
}

bool xjs_arr_set(XjsVm *vm, XjsVal arr, uint32_t idx, XjsVal val) {
    if (vm == NULL || !val_is_arr(arr)) {
        return false;
    }
    if (idx == FREE_NONE || val_as_u32(arr) >= vm->iso.heap.arrs_len) {
        return false;
    }
    JsArray *a = &vm->iso.heap.arrs[val_as_u32(arr)];
    if (a->indexed_props != 0 || a->fixed_length != 0) {
        return xjs_reflect_set(vm, arr, val_u32(idx), val, arr);
    }
    heap_arr_set(&vm->iso.heap, val_as_u32(arr), idx, val);
    return !vm->iso.heap.mem.oom;
}

bool xjs_arr_set_len(XjsVm *vm, XjsVal arr, uint32_t new_len) {
    if (vm == NULL || !val_is_arr(arr)) {
        return false;
    }
    uint32_t aid = val_as_u32(arr);
    if (aid >= vm->iso.heap.arrs_len) {
        return false;
    }
    JsArray *a = &vm->iso.heap.arrs[aid];
    if (a->fixed_length != 0) {
        return false;
    }
    if (a->indexed_props != 0) {
        return vm_set_array_length(&vm->iso, aid, val_u32(new_len)) && !vm->iso.heap.mem.oom;
    }
    if (new_len <= a->len) {
        array_truncate(a, new_len);
        return true;
    }
    heap_arr_set(&vm->iso.heap, aid, new_len - 1, JS_HOLE_V);
    return !vm->iso.heap.mem.oom;
}

XjsVal xjs_typed_from_items(XjsVm *vm, uint8_t kind, XjsVal src) {
    if (vm == NULL || !typed_elements(kind)) {
        return JS_UNDEFINED;
    }
    return vm_typed_from_items(&vm->iso, kind, src, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED);
}

XjsVal xjs_typed_from(XjsVm *vm, XjsVal ctor, XjsVal src, XjsVal mapper, XjsVal recv) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_typed_from_items(&vm->iso, 0, src, ctor, mapper, recv);
}

uint32_t xjs_typed_state(XjsVm *vm, XjsVal v, uint32_t *maximum) {
    {
        uint32_t *initial = maximum;
        if (initial) {
            *initial = 0;
        }
    }
    if (vm == NULL || !val_is_typed(v)) {
        return VIEW_INVALID;
    }
    uint32_t id = val_as_u32(v);
    if (id >= vm->iso.heap.typeds_len) {
        return VIEW_INVALID;
    }
    JsTypedArray *t = &vm->iso.heap.typeds[id];
    {
        uint32_t *p = maximum;
        if (p) {
            *p = t->buf_id != FREE_NONE ? vm->iso.heap.typeds[t->buf_id].extent : t->extent;
        }
    }
    return t->flags;
}

XjsVal xjs_buffer_create(XjsVm *vm, uint8_t kind, uint32_t length, uint32_t maximum, uint32_t flags) {
    uint32_t id = heap_new_typed_array(&vm->iso.heap, kind, length);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    vm->iso.heap.typeds[id].flags = flags;
    vm->iso.heap.typeds[id].extent = maximum;
    return val_typed(id);
}

XjsVal xjs_view_tracking(XjsVm *vm, XjsVal view) {
    if (val_is_typed(view)) {
        vm->iso.heap.typeds[val_as_u32(view)].flags |= VIEW_TRACKING;
    }
    return view;
}

bool xjs_buffer_resize(XjsVm *vm, XjsVal buffer, uint32_t len) {
    uint32_t id = val_as_u32(buffer);
    if (vm->iso.heap.typeds[id].owns_data == 0) {
        vm_throw_type_error(&vm->iso, STR("Cannot resize an alias"));
        return false;
    }
    return heap_resize_buffer(&vm->iso.heap, id, len, true);
}

bool xjs_detach_array_buffer(XjsVm *vm, XjsVal v) {
    if (vm == NULL) {
        return false;
    }
    uint32_t id = val_as_u32(v);
    if (!val_is_typed(v) || id >= vm->iso.heap.typeds_len || vm->iso.heap.typeds[id].kind != TYPED_ARRAYBUF ||
        vm->iso.heap.typeds[id].owns_data == 0 || (vm->iso.heap.typeds[id].flags & BUF_IMMUTABLE) != 0) {
        vm_throw_type_error(&vm->iso, STR("Cannot detach this buffer"));
        return false;
    }
    heap_detach_buffer(&vm->iso.heap, id);
    return true;
}

// Transfer moves the allocation. No second full-size copy has to fit
// into the host's budget. Failed reallocations leave the source intact.
XjsVal xjs_buffer_transfer(XjsVm *vm, XjsVal v, uint32_t length, uint32_t maximum, uint32_t flags) {
    uint32_t src = val_as_u32(v);
    if (vm->iso.heap.typeds[src].owns_data == 0) {
        vm_throw_type_error(&vm->iso, STR("Cannot transfer an alias"));
        return JS_UNDEFINED;
    }
    uint32_t dst = heap_new_typed_array(&vm->iso.heap, TYPED_ARRAYBUF, 0);
    if (vm->iso.heap.mem.oom || !heap_resize_buffer(&vm->iso.heap, src, length, false)) {
        return JS_UNDEFINED;
    }
    JsTypedArray *out = &vm->iso.heap.typeds[dst];
    out->flags = flags;
    out->extent = maximum;
    out->len = length;
    out->byte_len = length;
    out->data = vm->iso.heap.typeds[src].data;
    vm->iso.heap.typeds[src].data = NULL;
    heap_detach_buffer(&vm->iso.heap, src);
    return val_typed(dst);
}

XjsVal xjs_new_typed_array(XjsVm *vm, uint8_t kind, uint32_t len) {
    if (vm == NULL || kind > TYPED_SHARED) {
        return JS_UNDEFINED;
    }
    uint32_t tid = heap_new_typed_array(&vm->iso.heap, kind, len);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return val_typed(tid);
}

XjsVal xjs_new_typed_view(XjsVm *vm, uint8_t kind, XjsVal backing, uint32_t byte_off, uint32_t elem_len) {
    if (vm == NULL || !val_is_typed(backing) || kind > TYPED_SHARED) {
        return JS_UNDEFINED;
    }
    uint32_t tid = heap_new_typed_view(&vm->iso.heap, kind, val_as_u32(backing), byte_off, elem_len);
    if (tid == FREE_NONE) {
        vm->iso.exception_val = vm_named_error(&vm->iso, STR("RangeError"), STR("Invalid typed array view"));
        vm->iso.has_exception = true;
        return JS_UNDEFINED;
    }
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return val_typed(tid);
}

uint8_t *xjs_typed_info(XjsVm *vm, XjsVal v, uint8_t *out_kind, uint32_t *out_len, uint32_t *out_byte_len,
                        uint32_t *out_byte_off, XjsVal *out_backing) {
    if (vm == NULL || !val_is_typed(v)) {
        return NULL;
    }
    uint32_t tid = val_as_u32(v);
    if (tid >= vm->iso.heap.typeds_len) {
        return NULL;
    }
    JsTypedArray *t = &vm->iso.heap.typeds[tid];
    {
        uint8_t *p = out_kind;
        if (p) {
            *p = t->kind;
        }
    }
    {
        uint32_t *p = out_len;
        if (p) {
            *p = t->len;
        }
    }
    {
        uint32_t *p = out_byte_len;
        if (p) {
            *p = t->byte_len;
        }
    }
    // Expose the original offset to subarray even when temporarily out of bounds.
    {
        uint32_t *p = out_byte_off;
        if (p) {
            *p = t->byte_offset;
        }
    }
    {
        XjsVal *p = out_backing;
        if (p) {
            uint32_t buffer = heap_typed_buffer(&vm->iso.heap, tid);
            *p = buffer == FREE_NONE ? JS_UNDEFINED : val_typed(buffer);
        }
    }
    return vm->iso.heap.typeds[tid].data;
}

// AddEntriesFromIterable and GroupBy use the same iterator protocol as
// for-of. Keep the partially built collection and any callback results in
// registers across property access, conversion and user code.
XjsVal xjs_collect_items(XjsVm *vm, XjsVal target, XjsVal src, XjsVal callback, bool pairs, bool group) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_collect_items(&vm->iso, target, src, callback, pairs, group);
}

void xjs_install_collection_proto(XjsVm *vm, XjsVal proto, uint8_t kind) {
    if (vm == NULL || !val_is_obj(proto) || !capi_map_kind(kind)) {
        return;
    }
    vm_install_collection_proto(&vm->iso, val_as_u32(proto), kind);
}

void xjs_keep_during_job(XjsVm *vm, XjsVal target) {
    if (vm == NULL || target == JS_UNDEFINED) {
        return;
    }
    VmIsolate *iso = &vm->iso;
    if (iso->kept_objects == NO_PROTO) {
        uint32_t id = heap_new_map_obj(&iso->heap, true);
        if (iso->heap.mem.oom) {
            return;
        }
        iso->kept_objects = id;
    }
    uint32_t mid = (uint32_t)(size_t)iso->heap.objs[iso->kept_objects].native_ptr;
    heap_map_set(&iso->heap, &vm->mod, mid, target, JS_TRUE);
}

bool xjs_can_hold_weakly(XjsVm *vm, XjsVal key) {
    if (vm == NULL) {
        return false;
    }
    return heap_can_hold_weakly(&vm->iso.heap, key);
}

static bool capi_map_kind(uint8_t kind) {
    return kind == OBJ_KIND_MAP || kind == OBJ_KIND_SET || kind == OBJ_KIND_WEAKMAP || kind == OBJ_KIND_WEAKSET;
}

static uint32_t capi_map_id(XjsVm *vm, XjsVal obj) {
    uint32_t oid = val_as_u32(obj);
    if (oid >= vm->iso.heap.objs_len || !capi_map_kind(vm->iso.heap.objs[oid].special_kind)) {
        return FREE_NONE;
    }
    return (uint32_t)(size_t)vm->iso.heap.objs[oid].native_ptr;
}

XjsVal xjs_new_map_obj(XjsVm *vm, uint8_t special_kind, XjsVal proto_obj) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    if (!capi_map_kind(special_kind)) {
        return JS_UNDEFINED;
    }
    bool is_set = special_kind == OBJ_KIND_SET || special_kind == OBJ_KIND_WEAKSET;
    uint32_t oid = heap_new_map_obj(&vm->iso.heap, is_set);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    vm->iso.heap.objs[oid].special_kind = special_kind;
    if (val_is_obj(proto_obj)) {
        vm->iso.heap.objs[oid].proto_obj = val_as_u32(proto_obj);
    } else if (proto_obj == JS_UNDEFINED) {
        uint32_t proto = special_kind == OBJ_KIND_MAP ? vm->iso.map_proto_obj : vm->iso.set_proto_obj;
        if (special_kind == OBJ_KIND_WEAKMAP) {
            proto = vm->iso.weakmap_proto_obj;
        }
        if (special_kind == OBJ_KIND_WEAKSET) {
            proto = vm->iso.weakset_proto_obj;
        }
        vm->iso.heap.objs[oid].proto_obj = proto;
    }
    return val_obj(oid);
}

XjsVal xjs_map_get(XjsVm *vm, XjsVal map_obj, XjsVal key) {
    if (vm == NULL || !val_is_obj(map_obj)) {
        return JS_UNDEFINED;
    }
    uint32_t mid = capi_map_id(vm, map_obj);
    return heap_map_get(&vm->iso.heap, &vm->mod, mid, key);
}

void xjs_map_set(XjsVm *vm, XjsVal map_obj, XjsVal key, XjsVal val) {
    if (vm == NULL || !val_is_obj(map_obj)) {
        return;
    }
    uint32_t mid = capi_map_id(vm, map_obj);
    if (mid == FREE_NONE) {
        return;
    }
    uint8_t kind = vm->iso.heap.objs[val_as_u32(map_obj)].special_kind;
    if ((kind == OBJ_KIND_WEAKMAP || kind == OBJ_KIND_WEAKSET) && !heap_can_hold_weakly(&vm->iso.heap, key)) {
        vm_throw_type_error(&vm->iso, STR("Invalid weak key"));
        return;
    }
    heap_map_set(&vm->iso.heap, &vm->mod, mid, key, val);
}

bool xjs_map_has(XjsVm *vm, XjsVal map_obj, XjsVal key) {
    if (vm == NULL || !val_is_obj(map_obj)) {
        return false;
    }
    uint32_t mid = capi_map_id(vm, map_obj);
    return heap_map_has(&vm->iso.heap, &vm->mod, mid, key);
}

bool xjs_map_delete(XjsVm *vm, XjsVal map_obj, XjsVal key) {
    if (vm == NULL || !val_is_obj(map_obj)) {
        return false;
    }
    uint32_t mid = capi_map_id(vm, map_obj);
    return heap_map_delete(&vm->iso.heap, &vm->mod, mid, key);
}

void xjs_map_clear(XjsVm *vm, XjsVal map_obj) {
    if (vm == NULL || !val_is_obj(map_obj)) {
        return;
    }
    uint32_t mid = capi_map_id(vm, map_obj);
    heap_map_clear(&vm->iso.heap, mid);
}

uint32_t xjs_map_size(XjsVm *vm, XjsVal map_obj) {
    if (vm == NULL || !val_is_obj(map_obj)) {
        return 0;
    }
    uint32_t mid = capi_map_id(vm, map_obj);
    return mid < vm->iso.heap.maps_len ? vm->iso.heap.maps[mid].size : 0;
}

XjsVal xjs_map_entries_arr(XjsVm *vm, XjsVal map_obj) {
    if (vm == NULL || !val_is_obj(map_obj)) {
        return JS_UNDEFINED;
    }
    uint32_t mid = capi_map_id(vm, map_obj);
    if (mid == FREE_NONE) {
        return JS_UNDEFINED;
    }
    uint32_t out = heap_new_array(&vm->iso.heap, 8);
    if (mid < vm->iso.heap.maps_len) {
        JsMap *mp = &vm->iso.heap.maps[mid];
        for (uint32_t i = 0; i < mp->entries_len; i++) {
            if (mp->entries[i].key != JS_HOLE_V) {
                if (mp->is_set != 0) {
                    heap_arr_push(&vm->iso.heap, out, mp->entries[i].key);
                } else {
                    uint32_t pair = heap_new_array(&vm->iso.heap, 2);
                    heap_arr_push(&vm->iso.heap, pair, mp->entries[i].key);
                    heap_arr_push(&vm->iso.heap, pair, mp->entries[i].val);
                    heap_arr_push(&vm->iso.heap, out, val_arr(pair));
                }
            }
        }
    }
    return val_arr(out);
}

bool xjs_strict_eq(XjsVm *vm, XjsVal a, XjsVal b) {
    if (vm == NULL) {
        return a == b;
    }
    return vm_val_equals(&vm->iso, a, b);
}

// Unlike the non-calling formatter xjs_to_string, these ECMAScript
// operations may invoke user code and leave a pending exception.
XjsVal xjs_coerce_string(XjsVm *vm, XjsVal v) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_coerce_string(&vm->iso, v);
}

bool xjs_to_boolean(XjsVm *vm, XjsVal value) {
    if (vm == NULL) {
        return false;
    }
    return vm_truthy(&vm->iso, value);
}

// Optional per-host scratch. A tight heap can always use libc directly.
void *xjs_date_cache(XjsVm *vm, size_t size) {
    if (vm == NULL) {
        return NULL;
    }
    if (vm->date_cache == NULL && !vm->iso.heap.mem.oom) {
        vm->date_cache = mem_zalloc(&vm->iso.heap.mem, size);
        if (vm->date_cache == NULL) {
            vm->iso.heap.mem.oom = false;
            return NULL;
        }
        vm->date_cache_size = size;
    }
    return size == vm->date_cache_size ? vm->date_cache : NULL;
}

XjsVal xjs_date_prototype(XjsVm *vm) {
    if (vm == NULL) {
        return JS_NULL;
    }
    return vm->iso.date_proto_obj == NO_PROTO ? JS_NULL : val_obj(vm->iso.date_proto_obj);
}

XjsVal xjs_to_primitive(XjsVm *vm, XjsVal value, bool default_hint) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_to_primitive(&vm->iso, value, false, default_hint);
}

XjsVal xjs_number_value(XjsVm *vm, XjsVal value) {
    if (vm == NULL) {
        return VAL_CANON_NAN;
    }
    return vm_number_value(&vm->iso, value);
}

double xjs_coerce_number(XjsVm *vm, XjsVal value) {
    if (vm == NULL) {
        return 0.0;
    }
    return vm_coerce_number(&vm->iso, value);
}

XjsVal xjs_string_trim(XjsVm *vm, XjsVal text, bool start, bool end) {
    if (vm == NULL || !val_is_str(text)) {
        return JS_UNDEFINED;
    }
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_get_str_slice(&vm->iso, text, &p, &n);
    uint32_t a = 0;
    uint32_t b = n;
    trim_numeric_string(p, &a, &b);
    if (!start) {
        if (a == n) {
            b = 0;
        }
        a = 0;
    }
    if (!end) {
        b = n;
    }
    if (a == 0 && b == n) {
        return text;
    }
    return val_local_str(heap_new_local_str(&vm->iso.heap, &p[a], b - a));
}

// URI escapes represent UTF-8 octets. Annex B escape and unescape work
// on UTF-16 units instead, including lone surrogates.
static uint32_t uri_digits(const uint8_t *p, uint32_t n, uint32_t start, uint32_t count) {
    if (start > n || n - start < count) {
        return UTF_END;
    }
    uint32_t result = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t c = (uint32_t)p[start + i];
        if (c >= 48 && c <= 57) {
            c -= 48;
        } else if ((c | 32u) >= 97 && (c | 32u) <= 102) {
            c = (c | 32u) - 87;
        } else {
            return UTF_END;
        }
        result = result << 4 | c;
    }
    return result;
}

static void uri_percent(JsonWriter *out, uint32_t unit, bool wide) {
    json_push_byte(out, 37);
    if (wide) {
        json_push_byte(out, 117);
    }
    uint32_t bits = wide ? 16 : 8;
    while (bits > 0) {
        bits -= 4;
        uint32_t d = unit >> bits & 15;
        json_push_byte(out, (uint8_t)(d + (d < 10 ? 48 : 55)));
    }
}

static bool uri_reserved(uint32_t c) {
    return c != 0 && c < 128 && strchr(";/?:@&=+$,#", (int32_t)c) != NULL;
}

static bool uri_encode(JsonWriter *out, const uint8_t *p, uint32_t n, bool component, bool legacy) {
    uint32_t i = 0;
    while (i < n && !out->mem->oom) {
        uint32_t start = i;
        uint32_t c = utf8_next(p, n, &i);
        if ((c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122) ||
            (c != 0 && c < 128 &&
             (legacy ? strchr("@*_+-./", (int32_t)c) != NULL
                     : (strchr("-_.!~*'()", (int32_t)c) != NULL || (!component && uri_reserved(c)))))) {
            json_push_byte(out, (uint8_t)c);
        } else if (legacy) {
            if (c > 65535) {
                c -= 65536;
                uri_percent(out, 0xD800u | c >> 10, true);
                uri_percent(out, 0xDC00u | (c & 1023), true);
            } else {
                uri_percent(out, c, c > 255);
            }
        } else {
            if (c >= 0xD800u && c <= 0xDFFFu) {
                return false;
            }
            for (uint32_t k = start; k < i; k++) {
                uri_percent(out, (uint32_t)p[k], false);
            }
        }
    }
    return true;
}

static bool uri_decode(JsonWriter *out, const uint8_t *p, uint32_t n, bool component, bool legacy) {
    uint32_t i = 0;
    while (i < n && !out->mem->oom) {
        uint32_t start = i;
        while (i < n && p[i] != 37) {
            i += 1;
        }
        json_push_bytes(out, &p[start], i - start);
        if (i == n) {
            break;
        }
        if (legacy) {
            bool wide = i + 1 < n && p[i + 1] == 117;
            uint32_t digits = wide ? 4 : 2;
            uint32_t c = uri_digits(p, n, i + (wide ? 2 : 1), digits);
            if (c == UTF_END) {
                json_push_byte(out, 37);
                i += 1;
                continue;
            }
            if (!json_ensure(out, 4)) {
                break;
            }
            utf8_append(out->buf, &out->len, c);
            i += wide ? 6 : 3;
            continue;
        }
        uint32_t first = uri_digits(p, n, i + 1, 2);
        if (first < 128) {
            if (!component && uri_reserved(first)) {
                json_push_bytes(out, &p[i], 3);
            } else {
                json_push_byte(out, (uint8_t)first);
            }
            i += 3;
            continue;
        }
        if (first < 0xC2u || first > 0xF4u) {
            return false;
        }
        uint32_t count = first < 0xE0u ? 2 : (first < 0xF0u ? 3 : 4);
        uint8_t bytes[4] = {0};
        bytes[0] = (uint8_t)first;
        i += 3;
        for (uint32_t j = 1; j < count; j++) {
            if (i >= n || p[i] != 37) {
                return false;
            }
            uint32_t b = uri_digits(p, n, i + 1, 2);
            if (b < 128 || b > 191) {
                return false;
            }
            bytes[checked_index(j, 4)] = (uint8_t)b;
            i += 3;
        }
        // A malformed sequence consumes only its first byte. A correctly
        // percent-encoded U+FFFD consumes all three and is a valid result.
        uint32_t pos = 0;
        uint32_t cp = utf8_next(bytes, count, &pos);
        if (pos != count || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            return false;
        }
        json_push_bytes(out, bytes, count);
    }
    return true;
}

XjsVal xjs_uri_transform(XjsVm *vm, XjsVal input, uint8_t mode) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    VmIsolate *iso = &vm->iso;
    JsVal s = vm_coerce_string(iso, input);
    if (iso->has_exception || iso->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    const uint8_t *data = NULL;
    uint32_t n = 0;
    vm_get_str_slice(iso, s, &data, &n);
    if (n == 0) {
        return s;
    }
    const uint8_t *p = data;
    bool legacy = mode >= 4;
    bool decode = mode == 2 || mode == 3 || mode == 5;
    bool component = mode == 1 || mode == 3;
    if (decode && memchr((const void *)p, 37, (size_t)n) == NULL) {
        return s;
    }
    JsonWriter out = {.replacer = JS_UNDEFINED};
    json_init(&out, &iso->heap.mem, 64);
    bool ok = decode ? uri_decode(&out, p, n, component, legacy) : uri_encode(&out, p, n, component, legacy);
    if (!ok && !iso->heap.mem.oom) {
        iso->exception_val = vm_named_error(iso, STR("URIError"), STR("Malformed URI"));
        iso->has_exception = true;
        json_release(&out);
        return JS_UNDEFINED;
    }
    if (legacy && decode && !iso->heap.mem.oom) {
        out.len = utf8_pair_surrogates(out.buf, out.len);
    }
    XjsVal result = json_finish(&out, &iso->heap);
    json_release(&out);
    return result;
}

XjsVal xjs_string_well_formed(XjsVm *vm, XjsVal text, bool replace) {
    if (vm == NULL || !val_is_str(text)) {
        return JS_UNDEFINED;
    }
    const uint8_t *p = NULL;
    uint32_t n = 0;
    uint32_t i = 0;
    vm_get_str_slice(&vm->iso, text, &p, &n);
    // Paired surrogates are already stored as a single scalar. A lone
    // surrogate and U+FFFD both occupy three bytes in the local encoding.
    JsVal out = text;
    while (i < n) {
        uint32_t cp = utf8_next(p, n, &i);
        if (cp < 0xD800u || cp > 0xDFFFu) {
            continue;
        }
        if (!replace) {
            return JS_FALSE;
        }
        if (out == text) {
            out = val_local_str(heap_new_local_str(&vm->iso.heap, p, n));
            if (vm->iso.heap.mem.oom) {
                return JS_UNDEFINED;
            }
        }
        uint32_t at = i - 3;
        utf8_append(vm->iso.heap.strs[val_as_u32(out)].data, &at, 0xFFFDu);
    }
    return replace ? out : JS_TRUE;
}

// Take ownership of a VM allocation with exactly len + 1 bytes.
XjsVal xjs_adopt_ascii(XjsVm *vm, uint8_t *bytes, uint32_t len) {
    bytes[len] = 0;
    uint32_t id = heap_adopt_local_str(&vm->iso.heap, bytes, len, len + 1);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return val_local_str(id);
}

void *xjs_stdlib_resize(void *opaque, void *ptr, size_t old_size, size_t size) {
    if (opaque == NULL) {
        return NULL;
    }
    XjsVm *vm = (XjsVm *)opaque;
    return mem_realloc_sized(&vm->iso.heap.mem, ptr, old_size, size);
}

XjsVal xjs_string_raw(XjsVm *vm, int32_t argc, const XjsVal *args) {
    if (vm == NULL || (argc > 0 && args == NULL)) {
        return JS_UNDEFINED;
    }
    VmIsolate *iso = &vm->iso;
    JsVal tpl = vm_to_object(iso, argc > 0 ? args[0] : JS_UNDEFINED);
    if (iso->has_exception || iso->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    heap_pin_val(&iso->heap, tpl);
    uint64_t saved_tpl = tpl;
    JsVal value = vm_get_prop_full(iso, tpl, vm_intern_key_bytes(iso, STR("raw").ptr, 3), iso->reg_sp + 8);
    if (iso->has_exception || iso->heap.mem.oom) {
        heap_unpin_val(&iso->heap, saved_tpl);
        return JS_UNDEFINED;
    }
    JsVal raw = vm_to_object(iso, value);
    if (iso->has_exception || iso->heap.mem.oom) {
        heap_unpin_val(&iso->heap, saved_tpl);
        return JS_UNDEFINED;
    }
    heap_pin_val(&iso->heap, raw);
    uint64_t saved_raw = raw;
    JsVal size = vm_get_prop_full(iso, raw, vm_intern_key_bytes(iso, STR("length").ptr, 6), iso->reg_sp + 8);
    if (iso->has_exception || iso->heap.mem.oom) {
        heap_unpin_val(&iso->heap, saved_raw);
        heap_unpin_val(&iso->heap, saved_tpl);
        return JS_UNDEFINED;
    }
    double length = vm_coerce_number(iso, size);
    if (iso->has_exception || iso->heap.mem.oom) {
        heap_unpin_val(&iso->heap, saved_raw);
        heap_unpin_val(&iso->heap, saved_tpl);
        return JS_UNDEFINED;
    }
    uint64_t count = !(length > 0.0) ? 0 : (length >= 9007199254740991.0 ? 9007199254740991 : (uint64_t)length);
    JsonWriter text = {.replacer = JS_UNDEFINED};
    json_init(&text, &iso->heap.mem, 64);
    for (uint64_t i = 0; i < count; i++) {
        if (!vm_iteration_poll(iso)) {
            json_release(&text);
            heap_unpin_val(&iso->heap, saved_raw);
            heap_unpin_val(&iso->heap, saved_tpl);
            return JS_UNDEFINED;
        }
        if (i > 0 && i < (uint64_t)argc) {
            JsVal sub = vm_coerce_string(iso, args[i]);
            if (iso->has_exception || iso->heap.mem.oom) {
                json_release(&text);
                heap_unpin_val(&iso->heap, saved_raw);
                heap_unpin_val(&iso->heap, saved_tpl);
                return JS_UNDEFINED;
            }
            const uint8_t *buf = NULL;
            uint32_t len = 0;
            vm_get_str_slice(iso, sub, &buf, &len);
            json_push_bytes(&text, buf, len);
            if (iso->heap.mem.oom) {
                json_release(&text);
                heap_unpin_val(&iso->heap, saved_raw);
                heap_unpin_val(&iso->heap, saved_tpl);
                return JS_UNDEFINED;
            }
        }
        JsVal part = vm_get_prop_full(iso, raw, vm_val_to_key_atom(iso, val_num((double)i)), iso->reg_sp + 8);
        if (iso->has_exception || iso->heap.mem.oom) {
            json_release(&text);
            heap_unpin_val(&iso->heap, saved_raw);
            heap_unpin_val(&iso->heap, saved_tpl);
            return JS_UNDEFINED;
        }
        JsVal s = vm_coerce_string(iso, part);
        if (iso->has_exception || iso->heap.mem.oom) {
            json_release(&text);
            heap_unpin_val(&iso->heap, saved_raw);
            heap_unpin_val(&iso->heap, saved_tpl);
            return JS_UNDEFINED;
        }
        const uint8_t *p = NULL;
        uint32_t n = 0;
        vm_get_str_slice(iso, s, &p, &n);
        json_push_bytes(&text, p, n);
        if (iso->heap.mem.oom) {
            json_release(&text);
            heap_unpin_val(&iso->heap, saved_raw);
            heap_unpin_val(&iso->heap, saved_tpl);
            return JS_UNDEFINED;
        }
    }
    text.len = utf8_pair_surrogates(text.buf, text.len);
    XjsVal result = json_finish(&text, &iso->heap);
    json_release(&text);
    heap_unpin_val(&iso->heap, saved_raw);
    heap_unpin_val(&iso->heap, saved_tpl);
    return result;
}

XjsVal xjs_string_concat(XjsVm *vm, XjsVal recv, int32_t argc, const XjsVal *args) {
    if (vm == NULL || (argc > 0 && args == NULL)) {
        return JS_UNDEFINED;
    }
    JsonWriter text = {.replacer = JS_UNDEFINED};
    json_init(&text, &vm->iso.heap.mem, 64);
    for (int32_t i = -1; i < argc; i++) {
        JsVal s = vm_coerce_string(&vm->iso, i < 0 ? recv : args[i]);
        if (vm->iso.has_exception || vm->iso.heap.mem.oom) {
            json_release(&text);
            return JS_UNDEFINED;
        }
        const uint8_t *p = NULL;
        uint32_t n = 0;
        vm_get_str_slice(&vm->iso, s, &p, &n);
        json_push_bytes(&text, p, n);
        if (vm->iso.heap.mem.oom) {
            json_release(&text);
            return JS_UNDEFINED;
        }
    }
    text.len = utf8_pair_surrogates(text.buf, text.len);
    XjsVal result = json_finish(&text, &vm->iso.heap);
    json_release(&text);
    return result;
}

XjsVal xjs_join_list(XjsVm *vm, XjsVal recv, XjsVal separator, bool locale, bool typed_only) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_join_list(&vm->iso, recv, separator, locale, typed_only);
}

XjsVal xjs_array_join(XjsVm *vm, XjsVal arr, XjsVal separator) {
    return xjs_join_list(vm, arr, separator, false, false);
}

XjsVal xjs_to_string(XjsVm *vm, XjsVal v) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_string_value(&vm->iso, v);
}

XjsVal xjs_bigint_from_bits(XjsVm *vm, uint64_t bits, bool signed_value) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return heap_big_from_bits(&vm->iso.heap, bits, signed_value);
}

uint64_t xjs_bigint_bits(XjsVm *vm, XjsVal value) {
    if (vm == NULL || !val_is_bigint(value)) {
        return 0;
    }
    return heap_big_bits(&vm->iso.heap, value);
}

XjsVal xjs_to_bigint(XjsVm *vm, XjsVal v) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_to_bigint(&vm->iso, v, false);
}

XjsVal xjs_to_number(XjsVm *vm, XjsVal v) {
    if (vm == NULL) {
        return VAL_CANON_NAN;
    }
    return vm_val_to_num(&vm->iso, v);
}

XjsVal xjs_install_regexp_driver(XjsVm *vm, void *driver) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    vm->iso.regexp_driver = driver;
    if (vm->iso.regexp_history == NULL) {
        void *storage = mem_zalloc(&vm->iso.heap.mem, sizeof(RegexHistory));
        if (storage) {
            RegexHistory *hist = (RegexHistory *)storage;
            hist->input = JS_UNDEFINED;
            hist->subject = JS_UNDEFINED;
            vm->iso.regexp_history = hist;
        } else {
            return JS_UNDEFINED;
        }
    }
    return vm_ensure_regexp(&vm->iso);
}

XjsVal xjs_regexp_static(XjsVm *vm, XjsVal receiver, uint32_t slot, XjsVal value) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    VmIsolate *iso = &vm->iso;
    if (receiver != val_class(iso->regexp_class) || iso->regexp_history == NULL || slot > 14) {
        vm_throw_type_error(iso, STR("Expected the RegExp constructor"));
        return JS_UNDEFINED;
    }
    RegexHistory *hist = iso->regexp_history;
    if (slot == 14) {
        JsVal text = vm_coerce_string(iso, value);
        if (!iso->has_exception && !iso->heap.mem.oom) {
            hist->input = text;
        }
        return JS_UNDEFINED;
    }
    JsVal text = slot == 0 ? hist->input : hist->subject;
    if (text == JS_NULL) {
        vm_throw_type_error(iso, STR("RegExp statics unavailable after a subclass match"));
        return JS_UNDEFINED;
    }
    if (text == JS_UNDEFINED) {
        return val_local_str(heap_new_local_str(&iso->heap, STR("").ptr, 0));
    }
    if (slot == 0) {
        return text;
    }
    uint32_t i = slot >= 11 ? 0 : slot;
    uint32_t start = slot == 12 ? 0 : (slot == 13 ? hist->end[0] : hist->start[checked_index(i, 11)]);
    uint32_t end =
        slot == 12 ? hist->start[0] : (slot == 13 ? vm_text_units(iso, text) : hist->end[checked_index(i, 11)]);
    if (start == UTF_END || end <= start) {
        return val_local_str(heap_new_local_str(&iso->heap, STR("").ptr, 0));
    }
    if (start == 0 && end == vm_text_units(iso, text)) {
        return text;
    }
    const uint8_t *p = NULL;
    uint32_t n = 0;
    vm_get_str_slice(iso, text, &p, &n);
    if (iso->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return vm_str_slice(iso, p, n, start, end);
}

XjsVal xjs_regexp_create(XjsVm *vm, const char *pat, size_t plen, const char *flags, size_t flen) {
    if (vm == NULL || (pat == NULL && plen != 0) || (flags == NULL && flen != 0)) {
        return JS_UNDEFINED;
    }
    JsVal p = xjs_string(vm, pat == NULL ? (const char *)STR("").ptr : pat, plen);
    JsVal f = xjs_string(vm, flags == NULL ? (const char *)STR("").ptr : flags, flen);
    if (vm->iso.heap.mem.oom) {
        return JS_UNDEFINED;
    }
    return vm_regex_create(&vm->iso, p, f);
}

XjsVal xjs_regexp_exec(XjsVm *vm, XjsVal re, XjsVal input) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_regex_exec(&vm->iso, re, input, false);
}

bool xjs_regexp_test(XjsVm *vm, XjsVal re, XjsVal input) {
    if (vm == NULL) {
        return false;
    }
    return vm_regex_exec(&vm->iso, re, input, true) == JS_TRUE;
}

XjsVal xjs_error_constructor(XjsVm *vm, const char *name) {
    if (vm == NULL || name == NULL) {
        return JS_UNDEFINED;
    }
    return vm_error_constructor(&vm->iso,
                                module_intern_atom(&vm->mod, (const uint8_t *)name, (uint32_t)strlen(name)));
}

XjsVal xjs_new_error(XjsVm *vm, int err_class_id, const char *msg) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    uint32_t cid = (err_class_id >= 0 && err_class_id <= 2) ? (uint32_t)err_class_id : CLASS_ID_ERROR;
    if (msg != NULL) {
        JsVal mv = xjs_string(vm, msg, strlen(msg));
        return vm_make_builtin_error(&vm->iso, cid, &mv, 1);
    }
    JsVal dummy = JS_UNDEFINED;
    return vm_make_builtin_error(&vm->iso, cid, &dummy, 0);
}

const char *xjs_last_error_msg(const XjsVm *vm) {
    if (vm == NULL) {
        return "";
    }
    return &vm->last_err[0];
}

XjsStatus xjs_compile_bytecode_for(XjsVm *vm, const char *src, size_t len, const char *filename, uint8_t **buf,
                                   size_t *size) {
    if (buf == NULL || size == NULL) {
        return XJS_ERR_INVALID;
    }
    *buf = NULL;
    *size = 0;
    if (src == NULL || len > 0x7FFFFFFFu) {
        return XJS_ERR_INVALID;
    }
    SharedModule m = {0};
    module_init(&m);
    module_intern_cstr(&m, STR("constructor"));
    module_intern_cstr(&m, STR("toString"));
    Compiler comp = {0};
    compiler_set_defaults(&comp);
    if (vm != NULL) {
        comp.regexp_driver = vm->iso.regexp_driver;
        comp.debug_lines = vm->debug_lines;
        comp.debug_source = vm->debug_source;
    }
    if (!compiler_compile_eval(&comp, &m, (const uint8_t *)src, (uint32_t)len)) {
        if (comp.oom || m.oom) {
            module_destroy(&m);
            return XJS_ERR_OOM;
        }
        if (vm != NULL) {
            memcpy(&vm->last_err[0], &comp.err_msg[0], 256);
        }
        module_destroy(&m);
        return XJS_ERR_SYNTAX;
    }
    if (filename != NULL) {
        m.protos[m.entry_proto].name_atom =
            module_intern_atom(&m, (const uint8_t *)filename, (uint32_t)strlen(filename));
        if (m.oom) {
            module_destroy(&m);
            return XJS_ERR_OOM;
        }
    }
    XjsStatus result = xjb_encode(&m, buf, size);
    module_destroy(&m);
    return result;
}

XjsStatus xjs_compile_bytecode(const char *src, size_t len, uint8_t **buf, size_t *size) {
    return xjs_compile_bytecode_for(NULL, src, len, NULL, buf, size);
}

void xjs_free_bytecode(uint8_t *buf) {
    if (buf != NULL) {
        free(buf);
    }
}

void xjs_free_module_meta(XjsModuleMeta *meta) {
    if (meta == NULL) {
        return;
    }
    if (meta->reqs != NULL) {
        for (uint32_t i = 0; i < meta->req_count; i++) {
            free(meta->reqs[i].specifier);
            if (meta->reqs[i].attrs != NULL) {
                for (uint32_t j = 0; j < meta->reqs[i].attr_count; j++) {
                    free(meta->reqs[i].attrs[j].key);
                    free(meta->reqs[i].attrs[j].val);
                }
                free(meta->reqs[i].attrs);
            }
        }
        free(meta->reqs);
    }
    meta->reqs = NULL;
    meta->req_count = 0;
}

typedef struct CapiModBuf {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
    bool     oom;
} CapiModBuf;

static void capi_mbuf_free(CapiModBuf *b) {
    if (b->data != NULL) {
        free(b->data);
        b->data = NULL;
    }
    b->len = 0;
    b->cap = 0;
}

static void capi_mbuf_push_bytes(CapiModBuf *b, const uint8_t *s, uint32_t n) {
    if (b->oom || n == 0) {
        return;
    }
    if (n > 0x3FFFFFFFu - b->len) {
        b->oom = true;
        return;
    }
    if (b->len + n + 1u > b->cap) {
        uint32_t ncap = b->cap == 0 ? 256u : b->cap;
        while (ncap < b->len + n + 1u) {
            ncap *= 2u;
        }
        uint8_t *np = (uint8_t *)realloc(b->data, (size_t)ncap);
        if (np == NULL) {
            b->oom = true;
            return;
        }
        b->data = np;
        b->cap = ncap;
    }
    memcpy(&b->data[b->len], s, (size_t)n);
    b->len += n;
    b->data[b->len] = 0;
}

static void capi_mbuf_push(CapiModBuf *b, StrView s) {
    capi_mbuf_push_bytes(b, s.ptr, (uint32_t)s.len);
}

static void capi_mbuf_atom(CapiModBuf *b, SharedModule *m, uint32_t atom) {
    capi_mbuf_push_bytes(b, module_atom_ptr(m, atom), module_atom_len(m, atom));
}

static void capi_mbuf_quoted(CapiModBuf *b, SharedModule *m, uint32_t atom) {
    const uint8_t *p = module_atom_ptr(m, atom);
    uint32_t len = module_atom_len(m, atom);
    capi_mbuf_push(b, STR("\""));
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (c < 32 || c == 34 || c == 92) {
            char esc[5] = {0};
            snprintf(esc, sizeof(esc), "\\x%02X", (unsigned)c);
            capi_mbuf_push_bytes(b, (const uint8_t *)esc, 4);
        } else {
            capi_mbuf_push_bytes(b, &p[i], 1);
        }
    }
    capi_mbuf_push(b, STR("\""));
}

static void capi_mbuf_u32(CapiModBuf *b, uint32_t v) {
    char num[16] = {0};
    int n = snprintf(num, sizeof(num), "%u", (unsigned)v);
    if (n > 0) {
        capi_mbuf_push_bytes(b, (const uint8_t *)num, (uint32_t)n);
    }
}

static void capi_mbuf_newlines(CapiModBuf *b, const uint8_t *src, uint32_t start, uint32_t end) {
    const uint8_t nl = '\n';
    for (uint32_t i = start; i < end; i++) {
        if (src[i] == '\n') {
            capi_mbuf_push_bytes(b, &nl, 1);
        }
    }
}

typedef struct CapiModScan {
    SharedModule  *m;
    ModuleScope    scope;
    XjsModuleMeta  meta;
    uint32_t       req_cap;
    uint32_t      *star_deps;
    uint32_t       star_count;
    uint32_t       star_cap;
    CapiModBuf     body;
    uint32_t       default_atom;
    bool           has_error;
    bool           oom;
    char           err_msg[256];
} CapiModScan;

static void capi_mscan_fail(CapiModScan *st, const char *msg) {
    if (!st->has_error) {
        st->has_error = true;
        snprintf(st->err_msg, sizeof(st->err_msg), "%s", msg);
    }
}

static char *capi_dup_atom(CapiModScan *st, uint32_t atom) {
    if (st->oom || st->m->oom) {
        st->oom = true;
        return NULL;
    }
    uint32_t len = module_atom_len(st->m, atom);
    const uint8_t *ptr = module_atom_ptr(st->m, atom);
    char *copy = (char *)malloc((size_t)len + 1u);
    if (copy == NULL) {
        st->oom = true;
        return NULL;
    }
    if (len > 0) {
        memcpy(copy, ptr, (size_t)len);
    }
    copy[len] = '\0';
    return copy;
}

static uint32_t capi_mscan_take_name(CapiModScan *st, Compiler *lx, bool local) {
    if (!local && lx->cur.kind == TK_STR) {
        uint32_t label = compiler_intern_escaped_str(lx, lx->cur.start, lx->cur.len, false, false, false);
        if (st->m->oom || lx->oom) {
            st->oom = true;
            return 0xFFFFFFFFu;
        }
        uint32_t i = 0;
        while (i < module_atom_len(st->m, label)) {
            uint32_t cp = utf8_next(module_atom_ptr(st->m, label), module_atom_len(st->m, label), &i);
            if (cp >= 0xD800u && cp <= 0xDFFFu) {
                capi_mscan_fail(st, "unpaired surrogate in export name");
                return 0xFFFFFFFFu;
            }
        }
        compiler_next_token(lx);
        return label;
    }
    if ((local && lx->cur.kind != TK_IDENT) || !compiler_is_prop_name_tok(lx->cur.kind)) {
        capi_mscan_fail(st, "expected an identifier in module declaration");
        return 0xFFFFFFFFu;
    }
    uint32_t atom = compiler_current_atom(lx);
    if (st->m->oom) {
        st->oom = true;
        return 0xFFFFFFFFu;
    }
    compiler_next_token(lx);
    return atom;
}

static void capi_mscan_bind(CapiModScan *st, bool imported, uint32_t name, uint32_t source, uint32_t dep) {
    if (st->has_error || st->oom) {
        return;
    }
    if (module_scope_find(&st->scope, name, imported) >= 0) {
        capi_mscan_fail(st, imported ? "duplicate module import" : "duplicate module export");
        return;
    }
    ModuleBinding b = {.name = name, .source = source, .dep = dep, .imported = imported};
    if (!module_scope_append(&st->scope, &b)) {
        st->oom = true;
    }
}

static uint32_t capi_mscan_specifier(CapiModScan *st, Compiler *lx) {
    if (st->has_error || st->oom) {
        return 0xFFFFFFFFu;
    }
    if (lx->cur.kind != TK_STR || lx->pos != lx->cur.start + lx->cur.len + 1) {
        capi_mscan_fail(st, "expected a string literal module specifier");
        return 0xFFFFFFFFu;
    }
    uint32_t spec_atom = compiler_intern_escaped_str(lx, lx->cur.start, lx->cur.len, false, false, false);
    if (st->m->oom || lx->oom) {
        st->oom = true;
        return 0xFFFFFFFFu;
    }
    uint32_t attr_keys[32] = {0};
    uint32_t attr_vals[32] = {0};
    uint32_t attr_count = 0;

    uint32_t end = lx->pos;
    int32_t line = lx->line;
    Token last = {.line = 1, .before = 1};
    token_copy_from(&last, &lx->cur);
    compiler_next_token(lx);
    if (lx->cur.kind == TK_WITH) {
        compiler_next_token(lx);
        if (lx->cur.kind != TK_LBRACE) {
            capi_mscan_fail(st, "expected import attribute list");
            return 0xFFFFFFFFu;
        }
        compiler_next_token(lx);
        while (!st->has_error && !st->oom && lx->cur.kind != TK_RBRACE) {
            uint32_t key = capi_mscan_take_name(st, lx, false);
            if (st->has_error || st->oom) {
                return 0xFFFFFFFFu;
            }
            if (attr_count >= 32u) {
                capi_mscan_fail(st, "too many import attributes");
                return 0xFFFFFFFFu;
            }
            for (uint32_t i = 0; i < attr_count; i++) {
                if (attr_keys[i] == key) {
                    capi_mscan_fail(st, "duplicate import attribute");
                    return 0xFFFFFFFFu;
                }
            }
            if (lx->cur.kind != TK_COLON) {
                capi_mscan_fail(st, "missing import attribute value");
                return 0xFFFFFFFFu;
            }
            compiler_next_token(lx);
            if (lx->cur.kind != TK_STR) {
                capi_mscan_fail(st, "expected string import attribute");
                return 0xFFFFFFFFu;
            }
            uint32_t val = compiler_intern_escaped_str(lx, lx->cur.start, lx->cur.len, false, false, false);
            if (st->m->oom || lx->oom) {
                st->oom = true;
                return 0xFFFFFFFFu;
            }
            attr_keys[attr_count] = key;
            attr_vals[attr_count] = val;
            attr_count += 1;
            compiler_next_token(lx);
            if (lx->cur.kind != TK_COMMA) {
                break;
            }
            compiler_next_token(lx);
        }
        if (lx->cur.kind != TK_RBRACE) {
            capi_mscan_fail(st, "expected '}' after import attributes");
            return 0xFFFFFFFFu;
        }
        end = lx->pos;
        line = lx->line;
        token_copy_from(&last, &lx->cur);
        compiler_next_token(lx);
    }
    if (lx->cur.kind != TK_SEMI && lx->cur.kind != TK_EOF && lx->cur.line == line) {
        capi_mscan_fail(st, "missing module statement separator");
        return 0xFFFFFFFFu;
    }
    lx->pos = end;
    lx->line = line;
    token_copy_from(&lx->cur, &last);
    lx->prev_can_end_expr = true;

    const char *spec_s = (const char *)module_atom_ptr(st->m, spec_atom);
    uint32_t spec_l = module_atom_len(st->m, spec_atom);
    if (memchr(spec_s, 0, (size_t)spec_l) != NULL) {
        capi_mscan_fail(st, "invalid module specifier");
        return 0xFFFFFFFFu;
    }
    for (uint32_t i = 0; i < st->meta.req_count; i++) {
        XjsModuleReq *r = &st->meta.reqs[i];
        if (r->attr_count == attr_count && strlen(r->specifier) == spec_l &&
            memcmp(r->specifier, spec_s, (size_t)spec_l) == 0) {
            bool same = true;
            for (uint32_t j = 0; j < attr_count; j++) {
                uint32_t kl = module_atom_len(st->m, attr_keys[j]);
                uint32_t vl = module_atom_len(st->m, attr_vals[j]);
                if (strlen(r->attrs[j].key) != kl || strlen(r->attrs[j].val) != vl ||
                    memcmp(r->attrs[j].key, module_atom_ptr(st->m, attr_keys[j]), (size_t)kl) != 0 ||
                    memcmp(r->attrs[j].val, module_atom_ptr(st->m, attr_vals[j]), (size_t)vl) != 0) {
                    same = false;
                    break;
                }
            }
            if (same) {
                return i;
            }
        }
    }
    if (st->meta.req_count + 1u > st->req_cap) {
        uint32_t ncap = st->req_cap == 0 ? 4u : st->req_cap * 2u;
        XjsModuleReq *nr = (XjsModuleReq *)realloc(st->meta.reqs, (size_t)ncap * sizeof(XjsModuleReq));
        if (nr == NULL) {
            st->oom = true;
            return 0xFFFFFFFFu;
        }
        st->meta.reqs = nr;
        st->req_cap = ncap;
    }
    XjsModuleReq entry = {0};
    entry.specifier = capi_dup_atom(st, spec_atom);
    if (entry.specifier == NULL) {
        return 0xFFFFFFFFu;
    }
    if (attr_count > 0) {
        entry.attrs = (XjsModuleReqAttr *)calloc(attr_count, sizeof(XjsModuleReqAttr));
        if (entry.attrs == NULL) {
            free(entry.specifier);
            st->oom = true;
            return 0xFFFFFFFFu;
        }
        entry.attr_count = attr_count;
        for (uint32_t j = 0; j < attr_count; j++) {
            entry.attrs[j].key = capi_dup_atom(st, attr_keys[j]);
            entry.attrs[j].val = capi_dup_atom(st, attr_vals[j]);
            if (st->oom) {
                for (uint32_t k = 0; k <= j; k++) {
                    free(entry.attrs[k].key);
                    free(entry.attrs[k].val);
                }
                free(entry.attrs);
                free(entry.specifier);
                return 0xFFFFFFFFu;
            }
        }
    }
    uint32_t idx = st->meta.req_count;
    st->meta.reqs[idx] = entry;
    st->meta.req_count += 1;
    return idx;
}

static uint32_t capi_mscan_list(CapiModScan *st, Compiler *lx, bool imported) {
    uint32_t first = st->scope.count;
    bool star = false;
    if (imported && lx->cur.kind == TK_STR) {
        capi_mscan_specifier(st, lx);
        return lx->pos;
    }
    bool list = true;
    if (imported && lx->cur.kind == TK_IDENT) {
        uint32_t name = capi_mscan_take_name(st, lx, true);
        capi_mscan_bind(st, true, name, st->default_atom, 0xFFFFFFFFu);
        list = lx->cur.kind == TK_COMMA;
        if (list) {
            compiler_next_token(lx);
        }
    }
    if (list && lx->cur.kind == TK_STAR) {
        compiler_next_token(lx);
        if (compiler_is_cur_kw(lx, STR("as"))) {
            compiler_next_token(lx);
            capi_mscan_bind(st, imported, capi_mscan_take_name(st, lx, imported), 0xFFFFFFFFu, 0xFFFFFFFFu);
        } else if (!imported) {
            star = true;
        } else {
            capi_mscan_fail(st, "expected 'as' after import *");
        }
    } else if (list && lx->cur.kind == TK_LBRACE) {
        bool needs_from = false;
        compiler_next_token(lx);
        while (lx->cur.kind != TK_RBRACE && !st->has_error && !st->oom) {
            bool identifier = lx->cur.kind == TK_IDENT;
            if (!identifier) {
                needs_from = true;
            }
            uint32_t source = capi_mscan_take_name(st, lx, false);
            uint32_t name = source;
            if (compiler_is_cur_kw(lx, STR("as"))) {
                compiler_next_token(lx);
                name = capi_mscan_take_name(st, lx, imported);
            } else if (imported && !identifier) {
                capi_mscan_fail(st, "expected an import alias");
            }
            capi_mscan_bind(st, imported, name, source, 0xFFFFFFFFu);
            if (lx->cur.kind != TK_COMMA) {
                break;
            }
            compiler_next_token(lx);
        }
        if (lx->cur.kind != TK_RBRACE) {
            capi_mscan_fail(st, "expected '}' in module declaration");
            return lx->pos;
        }
        uint32_t end = lx->pos;
        compiler_next_token(lx);
        if (!imported && !compiler_is_cur_kw(lx, STR("from"))) {
            if (needs_from) {
                capi_mscan_fail(st, "expected a local binding in export");
                return end;
            }
            if (lx->cur.kind != TK_SEMI && lx->cur.kind != TK_EOF && lx->cur.line == lx->cur.before) {
                capi_mscan_fail(st, "missing export statement separator");
                return end;
            }
            lx->pos = end;
            lx->cur.kind = TK_RBRACE;
            return end;
        }
    } else if (list) {
        capi_mscan_fail(st, "invalid module declaration");
        return lx->pos;
    }
    if (!compiler_is_cur_kw(lx, STR("from"))) {
        capi_mscan_fail(st, "expected 'from' in module declaration");
        return lx->pos;
    }
    compiler_next_token(lx);
    uint32_t dep = capi_mscan_specifier(st, lx);
    if (dep == 0xFFFFFFFFu) {
        return lx->pos;
    }
    if (star) {
        if (st->star_count + 1u > st->star_cap) {
            uint32_t ncap = st->star_cap == 0 ? 4u : st->star_cap * 2u;
            uint32_t *ns = (uint32_t *)realloc(st->star_deps, (size_t)ncap * sizeof(uint32_t));
            if (ns == NULL) {
                st->oom = true;
                return lx->pos;
            }
            st->star_deps = ns;
            st->star_cap = ncap;
        }
        st->star_deps[st->star_count++] = dep;
    }
    for (uint32_t i = first; i < st->scope.count; i++) {
        st->scope.bindings[i].dep = dep;
    }
    return lx->pos;
}

static bool capi_mscan_decl(CapiModScan *st, Compiler *lx, bool is_default, uint32_t *end) {
    Compiler look = {0};
    compiler_set_defaults(&look);
    look.src = lx->src;
    look.src_len = lx->src_len;
    look.mod = st->m;
    look.regexp_driver = lx->regexp_driver;
    look.line = lx->line;
    look.pos = lx->cur.start;
    compiler_next_token(&look);
    if (!is_default && (look.cur.kind == TK_VAR || look.cur.kind == TK_LET || look.cur.kind == TK_CONST)) {
        look.export_names = &st->scope;
        while (!look.has_error && !st->oom) {
            compiler_next_token(&look);
            if (look.cur.kind != TK_IDENT && look.cur.kind != TK_LBRACE && look.cur.kind != TK_LBRACK) {
                capi_mscan_fail(st, "expected an exported binding");
                return false;
            }
            compiler_prescan_pattern_idents(&look, BIND_CONST);
            if (st->m->oom || look.oom) {
                st->oom = true;
                return false;
            }
            if (look.cur.kind == TK_ASSIGN) {
                compiler_next_token(&look);
                compiler_skip_decl_init_expr(&look);
            }
            if (look.cur.kind != TK_COMMA) {
                break;
            }
        }
        if (look.oom || st->m->oom) {
            st->oom = true;
        } else if (look.has_error) {
            capi_mscan_fail(st, look.err_msg);
        }
        return false;
    }
    if (compiler_is_cur_async(&look)) {
        compiler_next_token(&look);
    }
    if (look.cur.kind == TK_FUNC || look.cur.kind == TK_CLASS) {
        compiler_next_token(&look);
        if (look.cur.kind == TK_STAR) {
            compiler_next_token(&look);
        }
        if (look.cur.kind == TK_IDENT) {
            uint32_t name = capi_mscan_take_name(st, &look, true);
            capi_mscan_bind(st, false, is_default ? st->default_atom : name, name, 0xFFFFFFFFu);
            return false;
        }
        if (is_default) {
            uint32_t vatom = module_intern_cstr(st->m, STR("@value"));
            if (st->m->oom) {
                st->oom = true;
                return false;
            }
            capi_mscan_bind(st, false, st->default_atom, vatom, 0xFFFFFFFFu);
            capi_mbuf_push_bytes(&st->body, &lx->src[lx->cur.start], look.cur.start - lx->cur.start);
            capi_mbuf_push(&st->body, STR(" @value "));
            *end = look.cur.start;
            return false;
        }
    }
    if (!is_default) {
        capi_mscan_fail(st, "expected an exported declaration");
        return false;
    }
    uint32_t vatom = module_intern_cstr(st->m, STR("@value"));
    if (st->m->oom) {
        st->oom = true;
        return false;
    }
    capi_mscan_bind(st, false, st->default_atom, vatom, 0xFFFFFFFFu);
    return true;
}

static void capi_mscan_body(CapiModScan *st, Compiler *lx, uint32_t *copied, uint32_t nesting);

static void capi_mscan_template(CapiModScan *st, Compiler *lx, uint32_t *copied, uint32_t nesting) {
    if (nesting > 64u) {
        capi_mscan_fail(st, "module template nesting limit exceeded");
        return;
    }
    while (lx->pos < lx->src_len && !st->has_error && !st->oom) {
        uint8_t c = lx->src[lx->pos];
        lx->pos += 1;
        if (c == '`') {
            lx->prev_can_end_expr = true;
            return;
        }
        if (c == '\\' && lx->pos < lx->src_len) {
            lx->pos += 1;
            continue;
        }
        if (c == '\n') {
            lx->line += 1;
        }
        if (c == '$' && lx->pos < lx->src_len && lx->src[lx->pos] == '{') {
            lx->pos += 1;
            lx->prev_can_end_expr = false;
            capi_mscan_body(st, lx, copied, nesting + 1u);
        }
    }
    if (!st->has_error && !st->oom) {
        capi_mscan_fail(st, "unterminated module template");
    }
}

static void capi_mscan_body(CapiModScan *st, Compiler *lx, uint32_t *copied, uint32_t nesting) {
    uint32_t depth = 0;
    int32_t prev = TK_SEMI;
    bool control_head = false;
    while (!st->has_error && !st->oom && !lx->has_error) {
        compiler_next_token(lx);
        if (lx->oom || st->m->oom) {
            st->oom = true;
            return;
        }
        int32_t k = lx->cur.kind;
        if (k == TK_EOF) {
            break;
        }
        if (k == TK_BACKTICK) {
            capi_mscan_template(st, lx, copied, nesting);
            prev = TK_STR;
            continue;
        }
        if (depth == 0 && k == TK_LPAREN) {
            control_head = prev == TK_IF || prev == TK_WHILE || prev == TK_FOR || prev == TK_WITH;
        }
        if (k == TK_LBRACE || k == TK_LBRACK || k == TK_LPAREN) {
            depth += 1;
        }
        if (k == TK_RBRACE || k == TK_RBRACK || k == TK_RPAREN) {
            if (depth == 0) {
                if (nesting != 0 && k == TK_RBRACE) {
                    return;
                }
                capi_mscan_fail(st, "unexpected closing delimiter in module");
                return;
            }
            depth -= 1;
        }
        bool top = depth == 0 && nesting == 0;
        if ((k != TK_IMPORT && k != TK_EXPORT) || prev == TK_DOT || prev == TK_QUEST_DOT) {
            prev = k;
            continue;
        }
        uint32_t start = lx->cur.start;
        uint32_t end = lx->pos;
        int32_t line = lx->line;
        compiler_next_token(lx);
        if (lx->oom || st->m->oom) {
            st->oom = true;
            return;
        }
        bool expr = k == TK_IMPORT && (lx->cur.kind == TK_DOT || lx->cur.kind == TK_LPAREN);
        if (!top && !expr) {
            lx->pos = end;
            lx->line = line;
            lx->prev_can_end_expr = true;
            prev = k;
            continue;
        }
        capi_mbuf_push_bytes(&st->body, &lx->src[*copied], start - *copied);
        if (st->body.oom) {
            st->oom = true;
            return;
        }
        if (expr && lx->cur.kind == TK_DOT) {
            compiler_next_token(lx);
            if (compiler_is_cur_kw(lx, STR("meta"))) {
                capi_mbuf_push(&st->body, STR("@meta"));
                capi_mbuf_newlines(&st->body, lx->src, start, lx->pos);
                *copied = lx->pos;
                lx->prev_can_end_expr = true;
                prev = TK_IDENT;
                continue;
            }
            if (!compiler_is_cur_kw(lx, STR("source")) && !compiler_is_cur_kw(lx, STR("defer"))) {
                capi_mscan_fail(st, "invalid import expression");
                return;
            }
            compiler_next_token(lx);
        }
        if (expr) {
            if (lx->cur.kind != TK_LPAREN) {
                capi_mscan_fail(st, "expected '(' in dynamic import");
                return;
            }
            *copied = start;
            lx->pos = end;
            lx->line = line;
            lx->prev_can_end_expr = false;
            prev = k;
            continue;
        }
        if (prev == TK_ELSE || prev == TK_DO || prev == TK_COLON || (prev == TK_RPAREN && control_head)) {
            capi_mscan_fail(st, "module declaration outside top level");
            return;
        }
        if (k == TK_IMPORT || lx->cur.kind == TK_LBRACE || lx->cur.kind == TK_STAR) {
            end = capi_mscan_list(st, lx, k == TK_IMPORT);
            capi_mbuf_push(&st->body, STR(";"));
            capi_mbuf_newlines(&st->body, lx->src, start, end);
        } else {
            bool is_default = lx->cur.kind == TK_DEFAULT;
            if (is_default) {
                end = lx->pos;
                line = lx->line;
                compiler_next_token(lx);
            }
            uint32_t pre_end = end;
            if (capi_mscan_decl(st, lx, is_default, &end)) {
                capi_mbuf_newlines(&st->body, lx->src, start, pre_end);
                capi_mbuf_push(&st->body, STR("const @value = "));
            } else {
                capi_mbuf_newlines(&st->body, lx->src, start, pre_end);
            }
            lx->pos = end;
            lx->line = line;
        }
        *copied = end;
        lx->prev_can_end_expr = expr;
        prev = expr ? TK_RPAREN : TK_SEMI;
    }
    if (lx->oom || st->m->oom || st->body.oom) {
        st->oom = true;
        return;
    }
    if (lx->has_error) {
        capi_mscan_fail(st, lx->err_msg);
        return;
    }
    if (depth != 0 || nesting != 0) {
        capi_mscan_fail(st, "unclosed delimiter in module");
    }
}

XjsStatus xjs_compile_module_for(XjsVm *vm, const char *src, size_t len, const char *filename,
                                 XjsModuleMeta *out_meta, uint8_t **buf, size_t *size) {
    if (buf == NULL || size == NULL) {
        return XJS_ERR_INVALID;
    }
    *buf = NULL;
    *size = 0;
    if (out_meta != NULL) {
        *out_meta = (XjsModuleMeta){0};
    }
    if (src == NULL || len > 0x3FFFFFFFu) {
        return XJS_ERR_INVALID;
    }
    SharedModule m = {0};
    module_init(&m);
    module_intern_cstr(&m, STR("constructor"));
    module_intern_cstr(&m, STR("toString"));
    if (m.oom) {
        module_destroy(&m);
        return XJS_ERR_OOM;
    }
    CapiModScan st = {.m = &m};
    module_scope_set_defaults(&st.scope);
    st.default_atom = module_intern_cstr(&m, STR("default"));
    if (m.oom) {
        module_destroy(&m);
        return XJS_ERR_OOM;
    }
    Compiler lx = {0};
    compiler_set_defaults(&lx);
    lx.src = (const uint8_t *)src;
    lx.src_len = (uint32_t)len;
    lx.mod = &m;
    if (vm != NULL) {
        lx.regexp_driver = vm->iso.regexp_driver;
    }
    uint32_t copied = 0;
    capi_mscan_body(&st, &lx, &copied, 0);
    if (!st.has_error && !st.oom) {
        capi_mbuf_push_bytes(&st.body, (const uint8_t *)&src[copied], (uint32_t)len - copied);
        if (st.body.oom) {
            st.oom = true;
        }
    }
    CapiModBuf bundled = {0};
    XjsStatus result = XJS_OK;
    if (st.oom || m.oom) {
        result = XJS_ERR_OOM;
        goto cleanup;
    }
    if (st.has_error) {
        if (vm != NULL) {
            memcpy(&vm->last_err[0], st.err_msg, 256);
        }
        result = XJS_ERR_SYNTAX;
        goto cleanup;
    }

    capi_mbuf_push(&bundled, STR("(function(@deps,@meta,@def,@star,@run,@dynamic)"));
    st.scope.brace_pos = bundled.len;
    capi_mbuf_push(&bundled, STR("{\"use strict\";"));
    for (uint32_t i = 0; i < st.scope.count; i++) {
        ModuleBinding *b = &st.scope.bindings[i];
        if (!b->imported) {
            continue;
        }
        capi_mbuf_push(&bundled, STR("const "));
        capi_mbuf_atom(&bundled, &m, b->name);
        capi_mbuf_push(&bundled, STR("=@deps;"));
    }
    for (uint32_t i = 0; i < st.scope.count; i++) {
        ModuleBinding *b = &st.scope.bindings[i];
        if (b->imported) {
            continue;
        }
        capi_mbuf_push(&bundled, STR("@def("));
        capi_mbuf_quoted(&bundled, &m, b->name);
        capi_mbuf_push(&bundled, STR(",()=>"));
        if (b->dep == 0xFFFFFFFFu) {
            capi_mbuf_atom(&bundled, &m, b->source);
        } else {
            capi_mbuf_push(&bundled, STR("@deps["));
            capi_mbuf_u32(&bundled, b->dep);
            capi_mbuf_push(&bundled, STR("]"));
            if (b->source != 0xFFFFFFFFu) {
                capi_mbuf_push(&bundled, STR("["));
                capi_mbuf_quoted(&bundled, &m, b->source);
                capi_mbuf_push(&bundled, STR("]"));
            }
        }
        capi_mbuf_push(&bundled, STR(");"));
    }
    for (uint32_t i = 0; i < st.star_count; i++) {
        capi_mbuf_push(&bundled, STR("@star("));
        capi_mbuf_u32(&bundled, st.star_deps[i]);
        capi_mbuf_push(&bundled, STR(");"));
    }
    capi_mbuf_push(&bundled, STR("const @p=@run("));
    {
        bool first_arg = true;
        for (uint32_t i = 0; i < st.scope.count; i++) {
            ModuleBinding *b = &st.scope.bindings[i];
            if (b->dep == 0xFFFFFFFFu || b->source == 0xFFFFFFFFu) {
                continue;
            }
            if (!first_arg) {
                capi_mbuf_push(&bundled, STR(","));
            }
            first_arg = false;
            capi_mbuf_u32(&bundled, b->dep);
            capi_mbuf_push(&bundled, STR(","));
            capi_mbuf_quoted(&bundled, &m, b->source);
        }
    }
    capi_mbuf_push(&bundled, STR(");if(@p!==undefined)await @p;"));
    st.scope.body_pos = bundled.len;
    if (st.body.len > 0) {
        capi_mbuf_push_bytes(&bundled, st.body.data, st.body.len);
    }
    capi_mbuf_push(&bundled, STR("\n})"));
    if (bundled.oom || m.oom) {
        result = XJS_ERR_OOM;
        goto cleanup;
    }

    {
        Compiler comp = {0};
        compiler_set_defaults(&comp);
        comp.modules = &st.scope;
        comp.module_count = 1;
        if (vm != NULL) {
            comp.regexp_driver = vm->iso.regexp_driver;
            comp.debug_lines = vm->debug_lines;
            comp.debug_source = vm->debug_source;
        }
        if (!compiler_compile_eval(&comp, &m, bundled.data, bundled.len)) {
            if (comp.oom || m.oom) {
                result = XJS_ERR_OOM;
            } else {
                if (vm != NULL) {
                    memcpy(&vm->last_err[0], &comp.err_msg[0], 256);
                }
                result = XJS_ERR_SYNTAX;
            }
            goto cleanup;
        }
        if (st.scope.proto >= m.protos_len) {
            result = XJS_ERR_SYNTAX;
            goto cleanup;
        }
        m.protos[st.scope.proto].flags |= FN_FLAG_ASYNC;
    }
    if (filename != NULL) {
        m.protos[m.entry_proto].name_atom =
            module_intern_atom(&m, (const uint8_t *)filename, (uint32_t)strlen(filename));
        if (m.oom) {
            result = XJS_ERR_OOM;
            goto cleanup;
        }
    }
    result = xjb_encode(&m, buf, size);
    if (result == XJS_OK && out_meta != NULL) {
        *out_meta = st.meta;
        st.meta = (XjsModuleMeta){0};
    }

cleanup:
    xjs_free_module_meta(&st.meta);
    free(st.scope.bindings);
    free(st.star_deps);
    capi_mbuf_free(&st.body);
    capi_mbuf_free(&bundled);
    module_destroy(&m);
    return result;
}

XjsStatus xjs_link_bytecode(XjsVm *vm, const uint8_t *buf, size_t size, uint32_t flags, XjsVal *out_fn) {
    if (vm == NULL || buf == NULL || out_fn == NULL || (flags & ~XJS_BYTECODE_ROM_DATA) != 0) {
        return XJS_ERR_INVALID;
    }
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    uint32_t prev_protos = vm->mod.protos_len;
    uint32_t entry = 0;
    XjsStatus st = xjb_link(&vm->mod, buf, size, (flags & XJS_BYTECODE_ROM_DATA) != 0, &entry);
    if (st != XJS_OK) {
        return st;
    }
    uint8_t meta_flags = (vm->compile_muted ? PROTO_META_MUTED : 0u) |
                         (vm->installing_stdlib ? PROTO_META_STDLIB : 0u);
    capi_stamp_protos_meta(&vm->mod, prev_protos, vm->mod.protos_len, meta_flags, 0u);
    vm->eval_cps_len = 0;
    vm_sync_module(&vm->iso, &vm->mod);
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    *out_fn = val_func(entry);
    return XJS_OK;
}

const uint8_t *xjs_bytecode_view(const XjsVm *vm, XjsVal fn_val, size_t *size, const char **filename) {
    if (vm == NULL || !val_is_func(fn_val)) {
        return NULL;
    }
    uint32_t idx = val_as_u32(fn_val);
    {
        XjbImage *img = module_image_at((SharedModule *)&vm->mod, idx);
        if (img) {
            if (img->entry != idx) {
                return NULL;
            }
            if (size != NULL) {
                *size = img->size;
            }
            if (filename != NULL) {
                uint32_t name = vm->mod.protos[idx].name_atom;
                *filename = (const char *)&vm->mod.str_pool[vm->mod.atoms[name].off];
            }
            return img->bytes;
        }
    }
    return NULL;
}

XjsStatus xjs_eval_compiled(XjsVm *vm, XjsVal fn_val, XjsVal *out_opt) {
    if (vm == NULL || !val_is_func(fn_val)) {
        return XJS_ERR_INVALID;
    }
    uint32_t idx = val_as_u32(fn_val);
    if (idx >= vm->mod.protos_len || vm->mod.protos[idx].upval_count != 0) {
        return XJS_ERR_INVALID;
    }
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    uint32_t saved = vm->mod.entry_proto;
    vm->mod.entry_proto = idx;
    JsVal result = vm_run(&vm->iso);
    vm->mod.entry_proto = saved;
    if (out_opt != NULL) {
        *out_opt = result;
    }
    if (vm->iso.heap.mem.oom) {
        return XJS_ERR_OOM;
    }
    if (vm->iso.has_exception) {
        return XJS_ERR_EXCEPTION;
    }
    if (vm->iso.has_error) {
        return XJS_ERR_OOM;
    }
    return XJS_OK;
}

XjsStatus xjs_load_bytecode_ex(XjsVm *vm, const uint8_t *buf, size_t size, uint32_t flags, XjsVal *out_opt) {
    XjsVal entry = JS_UNDEFINED;
    XjsStatus st = xjs_link_bytecode(vm, buf, size, flags, &entry);
    if (st != XJS_OK) {
        return st;
    }
    return xjs_eval_compiled(vm, entry, out_opt);
}

XjsStatus xjs_load_bytecode(XjsVm *vm, const uint8_t *buf, size_t size, XjsVal *out_opt) {
    return xjs_load_bytecode_ex(vm, buf, size, 0, out_opt);
}

XjsStatus xjs_compile_script(XjsVm *vm, const char *src_opt, size_t len, XjsVal *out_fn) {
    if (vm == NULL || src_opt == NULL) {
        return XJS_ERR_INVALID;
    }
    Compiler comp = {0};
    compiler_set_defaults(&comp);
    comp.regexp_driver = vm->iso.regexp_driver;
    bool ok = compiler_compile_eval(&comp, &vm->mod, (const uint8_t *)src_opt, (uint32_t)len);
    if (!ok) {
        memcpy(&vm->last_err[0], &comp.err_msg[0], 256);
        return XJS_ERR_SYNTAX;
    }
    vm_sync_module(&vm->iso, &vm->mod);
    {
        XjsVal *of = out_fn;
        if (of) {
            *of = val_func(vm->mod.entry_proto);
        }
    }
    return XJS_OK;
}

bool xjs_enqueue_callback(XjsVm *vm, XjsVal fn_val, XjsVal arg_val) {
    if (vm == NULL) {
        return false;
    }
    // Store callback in microtask queue using JOB_CALLBACK
    uint32_t rid = heap_new_reaction(&vm->iso.heap, REACT_THEN, FREE_NONE, 0, 0, fn_val, JS_UNDEFINED);
    heap_enqueue_job(&vm->iso.heap, JOB_REACTION, 0, rid, arg_val);
    return !vm->iso.heap.mem.oom;
}

bool xjs_promise_is_handled(const XjsVm *vm, XjsVal promise) {
    if (vm == NULL || !val_is_promise(promise)) {
        return false;
    }
    uint32_t pid = val_as_u32(promise);
    return pid < vm->iso.heap.promises_len && (vm->iso.heap.promises[pid].flags & PROMISE_HANDLED) != 0;
}

XjsVal xjs_promise_then(XjsVm *vm, XjsVal promise, XjsVal on_fulfilled, XjsVal on_rejected) {
    if (vm == NULL || !val_is_promise(promise)) {
        return JS_UNDEFINED;
    }
    return vm_promise_then(&vm->iso, val_as_u32(promise), on_fulfilled, on_rejected);
}

static void api_capture_atom_guard(XjsVm *vm, uint32_t oid, uint32_t atom, StdlibPropGuard *out) {
    out->slot = 0xFFFFu;
    out->desc_idx = 0xFFFFu;
    out->val = JS_UNDEFINED;
    if (oid >= vm->iso.heap.objs_len) {
        return;
    }
    JsObject *o = &vm->iso.heap.objs[oid];
    int32_t slot = heap_shape_lookup(&vm->iso.heap, o->shape_id, atom);
    if (slot < 0) {
        return;
    }
    int32_t di = heap_obj_find_desc_idx(&vm->iso.heap, oid, atom);
    if (di >= 0 && (o->aux->descs[di].flags & (PROP_DELETED | PROP_ACCESSOR)) != 0) {
        return;
    }
    out->slot = (uint16_t)slot;
    out->desc_idx = di >= 0 ? (uint16_t)di : 0xFFFFu;
    out->val = heap_obj_read_slot(o, (uint16_t)slot);
}

static void api_capture_prop_guard(XjsVm *vm, uint32_t oid, StrView name, StdlibPropGuard *out) {
    api_capture_atom_guard(vm, oid, module_intern_cstr(&vm->mod, name), out);
}

static void api_capture_species_guard(XjsVm *vm, XjsVal ctor_val, uint32_t *out_static_oid,
                                      uint32_t *out_static_shape, uint16_t *out_di, JsVal *out_getter) {
    *out_static_oid = NO_PROTO;
    *out_static_shape = NO_PROTO;
    *out_di = 0xFFFFu;
    *out_getter = JS_UNDEFINED;
    if (!val_is_class(ctor_val)) {
        return;
    }
    uint32_t cid = val_as_u32(ctor_val) & ~FUNC_CLASS_BIT;
    if (cid >= vm->iso.heap.classes_len) {
        return;
    }
    uint32_t soid = vm->iso.heap.classes[cid].static_obj;
    if (soid >= vm->iso.heap.objs_len) {
        return;
    }
    JsObject *so = &vm->iso.heap.objs[soid];
    int32_t di = heap_obj_find_desc_idx(&vm->iso.heap, soid, ATOM_SYM_BIT | SYM_SPECIES);
    if (di < 0 || di >= 0xFFFF || (so->aux->descs[di].flags & (PROP_DELETED | PROP_ACCESSOR)) != PROP_ACCESSOR) {
        return;
    }
    *out_static_oid = soid;
    *out_static_shape = so->shape_id;
    *out_di = (uint16_t)di;
    *out_getter = so->aux->descs[di].getter;
}

void xjs_seal_stdlib_fastpaths(XjsVm *vm, XjsVal arr_ctor, XjsVal prom_ctor, XjsVal prom_slow_resolve) {
    if (vm == NULL) {
        return;
    }
    VmIsolate *iso = &vm->iso;
    iso->stdlib_fast_ready = false;
    iso->stdlib_prom_slow_resolve = prom_slow_resolve;
    iso->stdlib_func_call_val = JS_UNDEFINED;
    iso->stdlib_func_apply_val = JS_UNDEFINED;
    iso->stdlib_atom_length = module_intern_cstr(&vm->mod, STR("length"));
    iso->stdlib_atom_prototype = module_intern_cstr(&vm->mod, STR("prototype"));
    iso->stdlib_atom_arguments = module_intern_cstr(&vm->mod, STR("arguments"));
    iso->stdlib_atom_caller = module_intern_cstr(&vm->mod, STR("caller"));
    iso->stdlib_atom_get = module_intern_cstr(&vm->mod, STR("get"));
    iso->stdlib_atom_set = module_intern_cstr(&vm->mod, STR("set"));
    iso->stdlib_atom_get_own_desc = module_intern_cstr(&vm->mod, STR("getOwnPropertyDescriptor"));
    iso->stdlib_atom_define_prop = module_intern_cstr(&vm->mod, STR("defineProperty"));
    iso->stdlib_atom_symbol = module_intern_cstr(&vm->mod, STR("symbol"));
    iso->stdlib_atom_bigint = module_intern_cstr(&vm->mod, STR("bigint"));
    memset(iso->stdlib_arr_bm, 0, sizeof(iso->stdlib_arr_bm));
    for (size_t i = 0; i < 24; i++) {
        iso->stdlib_arr_bm[i].val = JS_UNDEFINED;
    }
    if (iso->array_proto_obj >= iso->heap.objs_len || iso->promise_proto_obj >= iso->heap.objs_len) {
        return;
    }

    JsObject *ap = &iso->heap.objs[iso->array_proto_obj];
    iso->stdlib_arr_ctor_val = arr_ctor;
    iso->stdlib_arr_proto_shape = ap->shape_id;
    iso->stdlib_arr_proto_descs_len = ap->aux != NULL ? ap->aux->descs_len : 0u;
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("constructor"), &iso->stdlib_arr_ctor_prop);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("includes"), &iso->stdlib_arr_bm[0]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("indexOf"), &iso->stdlib_arr_bm[1]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("slice"), &iso->stdlib_arr_bm[2]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("join"), &iso->stdlib_arr_bm[7]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("pop"), &iso->stdlib_arr_bm[8]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("fill"), &iso->stdlib_arr_bm[9]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("map"), &iso->stdlib_arr_bm[10]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("filter"), &iso->stdlib_arr_bm[11]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("forEach"), &iso->stdlib_arr_bm[12]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("reduce"), &iso->stdlib_arr_bm[13]);
    api_capture_prop_guard(vm, iso->array_proto_obj, STR("push"), &iso->stdlib_arr_bm[23]);
    api_capture_species_guard(vm, arr_ctor, &iso->stdlib_arr_static_obj, &iso->stdlib_arr_static_shape,
                              &iso->stdlib_arr_species_di, &iso->stdlib_arr_species_getter);

    JsObject *pp = &iso->heap.objs[iso->promise_proto_obj];
    iso->stdlib_prom_ctor_val = prom_ctor;
    iso->stdlib_prom_proto_shape = pp->shape_id;
    iso->stdlib_prom_proto_descs_len = pp->aux != NULL ? pp->aux->descs_len : 0u;
    api_capture_prop_guard(vm, iso->promise_proto_obj, STR("constructor"), &iso->stdlib_prom_ctor_prop);
    api_capture_prop_guard(vm, iso->promise_proto_obj, STR("then"), &iso->stdlib_prom_then);
    api_capture_prop_guard(vm, iso->promise_proto_obj, STR("catch"), &iso->stdlib_prom_catch);
    api_capture_species_guard(vm, prom_ctor, &iso->stdlib_prom_static_obj, &iso->stdlib_prom_static_shape,
                              &iso->stdlib_prom_species_di, &iso->stdlib_prom_species_getter);

    iso->stdlib_obj_proto_shape =
        iso->object_proto_obj < iso->heap.objs_len ? iso->heap.objs[iso->object_proto_obj].shape_id : NO_PROTO;
    iso->stdlib_iter_base_shape =
        iso->iterator_protos[4] < iso->heap.objs_len ? iso->heap.objs[iso->iterator_protos[4]].shape_id : NO_PROTO;
    api_capture_atom_guard(vm, iso->array_proto_obj, ATOM_SYM_BIT | SYM_ITERATOR, &iso->stdlib_arr_iter_sym);

    if (iso->map_proto_obj < iso->heap.objs_len) {
        JsObject *mp = &iso->heap.objs[iso->map_proto_obj];
        iso->stdlib_map_proto_shape = mp->shape_id;
        iso->stdlib_map_proto_descs_len = mp->aux != NULL ? mp->aux->descs_len : 0u;
        api_capture_atom_guard(vm, iso->map_proto_obj, ATOM_SYM_BIT | SYM_ITERATOR, &iso->stdlib_map_iter_sym);
    } else {
        iso->stdlib_map_proto_shape = NO_PROTO;
        iso->stdlib_map_iter_sym.val = JS_UNDEFINED;
    }
    if (iso->set_proto_obj < iso->heap.objs_len) {
        JsObject *sp = &iso->heap.objs[iso->set_proto_obj];
        iso->stdlib_set_proto_shape = sp->shape_id;
        iso->stdlib_set_proto_descs_len = sp->aux != NULL ? sp->aux->descs_len : 0u;
        api_capture_atom_guard(vm, iso->set_proto_obj, ATOM_SYM_BIT | SYM_ITERATOR, &iso->stdlib_set_iter_sym);
    } else {
        iso->stdlib_set_proto_shape = NO_PROTO;
        iso->stdlib_set_iter_sym.val = JS_UNDEFINED;
    }
    if (iso->function_proto_obj < iso->heap.objs_len) {
        StdlibPropGuard cg, ag;
        api_capture_prop_guard(vm, iso->function_proto_obj, STR("call"), &cg);
        api_capture_prop_guard(vm, iso->function_proto_obj, STR("apply"), &ag);
        iso->stdlib_func_call_val = cg.val;
        iso->stdlib_func_apply_val = ag.val;
    }
    iso->stdlib_fast_ready = true;
    vm->installing_stdlib = false;
}

bool xjs_promise_fast_resolve(XjsVm *vm, XjsVal ctor, XjsVal val, XjsVal *out) {
    if (vm == NULL || out == NULL) {
        return false;
    }
    VmIsolate *iso = &vm->iso;
    if (!vm_object_like(ctor)) {
        vm_throw_type_error(iso, STR("Expected constructor"));
        *out = JS_UNDEFINED;
        return true;
    }
    if (iso->stdlib_fast_ready && ctor == iso->stdlib_prom_ctor_val) {
        if (!vm_object_like(val)) {
            uint32_t pid = heap_new_promise(&iso->heap);
            if (iso->heap.mem.oom) {
                *out = JS_UNDEFINED;
                return true;
            }
            JsPromise *p = &iso->heap.promises[pid];
            p->flags |= PROMISE_LOCKED;
            p->state = PROMISE_FULFILLED;
            p->result = val;
            *out = val_promise(pid);
            return true;
        }
        if (!val_is_promise(val)) {
            uint32_t pid = heap_new_promise(&iso->heap);
            if (iso->heap.mem.oom) {
                *out = JS_UNDEFINED;
                return true;
            }
            vm_promise_resolve_val(iso, pid, val);
            *out = val_promise(pid);
            return true;
        }
        uint32_t pid = val_as_u32(val);
        if (pid < iso->heap.promises_len && iso->heap.promises[pid].props_or_next == NO_PROTO &&
            iso->promise_proto_obj < iso->heap.objs_len) {
            const JsObject *pp = &iso->heap.objs[iso->promise_proto_obj];
            const JsObjectAux *aux = pp->aux;
            uint32_t dlen = aux != NULL ? aux->descs_len : 0u;
            const StdlibPropGuard *g = &iso->stdlib_prom_ctor_prop;
            if (pp->shape_id == iso->stdlib_prom_proto_shape && pp->proto_obj == iso->object_proto_obj &&
                dlen == iso->stdlib_prom_proto_descs_len && (aux == NULL || aux->null_proto == 0) &&
                g->val != JS_UNDEFINED &&
                (g->desc_idx == 0xFFFFu ||
                 (aux != NULL && g->desc_idx < dlen &&
                  (aux->descs[g->desc_idx].flags & (PROP_DELETED | PROP_ACCESSOR)) == 0)) &&
                heap_obj_read_slot(pp, g->slot) == g->val) {
                *out = val;
                return true;
            }
        }
    }
    if (iso->stdlib_prom_slow_resolve != JS_UNDEFINED) {
        JsVal args[2] = {ctor, val};
        *out = vm_call_value_at(iso, iso->stdlib_prom_slow_resolve, JS_UNDEFINED, args, 2, iso->reg_sp + 8,
                                JS_UNDEFINED);
        return true;
    }
    return false;
}

XjsVal xjs_promise_finally(XjsVm *vm, XjsVal promise, XjsVal on_finally) {
    if (vm == NULL || !val_is_promise(promise)) {
        return JS_UNDEFINED;
    }
    return vm_promise_finally(&vm->iso, val_as_u32(promise), on_finally);
}

XjsVal xjs_raw_json(XjsVm *vm, XjsVal value, bool check_only) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    VmIsolate *iso = &vm->iso;
    if (check_only) {
        return val_bool(val_is_obj(value) &&
                        iso->heap.objs[val_as_u32(value)].special_kind == OBJ_KIND_RAW_JSON);
    }
    JsVal text = vm_coerce_string(iso, value);
    if (iso->has_exception || iso->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    const uint8_t *p = NULL;
    uint32_t len = 0;
    vm_get_str_slice(iso, text, &p, &len);
    // A raw payload must be exactly one primitive JSON token. The JSON
    // parser validates escapes, literals and number syntax without eval.
    if (len == 0 || p[0] <= 32 || p[len - 1] <= 32 || p[0] == 123 || p[0] == 91) {
        iso->exception_val = vm_named_error(iso, STR("SyntaxError"), STR("Invalid raw JSON"));
        iso->has_exception = true;
        return JS_UNDEFINED;
    }
    vm_json_parse(iso, text, JS_UNDEFINED);
    if (iso->has_exception || iso->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    JsVal result = vm_new_with_parent(iso, JS_NULL);
    if (iso->heap.mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t oid = val_as_u32(result);
    iso->heap.objs[oid].special_kind = OBJ_KIND_RAW_JSON;
    heap_obj_set_prop_direct(&iso->heap, oid, module_intern_cstr(&vm->mod, STR("rawJSON")), text);
    vm_restrict_object(iso, result, true, false);
    return result;
}

XjsVal xjs_json_parse_val(XjsVm *vm, XjsVal str_val) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_json_parse(&vm->iso, xjs_to_string(vm, str_val), JS_UNDEFINED);
}

XjsVal xjs_json_stringify_val(XjsVm *vm, XjsVal val) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm_json_stringify(&vm->iso, val, JS_UNDEFINED, JS_UNDEFINED);
}

XjsVal xjs_get_new_target(const XjsVm *vm) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    return vm->iso.cur_new_target;
}

static void realm_save_from_iso(XjsVm *vm, XjsRealm *r) {
    VmIsolate *iso = &vm->iso;
    r->globals = iso->globals;
    r->global_flags = iso->global_flags;
    r->globals_len = iso->globals_len;
    r->globals_cap = iso->globals_cap;
    memcpy(r->descriptor_keys, iso->descriptor_keys, sizeof(r->descriptor_keys));
    r->descriptor_proto_shape = iso->descriptor_proto_shape;
    r->map_proto_obj = iso->map_proto_obj;
    r->set_proto_obj = iso->set_proto_obj;
    r->weakmap_proto_obj = iso->weakmap_proto_obj;
    r->weakset_proto_obj = iso->weakset_proto_obj;
    r->object_proto_obj = iso->object_proto_obj;
    r->array_proto_obj = iso->array_proto_obj;
    r->plain_array_shape = iso->plain_array_shape;
    r->plain_object_shape = iso->plain_object_shape;
    r->string_proto_obj = iso->string_proto_obj;
    r->number_proto_obj = iso->number_proto_obj;
    r->boolean_proto_obj = iso->boolean_proto_obj;
    r->bigint_proto_obj = iso->bigint_proto_obj;
    r->symbol_proto_obj = iso->symbol_proto_obj;
    r->function_proto_obj = iso->function_proto_obj;
    r->typed_proto_obj = iso->typed_proto_obj;
    memcpy(r->typed_kind_protos, iso->typed_kind_protos, sizeof(r->typed_kind_protos));
    r->regexp_proto_obj = iso->regexp_proto_obj;
    r->reflect_obj = iso->reflect_obj;
    memcpy(r->function_kinds, iso->function_kinds, sizeof(r->function_kinds));
    memcpy(r->iterator_protos, iso->iterator_protos, sizeof(r->iterator_protos));
    r->regexp_class = iso->regexp_class;
    r->date_proto_obj = iso->date_proto_obj;
    r->promise_proto_obj = iso->promise_proto_obj;
    r->global_obj = iso->global_obj;
    r->eval_builtin = iso->eval_builtin;
    r->strict_eval_builtin = iso->strict_eval_builtin;
    r->stdlib_fast_ready = iso->stdlib_fast_ready;
    r->stdlib_arr_ctor_val = iso->stdlib_arr_ctor_val;
    r->stdlib_arr_static_obj = iso->stdlib_arr_static_obj;
    r->stdlib_arr_proto_shape = iso->stdlib_arr_proto_shape;
    r->stdlib_arr_proto_descs_len = iso->stdlib_arr_proto_descs_len;
    r->stdlib_arr_static_shape = iso->stdlib_arr_static_shape;
    r->stdlib_arr_species_di = iso->stdlib_arr_species_di;
    r->stdlib_arr_species_getter = iso->stdlib_arr_species_getter;
    r->stdlib_arr_ctor_prop = iso->stdlib_arr_ctor_prop;
    memcpy(r->stdlib_arr_bm, iso->stdlib_arr_bm, sizeof(r->stdlib_arr_bm));
    r->stdlib_prom_ctor_val = iso->stdlib_prom_ctor_val;
    r->stdlib_prom_static_obj = iso->stdlib_prom_static_obj;
    r->stdlib_prom_proto_shape = iso->stdlib_prom_proto_shape;
    r->stdlib_prom_proto_descs_len = iso->stdlib_prom_proto_descs_len;
    r->stdlib_prom_static_shape = iso->stdlib_prom_static_shape;
    r->stdlib_prom_species_di = iso->stdlib_prom_species_di;
    r->stdlib_prom_species_getter = iso->stdlib_prom_species_getter;
    r->stdlib_prom_ctor_prop = iso->stdlib_prom_ctor_prop;
    r->stdlib_prom_then = iso->stdlib_prom_then;
    r->stdlib_prom_catch = iso->stdlib_prom_catch;
    r->stdlib_prom_slow_resolve = iso->stdlib_prom_slow_resolve;
    if (iso->heap.classes_len >= 9) {
        memcpy(r->error_classes, iso->heap.classes, 9 * sizeof(JsClass));
        r->has_error_classes = true;
    }
}

static void realm_load_into_iso(XjsVm *vm, const XjsRealm *r) {
    VmIsolate *iso = &vm->iso;
    iso->globals = r->globals;
    iso->global_flags = r->global_flags;
    iso->globals_len = r->globals_len;
    iso->globals_cap = r->globals_cap;
    memcpy(iso->descriptor_keys, r->descriptor_keys, sizeof(iso->descriptor_keys));
    iso->descriptor_proto_shape = r->descriptor_proto_shape;
    iso->map_proto_obj = r->map_proto_obj;
    iso->set_proto_obj = r->set_proto_obj;
    iso->weakmap_proto_obj = r->weakmap_proto_obj;
    iso->weakset_proto_obj = r->weakset_proto_obj;
    iso->object_proto_obj = r->object_proto_obj;
    iso->array_proto_obj = r->array_proto_obj;
    iso->plain_array_shape = r->plain_array_shape;
    iso->plain_object_shape = r->plain_object_shape;
    iso->string_proto_obj = r->string_proto_obj;
    iso->number_proto_obj = r->number_proto_obj;
    iso->boolean_proto_obj = r->boolean_proto_obj;
    iso->bigint_proto_obj = r->bigint_proto_obj;
    iso->symbol_proto_obj = r->symbol_proto_obj;
    iso->function_proto_obj = r->function_proto_obj;
    iso->typed_proto_obj = r->typed_proto_obj;
    memcpy(iso->typed_kind_protos, r->typed_kind_protos, sizeof(iso->typed_kind_protos));
    iso->regexp_proto_obj = r->regexp_proto_obj;
    iso->reflect_obj = r->reflect_obj;
    memcpy(iso->function_kinds, r->function_kinds, sizeof(iso->function_kinds));
    memcpy(iso->iterator_protos, r->iterator_protos, sizeof(iso->iterator_protos));
    iso->regexp_class = r->regexp_class;
    iso->date_proto_obj = r->date_proto_obj;
    iso->promise_proto_obj = r->promise_proto_obj;
    iso->global_obj = r->global_obj;
    iso->eval_builtin = r->eval_builtin;
    iso->strict_eval_builtin = r->strict_eval_builtin;
    iso->stdlib_fast_ready = r->stdlib_fast_ready;
    iso->stdlib_arr_ctor_val = r->stdlib_arr_ctor_val;
    iso->stdlib_arr_static_obj = r->stdlib_arr_static_obj;
    iso->stdlib_arr_proto_shape = r->stdlib_arr_proto_shape;
    iso->stdlib_arr_proto_descs_len = r->stdlib_arr_proto_descs_len;
    iso->stdlib_arr_static_shape = r->stdlib_arr_static_shape;
    iso->stdlib_arr_species_di = r->stdlib_arr_species_di;
    iso->stdlib_arr_species_getter = r->stdlib_arr_species_getter;
    iso->stdlib_arr_ctor_prop = r->stdlib_arr_ctor_prop;
    memcpy(iso->stdlib_arr_bm, r->stdlib_arr_bm, sizeof(iso->stdlib_arr_bm));
    iso->stdlib_prom_ctor_val = r->stdlib_prom_ctor_val;
    iso->stdlib_prom_static_obj = r->stdlib_prom_static_obj;
    iso->stdlib_prom_proto_shape = r->stdlib_prom_proto_shape;
    iso->stdlib_prom_proto_descs_len = r->stdlib_prom_proto_descs_len;
    iso->stdlib_prom_static_shape = r->stdlib_prom_static_shape;
    iso->stdlib_prom_species_di = r->stdlib_prom_species_di;
    iso->stdlib_prom_species_getter = r->stdlib_prom_species_getter;
    iso->stdlib_prom_ctor_prop = r->stdlib_prom_ctor_prop;
    iso->stdlib_prom_then = r->stdlib_prom_then;
    iso->stdlib_prom_catch = r->stdlib_prom_catch;
    iso->stdlib_prom_slow_resolve = r->stdlib_prom_slow_resolve;
    if (r->has_error_classes && iso->heap.classes_len >= 9) {
        memcpy(iso->heap.classes, r->error_classes, 9 * sizeof(JsClass));
    }
    vm_sync_module(iso, &vm->mod);
}

XjsRealm *xjs_realm_primary(XjsVm *vm) {
    return vm != NULL ? &vm->primary_realm : NULL;
}

void xjs_realm_activate(XjsVm *vm, XjsRealm *realm) {
    if (vm == NULL || realm == NULL || vm->active_realm == realm) {
        return;
    }
    if (vm->active_realm != NULL) {
        realm_save_from_iso(vm, vm->active_realm);
    }
    vm->active_realm = realm;
    realm_load_into_iso(vm, realm);
    if (vm->iso.ic_cache != NULL && vm->iso.ic_count > 0) {
        for (uint32_t i = 0; i < vm->iso.ic_count; i++) {
            vm->iso.ic_cache[i].shape_id = NO_PROTO;
            vm->iso.ic_cache[i].trans_from = NO_PROTO;
            vm->iso.ic_cache[i].holder_obj = NO_PROTO;
        }
    }
}

XjsRealm *xjs_realm_create(XjsVm *vm) {
    if (vm == NULL || vm->iso.heap.mem.oom) {
        return NULL;
    }
    if (vm->active_realm != NULL) {
        realm_save_from_iso(vm, vm->active_realm);
    }
    XjsRealm *r = (XjsRealm *)mem_zalloc(&vm->iso.heap.mem, sizeof(XjsRealm));
    if (r == NULL) {
        return NULL;
    }
    r->descriptor_keys[0] = FREE_NONE;
    r->descriptor_proto_shape = NO_PROTO;
    r->map_proto_obj = NO_PROTO;
    r->set_proto_obj = NO_PROTO;
    r->weakmap_proto_obj = NO_PROTO;
    r->weakset_proto_obj = NO_PROTO;
    r->object_proto_obj = NO_PROTO;
    r->array_proto_obj = NO_PROTO;
    r->plain_array_shape = NO_PROTO;
    r->plain_object_shape = NO_PROTO;
    r->string_proto_obj = NO_PROTO;
    r->number_proto_obj = NO_PROTO;
    r->boolean_proto_obj = NO_PROTO;
    r->bigint_proto_obj = NO_PROTO;
    r->symbol_proto_obj = NO_PROTO;
    r->function_proto_obj = NO_PROTO;
    r->typed_proto_obj = NO_PROTO;
    for (size_t i = 0; i < 15; i++) r->typed_kind_protos[i] = NO_PROTO;
    r->regexp_proto_obj = NO_PROTO;
    r->reflect_obj = NO_PROTO;
    for (size_t i = 0; i < 3; i++) r->function_kinds[i] = NO_PROTO;
    for (size_t i = 0; i < 11; i++) r->iterator_protos[i] = NO_PROTO;
    r->regexp_class = NO_CLASS;
    r->date_proto_obj = NO_PROTO;
    r->promise_proto_obj = NO_PROTO;
    r->eval_builtin = JS_UNDEFINED;
    r->strict_eval_builtin = JS_UNDEFINED;
    r->stdlib_prom_slow_resolve = JS_UNDEFINED;
    for (size_t i = 0; i < 24; i++) r->stdlib_arr_bm[i].val = JS_UNDEFINED;
    r->global_obj = heap_new_object(&vm->iso.heap);
    if (vm->iso.heap.mem.oom) {
        mem_free_sized(&vm->iso.heap.mem, r, sizeof(XjsRealm));
        return NULL;
    }
    if (vm->iso.heap.classes_len >= 9) {
        memcpy(r->error_classes, vm->iso.heap.classes, 9 * sizeof(JsClass));
        for (uint32_t i = 0; i < 9; i++) {
            uint32_t p = heap_new_object(&vm->iso.heap);
            uint32_t s = heap_new_object(&vm->iso.heap);
            if (vm->iso.heap.mem.oom) {
                mem_free_sized(&vm->iso.heap.mem, r, sizeof(XjsRealm));
                return NULL;
            }
            r->error_classes[i].proto_obj = p;
            r->error_classes[i].static_obj = s;
            uint32_t na = r->error_classes[i].name_atom;
            heap_define_hidden(&vm->iso.heap, p, ATOM_NAME, val_shared_str(na));
            heap_define_hidden(&vm->iso.heap, p, ATOM_MESSAGE,
                               val_shared_str(module_intern_cstr(&vm->mod, STR(""))));
            heap_define_hidden(&vm->iso.heap, p, module_intern_cstr(&vm->mod, STR("constructor")), val_class(i));
            if (i == 0) {
                uint32_t ts_atom = module_intern_cstr(&vm->mod, STR("toString"));
                JsVal ts_fn = heap_obj_get_prop_no_ic(&vm->iso.heap, vm->iso.heap.classes[0].proto_obj, ts_atom);
                if (val_is_func(ts_fn)) {
                    heap_define_hidden(&vm->iso.heap, p, ts_atom, ts_fn);
                }
            }
            vm_builtin_slot(&vm->iso, s, module_intern_cstr(&vm->mod, STR("prototype")), val_obj(p), 0);
            vm_builtin_slot(&vm->iso, s, module_intern_cstr(&vm->mod, STR("name")), val_shared_str(na),
                            PROP_CONFIGURABLE);
            vm_builtin_slot(&vm->iso, s, module_intern_cstr(&vm->mod, STR("length")),
                            val_i32((int32_t)r->error_classes[i].is_builtin_error), PROP_CONFIGURABLE);
        }
        r->has_error_classes = true;
    }
    r->next = vm->realms_head;
    vm->realms_head = r;
    return r;
}

void xjs_realm_destroy(XjsVm *vm, XjsRealm *realm) {
    if (vm == NULL || realm == NULL || realm == &vm->primary_realm) {
        return;
    }
    if (vm->active_realm == realm) {
        xjs_realm_activate(vm, &vm->primary_realm);
    }
    XjsRealm **link = &vm->realms_head;
    while (*link != NULL && *link != realm) {
        link = &(*link)->next;
    }
    if (*link == realm) {
        *link = realm->next;
    }
    if (realm->globals != NULL) {
        mem_free_sized(&vm->iso.heap.mem, realm->globals, (size_t)realm->globals_cap * (sizeof(JsVal) + 1u));
    }
    mem_free_sized(&vm->iso.heap.mem, realm, sizeof(XjsRealm));
}

void xjs_set_roots_tracer(XjsVm *vm, XjsRootsTraceFn cb, void *opaque) {
    if (vm != NULL) {
        vm->roots_trace_fn = cb;
        vm->roots_trace_opaque = opaque;
    }
}

static void api_roots_mark_tramp(void *ctx, XjsVal v) {
    if (ctx != NULL) {
        heap_gc_mark_val((IsolateHeap *)ctx, v);
    }
}

static void mark_oid_if_valid(IsolateHeap *h, uint32_t oid) {
    if (oid != NO_PROTO && oid < h->objs_len) {
        heap_gc_mark_val(h, val_obj(oid));
    }
}

XJS_LOCAL void xjs_gc_mark_realms(XjsVm *vm) {
    if (vm == NULL) {
        return;
    }
    IsolateHeap *h = &vm->iso.heap;
    if (vm->roots_trace_fn != NULL) {
        vm->roots_trace_fn(vm->roots_trace_opaque, api_roots_mark_tramp, (void *)h);
    }
    for (XjsRealm *r = vm->realms_head; r != NULL; r = r->next) {
        if (r == vm->active_realm) {
            continue;
        }
        if (r->globals != NULL && r->globals_len > 0) {
            heap_gc_mark_slots(h, r->globals, r->globals_len);
        }
        mark_oid_if_valid(h, r->global_obj);
        mark_oid_if_valid(h, r->object_proto_obj);
        mark_oid_if_valid(h, r->array_proto_obj);
        mark_oid_if_valid(h, r->string_proto_obj);
        mark_oid_if_valid(h, r->number_proto_obj);
        mark_oid_if_valid(h, r->boolean_proto_obj);
        mark_oid_if_valid(h, r->bigint_proto_obj);
        mark_oid_if_valid(h, r->symbol_proto_obj);
        mark_oid_if_valid(h, r->function_proto_obj);
        mark_oid_if_valid(h, r->typed_proto_obj);
        for (size_t i = 0; i < 15; i++) mark_oid_if_valid(h, r->typed_kind_protos[i]);
        mark_oid_if_valid(h, r->regexp_proto_obj);
        mark_oid_if_valid(h, r->reflect_obj);
        for (size_t i = 0; i < 3; i++) mark_oid_if_valid(h, r->function_kinds[i]);
        for (size_t i = 0; i < 11; i++) mark_oid_if_valid(h, r->iterator_protos[i]);
        if (r->regexp_class != NO_CLASS && r->regexp_class < h->classes_len) {
            heap_gc_mark_val(h, val_class(r->regexp_class));
        }
        mark_oid_if_valid(h, r->date_proto_obj);
        mark_oid_if_valid(h, r->promise_proto_obj);
        mark_oid_if_valid(h, r->map_proto_obj);
        mark_oid_if_valid(h, r->set_proto_obj);
        mark_oid_if_valid(h, r->weakmap_proto_obj);
        mark_oid_if_valid(h, r->weakset_proto_obj);
        heap_gc_mark_val(h, r->eval_builtin);
        heap_gc_mark_val(h, r->strict_eval_builtin);
        heap_gc_mark_val(h, r->stdlib_prom_slow_resolve);
        if (r->has_error_classes) {
            for (size_t i = 0; i < 9; i++) {
                mark_oid_if_valid(h, r->error_classes[i].proto_obj);
                mark_oid_if_valid(h, r->error_classes[i].static_obj);
                heap_gc_mark_val(h, r->error_classes[i].ctor_fn);
            }
        }
    }
}

XjsVal xjs_format_stack(XjsVm *vm, const char *header) {
    if (vm == NULL) {
        return JS_UNDEFINED;
    }
    char sbuf[512] = {0};
    int32_t pos = 0;
    const char *hdr = header != NULL ? header : "Error";
    pos += snprintf(&sbuf[checked_index(pos, 512)], (size_t)(512 - pos), "%s", hdr);
    const SharedModule *m = &vm->mod;
    int32_t d = (int32_t)vm->iso.frame_depth - 1;
    int32_t shown = 0;
    while (d >= 0 && shown < 10 && pos < 450) {
        uint32_t pidx = vm->iso.frames[checked_index((uint32_t)d, vm->iso.frame_limit)].proto_idx;
        if (pidx < m->protos_len) {
            uint32_t na = m->protos[pidx].name_atom;
            const uint8_t *fp = module_atom_ptr((SharedModule *)m, na);
            uint32_t fl = module_atom_len((SharedModule *)m, na);
            pos += snprintf(&sbuf[checked_index(pos, 512)], (size_t)(512 - pos), "\n    at %.*s (<script>)",
                            (int)(fl < 48 ? fl : 48), (const char *)fp);
        }
        d -= 1;
        shown += 1;
    }
    return val_local_str(heap_new_local_str(&vm->iso.heap, (const uint8_t *)sbuf, (uint32_t)pos));
}
#endif
