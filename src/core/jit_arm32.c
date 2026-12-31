/*
 * XJS Engine
 * src/core/jit_arm32.c    2026-12-30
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

#if defined(XJS_ARM32)
static void a32_emit_bail(A32Buf *self, uint32_t rel_pc);

// A nested native frame has no standalone VM frame. Only operations
// without user code, allocation or pointer invalidation may run here.
static uint32_t arm32_leaf(VmIsolate *iso, JsVal *R, uint32_t ins, uint32_t site) {
    uint8_t op = dec_op(ins);
    uint32_t a = (uint32_t)dec_a(ins);
    uint32_t b = (uint32_t)dec_b(ins);
    IsolateHeap *h = &iso->heap;
    if (op == OP_LEN) {
        JsVal v = R[b];
        if (ins >> 24 != 0) {
            return 0;
        }
        if (val_is_arr(v)) {
            R[a] = val_u32(h->arrs[val_as_u32(v)].len);
        } else if (val_is_str(v)) {
            R[a] = val_u32(vm_text_units(iso, v));
        } else if (val_is_typed(v) && h->typed_length_custom == 0 &&
                   typed_elements(h->typeds[val_as_u32(v)].kind)) {
            R[a] = val_u32(h->typeds[val_as_u32(v)].len);
        } else {
            return 0;
        }
        return 1;
    }
    if (op == OP_GET_PROP) {
        JsVal recv = R[b];
        if (!val_is_obj(recv) && !val_is_num(recv)) {
            return 0;
        }
        uint32_t oid = val_is_obj(recv) ? val_as_u32(recv) : iso->number_proto_obj;
        if (oid >= h->objs_len) {
            return 0;
        }
        JsObject *o = &h->objs[oid];
        if (o->special_kind != OBJ_KIND_NORMAL && o->special_kind != OBJ_KIND_BOXED_PRIMITIVE) {
            return 0;
        }
        const SharedModule *m = iso->mod;
        uint32_t atom = m->ic_atoms[site];
        if (o->aux != NULL && !vm_can_read_slot(iso, oid, atom, NULL)) {
            return 0;
        }
        IcEntry *ic = &iso->ic_cache[site];
        if (val_is_obj(recv) && o->aux == NULL && ic->holder_obj != NO_PROTO && (ic->slot_idx & 0x8000u) == 0 &&
            o->shape_id == ic->shape_id && o->proto_obj == ic->proto_guard && vm_cached_holder(iso, ic, atom)) {
            R[a] = heap_obj_read_slot(&h->objs[ic->holder_obj], ic->slot_idx);
            return 1;
        }
        if (ic->holder_obj == NO_PROTO && (o->shape_id | IC_SECOND_SHAPE) == ic->trans_from &&
            o->proto_obj == ic->trans_to) {
            R[a] = heap_obj_read_slot(o, ic->trans_slot);
            return 1;
        }
        int32_t slot = heap_shape_lookup(h, o->shape_id, atom);
        if (slot < 0) {
            return 0;
        }
        R[a] = heap_obj_read_slot(o, (uint16_t)slot);
        return 1;
    }
    uint32_t argc = op == OP_CALL ? b : ins >> 24;
    JsVal f = R[a];
    if (!val_is_func(f) || (val_as_u32(f) & FUNC_NATIVE_BIT) == 0 || (argc != 1 && argc != 2) ||
        !val_is_num(R[a + 1]) || (argc == 2 && !val_is_num(R[a + 2]))) {
        return 0;
    }
    uint32_t nid = val_as_u32(f) & ~FUNC_NATIVE_BIT;
    if (nid == NATIVE_MATH_SQRT) {
        R[a] = val_f64(sqrt(val_as_f64(R[a + 1])));
        return 1;
    }
    if (nid < HOST_NATIVE_BASE || nid - HOST_NATIVE_BASE >= h->host_native_count) {
        return 0;
    }
    HostNativeEntry *native = &h->host_natives[nid - HOST_NATIVE_BASE];
    if (native->kind != HOST_MATH) {
        return 0;
    }
    {
        XjsNativeFn cb = native->fn_ptr;
        if (cb) {
            R[a] = cb(iso->host_vm, native->user_data, op == OP_CALL ? JS_UNDEFINED : R[b], (int32_t)argc,
                      &R[a + 1]);
            return 1;
        }
    }
    return 0;
}

// Only the outer VM loop has a published register window. Keep this and
// the current closure alive through native callbacks and nested eval. A true
// result consumes the instruction even when the host raises an exception.
static bool arm32_host_step(VmIsolate *iso, JsVal *R, uint32_t proto, uint32_t ins, uint32_t closure,
                            JsVal receiver) {
    uint8_t op = dec_op(ins);
    uint32_t a = (uint32_t)dec_a(ins);
    uint32_t b = (uint32_t)dec_b(ins);
    uint32_t c = ins >> 24;
    if (op == OP_ADD) {
        JsVal x = R[b];
        JsVal y = R[c];
        if (!((val_is_str(x) && (val_is_str(y) || val_is_num(y))) || (val_is_num(x) && val_is_str(y)))) {
            return false;
        }
        R[a] = vm_concat_strings(iso, x, y);
        return true;
    }
    if (op != OP_GET_PROP && op != OP_SET_PROP && op != OP_CALL && op != OP_CALL_METHOD) {
        return false;
    }
    uint32_t root = iso->reg_sp;
    if (root + 272 >= iso->reg_cap) {
        return false;
    }
    iso->regs[root] = receiver;
    iso->regs[root + 1] = closure == NO_CLOSURE ? JS_UNDEFINED : val_closure(closure);
    iso->reg_sp = root + 2;
    VmIsolate *saved_iso = iso;
    uint32_t saved_root = root;
    if (op == OP_CALL || op == OP_CALL_METHOD) {
        JsVal f = R[a];
        uint32_t argc = op == OP_CALL ? b : c;
        if (argc == 255 || !val_is_func(f) || (val_as_u32(f) & FUNC_NATIVE_BIT) == 0) {
            vm_restore_reg_sp(saved_iso, saved_root);
            return false;
        }
        uint32_t nid = val_as_u32(f) & ~FUNC_NATIVE_BIT;
        if (nid < HOST_NATIVE_BASE) {
            vm_restore_reg_sp(saved_iso, saved_root);
            return false;
        }
        R[a] = vm_call_native(iso, nid, op == OP_CALL ? JS_UNDEFINED : R[b], &R[a + 1], (uint8_t)argc,
                              JS_UNDEFINED);
        vm_restore_reg_sp(saved_iso, saved_root);
        return true;
    }
    JsVal vo = R[op == OP_GET_PROP ? b : a];
    if (!val_is_obj(vo)) {
        vm_restore_reg_sp(saved_iso, saved_root);
        return false;
    }
    JsObject *o = &iso->heap.objs[val_as_u32(vo)];
    if (o->native_class_id == 0) {
        vm_restore_reg_sp(saved_iso, saved_root);
        return false;
    }
    const SharedModule *m = iso->mod;
    const FnProto *fp = &m->protos[proto];
    if (c >= (uint32_t)fp->ic_count) {
        vm_restore_reg_sp(saved_iso, saved_root);
        return false;
    }
    uint32_t site = fp->ic_base + c;
    uint32_t atom = m->ic_atoms[site];
    uint32_t scratch = root + 2;
    bool plain = o->aux == NULL && o->special_kind == OBJ_KIND_NORMAL;
    if (op == OP_GET_PROP) {
        if (plain) {
            R[a] = vm_read_inherited_or_miss(iso, val_as_u32(vo), vo, atom, &iso->ic_cache[site], scratch);
        } else {
            R[a] = vm_get_prop_full(iso, vo, atom, scratch);
        }
    } else {
        IcEntry *ic = &iso->ic_cache[site];
        if (plain && o->integrity == INTEGRITY_OPEN && val_as_u32(vo) != iso->global_obj &&
            o->shape_id == ic->shape_id && o->proto_obj == ic->proto_guard && (ic->slot_idx & 0x8000u) != 0 &&
            vm_cached_holder(iso, ic, atom)) {
            JsVal setter = iso->heap.objs[ic->holder_obj].aux->descs[ic->slot_idx & 0x7FFFu].setter;
            vm_call_setter(iso, setter, vo, R[b], scratch, (fp->flags & FN_FLAG_STRICT) != 0);
        } else if (plain && o->integrity == INTEGRITY_OPEN && val_as_u32(vo) != iso->global_obj) {
            vm_set_prop_obj_ic(iso, val_as_u32(vo), vo, atom, R[b], ic, scratch,
                               (fp->flags & FN_FLAG_STRICT) != 0);
        } else if (o->special_kind != OBJ_KIND_EXOTIC ||
                   !vm_indexed_host_setter(iso, o, vo, atom, R[b], ic, scratch,
                                           (fp->flags & FN_FLAG_STRICT) != 0)) {
            vm_set_prop_full(iso, vo, atom, R[b], scratch, (fp->flags & FN_FLAG_STRICT) != 0);
        }
    }
    vm_restore_reg_sp(saved_iso, saved_root);
    return true;
}

static uint64_t arm32_remainder(JsVal x, JsVal y) {
    if (!val_is_num(x) || !val_is_num(y)) {
        return JS_UNDEFINED;
    }
    return val_f64(fmod(val_as_f64(x), val_as_f64(y)));
}

// Step only from an OSR loop with a published register window. Generated
// children share the environment, but have a different R. Zero continues
// native execution. A positive return is the one-based PC for the interpreter.
static uint32_t arm32_osr_step(JitArm32Env *env, JsVal *R, uint32_t ins, uint32_t pc) {
    if (env->outer != R || pc < env->begin || pc >= env->end) {
        return pc + 1;
    }
    VmIsolate *iso = env->iso;
    JitArm32State *jit = env->owner;
    bool guarded = jit->guarded;
    if (guarded) {
        iso->interrupt_tick = 4096 - env->remaining;
    }
    bool done = arm32_host_step(iso, R, env->proto, ins, env->closure, env->receiver);
    if (!done) {
        return pc + 1;
    }
    if (guarded) {
        env->remaining = 4096 - iso->interrupt_tick;
    }
    // On return the native frame still has cached pointers. An eval or GC
    // may have moved any of these tables. Leave at the *next* PC to avoid
    // repeating the completed operation or overwriting the new poll budget.
    IsolateHeap *h = &iso->heap;
    if (iso->has_exception || iso->has_error || h->mem.oom || h->alloc_since_gc >= h->gc_threshold ||
        guarded != (iso->interrupt_fn != NULL) || iso->jit_disabled || env->remaining == 0 ||
        env->objs != h->objs || env->typeds != h->typeds || env->arrs != h->arrs || env->upvals != h->upvals ||
        env->closures != h->closures || env->globals != iso->globals || env->flags != iso->global_flags ||
        env->global_obj != iso->global_obj || env->fn_entries != jit->fn_entries ||
        env->fn_arities != jit->fn_arities) {
        env->consumed = true;
        return pc + 2;
    }
    return 0;
}

static uint32_t a32_emit(A32Buf *self, uint32_t w) {
    if (self->oom || self->len >= self->cap) {
        self->oom = true;
        return 0;
    }
    uint32_t idx = self->len;
    self->code[idx] = w;
    self->len += 1;
    return idx;
}

// ─── Control Flow & Stack ─────────────────────────────────────────────────
static void a32_push_mask(A32Buf *self, uint32_t mask) {
    // ─── Control Flow & Stack ─────────────────────────────────────────────────
    a32_emit(self, 0xE92D0000u | (mask & 0xFFFFu));
}

static void a32_pop_mask(A32Buf *self, uint32_t mask) {
    a32_emit(self, 0xE8BD0000u | (mask & 0xFFFFu));
}

static void a32_bx_lr(A32Buf *self) {
    a32_emit(self, 0xE12FFF1Eu);
}

static void a32_blx(A32Buf *self, uint32_t rm) {
    a32_emit(self, 0xE12FFF30u | (rm & 0xFu));
}

static uint32_t a32_emit_b(A32Buf *self, int32_t imm24) {
    return a32_emit(self, 0xEA000000u | ((uint32_t)imm24 & 0x00FFFFFFu));
}

static uint32_t a32_emit_bl(A32Buf *self, int32_t imm24) {
    return a32_emit(self, 0xEB000000u | ((uint32_t)imm24 & 0x00FFFFFFu));
}

static uint32_t a32_emit_bcond(A32Buf *self, uint32_t cond, int32_t imm24) {
    return a32_emit(self, ((cond & 0xFu) << 28 | 0x0A000000u) | ((uint32_t)imm24 & 0x00FFFFFFu));
}

static void a32_patch_b(A32Buf *self, uint32_t at, uint32_t target) {
    if (self->oom) {
        return;
    }
    int32_t off = (int32_t)target - ((int32_t)at + 2);
    self->code[at] = 0xEA000000u | ((uint32_t)off & 0x00FFFFFFu);
}

static void a32_patch_bcond(A32Buf *self, uint32_t at, uint32_t cond, uint32_t target) {
    if (self->oom) {
        return;
    }
    int32_t off = (int32_t)target - ((int32_t)at + 2);
    self->code[at] = ((cond & 0xFu) << 28 | 0x0A000000u) | ((uint32_t)off & 0x00FFFFFFu);
}

// ─── Moves & Immediates ───────────────────────────────────────────────────
static void a32_mov_r(A32Buf *self, uint32_t rd, uint32_t rm) {
    // ─── Moves & Immediates ───────────────────────────────────────────────────
    a32_emit(self, (0xE1A00000u | rd << 12) | rm);
}

static void a32_movw(A32Buf *self, uint32_t rd, uint32_t imm16) {
    uint32_t v = imm16 & 0xFFFFu;
    a32_emit(self, ((0xE3000000u | (v >> 12 & 0xFu) << 16) | rd << 12) | (v & 0xFFFu));
}

static void a32_movt(A32Buf *self, uint32_t rd, uint32_t imm16) {
    uint32_t v = imm16 & 0xFFFFu;
    a32_emit(self, ((0xE3400000u | (v >> 12 & 0xFu) << 16) | rd << 12) | (v & 0xFFFu));
}

static void a32_load_u32(A32Buf *self, uint32_t rd, uint32_t val) {
    a32_movw(self, rd, val & 0xFFFFu);
    if (val >> 16 != 0) {
        a32_movt(self, rd, val >> 16 & 0xFFFFu);
    }
}

static void a32_load_u64_pair(A32Buf *self, uint32_t rd_even, uint64_t val) {
    a32_load_u32(self, rd_even, (uint32_t)(val & 0xFFFFFFFFull));
    a32_load_u32(self, rd_even + 1, (uint32_t)(val >> 32 & 0xFFFFFFFFull));
}

// ─── Loads & Stores ───────────────────────────────────────────────────────
static void a32_ldr_imm(A32Buf *self, uint32_t rt, uint32_t rn, uint32_t imm12) {
    // ─── Loads & Stores ───────────────────────────────────────────────────────
    a32_emit(self, ((0xE5900000u | rn << 16) | rt << 12) | (imm12 & 0xFFFu));
}

static void a32_str_imm(A32Buf *self, uint32_t rt, uint32_t rn, uint32_t imm12) {
    a32_emit(self, ((0xE5800000u | rn << 16) | rt << 12) | (imm12 & 0xFFFu));
}

static void a32_ldrb_imm(A32Buf *self, uint32_t rt, uint32_t rn, uint32_t imm12) {
    a32_emit(self, ((0xE5D00000u | rn << 16) | rt << 12) | (imm12 & 0xFFFu));
}

static void a32_strb_imm(A32Buf *self, uint32_t rt, uint32_t rn, uint32_t imm12) {
    a32_emit(self, ((0xE5C00000u | rn << 16) | rt << 12) | (imm12 & 0xFFFu));
}

static void a32_ldrb_reg(A32Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE7D00000u | rn << 16) | rt << 12) | rm);
}

static void a32_ldr_lsl2(A32Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE7900100u | rn << 16) | rt << 12) | rm);
}

static void a32_ldrh_imm(A32Buf *self, uint32_t rt, uint32_t rn, uint32_t imm8) {
    uint32_t o = imm8 & 0xFFu;
    a32_emit(self, (((0xE1D000B0u | rn << 16) | rt << 12) | (o & 0xF0u) << 4) | (o & 0xFu));
}

static void a32_tst_r0_0xB0000000(A32Buf *self) {
    a32_emit(self, 0xE310020Bu);
}

static void a32_tst_r0_0x40000000(A32Buf *self) {
    a32_emit(self, 0xE3100101u);
}

static void a32_bic_r0_0x40000000(A32Buf *self) {
    a32_emit(self, 0xE3C00101u);
}

static void a32_add_sp_imm8(A32Buf *self, uint32_t imm8) {
    a32_emit(self, 0xE28DD000u | (imm8 & 0xFFu));
}

static void a32_ldrd_imm(A32Buf *self, uint32_t rt_even, uint32_t rn, uint32_t imm8) {
    uint32_t o = imm8 & 0xFFu;
    a32_emit(self, (((0xE1C000D0u | rn << 16) | rt_even << 12) | (o & 0xF0u) << 4) | (o & 0xFu));
}

static void a32_strd_imm(A32Buf *self, uint32_t rt_even, uint32_t rn, uint32_t imm8) {
    uint32_t o = imm8 & 0xFFu;
    a32_emit(self, (((0xE1C000F0u | rn << 16) | rt_even << 12) | (o & 0xF0u) << 4) | (o & 0xFu));
}

static void a32_ldrd_reg(A32Buf *self, uint32_t rt_even, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE18000D0u | rn << 16) | rt_even << 12) | rm);
}

static void a32_strd_reg(A32Buf *self, uint32_t rt_even, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE18000F0u | rn << 16) | rt_even << 12) | rm);
}

// Safe 64-bit load/store with arbitrary byte offset (clobbers r12 only when off > 255)
static void a32_ldrd_off(A32Buf *self, uint32_t rt_even, uint32_t rn, uint32_t off) {
    if (off <= 255u) {
        a32_ldrd_imm(self, rt_even, rn, off);
    } else {
        a32_load_u32(self, 12, off);
        a32_ldrd_reg(self, rt_even, rn, 12);
    }
}

static void a32_strd_off(A32Buf *self, uint32_t rt_even, uint32_t rn, uint32_t off) {
    if (off <= 255u) {
        a32_strd_imm(self, rt_even, rn, off);
    } else {
        a32_load_u32(self, 12, off);
        a32_strd_reg(self, rt_even, rn, 12);
    }
}

// Load/Store VM register R[reg_idx] into/from (rt_even, rt_even+1)
static void a32_load_r(A32Buf *self, uint32_t rt_even, uint32_t reg_idx) {
    // Load/Store VM register R[reg_idx] into/from (rt_even, rt_even+1)
    a32_ldrd_off(self, rt_even, 4, reg_idx * 8u);
}

static void a32_store_r(A32Buf *self, uint32_t rt_even, uint32_t reg_idx) {
    a32_strd_off(self, rt_even, 4, reg_idx * 8u);
}

// ─── Integer ALU ──────────────────────────────────────────────────────────
static void a32_add_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    // ─── Integer ALU ──────────────────────────────────────────────────────────
    a32_emit(self, ((0xE0800000u | rn << 16) | rd << 12) | rm);
}

static void a32_add_lsl2(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE0800100u | rn << 16) | rd << 12) | rm);
}

static void a32_add_lsl3(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE0800180u | rn << 16) | rd << 12) | rm);
}

static void a32_add_imm8(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t imm8) {
    a32_emit(self, ((0xE2800000u | rn << 16) | rd << 12) | (imm8 & 0xFFu));
}

static void a32_sub_imm8(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t imm8) {
    a32_emit(self, ((0xE2400000u | rn << 16) | rd << 12) | (imm8 & 0xFFu));
}

static void a32_adds_imm8(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t imm8) {
    a32_emit(self, ((0xE2900000u | rn << 16) | rd << 12) | (imm8 & 0xFFu));
}

static void a32_subs_imm8(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t imm8) {
    a32_emit(self, ((0xE2500000u | rn << 16) | rd << 12) | (imm8 & 0xFFu));
}

static void a32_sub_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE0400000u | rn << 16) | rd << 12) | rm);
}

static void a32_adds_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE0900000u | rn << 16) | rd << 12) | rm);
}

static void a32_subs_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE0500000u | rn << 16) | rd << 12) | rm);
}

static void a32_mul_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE0000090u | rd << 16) | rm << 8) | rn);
}

static void a32_sdiv_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE710F010u | rd << 16) | rm << 8) | rn);
}

static void a32_mls_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm, uint32_t ra) {
    a32_emit(self, (((0xE0600090u | rd << 16) | ra << 12) | rm << 8) | rn);
}

static void a32_smull(A32Buf *self, uint32_t rdlo, uint32_t rdhi, uint32_t rn, uint32_t rm) {
    a32_emit(self, (((0xE0C00090u | rdhi << 16) | rdlo << 12) | rm << 8) | rn);
}

static void a32_cmp_asr31(A32Buf *self, uint32_t rn, uint32_t rm) {
    a32_emit(self, (0xE1500FC0u | rn << 16) | rm);
}

static void a32_and_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE0000000u | rn << 16) | rd << 12) | rm);
}

static void a32_and_imm8(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t imm8) {
    a32_emit(self, ((0xE2000000u | rn << 16) | rd << 12) | (imm8 & 0xFFu));
}

static void a32_orr_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE1800000u | rn << 16) | rd << 12) | rm);
}

static void a32_eor_r(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a32_emit(self, ((0xE0200000u | rn << 16) | rd << 12) | rm);
}

static void a32_lsl_r(A32Buf *self, uint32_t rd, uint32_t rm, uint32_t rs) {
    a32_emit(self, ((0xE1A00010u | rd << 12) | rs << 8) | rm);
}

static void a32_asr_r(A32Buf *self, uint32_t rd, uint32_t rm, uint32_t rs) {
    a32_emit(self, ((0xE1A00050u | rd << 12) | rs << 8) | rm);
}

static void a32_cmp_r(A32Buf *self, uint32_t rn, uint32_t rm) {
    a32_emit(self, (0xE1500000u | rn << 16) | rm);
}

static void a32_cmp_imm8(A32Buf *self, uint32_t rn, uint32_t imm8) {
    a32_emit(self, (0xE3500000u | rn << 16) | (imm8 & 0xFFu));
}

// Compare rn against (imm8 << 16) via rotated immediate (rot=8 -> ROR 16 == SHL 16)
static void a32_cmp_imm_shl16(A32Buf *self, uint32_t rn, uint32_t imm8) {
    // Compare rn against (imm8 << 16) via rotated immediate (rot=8 -> ROR 16 == SHL 16)
    a32_emit(self, (0xE3500800u | rn << 16) | (imm8 & 0xFFu));
}

static void a32_add_const(A32Buf *self, uint32_t rd, uint32_t rn, uint32_t val) {
    if (val <= 255u) {
        a32_add_imm8(self, rd, rn, val);
    } else {
        a32_load_u32(self, 12, val);
        a32_add_r(self, rd, rn, 12);
    }
}

// ─── VFPv4 Floating-Point ─────────────────────────────────────────────────
static void a32_vmov_d_rr(A32Buf *self, uint32_t dd, uint32_t rt, uint32_t rt2) {
    // ─── VFPv4 Floating-Point ─────────────────────────────────────────────────
    a32_emit(self, ((0xEC400B10u | rt2 << 16) | rt << 12) | (dd & 0xFu));
}

static void a32_vmov_rr_d(A32Buf *self, uint32_t rt, uint32_t rt2, uint32_t dm) {
    a32_emit(self, ((0xEC500B10u | rt2 << 16) | rt << 12) | (dm & 0xFu));
}

static void a32_vmov_s_r(A32Buf *self, uint32_t sn, uint32_t rt) {
    a32_emit(self, ((0xEE000A10u | (sn >> 1 & 0xFu) << 16) | rt << 12) | (sn & 1u) << 7);
}

static void a32_vmov_r_s(A32Buf *self, uint32_t rt, uint32_t sn) {
    a32_emit(self, ((0xEE100A10u | (sn >> 1 & 0xFu) << 16) | rt << 12) | (sn & 1u) << 7);
}

static void a32_vcvt_f64_s32(A32Buf *self, uint32_t dd, uint32_t sm) {
    a32_emit(self, ((0xEEB80BC0u | (dd & 0xFu) << 12) | (sm & 1u) << 5) | (sm >> 1 & 0xFu));
}

static void a32_vcvt_s32_f64(A32Buf *self, uint32_t sd, uint32_t dm) {
    a32_emit(self, ((0xEEBD0BC0u | (sd & 1u) << 22) | (sd >> 1 & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vcvt_f64_f32(A32Buf *self, uint32_t dd, uint32_t sm) {
    a32_emit(self, ((0xEEB70AC0u | (dd & 0xFu) << 12) | (sm & 1u) << 5) | (sm >> 1 & 0xFu));
}

static void a32_vcvt_f32_f64(A32Buf *self, uint32_t sd, uint32_t dm) {
    a32_emit(self, ((0xEEB70BC0u | (sd & 1u) << 22) | (sd >> 1 & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vadd_f64(A32Buf *self, uint32_t dd, uint32_t dn, uint32_t dm) {
    a32_emit(self, ((0xEE300B00u | (dn & 0xFu) << 16) | (dd & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vsub_f64(A32Buf *self, uint32_t dd, uint32_t dn, uint32_t dm) {
    a32_emit(self, ((0xEE300B40u | (dn & 0xFu) << 16) | (dd & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vmul_f64(A32Buf *self, uint32_t dd, uint32_t dn, uint32_t dm) {
    a32_emit(self, ((0xEE200B00u | (dn & 0xFu) << 16) | (dd & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vdiv_f64(A32Buf *self, uint32_t dd, uint32_t dn, uint32_t dm) {
    a32_emit(self, ((0xEE800B00u | (dn & 0xFu) << 16) | (dd & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vsqrt_f64(A32Buf *self, uint32_t dd, uint32_t dm) {
    a32_emit(self, (0xEEB10BC0u | (dd & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vabs_f64(A32Buf *self, uint32_t dd, uint32_t dm) {
    a32_emit(self, (0xEEB00BC0u | (dd & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vneg_f64(A32Buf *self, uint32_t dd, uint32_t dm) {
    a32_emit(self, (0xEEB10B40u | (dd & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vcmp_f64(A32Buf *self, uint32_t dd, uint32_t dm) {
    a32_emit(self, (0xEEB40B40u | (dd & 0xFu) << 12) | (dm & 0xFu));
}

static void a32_vcmp_f64_zero(A32Buf *self, uint32_t dd) {
    a32_emit(self, 0xEEB50B40u | (dd & 0xFu) << 12);
}

static void a32_vmrs_apsr(A32Buf *self) {
    a32_emit(self, 0xEEF1FA10u);
}

static void a32_vldr_s0(A32Buf *self, uint32_t rn) {
    a32_emit(self, 0xED900A00u | rn << 16);
}

static void a32_vstr_s0(A32Buf *self, uint32_t rn) {
    a32_emit(self, 0xED800A00u | rn << 16);
}

// ─── NaN-Boxed JsVal Helpers ──────────────────────────────────────────────
// For a comparison against a small literal the compiler emits MOV,
// LOADI, LT/LE, JMP_{TRUE,FALSE}. Keep every bytecode PC available
// for OSR and side exits. Only the integer path skips the four ops.
static bool a32_compare_literal(A32Buf *self, const uint32_t *bc, uint32_t rel, uint32_t len,
                                A32JumpPatch *patch) {
    if (rel + 4 >= len) {
        return false;
    }
    uint32_t mov = bc[rel];
    uint32_t lit = bc[rel + 1];
    uint32_t cmp = bc[rel + 2];
    uint32_t br = bc[rel + 3];
    uint8_t dst = dec_a(mov);
    if (dec_op(lit) != OP_LOADI || dec_a(lit) == dst || dec_sbx(lit) < 0 || dec_sbx(lit) > 255 ||
        (dec_op(cmp) != OP_LE && dec_op(cmp) != OP_LT) || dec_b(cmp) != dst || dec_c(cmp) != dec_a(lit) ||
        dec_a(cmp) != dst || dec_a(br) != dst || (dec_op(br) != OP_JMP_TRUE && dec_op(br) != OP_JMP_FALSE) ||
        dec_sbx(br) < 0) {
        return false;
    }
    uint32_t cc = dec_op(cmp) == OP_LT ? A32_LT : A32_LE;
    a32_load_r(self, 0, dec_b(mov));
    a32_cmp_r(self, 1, 11);
    uint32_t normal = a32_emit_bcond(self, A32_NE, 0);
    a32_movw(self, 2, (uint32_t)dec_sbx(lit));
    a32_mov_r(self, 3, 11);
    a32_store_r(self, 2, dec_a(lit));
    a32_cmp_r(self, 0, 2);
    a32_movw(self, 0, 2);
    a32_emit(self, cc << 28 | 0x03000003u); // movw{lt,le} r0,#3
    a32_movt(self, 1, 0xFFF9u);
    a32_store_r(self, 0, dst);
    uint32_t take = dec_op(br) == OP_JMP_TRUE ? cc : cc ^ 1u;
    patch[0].ins_idx = a32_emit_bcond(self, take, 0);
    patch[0].target_bc = rel + 4 + (uint32_t)dec_sbx(br);
    patch[0].kind = 1;
    patch[0].cond = (uint8_t)take;
    patch[1].ins_idx = a32_emit_b(self, 0);
    patch[1].target_bc = rel + 4;
    patch[1].kind = 0;
    a32_patch_bcond(self, normal, A32_NE, self->len);
    return true;
}

// r0 is a one-based PC. jit_budget bounds the number of saved PCs.
static void a32_save_child(A32Buf *self, uint32_t offset) {
    a32_ldr_imm(self, 1, 10, offset);
    a32_ldr_imm(self, 2, 1, 0);
    a32_add_imm8(self, 2, 2, 1);
    a32_str_imm(self, 2, 1, 0);
    a32_emit(self, 0xE7810102u); // str r0,[r1,r2,lsl #2]
}

// r0/r1 are the child's upvalues and remaining stack budget. Preserve
// the actual callable in r5, including its closure id, across nested
// calls. The low word in R[A] is live until the child returns.
static uint32_t a32_call_child(A32Buf *self, uint32_t ra, uint32_t entry, uint32_t frame_pc, uint32_t offset,
                               bool dynamic) {
    a32_push_mask(self, 0x4230u); // r4, r5, r9, lr
    if (dynamic) {
        if (entry == 0) {
            a32_ldr_imm(self, 5, 4, ra * 8u);
        }
    } else {
        a32_mov_r(self, 5, 12);
    }
    a32_push_mask(self, 0x0003u);
    a32_add_const(self, 9, 4, ra * 8u);
    a32_add_const(self, 4, 4, (ra + 1u) * 8u);
    if (entry != 0) {
        a32_emit_bl(self, (int32_t)entry - ((int32_t)self->len + 2));
    } else {
        a32_blx(self, 3);
    }
    a32_add_sp_imm8(self, 8);
    a32_pop_mask(self, 0x4230u);
    a32_cmp_imm8(self, 0, 0);
    uint32_t done = a32_emit_bcond(self, A32_EQ, 0);
    a32_save_child(self, offset);
    a32_emit_bail(self, frame_pc);
    return done;
}

static void a32_emit_bail(A32Buf *self, uint32_t rel_pc) {
    a32_load_u32(self, 0, rel_pc + 1u);
    a32_bx_lr(self);
}

// Store f64 in d0 into R[dst_reg] with NaN canonicalization
// Clobbers r0, r1 (and r12 if dst_reg >= 32)
static void a32_store_f64_canon(A32Buf *self, uint32_t dst_reg) {
    a32_vcmp_f64(self, 0, 0);
    a32_vmrs_apsr(self);
    uint32_t j_ok = a32_emit_bcond(self, A32_VC, 0);
    a32_movw(self, 0, 0);
    a32_movw(self, 1, 0);
    a32_movt(self, 1, 0x7FF8u); // VAL_CANON_NAN = 0x7FF80000_00000000
    uint32_t j_st = a32_emit_b(self, 0);
    a32_patch_bcond(self, j_ok, A32_VC, self->len);
    a32_vmov_rr_d(self, 0, 1, 0);
    a32_patch_b(self, j_st, self->len);
    a32_store_r(self, 0, dst_reg);
}

// Unbox JsVal in (r_even, r_even+1) -> f64 in d_reg (uses s_tmp = 4 + d_reg*2 so no alias!)
// Returns patch index of single B.NE bailout instruction. Zero GPR clobbers!
static uint32_t a32_unbox_num_to_d(A32Buf *self, uint32_t r_even, uint32_t d_reg) {
    uint32_t s_tmp = 4u + d_reg * 2u; // d0->s4 (d2), d1->s6 (d3)
    a32_cmp_r(self, r_even + 1u, 11);
    uint32_t j_f64 = a32_emit_bcond(self, A32_LO, 0);
    uint32_t j_bail = a32_emit_bcond(self, A32_NE, 0);
    a32_vmov_s_r(self, s_tmp, r_even);
    a32_vcvt_f64_s32(self, d_reg, s_tmp);
    uint32_t j_done = a32_emit_b(self, 0);
    a32_patch_bcond(self, j_f64, A32_LO, self->len);
    a32_vmov_d_rr(self, d_reg, r_even, r_even + 1u);
    a32_patch_b(self, j_done, self->len);
    return j_bail;
}

// ECMAScript ToInt32. VCVT saturates outside the signed range. Above
// 2^31 use the mantissa modulo 2^32 instead. r12, hi and s8 are scratch,
// leaving the other JsVal register pair intact.
static uint32_t a32_unbox_to_i32(A32Buf *self, uint32_t lo) {
    uint32_t hi = lo + 1;
    a32_cmp_r(self, hi, 11);
    uint32_t integer = a32_emit_bcond(self, A32_EQ, 0);
    uint32_t other = a32_emit_bcond(self, A32_HI, 0);
    a32_emit(self, 0xE7EACA50u | hi); // ubfx ip,hi,#20,#11
    a32_emit(self, 0xE24CCB01u);      // ip = exponent - 1024
    a32_cmp_imm8(self, 12, 30);
    uint32_t small = a32_emit_bcond(self, A32_LT, 0);
    a32_subs_imm8(self, 12, 12, 51); // ip = e - 52
    uint32_t right = a32_emit_bcond(self, A32_LT, 0);
    // e >= 52. All bits shift out for e >= 84, infinities and NaNs.
    a32_cmp_imm8(self, 12, 32);
    a32_emit(self, 0x23A00000u | lo << 12);        // movhs lo,#0
    a32_emit(self, (0x31A00C10u | lo << 12) | lo); // lsllo lo,lo,ip
    uint32_t sign = a32_emit_b(self, 0);
    // 31 <= e < 52. Shift the low and high halves together, adding
    // the implicit bit. Exponent bits shift beyond the low 32 bits.
    a32_patch_bcond(self, right, A32_LT, self->len);
    a32_emit(self, 0xE26CC000u); // rsb ip,ip,#0
    a32_emit(self, (0xE1A00C30u | lo << 12) | lo);
    a32_emit(self, (0xE3800601u | hi << 16) | hi << 12);
    a32_emit(self, 0xE26CC020u); // rsb ip,ip,#32
    a32_emit(self, ((0xE1800C10u | lo << 16) | lo << 12) | hi);
    a32_patch_b(self, sign, self->len);
    a32_emit(self, 0xE3100102u | hi << 16);              // tst hi,#sign
    a32_emit(self, (0x42600000u | lo << 16) | lo << 12); // rsbmi lo,lo,#0
    uint32_t converted = a32_emit_b(self, 0);
    a32_patch_bcond(self, small, A32_LT, self->len);
    a32_vmov_d_rr(self, 2, lo, hi);
    a32_vcvt_s32_f64(self, 8, 2);
    a32_vmov_r_s(self, lo, 8);
    a32_patch_b(self, converted, self->len);
    a32_patch_bcond(self, integer, A32_EQ, self->len);
    return other;
}

static void a32_state_init(JitArm32State *self) {
    self->protos = NULL;
    self->fn_entries = NULL;
    self->fn_arities = NULL;
    self->protos_len = 0;
    self->enabled = true;
    JsObject o = {.proto_obj = NO_PROTO, .gc_state = SLOT_FREE, .integrity = INTEGRITY_OPEN};
    size_t ob = (size_t)&o;
    self->sz_obj = (uint32_t)sizeof(JsObject);
    self->off_obj_shape = (uint32_t)((size_t)&o.shape_id - ob);
    self->off_obj_integrity = (uint32_t)((size_t)&o.integrity - ob);
    self->off_obj_aux = (uint32_t)((size_t)&o.aux - ob);
    self->off_obj_special = (uint32_t)((size_t)&o.special_kind - ob);
    self->off_obj_native = (uint32_t)((size_t)&o.native_class_id - ob);
    self->off_obj_slots = (uint32_t)((size_t)&o.inline_slots[0] - ob);
    JsArray a = {.prop_obj = NO_PROTO, .gc_state = SLOT_FREE, .next_free = 0xFFFFFFFFu};
    size_t ab = (size_t)&a;
    self->sz_arr = (uint32_t)sizeof(JsArray);
    self->off_arr_data = (uint32_t)((size_t)&a.data - ab);
    self->off_arr_len = (uint32_t)((size_t)&a.len - ab);
    self->off_arr_indexed = (uint32_t)((size_t)&a.indexed_props - ab);
    JsTypedArray t = {.owns_data = 1, .props_or_next = 0xFFFFFFFFu, .buf_id = 0xFFFFFFFFu};
    size_t tb = (size_t)&t;
    self->sz_ta = (uint32_t)sizeof(JsTypedArray);
    self->off_ta_data = (uint32_t)((size_t)&t.data - tb);
    self->off_ta_len = (uint32_t)((size_t)&t.len - tb);
    self->off_ta_kind = (uint32_t)((size_t)&t.kind - tb);
    self->off_ta_flags = (uint32_t)((size_t)&t.flags - tb);
    JsClosure cl = {.next_free = 0xFFFFFFFFu, .prop_obj = NO_PROTO};
    size_t clb = (size_t)&cl;
    self->sz_clo = (uint32_t)sizeof(JsClosure);
    self->off_clo_proto = (uint32_t)((size_t)&cl.proto_idx - clb);
    self->off_clo_ucnt = (uint32_t)((size_t)&cl.upval_count - clb);
    self->off_clo_inline = (uint32_t)((size_t)&cl.inline_upvals[0] - clb);
    JsUpval uv = {.next_id = FREE_NONE};
    size_t uvb = (size_t)&uv;
    self->sz_uv = (uint32_t)sizeof(JsUpval);
    self->off_uv_open = (uint32_t)((size_t)&uv.is_open - uvb);
    self->off_uv_slot = (uint32_t)((size_t)&uv.stack_slot - uvb);
    self->off_uv_closed = (uint32_t)((size_t)&uv.closed_val - uvb);
    JitArm32Env ev = {.receiver = JS_UNDEFINED, .closure = NO_CLOSURE, .global_obj = NO_PROTO};
    size_t evb = (size_t)&ev;
    self->guarded = false;
    self->active_frames = 0;
    self->off_env_step = (uint32_t)((size_t)&ev.step - evb);
    self->off_env_regs = (uint32_t)((size_t)&ev.regs - evb);
    self->off_env_globals = (uint32_t)((size_t)&ev.globals - evb);
    self->off_env_global_obj = (uint32_t)((size_t)&ev.global_obj - evb);
    self->off_env_flags = (uint32_t)((size_t)&ev.flags - evb);
    self->off_env_iso = (uint32_t)((size_t)&ev.iso - evb);
    self->off_env_leaf = (uint32_t)((size_t)&ev.leaf - evb);
    self->off_env_child_pc = (uint32_t)((size_t)&ev.child_pc - evb);
    self->off_env_rem = (uint32_t)((size_t)&ev.rem - evb);
    self->off_env_remaining = (uint32_t)((size_t)&ev.remaining - evb);
    self->off_env_first_cell = (uint32_t)((size_t)&ev.first_cell - evb);
    self->off_env_callable = (uint32_t)((size_t)&ev.callable - evb);
    self->off_env_objs = (uint32_t)((size_t)&ev.objs - evb);
    self->off_env_typeds = (uint32_t)((size_t)&ev.typeds - evb);
    self->off_env_arrs = (uint32_t)((size_t)&ev.arrs - evb);
    self->off_env_closures = (uint32_t)((size_t)&ev.closures - evb);
    self->off_env_upvals = (uint32_t)((size_t)&ev.upvals - evb);
    self->off_env_entries = (uint32_t)((size_t)&ev.fn_entries - evb);
    self->off_env_arities = (uint32_t)((size_t)&ev.fn_arities - evb);
}

static void a32_state_destroy(JitArm32State *self) {
    {
        JitArm32Proto *ps = self->protos;
        if (ps) {
            for (uint32_t i = 0; i < self->protos_len; i++) {
                {
                    void *m = ps[i].mem;
                    if (m) {
                        xjs_jit_free(m, ps[i].mem_size);
                    }
                }
                {
                    uint32_t *po = ps[i].pc_offsets;
                    if (po) {
                        free(po);
                    }
                }
            }
            free(ps);
            self->protos = NULL;
        }
    }
    {
        size_t *fe = self->fn_entries;
        if (fe) {
            free(fe);
            self->fn_entries = NULL;
        }
    }
    {
        uint8_t *fa = self->fn_arities;
        if (fa) {
            free(fa);
            self->fn_arities = NULL;
        }
    }
    self->protos_len = 0;
}

static void a32_state_ensure_protos(JitArm32State *self, uint32_t n) {
    if (n <= self->protos_len) {
        return;
    }
    void *np = realloc((void *)self->protos, (size_t)n * sizeof(JitArm32Proto));
    if (np == NULL) {
        return;
    }
    // realloc may invalidate the original pointer even if the next
    // allocation fails. Publish each pointer before attempting the next.
    self->protos = (JitArm32Proto *)np;
    void *ne = realloc((void *)self->fn_entries, (size_t)n * sizeof(size_t));
    if (ne == NULL) {
        return;
    }
    self->fn_entries = (size_t *)ne;
    void *na = realloc((void *)self->fn_arities, (size_t)n * sizeof(uint8_t));
    if (na == NULL) {
        return;
    }
    self->fn_arities = (uint8_t *)na;
    JitArm32Proto empty = {.last_bail_pc = 0xFFFFFFFFu};
    for (uint32_t i = self->protos_len; i < n; i++) {
        self->protos[i] = empty;
        self->fn_entries[i] = 0;
        self->fn_arities[i] = 255;
    }
    self->protos_len = n;
}

static bool a32_state_check_callable(const FnProto *fp, const uint32_t *code, bool nested) {
    if ((fp->flags & ~(FN_FLAG_STRICT | FN_METADATA)) != 0 || fp->code_len == 0 || fp->code_len > 2048 ||
        fp->arity >= 250) {
        return false;
    }
    bool wrote = false;
    uint32_t written_uv = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < fp->code_len; i++) {
        uint32_t ins = code[fp->code_off + i];
        uint8_t op = (uint8_t)(ins & 0xFFu);
        // Only publish callees that leave the overlapping caller's
        // argument slots and captured values intact on a side exit.
        if (nested && (op == OP_SET_UPVAL ||
                       (dec_a(ins) < fp->arity && op != OP_NOP && op != OP_JMP && op != OP_JMP_FALSE &&
                        op != OP_JMP_TRUE && op != OP_RET && op != OP_RET_UNDEF))) {
            return false;
        }
        {
            if (op == OP_NOP || op == OP_MOV || op == OP_LOADK || op == OP_LOADI || op == OP_LOAD_PRIM ||
                op == OP_RET || op == OP_RET_UNDEF) {
                (void)0;
            } else if (op == OP_GET_UPVAL) {
                uint32_t uidx = ins >> 16 & 0xFFu;
                if (wrote && uidx != written_uv) {
                    return false;
                }
            } else if (op == OP_GET_GLOBAL || op == OP_ADD || op == OP_SUB || op == OP_MUL || op == OP_DIV ||
                       op == OP_MOD || op == OP_ADDI || op == OP_JS_ADDI || op == OP_SUBI || op == OP_NEG ||
                       op == OP_BIT_AND || op == OP_BIT_OR || op == OP_BIT_XOR || op == OP_SHL ||
                       op == OP_SHR || op == OP_LT || op == OP_LE || op == OP_EQ || op == OP_NE ||
                       op == OP_JMP || op == OP_JMP_FALSE || op == OP_JMP_TRUE || op == OP_FOR_LT_INC ||
                       op == OP_GET_PROP || op == OP_GET_ELEM || op == OP_LEN || op == OP_SQRT ||
                       op == OP_ROUND || op == OP_FLOOR || op == OP_ABS || op == OP_CALL_DIRECT ||
                       op == OP_CALL || op == OP_CALL_METHOD) {
                if (wrote) {
                    return false;
                }
            } else if (op == OP_SET_UPVAL) {
                if (wrote) {
                    return false;
                }
                wrote = true;
                written_uv = ins >> 8 & 0xFFu;
            } else {
                return false;
            }
        }
    }
    return true;
}

static void a32_state_osr_step(JitArm32State *self, A32Buf *a, uint32_t ins, uint32_t rel) {
    a32_mov_r(a, 0, 10);
    a32_mov_r(a, 1, 4);
    a32_load_u32(a, 2, ins);
    a32_load_u32(a, 3, rel);
    if (self->guarded) {
        a32_str_imm(a, 8, 10, self->off_env_remaining);
    }
    a32_ldr_imm(a, 12, 10, self->off_env_step);
    a32_push_mask(a, 0x5000u);
    a32_blx(a, 12);
    a32_pop_mask(a, 0x5000u);
    if (self->guarded) {
        a32_ldr_imm(a, 8, 10, self->off_env_remaining);
    }
    a32_cmp_imm8(a, 0, 0);
    a32_emit(a, 0x112FFF1Eu); // bxne lr
}

static void a32_state_leaf(JitArm32State *self, A32Buf *a, uint32_t ins, uint32_t rel, uint32_t site) {
    a32_ldr_imm(a, 0, 10, self->off_env_iso);
    a32_mov_r(a, 1, 4);
    a32_load_u32(a, 2, ins);
    a32_load_u32(a, 3, site);
    a32_ldr_imm(a, 12, 10, self->off_env_leaf);
    a32_push_mask(a, 0x5000u); // ip, lr. Preserve AAPCS stack alignment.
    a32_blx(a, 12);
    a32_pop_mask(a, 0x5000u);
    a32_cmp_imm8(a, 0, 0);
    uint32_t ok = a32_emit_bcond(a, A32_NE, 0);
    if (dec_op(ins) == OP_CALL || dec_op(ins) == OP_CALL_METHOD) {
        a32_state_osr_step(self, a, ins, rel);
    } else {
        a32_emit_bail(a, rel);
    }
    a32_patch_bcond(a, ok, A32_NE, a->len);
}

static bool a32_state_compile_proto(JitArm32State *self, const SharedModule *m, uint32_t proto_idx,
                                    const IcEntry *ic_base) {
    a32_state_ensure_protos(self, m->protos_len);
    if (proto_idx >= self->protos_len) {
        return false;
    }
    JitArm32Proto *jp = &self->protos[proto_idx];
    if (jp->state == 1) {
        return true;
    }
    if (jp->state == 2) {
        return false;
    }
    const FnProto *fp = &m->protos[proto_idx];
    if (fp->code_len == 0 || fp->code_len > 2048 || (fp->flags & (FN_FLAG_ASYNC | FN_FLAG_GENERATOR)) != 0) {
        jp->state = 2;
        return false;
    }
    size_t est_bytes = (size_t)fp->code_len * 640 + 4096 & ~((size_t)4095);
    if (est_bytes < 16384) {
        est_bytes = 16384;
    }
    void *exec_mem = xjs_jit_alloc(est_bytes);
    if (exec_mem == NULL) {
        jp->state = 2;
        return false;
    }
    uint32_t *pc_offs = malloc((size_t)fp->code_len * sizeof(uint32_t));
    if (pc_offs == NULL) {
        xjs_jit_free(exec_mem, est_bytes);
        jp->state = 2;
        return false;
    }
    uint32_t max_patches = fp->code_len * 2 + 64;
    A32JumpPatch *patches = malloc((size_t)max_patches * sizeof(A32JumpPatch));
    uint32_t patch_cnt = 0;
    if (patches == NULL) {
        free(pc_offs);
        xjs_jit_free(exec_mem, est_bytes);
        jp->state = 2;
        return false;
    }
    XjbImage *image = module_image_at((SharedModule *)m, proto_idx);
    const uint32_t *bc = module_code_for((SharedModule *)m, proto_idx);
    bool is_callable = a32_state_check_callable(fp, bc, false);
    bool publish = is_callable && a32_state_check_callable(fp, bc, true);
    xjs_jit_begin_write();
    A32Buf a = {0};
    a.code = (uint32_t *)exec_mem;
    a.len = 0;
    a.cap = (uint32_t)(est_bytes / 4);
    a.oom = false;
    // ─── Outer C-ABI Entry Wrapper (AAPCS-VFP) ────────────────────────────
    // Args: r0=R, r1=out_ret, r2=env, r3=cur_upvals, [sp+0]=entry_offset, [sp+4]=stack_budget
    // Push 10 regs {r4-r11, r12, lr} = 40 bytes (keeps SP 8-byte aligned!)
    a32_push_mask(&a, 0x5FF0u);
    a32_mov_r(&a, 4, 0);  // r4 = R
    a32_mov_r(&a, 9, 1);  // r9 = out_ret
    a32_mov_r(&a, 10, 2); // r10 = env
    a32_ldr_imm(&a, 5, 10, self->off_env_callable);
    a32_ldr_imm(&a, 6, 10, self->off_env_objs);   // r6 = objs
    a32_ldr_imm(&a, 7, 10, self->off_env_typeds); // r7 = typeds
    a32_ldr_imm(&a, 8, 10, self->guarded ? self->off_env_remaining : self->off_env_arrs);
    a32_movw(&a, 11, 0);
    a32_movt(&a, 11, 0xFFF8u);   // r11 = 0xFFF80000
    a32_ldr_imm(&a, 12, 13, 40); // r12 = entry_offset
    a32_ldr_imm(&a, 1, 13, 44);  // r1 = stack_budget
    a32_mov_r(&a, 0, 3);         // r0 = cur_upvals
    a32_push_mask(&a, 0x0003u);  // push {r0, r1} -> [sp+0]=cur_upvals, [sp+4]=stack_budget
                                 // ARM reads PC two instructions ahead. Only the outer wrapper
                                 // loads and stores the watchdog budget shared by every child.
    a32_add_imm8(&a, 0, 15, self->guarded ? 16u : 12u);
    a32_add_r(&a, 12, 0, 12); // r12 = &pc0 + entry_offset
    a32_blx(&a, 12);
    if (self->guarded) {
        a32_str_imm(&a, 8, 10, self->off_env_remaining);
    }
    a32_add_sp_imm8(&a, 8);    // pop {cur_upvals, stack_budget}
    a32_pop_mask(&a, 0x9FF0u); // pop {r4-r11, r12, pc}
                               // ─── Bytecode Body Start (`pc0`) ──────────────────────────────────────
    uint32_t pc0_ins = a.len;
    for (uint32_t rel = 0; rel < fp->code_len && !a.oom; rel++) {
        pc_offs[rel] = (a.len - pc0_ins) * 4u;
        uint32_t ins = bc[fp->code_off + rel];
        uint8_t op = (uint8_t)(ins & 0xFFu);
        uint32_t ra = ins >> 8 & 0xFFu;
        uint32_t rb = ins >> 16 & 0xFFu;
        uint32_t rc = ins >> 24 & 0xFFu;
        // Check before mutating the loop counter. A zero budget hands
        // this exact instruction back to the interpreter for polling.
        if (self->guarded && rel == 0) {
            a32_subs_imm8(&a, 8, 8, 1);
            uint32_t run = a32_emit_bcond(&a, A32_NE, 0);
            a32_emit_bail(&a, rel);
            a32_patch_bcond(&a, run, A32_NE, a.len);
        } else if (self->guarded && op >= OP_JMP && op <= OP_FOR_LT_INC && dec_sbx(ins) < 0) {
            if (patch_cnt >= max_patches) {
                a.oom = true;
                break;
            }
            a32_subs_imm8(&a, 8, 8, 1);
            patches[patch_cnt].ins_idx = a32_emit_bcond(&a, A32_EQ, 0);
            patches[patch_cnt].target_bc = rel;
            patches[patch_cnt].kind = 2;
            patch_cnt += 1;
        }
        {
            if (op == OP_NOP) {
                (void)0;
            } else if (op == OP_MOV) {
                if (patch_cnt + 2 <= max_patches &&
                    a32_compare_literal(&a, &bc[fp->code_off], rel, fp->code_len, &patches[patch_cnt])) {
                    patch_cnt += 2;
                }
                a32_load_r(&a, 0, rb);
                a32_store_r(&a, 0, ra);
            } else if (op == OP_TO_STR) {
                // Template substitutions often already hold a string.
                // All other types may need formatting or user coercion.
                a32_load_r(&a, 0, rb);
                a32_load_u32(&a, 2, (uint32_t)(VAL_TAG_STR >> 32));
                a32_cmp_r(&a, 1, 2);
                uint32_t is_string = a32_emit_bcond(&a, A32_EQ, 0);
                a32_emit_bail(&a, rel);
                a32_patch_bcond(&a, is_string, A32_EQ, a.len);
                if (ra != rb) {
                    a32_store_r(&a, 0, ra);
                }
            } else if (op == OP_CHECK_BINDING) {
                // A const write always throws. Preserve the original PC
                // for both exceptions so the VM runs the active handler.
                if (rb != 0) {
                    a32_emit_bail(&a, rel);
                    continue;
                }
                a32_load_r(&a, 0, ra);
                a32_cmp_imm8(&a, 0, (uint32_t)JS_UNINIT_V);
                uint32_t initialized = a32_emit_bcond(&a, A32_NE, 0);
                a32_load_u32(&a, 2, (uint32_t)(JS_UNINIT_V >> 32));
                a32_cmp_r(&a, 1, 2);
                uint32_t normal = a32_emit_bcond(&a, A32_NE, 0);
                a32_emit_bail(&a, rel);
                a32_patch_bcond(&a, initialized, A32_NE, a.len);
                a32_patch_bcond(&a, normal, A32_NE, a.len);
            } else if (op == OP_LOADK) {
                uint32_t k = ins >> 16 & 0xFFFFu;
                // Constant pools use stable integer ids, never VM pointers.
                a32_load_u64_pair(&a, 0, image != NULL ? image_constant(image, k) : m->consts[k]);
                a32_store_r(&a, 0, ra);
            } else if (op == OP_LOADI) {
                int32_t imm = (int32_t)(ins >> 16 & 0xFFFFu) - SBX_BIAS;
                a32_load_u32(&a, 0, (uint32_t)imm);
                a32_mov_r(&a, 1, 11);
                a32_store_r(&a, 0, ra);
            } else if (op == OP_LOAD_PRIM) {
                a32_movw(&a, 0, rb);
                a32_movw(&a, 1, 0);
                a32_movt(&a, 1, 0xFFF9u); // VAL_TAG_PRIM_HI
                a32_store_r(&a, 0, ra);
            } else if (op == OP_ADDI || op == OP_JS_ADDI || op == OP_SUBI) {
                int8_t imm = (int8_t)(ins >> 24 & 0xFFu);
                a32_load_r(&a, 0, rb);
                a32_cmp_r(&a, 1, 11);
                uint32_t j_not_i32 = a32_emit_bcond(&a, A32_NE, 0);
                if (imm >= 0) {
                    a32_adds_imm8(&a, 0, 0, (uint32_t)imm);
                } else {
                    a32_subs_imm8(&a, 0, 0, (uint32_t)-((int32_t)imm));
                }
                uint32_t j_ov = a32_emit_bcond(&a, A32_VS, 0);
                a32_store_r(&a, 0, ra);
                uint32_t j_end = a32_emit_b(&a, 0);
                // R[rb] is intact, including on signed integer overflow.
                a32_patch_bcond(&a, j_not_i32, A32_NE, a.len);
                a32_patch_bcond(&a, j_ov, A32_VS, a.len);
                a32_load_r(&a, 0, rb);
                uint32_t other = a32_unbox_num_to_d(&a, 0, 0);
                a32_load_u32(&a, 2, (uint32_t)(int32_t)imm);
                a32_vmov_s_r(&a, 6, 2);
                a32_vcvt_f64_s32(&a, 1, 6);
                a32_vadd_f64(&a, 0, 0, 1);
                a32_store_f64_canon(&a, ra);
                uint32_t f_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, other, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, f_done, a.len);
                a32_patch_b(&a, j_end, a.len);
            } else if (op == OP_ADD || op == OP_SUB || op == OP_MUL) {
                a32_load_r(&a, 0, rb);
                a32_load_r(&a, 2, rc);
                // Fast path 1: both f64 (`hi < 0xFFF80000`)
                a32_cmp_r(&a, 1, 11);
                uint32_t j_a_not_f64 = a32_emit_bcond(&a, A32_HS, 0);
                a32_cmp_r(&a, 3, 11);
                uint32_t j_b_not_f64 = a32_emit_bcond(&a, A32_HS, 0);
                a32_vmov_d_rr(&a, 0, 0, 1);
                a32_vmov_d_rr(&a, 1, 2, 3);
                if (op == OP_ADD) {
                    a32_vadd_f64(&a, 0, 0, 1);
                } else if (op == OP_SUB) {
                    a32_vsub_f64(&a, 0, 0, 1);
                } else {
                    a32_vmul_f64(&a, 0, 0, 1);
                }
                a32_store_f64_canon(&a, ra);
                uint32_t j_done1 = a32_emit_b(&a, 0);
                // Fast path 2: both i32 (`hi == 0xFFF80000`)
                a32_patch_bcond(&a, j_a_not_f64, A32_HS, a.len);
                a32_patch_bcond(&a, j_b_not_f64, A32_HS, a.len);
                a32_cmp_r(&a, 1, 11);
                uint32_t j_mixed1 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_r(&a, 3, 11);
                uint32_t j_mixed2 = a32_emit_bcond(&a, A32_NE, 0);
                uint32_t j_i32_ov = 0;
                uint32_t j_mul_ov = 0xFFFFFFFFu;
                uint32_t j_zero_product = 0;
                if (op == OP_ADD) {
                    a32_adds_r(&a, 12, 0, 2);
                    j_i32_ov = a32_emit_bcond(&a, A32_VS, 0);
                    a32_mov_r(&a, 0, 12);
                } else if (op == OP_SUB) {
                    a32_subs_r(&a, 12, 0, 2);
                    j_i32_ov = a32_emit_bcond(&a, A32_VS, 0);
                    a32_mov_r(&a, 0, 12);
                } else {
                    a32_smull(&a, 12, 3, 0, 2);
                    a32_cmp_asr31(&a, 3, 12);
                    j_mul_ov = a32_emit_bcond(&a, A32_NE, 0);
                    a32_cmp_imm8(&a, 12, 0);
                    j_zero_product = a32_emit_bcond(&a, A32_EQ, 0); // use vmul to preserve -0
                    a32_mov_r(&a, 0, 12);
                }
                a32_mov_r(&a, 1, 11);
                a32_store_r(&a, 0, ra);
                uint32_t j_done2 = a32_emit_b(&a, 0);
                // Restore r3 = r11 if OP_MUL overflowed
                if (op == OP_MUL) {
                    a32_patch_bcond(&a, j_mul_ov, A32_NE, a.len);
                    a32_patch_bcond(&a, j_zero_product, A32_EQ, a.len);
                    a32_mov_r(&a, 3, 11);
                } else {
                    a32_patch_bcond(&a, j_i32_ov, A32_VS, a.len);
                }
                // Path 3: mixed i32 + f64 (or i32 overflow -> f64)
                a32_patch_bcond(&a, j_mixed1, A32_NE, a.len);
                a32_patch_bcond(&a, j_mixed2, A32_NE, a.len);
                uint32_t jb1 = a32_unbox_num_to_d(&a, 0, 0);
                uint32_t jb2 = a32_unbox_num_to_d(&a, 2, 1);
                if (op == OP_ADD) {
                    a32_vadd_f64(&a, 0, 0, 1);
                } else if (op == OP_SUB) {
                    a32_vsub_f64(&a, 0, 0, 1);
                } else {
                    a32_vmul_f64(&a, 0, 0, 1);
                }
                a32_store_f64_canon(&a, ra);
                uint32_t j_done3 = a32_emit_b(&a, 0);
                // Non-numeric addition may still be simple concatenation.
                a32_patch_bcond(&a, jb1, A32_NE, a.len);
                a32_patch_bcond(&a, jb2, A32_NE, a.len);
                if (op == OP_ADD) {
                    a32_state_osr_step(self, &a, ins, rel);
                } else {
                    a32_emit_bail(&a, rel);
                }
                a32_patch_b(&a, j_done1, a.len);
                a32_patch_b(&a, j_done2, a.len);
                a32_patch_b(&a, j_done3, a.len);
            } else if (op == OP_MOD) {
                // Fast path: non-negative i32 % positive i32 via Cortex-A7 hardware SDIV + MLS
                a32_load_r(&a, 0, rb);
                a32_load_r(&a, 2, rc);
                a32_cmp_r(&a, 1, 11);
                uint32_t j_b1 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_r(&a, 3, 11);
                uint32_t j_b2 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_imm8(&a, 0, 0);
                uint32_t j_b3 = a32_emit_bcond(&a, A32_LT, 0); // a < 0 -> bail (-0 / signed semantics)
                a32_cmp_imm8(&a, 2, 0);
                uint32_t j_b4 = a32_emit_bcond(&a, A32_LE, 0); // b <= 0 -> bail (div-by-0 / neg)
                a32_sdiv_r(&a, 12, 0, 2);
                a32_mls_r(&a, 0, 12, 2, 0);
                a32_mov_r(&a, 1, 11);
                a32_store_r(&a, 0, ra);
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_b1, A32_NE, a.len);
                a32_patch_bcond(&a, j_b2, A32_NE, a.len);
                a32_patch_bcond(&a, j_b3, A32_LT, a.len);
                a32_patch_bcond(&a, j_b4, A32_LE, a.len);
                // Numeric remainder uses fmod for exact signed zero,
                // NaN and large quotients. The leaf cannot allocate.
                a32_push_mask(&a, 0x5000u); // r12, lr (AAPCS alignment)
                a32_ldr_imm(&a, 12, 10, self->off_env_rem);
                a32_blx(&a, 12);
                a32_pop_mask(&a, 0x5000u);
                a32_cmp_r(&a, 1, 11);
                uint32_t numeric = a32_emit_bcond(&a, A32_LO, 0);
                a32_emit_bail(&a, rel);
                a32_patch_bcond(&a, numeric, A32_LO, a.len);
                a32_store_r(&a, 0, ra);
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_DIV) {
                a32_load_r(&a, 0, rb);
                a32_load_r(&a, 2, rc);
                uint32_t jb1 = a32_unbox_num_to_d(&a, 0, 0);
                uint32_t jb2 = a32_unbox_num_to_d(&a, 2, 1);
                a32_vdiv_f64(&a, 0, 0, 1);
                a32_store_f64_canon(&a, ra);
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb1, A32_NE, a.len);
                a32_patch_bcond(&a, jb2, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_SQRT) {
                a32_load_r(&a, 0, rb);
                uint32_t jb1 = a32_unbox_num_to_d(&a, 0, 0);
                a32_vsqrt_f64(&a, 0, 0);
                a32_store_f64_canon(&a, ra);
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb1, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_ABS) {
                a32_load_r(&a, 0, rb);
                uint32_t jb1 = a32_unbox_num_to_d(&a, 0, 0);
                a32_vabs_f64(&a, 0, 0);
                a32_store_f64_canon(&a, ra);
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb1, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_FLOOR || op == OP_ROUND) {
                a32_load_r(&a, 0, rb);
                a32_cmp_r(&a, 1, 11);
                uint32_t j_not_i32 = a32_emit_bcond(&a, A32_NE, 0);
                a32_store_r(&a, 0, ra);
                uint32_t j_done1 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_not_i32, A32_NE, a.len);
                uint32_t j_bail1 = a32_emit_bcond(&a, A32_HI, 0); // non-number
                a32_vmov_d_rr(&a, 0, 0, 1);
                a32_vcmp_f64(&a, 0, 0);
                a32_vmrs_apsr(&a);
                uint32_t j_bail2 = a32_emit_bcond(&a, A32_VS, 0); // NaN -> bail
                if (op == OP_ROUND) {
                    a32_movw(&a, 2, 0);
                    a32_movw(&a, 3, 0);
                    a32_movt(&a, 3, 0x3FE0u); // 0.5
                    a32_vmov_d_rr(&a, 1, 2, 3);
                    a32_vadd_f64(&a, 0, 0, 1);
                }
                // Check |d0| < 2147483647.0 and d0 != 0.0 (preserves -0.0)
                a32_vcmp_f64_zero(&a, 0);
                a32_vmrs_apsr(&a);
                uint32_t j_bail3 = a32_emit_bcond(&a, A32_EQ, 0);
                a32_vabs_f64(&a, 2, 0);
                a32_load_u32(&a, 2, 0xFFC00000u);
                a32_load_u32(&a, 3, 0x41DFFFFFu);
                a32_vmov_d_rr(&a, 1, 2, 3);
                a32_vcmp_f64(&a, 2, 1);
                a32_vmrs_apsr(&a);
                uint32_t j_bail4 = a32_emit_bcond(&a, A32_GE, 0);
                // Exact floor(d0) via VFPv4 trunc-to-zero + adjustment when d0 < trunc(d0)
                a32_vcvt_s32_f64(&a, 4, 0); // s4 = (i32)trunc(d0)
                a32_vmov_r_s(&a, 0, 4);     // r0 = trunc
                a32_vcvt_f64_s32(&a, 1, 4); // d1 = (f64)trunc
                a32_vcmp_f64(&a, 0, 1);
                a32_vmrs_apsr(&a);
                uint32_t j_no_dec = a32_emit_bcond(&a, A32_GE, 0);
                a32_sub_imm8(&a, 0, 0, 1);
                a32_patch_bcond(&a, j_no_dec, A32_GE, a.len);
                a32_mov_r(&a, 1, 11);
                a32_store_r(&a, 0, ra);
                uint32_t j_done2 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_bail1, A32_HI, a.len);
                a32_patch_bcond(&a, j_bail2, A32_VS, a.len);
                a32_patch_bcond(&a, j_bail3, A32_EQ, a.len);
                a32_patch_bcond(&a, j_bail4, A32_GE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done1, a.len);
                a32_patch_b(&a, j_done2, a.len);
            } else if (op == OP_NEG) {
                a32_load_r(&a, 0, rb);
                uint32_t jb1 = a32_unbox_num_to_d(&a, 0, 0);
                a32_vneg_f64(&a, 0, 0);
                a32_store_f64_canon(&a, ra);
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb1, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_BIT_AND || op == OP_BIT_OR || op == OP_BIT_XOR || op == OP_SHL ||
                       op == OP_SHR) {
                a32_load_r(&a, 0, rb);
                a32_load_r(&a, 2, rc);
                uint32_t b1 = a32_unbox_to_i32(&a, 0);
                uint32_t c1 = a32_unbox_to_i32(&a, 2);
                if (op == OP_BIT_AND) {
                    a32_and_r(&a, 0, 0, 2);
                } else if (op == OP_BIT_OR) {
                    a32_orr_r(&a, 0, 0, 2);
                } else if (op == OP_BIT_XOR) {
                    a32_eor_r(&a, 0, 0, 2);
                } else if (op == OP_SHL) {
                    a32_and_imm8(&a, 2, 2, 31);
                    a32_lsl_r(&a, 0, 0, 2);
                } else {
                    a32_and_imm8(&a, 2, 2, 31);
                    a32_asr_r(&a, 0, 0, 2);
                }
                a32_mov_r(&a, 1, 11);
                a32_store_r(&a, 0, ra);
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, b1, A32_HI, a.len);
                a32_patch_bcond(&a, c1, A32_HI, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_EQ || op == OP_NE) {
                a32_load_r(&a, 0, rb);
                a32_load_r(&a, 2, rc);
                uint32_t cc_t = op == OP_EQ ? A32_EQ : A32_NE;
                // Fast path 1: both i32 (`r1 == r11 && r3 == r11`)
                a32_cmp_r(&a, 1, 11);
                uint32_t j_ni1 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_r(&a, 3, 11);
                uint32_t j_ni2 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_r(&a, 0, 2);
                uint32_t j_it = a32_emit_bcond(&a, cc_t, 0);
                a32_movw(&a, 0, 2); // JS_FALSE
                uint32_t j_id = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_it, cc_t, a.len);
                a32_movw(&a, 0, 3); // JS_TRUE
                a32_patch_b(&a, j_id, a.len);
                a32_movw(&a, 1, 0);
                a32_movt(&a, 1, 0xFFF9u);
                a32_store_r(&a, 0, ra);
                uint32_t j_done1 = a32_emit_b(&a, 0);
                // Fast path 2: both prim (bool/null/undef: `r1 - r11 == 0x10000 && r3 == r1`)
                a32_patch_bcond(&a, j_ni1, A32_NE, a.len);
                a32_patch_bcond(&a, j_ni2, A32_NE, a.len);
                a32_sub_r(&a, 12, 1, 11);
                a32_cmp_imm_shl16(&a, 12, 1);
                uint32_t j_np1 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_r(&a, 1, 3);
                uint32_t j_np2 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_imm8(&a, 0, 3); // extended primitives may need value comparison
                uint32_t j_extended = a32_emit_bcond(&a, A32_HI, 0);
                a32_cmp_r(&a, 0, 2);
                uint32_t j_pt = a32_emit_bcond(&a, cc_t, 0);
                a32_movw(&a, 0, 2);
                uint32_t j_pd = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_pt, cc_t, a.len);
                a32_movw(&a, 0, 3);
                a32_patch_b(&a, j_pd, a.len);
                a32_movw(&a, 1, 0);
                a32_movt(&a, 1, 0xFFF9u);
                a32_store_r(&a, 0, ra);
                uint32_t j_done2 = a32_emit_b(&a, 0);
                // Fast path 3: numeric f64/i32 mix
                a32_patch_bcond(&a, j_np1, A32_NE, a.len);
                a32_patch_bcond(&a, j_np2, A32_NE, a.len);
                uint32_t jb1 = a32_unbox_num_to_d(&a, 0, 0);
                uint32_t jb2 = a32_unbox_num_to_d(&a, 2, 1);
                a32_vcmp_f64(&a, 0, 1);
                a32_vmrs_apsr(&a);
                uint32_t j_nan = a32_emit_bcond(&a, A32_VS, 0);
                uint32_t j_ft = a32_emit_bcond(&a, cc_t, 0);
                // false (for EQ) or true (for NE when NaN)
                a32_movw(&a, 0, 2);
                uint32_t j_fd1 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_nan, A32_VS, a.len);
                a32_movw(&a, 0, op == OP_EQ ? 2u : 3u);
                uint32_t j_fd2 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_ft, cc_t, a.len);
                a32_movw(&a, 0, 3);
                a32_patch_b(&a, j_fd1, a.len);
                a32_patch_b(&a, j_fd2, a.len);
                a32_movw(&a, 1, 0);
                a32_movt(&a, 1, 0xFFF9u);
                a32_store_r(&a, 0, ra);
                uint32_t j_done3 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_extended, A32_HI, a.len);
                a32_patch_bcond(&a, jb1, A32_NE, a.len);
                a32_patch_bcond(&a, jb2, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done1, a.len);
                a32_patch_b(&a, j_done2, a.len);
                a32_patch_b(&a, j_done3, a.len);
            } else if (op == OP_LT || op == OP_LE) {
                a32_load_r(&a, 0, rb);
                a32_load_r(&a, 2, rc);
                uint32_t cc_true = op == OP_LT ? A32_LT : A32_LE;
                // Fast i32 compare
                a32_cmp_r(&a, 1, 11);
                uint32_t j_ni1 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_r(&a, 3, 11);
                uint32_t j_ni2 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_r(&a, 0, 2);
                uint32_t j_it = a32_emit_bcond(&a, cc_true, 0);
                a32_movw(&a, 0, 2); // JS_FALSE lo
                uint32_t j_id = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_it, cc_true, a.len);
                a32_movw(&a, 0, 3); // JS_TRUE lo
                a32_patch_b(&a, j_id, a.len);
                a32_movw(&a, 1, 0);
                a32_movt(&a, 1, 0xFFF9u);
                a32_store_r(&a, 0, ra);
                uint32_t j_done1 = a32_emit_b(&a, 0);
                // f64 compare
                a32_patch_bcond(&a, j_ni1, A32_NE, a.len);
                a32_patch_bcond(&a, j_ni2, A32_NE, a.len);
                uint32_t jb1 = a32_unbox_num_to_d(&a, 0, 0);
                uint32_t jb2 = a32_unbox_num_to_d(&a, 2, 1);
                a32_vcmp_f64(&a, 0, 1);
                a32_vmrs_apsr(&a);
                uint32_t j_nan = a32_emit_bcond(&a, A32_VS, 0);
                uint32_t j_ft = a32_emit_bcond(&a, cc_true, 0);
                a32_patch_bcond(&a, j_nan, A32_VS, a.len);
                a32_movw(&a, 0, 2); // JS_FALSE
                uint32_t j_fd = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_ft, cc_true, a.len);
                a32_movw(&a, 0, 3); // JS_TRUE
                a32_patch_b(&a, j_fd, a.len);
                a32_movw(&a, 1, 0);
                a32_movt(&a, 1, 0xFFF9u);
                a32_store_r(&a, 0, ra);
                uint32_t j_done2 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb1, A32_NE, a.len);
                a32_patch_bcond(&a, jb2, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done1, a.len);
                a32_patch_b(&a, j_done2, a.len);
            } else if (op == OP_JMP) {
                int32_t off = dec_sbx(ins);
                uint32_t target_bc = (uint32_t)((int32_t)rel + 1 + off);
                uint32_t jidx = a32_emit_b(&a, 0);
                if (patch_cnt < max_patches) {
                    A32JumpPatch patch = {0};
                    patch.ins_idx = jidx;
                    patch.target_bc = target_bc;
                    patch.kind = 0;
                    patch.cond = 0;
                    patches[patch_cnt] = patch;
                    patch_cnt += 1;
                }
            } else if (op == OP_JMP_FALSE || op == OP_JMP_TRUE) {
                int32_t off = dec_sbx(ins);
                uint32_t target_bc = (uint32_t)((int32_t)rel + 1 + off);
                a32_load_r(&a, 0, ra);
                a32_cmp_r(&a, 1, 11);
                uint32_t j_not_i32 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_imm8(&a, 0, 0);
                uint32_t j_i32_take = a32_emit_bcond(&a, op == OP_JMP_FALSE ? A32_EQ : A32_NE, 0);
                uint32_t j_done1 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_not_i32, A32_NE, a.len);
                a32_sub_r(&a, 12, 1, 11);
                a32_cmp_imm_shl16(&a, 12, 1); // VAL_TAG_PRIM_HI - VAL_TAG_INT32_HI = 0x10000
                uint32_t j_bail = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_imm8(&a, 0, 3); // JS_TRUE lo == 3
                uint32_t j_extended = a32_emit_bcond(&a, A32_HI, 0);
                uint32_t j_prim_take = a32_emit_bcond(&a, op == OP_JMP_FALSE ? A32_NE : A32_EQ, 0);
                uint32_t j_done2 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_extended, A32_HI, a.len);
                a32_patch_bcond(&a, j_bail, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_bcond(&a, j_i32_take, op == OP_JMP_FALSE ? A32_EQ : A32_NE, a.len);
                a32_patch_bcond(&a, j_prim_take, op == OP_JMP_FALSE ? A32_NE : A32_EQ, a.len);
                uint32_t jidx = a32_emit_b(&a, 0);
                if (patch_cnt < max_patches) {
                    A32JumpPatch patch = {0};
                    patch.ins_idx = jidx;
                    patch.target_bc = target_bc;
                    patch.kind = 0;
                    patch.cond = 0;
                    patches[patch_cnt] = patch;
                    patch_cnt += 1;
                }
                a32_patch_b(&a, j_done1, a.len);
                a32_patch_b(&a, j_done2, a.len);
            } else if (op == OP_FOR_LT_INC) {
                int32_t off = dec_sbx(ins);
                uint32_t target_bc = (uint32_t)((int32_t)rel + 1 + off);
                a32_load_r(&a, 0, ra);
                a32_load_r(&a, 2, ra + 1u);
                a32_cmp_r(&a, 1, 11);
                uint32_t j_b1 = a32_emit_bcond(&a, A32_NE, 0);
                a32_cmp_r(&a, 3, 11);
                uint32_t j_b2 = a32_emit_bcond(&a, A32_NE, 0);
                a32_adds_imm8(&a, 0, 0, 1);
                uint32_t j_ov = a32_emit_bcond(&a, A32_VS, 0);
                a32_store_r(&a, 0, ra);
                a32_cmp_r(&a, 0, 2);
                uint32_t j_loop = a32_emit_bcond(&a, A32_LT, 0);
                if (patch_cnt < max_patches) {
                    A32JumpPatch patch = {0};
                    patch.ins_idx = j_loop;
                    patch.target_bc = target_bc;
                    patch.kind = 1;
                    patch.cond = (uint8_t)A32_LT;
                    patches[patch_cnt] = patch;
                    patch_cnt += 1;
                }
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, j_b1, A32_NE, a.len);
                a32_patch_bcond(&a, j_b2, A32_NE, a.len);
                a32_patch_bcond(&a, j_ov, A32_VS, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_LEN) {
                a32_state_leaf(self, &a, ins, rel, 0);
            } else if (op == OP_GET_PROP || op == OP_SET_PROP) {
                // A descriptor, proxy or host hook can replace a data
                // property without changing the receiver's shape.
                if (ic_base == NULL || rc >= (uint32_t)fp->ic_count) {
                    a32_emit_bail(&a, rel);
                    continue;
                }
                const IcEntry *ic = &ic_base[rc];
                if (ic->shape_id == NO_PROTO || ic->holder_obj != NO_PROTO ||
                    (uint32_t)ic->slot_idx >= OBJ_INLINE_SLOTS) {
                    if (op == OP_GET_PROP && (ic->holder_obj == NO_PROTO || (ic->slot_idx & 0x8000u) == 0)) {
                        a32_state_leaf(self, &a, ins, rel, fp->ic_base + rc);
                    } else {
                        a32_state_osr_step(self, &a, ins, rel);
                    }
                    continue;
                }
                bool store = op == OP_SET_PROP;
                a32_load_r(&a, 0, store ? ra : rb);
                a32_sub_r(&a, 12, 1, 11);
                a32_cmp_imm_shl16(&a, 12, 2);
                uint32_t jb_tag = a32_emit_bcond(&a, A32_NE, 0);
                uint32_t jb_global = 0;
                if (store) {
                    // Assignments on globalThis also update identifier bindings.
                    a32_ldr_imm(&a, 3, 10, self->off_env_global_obj);
                    a32_cmp_r(&a, 0, 3);
                    jb_global = a32_emit_bcond(&a, A32_EQ, 0);
                }
                a32_load_u32(&a, 2, self->sz_obj);
                a32_mul_r(&a, 2, 0, 2);
                a32_add_r(&a, 2, 6, 2);
                a32_ldr_imm(&a, 3, 2, self->off_obj_aux);
                a32_ldrb_imm(&a, 12, 2, self->off_obj_special);
                a32_orr_r(&a, 3, 3, 12);
                a32_ldrh_imm(&a, 12, 2, self->off_obj_native);
                a32_orr_r(&a, 3, 3, 12);
                if (store) {
                    a32_ldrb_imm(&a, 12, 2, self->off_obj_integrity);
                    a32_orr_r(&a, 3, 3, 12);
                }
                a32_cmp_imm8(&a, 3, 0);
                uint32_t jb_special = a32_emit_bcond(&a, A32_NE, 0);
                a32_ldr_imm(&a, 3, 2, self->off_obj_shape);
                if (ic->shape_id <= 255u) {
                    a32_cmp_imm8(&a, 3, ic->shape_id);
                } else {
                    a32_load_u32(&a, 12, ic->shape_id);
                    a32_cmp_r(&a, 3, 12);
                }
                uint32_t jb_shape = a32_emit_bcond(&a, A32_NE, 0);
                uint32_t slot_off = self->off_obj_slots + (uint32_t)ic->slot_idx * 8;
                if (store) {
                    a32_load_r(&a, 0, rb);
                    a32_strd_off(&a, 0, 2, slot_off);
                } else {
                    a32_ldrd_off(&a, 0, 2, slot_off);
                    a32_store_r(&a, 0, ra);
                }
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb_tag, A32_NE, a.len);
                if (store) {
                    a32_patch_bcond(&a, jb_global, A32_EQ, a.len);
                }
                a32_patch_bcond(&a, jb_special, A32_NE, a.len);
                a32_patch_bcond(&a, jb_shape, A32_NE, a.len);
                if (store) {
                    a32_emit_bail(&a, rel);
                } else {
                    a32_state_leaf(self, &a, ins, rel, fp->ic_base + rc);
                }
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_GET_ELEM) {
                a32_load_r(&a, 0, rb); // container: r0=id, r1=tag_hi
                a32_load_r(&a, 2, rc); // idx: r2=idx, r3=tag_hi
                a32_cmp_r(&a, 3, 11);
                uint32_t jb_idx = a32_emit_bcond(&a, A32_NE, 0);
                a32_sub_r(&a, 12, 1, 11);
                a32_cmp_imm_shl16(&a, 12, 3); // VAL_TAG_ARR (0x30000)
                uint32_t j_not_arr = a32_emit_bcond(&a, A32_NE, 0);
                // Path A: JsArray
                a32_load_u32(&a, 1, self->sz_arr);
                a32_mul_r(&a, 1, 0, 1);
                if (self->guarded) {
                    a32_ldr_imm(&a, 12, 10, self->off_env_arrs);
                }
                a32_add_r(&a, 1, self->guarded ? 12u : 8u, 1); // r1 = &arrs[aid]
                a32_ldrb_imm(&a, 3, 1, self->off_arr_indexed);
                a32_cmp_imm8(&a, 3, 0);
                uint32_t jb_arr_desc = a32_emit_bcond(&a, A32_NE, 0);
                a32_ldr_imm(&a, 3, 1, self->off_arr_len);
                a32_cmp_r(&a, 2, 3);
                uint32_t jb_arr_oob = a32_emit_bcond(&a, A32_HS, 0);
                a32_ldr_imm(&a, 1, 1, self->off_arr_data);
                a32_add_lsl3(&a, 12, 1, 2);
                a32_ldrd_imm(&a, 0, 12, 0);
                a32_cmp_imm8(&a, 0, (uint32_t)JS_HOLE_V);
                uint32_t j_present = a32_emit_bcond(&a, A32_NE, 0);
                a32_load_u32(&a, 3, (uint32_t)(JS_HOLE_V >> 32));
                a32_cmp_r(&a, 1, 3);
                uint32_t jb_hole = a32_emit_bcond(&a, A32_EQ, 0); // may inherit an indexed property
                a32_patch_bcond(&a, j_present, A32_NE, a.len);
                a32_store_r(&a, 0, ra);
                uint32_t j_done_arr = a32_emit_b(&a, 0);
                // Path B: JsTypedArray
                a32_patch_bcond(&a, j_not_arr, A32_NE, a.len);
                a32_cmp_imm_shl16(&a, 12, 6); // VAL_TAG_TYPED (0x60000)
                uint32_t jb_tag = a32_emit_bcond(&a, A32_NE, 0);
                a32_load_u32(&a, 1, self->sz_ta);
                a32_mul_r(&a, 1, 0, 1);
                a32_add_r(&a, 1, 7, 1); // r1 = &typeds[tid]
                a32_ldr_imm(&a, 3, 1, self->off_ta_len);
                a32_cmp_r(&a, 2, 3);
                uint32_t jb_ta_oob = a32_emit_bcond(&a, A32_HS, 0);
                a32_ldrb_imm(&a, 3, 1, self->off_ta_kind);
                a32_ldr_imm(&a, 1, 1, self->off_ta_data);
                // kind == 0 (Uint8Array)
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_UINT8);
                uint32_t j_not_u8 = a32_emit_bcond(&a, A32_NE, 0);
                a32_ldrb_reg(&a, 0, 1, 2);
                a32_mov_r(&a, 1, 11);
                a32_store_r(&a, 0, ra);
                uint32_t j_done_u8 = a32_emit_b(&a, 0);
                // kind == 2 (Float32Array)
                a32_patch_bcond(&a, j_not_u8, A32_NE, a.len);
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_FLOAT32);
                uint32_t j_not_f32 = a32_emit_bcond(&a, A32_NE, 0);
                a32_add_lsl2(&a, 12, 1, 2);
                a32_vldr_s0(&a, 12);
                a32_vcvt_f64_f32(&a, 0, 0);
                a32_store_f64_canon(&a, ra);
                uint32_t j_done_f32 = a32_emit_b(&a, 0);
                // kind == 1 (Int32Array)
                a32_patch_bcond(&a, j_not_f32, A32_NE, a.len);
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_INT32);
                uint32_t j_not_i32 = a32_emit_bcond(&a, A32_NE, 0);
                a32_ldr_lsl2(&a, 0, 1, 2);
                a32_mov_r(&a, 1, 11);
                a32_store_r(&a, 0, ra);
                uint32_t j_done_i32 = a32_emit_b(&a, 0);
                // kind == 3 (Float64Array)
                a32_patch_bcond(&a, j_not_i32, A32_NE, a.len);
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_FLOAT64);
                uint32_t j_not_f64 = a32_emit_bcond(&a, A32_NE, 0);
                a32_add_lsl3(&a, 12, 1, 2);
                a32_ldrd_imm(&a, 0, 12, 0);
                a32_vmov_d_rr(&a, 0, 0, 1);
                a32_store_f64_canon(&a, ra);
                uint32_t j_done_f64 = a32_emit_b(&a, 0);
                // kind == 4 (Uint32Array: fast path for < 0x80000000, bail to VM if high bit set)
                a32_patch_bcond(&a, j_not_f64, A32_NE, a.len);
                // Narrow and non-numeric views have different strides.
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_UINT32);
                uint32_t jb_kind = a32_emit_bcond(&a, A32_NE, 0);
                a32_ldr_lsl2(&a, 0, 1, 2);
                a32_cmp_imm8(&a, 0, 0);
                uint32_t jb_u32_hi = a32_emit_bcond(&a, A32_LT, 0);
                a32_mov_r(&a, 1, 11);
                a32_store_r(&a, 0, ra);
                uint32_t j_done_u32 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb_idx, A32_NE, a.len);
                a32_patch_bcond(&a, jb_arr_desc, A32_NE, a.len);
                a32_patch_bcond(&a, jb_arr_oob, A32_HS, a.len);
                a32_patch_bcond(&a, jb_hole, A32_EQ, a.len);
                a32_patch_bcond(&a, jb_tag, A32_NE, a.len);
                a32_patch_bcond(&a, jb_ta_oob, A32_HS, a.len);
                a32_patch_bcond(&a, jb_kind, A32_NE, a.len);
                a32_patch_bcond(&a, jb_u32_hi, A32_LT, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done_arr, a.len);
                a32_patch_b(&a, j_done_u8, a.len);
                a32_patch_b(&a, j_done_f32, a.len);
                a32_patch_b(&a, j_done_i32, a.len);
                a32_patch_b(&a, j_done_f64, a.len);
                a32_patch_b(&a, j_done_u32, a.len);
            } else if (op == OP_SET_ELEM) {
                a32_load_r(&a, 0, ra); // container
                a32_load_r(&a, 2, rb); // idx
                a32_cmp_r(&a, 3, 11);
                uint32_t jb_idx = a32_emit_bcond(&a, A32_NE, 0);
                a32_sub_r(&a, 12, 1, 11);
                a32_cmp_imm_shl16(&a, 12, 3); // VAL_TAG_ARR
                uint32_t j_not_arr = a32_emit_bcond(&a, A32_NE, 0);
                // Path A: JsArray
                a32_load_u32(&a, 1, self->sz_arr);
                a32_mul_r(&a, 1, 0, 1);
                if (self->guarded) {
                    a32_ldr_imm(&a, 12, 10, self->off_env_arrs);
                }
                a32_add_r(&a, 1, self->guarded ? 12u : 8u, 1);
                a32_ldrb_imm(&a, 3, 1, self->off_arr_indexed);
                a32_cmp_imm8(&a, 3, 0);
                uint32_t jb_arr_desc = a32_emit_bcond(&a, A32_NE, 0);
                a32_ldr_imm(&a, 3, 1, self->off_arr_len);
                a32_cmp_r(&a, 2, 3);
                uint32_t jb_arr_oob = a32_emit_bcond(&a, A32_HS, 0);
                a32_ldr_imm(&a, 1, 1, self->off_arr_data);
                a32_add_lsl3(&a, 2, 1, 2); // r2 = &data[idx] (safe from load_r's r12!)
                a32_ldrd_imm(&a, 0, 2, 0);
                a32_cmp_imm8(&a, 0, (uint32_t)JS_HOLE_V);
                uint32_t j_present = a32_emit_bcond(&a, A32_NE, 0);
                a32_load_u32(&a, 3, (uint32_t)(JS_HOLE_V >> 32));
                a32_cmp_r(&a, 1, 3);
                uint32_t jb_hole = a32_emit_bcond(&a, A32_EQ, 0);
                a32_patch_bcond(&a, j_present, A32_NE, a.len);
                a32_load_r(&a, 0, rc);
                a32_strd_imm(&a, 0, 2, 0);
                uint32_t j_done_arr = a32_emit_b(&a, 0);
                // Path B: JsTypedArray
                a32_patch_bcond(&a, j_not_arr, A32_NE, a.len);
                a32_cmp_imm_shl16(&a, 12, 6); // VAL_TAG_TYPED
                uint32_t jb_tag = a32_emit_bcond(&a, A32_NE, 0);
                a32_load_u32(&a, 1, self->sz_ta);
                a32_mul_r(&a, 1, 0, 1);
                a32_add_r(&a, 1, 7, 1);
                a32_ldr_imm(&a, 3, 1, self->off_ta_len);
                a32_cmp_r(&a, 2, 3);
                uint32_t jb_ta_oob = a32_emit_bcond(&a, A32_HS, 0);
                a32_ldr_imm(&a, 3, 1, self->off_ta_flags);
                a32_cmp_imm8(&a, 3, 0);
                uint32_t jb_special_view = a32_emit_bcond(&a, A32_NE, 0);
                a32_ldrb_imm(&a, 3, 1, self->off_ta_kind);
                a32_ldr_imm(&a, 1, 1, self->off_ta_data);
                // kind == 0 (Uint8Array)
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_UINT8);
                uint32_t j_not_u8 = a32_emit_bcond(&a, A32_NE, 0);
                a32_add_r(&a, 2, 1, 2);
                a32_load_r(&a, 0, rc);
                a32_cmp_r(&a, 1, 11);
                uint32_t jb_u8_v = a32_emit_bcond(&a, A32_NE, 0);
                a32_strb_imm(&a, 0, 2, 0);
                uint32_t j_done_u8 = a32_emit_b(&a, 0);
                // kind == 2 (Float32Array)
                a32_patch_bcond(&a, j_not_u8, A32_NE, a.len);
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_FLOAT32);
                uint32_t j_not_f32 = a32_emit_bcond(&a, A32_NE, 0);
                a32_add_lsl2(&a, 2, 1, 2);
                a32_load_r(&a, 0, rc);
                uint32_t jb_f32_v = a32_unbox_num_to_d(&a, 0, 0);
                a32_vcvt_f32_f64(&a, 0, 0);
                a32_vstr_s0(&a, 2);
                uint32_t j_done_f32 = a32_emit_b(&a, 0);
                // kind == 1 (Int32Array)
                a32_patch_bcond(&a, j_not_f32, A32_NE, a.len);
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_INT32);
                uint32_t j_not_i32 = a32_emit_bcond(&a, A32_NE, 0);
                a32_add_lsl2(&a, 2, 1, 2);
                a32_load_r(&a, 0, rc);
                a32_cmp_r(&a, 1, 11);
                uint32_t jb_i32_v = a32_emit_bcond(&a, A32_NE, 0);
                a32_str_imm(&a, 0, 2, 0);
                uint32_t j_done_i32 = a32_emit_b(&a, 0);
                // kind == 3 (Float64Array)
                a32_patch_bcond(&a, j_not_i32, A32_NE, a.len);
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_FLOAT64);
                uint32_t j_not_f64 = a32_emit_bcond(&a, A32_NE, 0);
                a32_add_lsl3(&a, 2, 1, 2);
                a32_load_r(&a, 0, rc);
                uint32_t jb_f64_v = a32_unbox_num_to_d(&a, 0, 0);
                a32_vmov_rr_d(&a, 0, 1, 0);
                a32_strd_imm(&a, 0, 2, 0);
                uint32_t j_done_f64 = a32_emit_b(&a, 0);
                // kind == 4 (Uint32Array: i32 fast path -> 32-bit store)
                a32_patch_bcond(&a, j_not_f64, A32_NE, a.len);
                // Narrow and non-numeric views have different strides.
                a32_cmp_imm8(&a, 3, (uint32_t)TYPED_UINT32);
                uint32_t jb_kind = a32_emit_bcond(&a, A32_NE, 0);
                a32_add_lsl2(&a, 2, 1, 2);
                a32_load_r(&a, 0, rc);
                a32_cmp_r(&a, 1, 11);
                uint32_t jb_u32_v = a32_emit_bcond(&a, A32_NE, 0);
                a32_str_imm(&a, 0, 2, 0);
                uint32_t j_done_u32 = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb_idx, A32_NE, a.len);
                a32_patch_bcond(&a, jb_arr_desc, A32_NE, a.len);
                a32_patch_bcond(&a, jb_arr_oob, A32_HS, a.len);
                a32_patch_bcond(&a, jb_hole, A32_EQ, a.len);
                a32_patch_bcond(&a, jb_tag, A32_NE, a.len);
                a32_patch_bcond(&a, jb_ta_oob, A32_HS, a.len);
                a32_patch_bcond(&a, jb_kind, A32_NE, a.len);
                a32_patch_bcond(&a, jb_special_view, A32_NE, a.len);
                a32_patch_bcond(&a, jb_u8_v, A32_NE, a.len);
                a32_patch_bcond(&a, jb_f32_v, A32_NE, a.len);
                a32_patch_bcond(&a, jb_i32_v, A32_NE, a.len);
                a32_patch_bcond(&a, jb_f64_v, A32_NE, a.len);
                a32_patch_bcond(&a, jb_u32_v, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done_arr, a.len);
                a32_patch_b(&a, j_done_u8, a.len);
                a32_patch_b(&a, j_done_f32, a.len);
                a32_patch_b(&a, j_done_i32, a.len);
                a32_patch_b(&a, j_done_f64, a.len);
                a32_patch_b(&a, j_done_u32, a.len);
            } else if (op == OP_GET_GLOBAL || op == OP_SET_GLOBAL) {
                uint32_t gidx = (uint32_t)dec_bx(ins);
                if (image != NULL) {
                    gidx = image->globals[gidx];
                }
                // Linked global indices have already passed validation.
                // An undefined slot can require a TDZ or property lookup.
                a32_ldr_imm(&a, 2, 10, self->off_env_globals);
                if (op == OP_GET_GLOBAL) {
                    a32_ldrd_off(&a, 0, 2, gidx * 8);
                    a32_sub_r(&a, 3, 1, 11);
                    a32_cmp_imm_shl16(&a, 3, 1); // primitive tag
                    a32_emit(&a, 0x03500000u);   // cmpeq r0,#0
                    uint32_t known = a32_emit_bcond(&a, A32_NE, 0);
                    a32_emit_bail(&a, rel);
                    a32_patch_bcond(&a, known, A32_NE, a.len);
                    a32_store_r(&a, 0, ra);
                } else {
                    // Global var writes may invoke a setter. Only plain,
                    // initialized mutable lexical slots can be stored.
                    a32_ldr_imm(&a, 1, 10, self->off_env_flags);
                    a32_load_u32(&a, 3, gidx);
                    a32_ldrb_reg(&a, 0, 1, 3);
                    a32_cmp_imm8(&a, 0, BIND_LET);
                    uint32_t mutable = a32_emit_bcond(&a, A32_EQ, 0);
                    a32_emit_bail(&a, rel);
                    a32_patch_bcond(&a, mutable, A32_EQ, a.len);
                    a32_load_r(&a, 0, ra);
                    a32_strd_off(&a, 0, 2, gidx * 8);
                }
            } else if (op == OP_GET_UPVAL) {
                // The outer closure often reads its first cell on every
                // recursive call. Other closures share this prototype.
                uint32_t cached = 0;
                if (rb == 0) {
                    a32_ldr_imm(&a, 2, 10, self->off_env_callable);
                    a32_cmp_r(&a, 2, 5);
                    uint32_t other = a32_emit_bcond(&a, A32_NE, 0);
                    a32_ldr_imm(&a, 2, 10, self->off_env_first_cell);
                    a32_cmp_imm8(&a, 2, 0);
                    uint32_t missing = a32_emit_bcond(&a, A32_EQ, 0);
                    a32_ldrd_imm(&a, 0, 2, 0);
                    cached = a32_emit_b(&a, 0);
                    a32_patch_bcond(&a, missing, A32_EQ, a.len);
                    a32_patch_bcond(&a, other, A32_NE, a.len);
                }
                // stack_slot is absolute even when a nested native caller reads it.
                a32_ldr_imm(&a, 2, 13, 0);
                a32_cmp_imm8(&a, 2, 0);
                uint32_t jb_null = a32_emit_bcond(&a, A32_EQ, 0);
                a32_ldr_imm(&a, 0, 2, rb * 4u);               // r0 = uid
                a32_ldr_imm(&a, 2, 10, self->off_env_upvals); // r2 = upvals*
                a32_load_u32(&a, 3, self->sz_uv);
                a32_mul_r(&a, 3, 0, 3);
                a32_add_r(&a, 2, 2, 3); // r2 = &upvals[uid]
                a32_ldrb_imm(&a, 3, 2, self->off_uv_open);
                a32_cmp_imm8(&a, 3, 0);
                uint32_t closed = a32_emit_bcond(&a, A32_EQ, 0);
                a32_ldr_imm(&a, 3, 2, self->off_uv_slot);
                a32_ldr_imm(&a, 2, 10, self->off_env_regs);
                a32_emit(&a, 0xE0822183u); // add r2,r2,r3,lsl #3
                a32_ldrd_imm(&a, 0, 2, 0);
                uint32_t ready = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, closed, A32_EQ, a.len);
                a32_ldrd_off(&a, 0, 2, self->off_uv_closed);
                a32_patch_b(&a, ready, a.len);
                if (cached != 0) {
                    a32_patch_b(&a, cached, a.len);
                }
                a32_store_r(&a, 0, ra);
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb_null, A32_EQ, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_SET_UPVAL) {
                a32_ldr_imm(&a, 2, 13, 0);
                a32_cmp_imm8(&a, 2, 0);
                uint32_t jb_null = a32_emit_bcond(&a, A32_EQ, 0);
                a32_ldr_imm(&a, 0, 2, ra * 4u); // r0 = uid
                a32_ldr_imm(&a, 2, 10, self->off_env_upvals);
                a32_load_u32(&a, 3, self->sz_uv);
                a32_mul_r(&a, 3, 0, 3);
                a32_add_r(&a, 2, 2, 3); // r2 = &upvals[uid]
                a32_ldrb_imm(&a, 3, 2, self->off_uv_open);
                a32_cmp_imm8(&a, 3, 0);
                uint32_t jb_open = a32_emit_bcond(&a, A32_NE, 0);
                a32_load_r(&a, 0, rb);
                a32_strd_off(&a, 0, 2, self->off_uv_closed);
                uint32_t j_done = a32_emit_b(&a, 0);
                a32_patch_bcond(&a, jb_null, A32_EQ, a.len);
                a32_patch_bcond(&a, jb_open, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_b(&a, j_done, a.len);
            } else if (op == OP_CALL_DIRECT) {
                // 255 marks an unpublished entry in fn_arities.
                if (rc == 255) {
                    a32_emit_bail(&a, rel);
                    continue;
                }
                if (image != NULL) {
                    rb += image->proto_base;
                }
                a32_ldr_imm(&a, 1, 13, 4);
                a32_cmp_imm8(&a, 1, 0);
                uint32_t j_budget = a32_emit_bcond(&a, A32_EQ, 0);
                a32_load_u32(&a, 12, rb);
                uint32_t direct = 0;
                uint32_t j_arity = 0;
                if (publish && rb == proto_idx && rc == (uint32_t)fp->arity) {
                    direct = pc0_ins;
                } else {
                    a32_ldr_imm(&a, 2, 10, self->off_env_arities);
                    a32_ldrb_reg(&a, 3, 2, 12);
                    a32_cmp_imm8(&a, 3, rc);
                    j_arity = a32_emit_bcond(&a, A32_NE, 0);
                    a32_ldr_imm(&a, 2, 10, self->off_env_entries);
                    a32_ldr_lsl2(&a, 3, 2, 12);
                }
                a32_sub_imm8(&a, 1, 1, 1);
                a32_movw(&a, 0, 0);
                uint32_t j_done = a32_call_child(&a, ra, direct, rel, self->off_env_child_pc, false);
                a32_patch_bcond(&a, j_budget, A32_EQ, a.len);
                if (j_arity != 0) {
                    a32_patch_bcond(&a, j_arity, A32_NE, a.len);
                }
                a32_emit_bail(&a, rel);
                a32_patch_bcond(&a, j_done, A32_EQ, a.len);
            } else if (op == OP_CALL || op == OP_CALL_METHOD) {
                if (op == OP_CALL_METHOD && rb > ra) {
                    a32_state_leaf(self, &a, ins, rel, 0);
                    continue;
                }
                uint32_t argc_v = op == OP_CALL ? rb : rc;
                if (argc_v == 255) {
                    a32_emit_bail(&a, rel);
                    continue;
                }
                a32_ldr_imm(&a, 12, 13, 4); // stack_budget
                a32_cmp_imm8(&a, 12, 0);
                uint32_t j_budget = a32_emit_bcond(&a, A32_EQ, 0);
                a32_load_r(&a, 0, ra); // r0=raw, r1=tag_hi
                a32_sub_r(&a, 12, 1, 11);
                a32_cmp_imm_shl16(&a, 12, 5); // VAL_TAG_FUNC (0xFFFD - 0xFFF8 = 5)
                uint32_t j_nfunc = a32_emit_bcond(&a, A32_NE, 0);
                // Eval recursion reads a mutable global or upvalue. Guard
                // the value, not the name or prototype, on every call.
                uint32_t j_self = 0;
                if (publish && op == OP_CALL && argc_v == (uint32_t)fp->arity) {
                    a32_cmp_r(&a, 0, 5);
                    uint32_t other = a32_emit_bcond(&a, A32_NE, 0);
                    a32_ldrd_imm(&a, 0, 13, 0);
                    a32_sub_imm8(&a, 1, 1, 1);
                    j_self = a32_call_child(&a, ra, pc0_ins, rel, self->off_env_child_pc, true);
                    a32_patch_bcond(&a, other, A32_NE, a.len);
                }
                a32_tst_r0_0xB0000000(&a); // NATIVE | CLASS | RESOLVER
                uint32_t j_special = a32_emit_bcond(&a, A32_NE, 0);
                a32_tst_r0_0x40000000(&a); // FUNC_CLOSURE_BIT
                uint32_t j_plain = a32_emit_bcond(&a, A32_EQ, 0);
                // Closure path: r0=child_proto, r2=child_upvals
                a32_bic_r0_0x40000000(&a); // r0 = cid
                a32_ldr_imm(&a, 1, 10, self->off_env_closures);
                a32_load_u32(&a, 2, self->sz_clo);
                a32_mul_r(&a, 2, 0, 2);
                a32_add_r(&a, 1, 1, 2); // r1 = &closures[cid]
                a32_ldrh_imm(&a, 2, 1, self->off_clo_ucnt);
                a32_cmp_imm8(&a, 2, CLO_INLINE_UPVALS);
                uint32_t j_biguv = a32_emit_bcond(&a, A32_GT, 0);
                a32_ldr_imm(&a, 0, 1, self->off_clo_proto);    // r0 = child_proto
                a32_add_const(&a, 2, 1, self->off_clo_inline); // r2 = &closures[cid].inline_upvals[0]
                uint32_t j_have_target = a32_emit_b(&a, 0);
                // Plain 0-upval function path
                a32_patch_bcond(&a, j_plain, A32_EQ, a.len);
                a32_movw(&a, 2, 0); // r2 = NULL
                a32_patch_b(&a, j_have_target, a.len);
                a32_ldr_imm(&a, 1, 10, self->off_env_arities);
                a32_ldrb_reg(&a, 3, 1, 0);
                a32_cmp_imm8(&a, 3, argc_v);
                uint32_t j_arity = a32_emit_bcond(&a, A32_NE, 0);
                a32_ldr_imm(&a, 1, 10, self->off_env_entries);
                a32_ldr_lsl2(&a, 3, 1, 0); // r3 = entry_ptr
                a32_ldr_imm(&a, 1, 13, 4);
                a32_sub_imm8(&a, 1, 1, 1); // r1 = child_budget
                a32_mov_r(&a, 0, 2);       // r0 = child_upvals
                uint32_t j_done = a32_call_child(&a, ra, 0, rel, self->off_env_child_pc, true);
                a32_patch_bcond(&a, j_budget, A32_EQ, a.len);
                a32_patch_bcond(&a, j_nfunc, A32_NE, a.len);
                a32_patch_bcond(&a, j_biguv, A32_GT, a.len);
                a32_patch_bcond(&a, j_arity, A32_NE, a.len);
                a32_emit_bail(&a, rel);
                a32_patch_bcond(&a, j_special, A32_NE, a.len);
                a32_state_leaf(self, &a, ins, rel, 0);
                a32_patch_bcond(&a, j_done, A32_EQ, a.len);
                if (j_self != 0) {
                    a32_patch_bcond(&a, j_self, A32_EQ, a.len);
                }
            } else if (op == OP_RET) {
                a32_load_r(&a, 0, ra);
                a32_strd_imm(&a, 0, 9, 0);
                a32_movw(&a, 0, 0);
                a32_bx_lr(&a);
            } else if (op == OP_RET_UNDEF) {
                a32_movw(&a, 0, 0);
                a32_movw(&a, 1, 0);
                a32_movt(&a, 1, 0xFFF9u); // JS_UNDEFINED
                a32_strd_imm(&a, 0, 9, 0);
                a32_movw(&a, 0, 0);
                a32_bx_lr(&a);
            } else {
                a32_emit_bail(&a, rel);
            }
        }
    }
    // Resolve all bytecode jump patches
    for (uint32_t pi = 0; pi < patch_cnt && !a.oom; pi++) {
        A32JumpPatch *p = &patches[pi];
        if (p->kind == 2) {
            // A cold exit keeps the fast path down to SUBS and a
            // normally untaken branch. Resume the precise bytecode PC.
            a32_patch_bcond(&a, p->ins_idx, A32_EQ, a.len);
            a32_emit_bail(&a, p->target_bc);
        } else if (p->target_bc < fp->code_len) {
            uint32_t target_ins = pc0_ins + pc_offs[p->target_bc] / 4u;
            if (p->kind == 0) {
                a32_patch_b(&a, p->ins_idx, target_ins);
            } else {
                a32_patch_bcond(&a, p->ins_idx, (uint32_t)p->cond, target_ins);
            }
        } else {
            a.oom = true;
        }
    }
    xjs_jit_end_write(exec_mem, (size_t)a.len * 4);
    free(patches);
    if (a.oom) {
        free(pc_offs);
        xjs_jit_free(exec_mem, est_bytes);
        jp->state = 2;
        return false;
    }
    jp->mem = exec_mem;
    jp->mem_size = est_bytes;
    jp->pc_offsets = pc_offs;
    jp->code_len = fp->code_len;
    jp->is_callable = is_callable ? 1 : 0;
    jp->state = 1;
    if (publish && self->fn_entries != NULL && self->fn_arities != NULL) {
        self->fn_entries[proto_idx] = (size_t)exec_mem + (size_t)pc0_ins * 4;
        self->fn_arities[proto_idx] = fp->arity;
    }
    return true;
}

static uint32_t a32_state_find_osr_loop_end(const uint32_t *code, uint32_t code_off, uint32_t code_len,
                                            uint32_t start_rel) {
    uint32_t loop_end = start_rel;
    for (uint32_t i = start_rel; i < code_len; i++) {
        uint32_t ins = code[code_off + i];
        uint8_t op = (uint8_t)(ins & 0xFFu);
        if (op == OP_FOR_LT_INC || op == OP_JMP) {
            int32_t off = dec_sbx(ins);
            if (off < 0) {
                uint32_t tgt = (uint32_t)((int32_t)i + 1 + off);
                if (tgt == start_rel && i > loop_end) {
                    loop_end = i;
                }
            }
        }
    }
    if (loop_end <= start_rel) {
        return 0;
    }
    for (uint32_t i = start_rel; i <= loop_end; i++) {
        uint32_t ins = code[code_off + i];
        uint8_t op = (uint8_t)(ins & 0xFFu);
        {
            if (op == OP_NOP || op == OP_MOV || op == OP_LOADK || op == OP_LOADI || op == OP_LOAD_PRIM ||
                op == OP_ADD || op == OP_SUB || op == OP_MUL || op == OP_DIV || op == OP_MOD || op == OP_ADDI ||
                op == OP_JS_ADDI || op == OP_SUBI || op == OP_NEG || op == OP_BIT_AND || op == OP_BIT_OR ||
                op == OP_BIT_XOR || op == OP_SHL || op == OP_SHR || op == OP_LT || op == OP_LE || op == OP_EQ ||
                op == OP_NE || op == OP_JMP || op == OP_JMP_FALSE || op == OP_JMP_TRUE || op == OP_FOR_LT_INC ||
                op == OP_GET_PROP || op == OP_SET_PROP || op == OP_GET_ELEM || op == OP_SET_ELEM ||
                op == OP_LEN || op == OP_TO_STR || op == OP_CHECK_BINDING || op == OP_GET_GLOBAL ||
                op == OP_SET_GLOBAL || op == OP_GET_UPVAL || op == OP_SET_UPVAL || op == OP_CALL_DIRECT ||
                op == OP_CALL || op == OP_CALL_METHOD || op == OP_SQRT || op == OP_ROUND || op == OP_FLOOR ||
                op == OP_ABS || op == OP_RET || op == OP_RET_UNDEF) {
                (void)0;
            } else {
                return 0;
            }
        }
    }
    return loop_end;
}

static bool a32_state_is_bad_osr(JitArm32Proto *jp, uint32_t rel_pc) {
    for (uint32_t i = 0; i < jp->bad_osr_cnt; i++) {
        if (jp->bad_osr_pcs[checked_index(i, 8)] == rel_pc) {
            return true;
        }
    }
    return false;
}

static void a32_state_mark_bad_osr(JitArm32Proto *jp, uint32_t rel_pc) {
    if (jp->bad_osr_cnt < 8 && !a32_state_is_bad_osr(jp, rel_pc)) {
        jp->bad_osr_pcs[checked_index(jp->bad_osr_cnt, 8)] = rel_pc;
        jp->bad_osr_cnt += 1;
    }
}

static int32_t a32_state_try_exec(JitArm32State *self, VmIsolate *iso, uint32_t proto_idx, uint32_t rel_pc,
                                  JsVal *R, uint32_t cur_closure_id, JsVal cur_this, JsVal *out_ret,
                                  uint32_t stack_budget, uint32_t *child_pc) {
    const SharedModule *m = iso->mod;
    if (!self->enabled) {
        return -1;
    }
    // A new handler must cover previously compiled code, including all
    // published child entries. Switch at dispatch, outside native frames.
    bool guarded = iso->interrupt_fn != NULL;
    if (guarded != self->guarded) {
        // A re-entrant call must not unmap its caller. If its watchdog
        // mode changed, use the interpreter until all native frames exit.
        if (self->active_frames != 0) {
            return -1;
        }
        a32_state_destroy(self);
        self->guarded = guarded;
    }
    a32_state_ensure_protos(self, m->protos_len);
    if (proto_idx >= self->protos_len) {
        return -1;
    }
    JitArm32Proto *jp = &self->protos[proto_idx];
    if (jp->state == 2) {
        return JIT_SKIP_SITE;
    }
    if (rel_pc == 0) {
        if (jp->entry_skip != 0) {
            return JIT_SKIP_SITE;
        }
        // Retry one call in 32 after eight short exits. A numeric
        // first argument immediately reopens the fast path.
        if (jp->entry_misses >= 8) {
            if (m->protos[proto_idx].arity == 0 || !val_is_num(R[0])) {
                jp->entry_misses -= 1;
                return -1;
            }
            jp->entry_misses = 0;
        }
    }
    uint32_t loop_end = 0;
    uint32_t loop_iv_reg = 0xFFFFFFFFu;
    if (rel_pc > 0) {
        if (a32_state_is_bad_osr(jp, rel_pc)) {
            return JIT_SKIP_SITE;
        }
        const FnProto *fp = &m->protos[proto_idx];
        // compile_proto rejects oversized functions. Avoid rescanning
        // their bytecode on every new loop header.
        if (fp->code_len > 2048) {
            jp->state = 2;
            return JIT_SKIP_SITE;
        }
        loop_end = a32_state_find_osr_loop_end(module_code_for((SharedModule *)m, proto_idx), fp->code_off,
                                               fp->code_len, rel_pc);
        if (loop_end == 0) {
            a32_state_mark_bad_osr(jp, rel_pc);
            return JIT_SKIP_SITE;
        }
        uint32_t end_ins = module_code_for((SharedModule *)m, proto_idx)[fp->code_off + loop_end];
        if ((uint8_t)(end_ins & 0xFFu) == OP_FOR_LT_INC) {
            loop_iv_reg = end_ins >> 8 & 0xFFu;
        }
    }
    if (jp->state == 0) {
        jp->hot_hits += 1;
        if (jp->hot_hits < 16) {
            return -1;
        }
        if (rel_pc == 0) {
            const FnProto *fp = &m->protos[proto_idx];
            if (!a32_state_check_callable(fp, module_code_for((SharedModule *)m, proto_idx), false)) {
                jp->entry_skip = 1;
                return JIT_SKIP_SITE;
            }
        }
        IcEntry *ic_base = iso->ic_cache != NULL ? &iso->ic_cache[m->protos[proto_idx].ic_base] : NULL;
        if (!a32_state_compile_proto(self, m, proto_idx, ic_base)) {
            return -1;
        }
    }
    if (rel_pc == 0 && jp->is_callable == 0) {
        jp->entry_skip = 1;
        return JIT_SKIP_SITE;
    }
    if (rel_pc >= jp->code_len) {
        return -1;
    }
    IsolateHeap *heap = &iso->heap;
    JsClosure *closures = heap->closures;
    JsUpval *upvals = heap->upvals;
    const uint32_t *cur_uv = NULL;
    if (cur_closure_id != 0xFFFFFFFFu && closures != NULL) {
        JsClosure *cl = &closures[cur_closure_id];
        if (cl->upval_count > 0) {
            cur_uv = (const uint32_t *)closure_upval_ptr(cl);
        }
    }
    JitArm32Env env = {.receiver = JS_UNDEFINED, .closure = NO_CLOSURE, .global_obj = NO_PROTO};
    env.owner = self;
    env.step = arm32_osr_step;
    env.outer = rel_pc == 0 ? NULL : R;
    env.receiver = cur_this;
    env.proto = proto_idx;
    env.closure = cur_closure_id;
    env.begin = rel_pc;
    env.end = loop_end;
    env.iso = iso;
    env.leaf = arm32_leaf;
    env.child_pc = child_pc;
    env.rem = arm32_remainder;
    env.regs = iso->regs;
    env.globals = iso->globals;
    env.global_obj = iso->global_obj;
    env.flags = iso->global_flags;
    env.remaining = 4096 - iso->interrupt_tick;
    // A callback that moves the upvalue table ends the native segment.
    env.first_cell = NULL;
    if (cur_uv != NULL && upvals != NULL) {
        JsUpval *first = &upvals[cur_uv[0]];
        env.first_cell = first->is_open ? &iso->regs[first->stack_slot] : &first->closed_val;
    }
    env.callable = cur_closure_id == NO_CLOSURE ? proto_idx : cur_closure_id | FUNC_CLOSURE_BIT;
    env.objs = heap->objs;
    env.typeds = heap->typeds;
    env.arrs = heap->arrs;
    env.closures = closures;
    env.upvals = upvals;
    env.fn_entries = self->fn_entries;
    env.fn_arities = self->fn_arities;
    JsVal prev_iv = loop_iv_reg != 0xFFFFFFFFu ? R[loop_iv_reg] : 0;
    int32_t (*fn_ptr)(uint64_t *, uint64_t *, JitArm32Env *, const uint32_t *, uint32_t, uint32_t) =
        (JitArm32CodeFn)jp->mem;
    self->active_frames += 1;
    int32_t rc = fn_ptr(R, out_ret, &env, cur_uv, jp->pc_offsets[rel_pc], stack_budget);
    self->active_frames -= 1;
    if (env.consumed) {
        iso->jit_loops += 1;
        iso->jit_bailouts += 1;
        return rc;
    }
    // A nested eval may have reallocated the prototype table.
    jp = &self->protos[proto_idx];
    if (vm_jit_return(iso, rel_pc, rc, env.remaining)) {
        jp->bail_streak = 0;
        jp->entry_misses = 0;
        return rc;
    }
    if (rel_pc == 0) {
        // Never restart a partial call. Only delay future calls that
        // repeatedly exit within the first few instructions.
        if (rc > 0 && rc <= 8 && child_pc[0] == 0) {
            if (jp->entry_misses == 7) {
                jp->entry_misses = 38;
            } else {
                jp->entry_misses += 1;
            }
        } else {
            jp->entry_misses = 0;
        }
    }
    if (rc > 0 && rel_pc > 0) {
        uint32_t bail_pc = (uint32_t)(rc - 1);
        // Generic for-loops put their step before the body. A later
        // bailout PC alone does not prove the loop ran an iteration.
        bool made_progress = loop_iv_reg != 0xFFFFFFFFu && (bail_pc > loop_end || R[loop_iv_reg] != prev_iv);
        if (made_progress) {
            jp->bail_streak = 0;
        } else if (jp->last_bail_pc == rel_pc) {
            jp->bail_streak += 1;
            if (jp->bail_streak >= 4) {
                a32_state_mark_bad_osr(jp, rel_pc);
            }
        } else {
            jp->last_bail_pc = rel_pc;
            jp->bail_streak = 1;
        }
    }
    return rc;
}

XJS_LOCAL void *jit_arm32_create(void) {
    if (xjs_jit_can_arm32() == 0) {
        return NULL;
    }
    void *p = malloc(sizeof(JitArm32State));
    if (p == NULL) {
        return NULL;
    }
    JitArm32State *js = (JitArm32State *)p;
    a32_state_init(js);
    return p;
}

XJS_LOCAL void jit_arm32_destroy(void *ctx) {
    {
        void *p = ctx;
        if (p) {
            JitArm32State *js = (JitArm32State *)p;
            a32_state_destroy(js);
            free(p);
        }
    }
}

XJS_LOCAL int32_t jit_arm32_dispatch(void *ctx, VmIsolate *iso, uint32_t proto_idx, uint32_t rel_pc, JsVal *R,
                                     uint32_t cur_closure_id, JsVal cur_this, JsVal *out_ret,
                                     uint32_t stack_budget, uint32_t *child_pc) {
    {
        void *p = ctx;
        if (p) {
            JitArm32State *js = (JitArm32State *)p;
            return a32_state_try_exec(js, iso, proto_idx, rel_pc, R, cur_closure_id, cur_this, out_ret,
                                      stack_budget, child_pc);
        }
    }
    return -1;
}
#endif
