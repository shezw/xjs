/*
 * XJS Engine
 * src/core/jit_arm64.c    2026-12-30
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

#if defined(XJS_ARM64)
static void a64_ldr_x(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t byte_off);

// The native frame caches object and array bases. Pool growth and GC
// must resume in the VM before any mutation. Zero is not a boxed object.
static uint64_t try_new_object(IsolateHeap *heap) {
    if (heap->mem.oom || heap->alloc_since_gc >= heap->gc_threshold) {
        return 0;
    }
    if (heap->free_obj == FREE_NONE && heap->objs_len >= heap->objs_cap) {
        return 0;
    }
    return val_obj(heap_new_object(heap));
}

// A host can rebind a global or replace any static function between calls.
// Inspect only an own data property and never run JS from a native guard.
static uint64_t lookup_intrinsic(VmIsolate *iso, uint32_t idx, uint32_t atom) {
    if (idx >= iso->globals_len || (iso->global_flags[idx] & BIND_PENDING) != 0) {
        return JS_UNDEFINED;
    }
    JsVal recv = iso->globals[idx];
    if (!val_is_obj(recv)) {
        return JS_UNDEFINED;
    }
    uint32_t id = val_as_u32(recv);
    JsObject *obj = &iso->heap.objs[id];
    if (obj->special_kind != OBJ_KIND_NORMAL) {
        return JS_UNDEFINED;
    }
    {
        JsPropDesc *desc = heap_obj_find_desc(&iso->heap, id, atom);
        if (desc) {
            if ((desc->flags & (PROP_DELETED | PROP_ACCESSOR)) != 0) {
                return JS_UNDEFINED;
            }
        }
    }
    int32_t slot = heap_shape_lookup(&iso->heap, obj->shape_id, atom);
    return slot >= 0 ? heap_obj_read_slot(obj, (uint16_t)slot) : JS_UNDEFINED;
}

static uint32_t try_leaf(VmIsolate *iso, JsVal *R, uint32_t ins, uint32_t site) {
    uint8_t op = dec_op(ins);
    uint32_t x = (uint32_t)dec_a(ins);
    uint32_t y = (uint32_t)dec_b(ins);
    uint32_t z = (uint32_t)dec_c(ins);
    IsolateHeap *heap = &iso->heap;
    {
        if (op == OP_GET_PROP) {
            const SharedModule *m = iso->mod;
            uint32_t atom = m->ic_atoms[site];
            // Constructors keep their static data on a separate object.
            // A missing key may need lazy metadata or a prototype lookup.
            bool ctor = val_is_class(R[y]);
            if (!ctor && !val_is_obj(R[y])) {
                return 0;
            }
            uint32_t oid = ctor ? heap_func_prop_obj(heap, R[y], false, NO_PROTO) : val_as_u32(R[y]);
            if (oid >= heap->objs_len) {
                return 0;
            }
            JsObject *obj = &heap->objs[oid];
            if (obj->special_kind != OBJ_KIND_NORMAL) {
                return 0;
            }
            if (obj->aux != NULL) {
                JsPropDesc *desc = heap_obj_find_desc(heap, oid, atom);
                if (desc) {
                    if ((desc->flags & (PROP_DELETED | PROP_ACCESSOR)) != 0) {
                        return 0;
                    }
                }
            }
            int32_t slot = heap_shape_lookup(heap, obj->shape_id, atom);
            if (slot >= 0) {
                // A second layout can appear only after native code starts.
                // Populate the same cache as the VM once, leaving further
                // layouts on this lookup path without evicting either hit.
                if (!ctor && obj->aux == NULL && (uint32_t)slot < OBJ_INLINE_SLOTS) {
                    IcEntry *ic = &iso->ic_cache[site];
                    if (ic->holder_obj == NO_PROTO && ic->shape_id != NO_PROTO &&
                        ic->shape_id != obj->shape_id && ic->trans_from == NO_PROTO) {
                        ic_entry_second_shape(ic, obj, (uint16_t)slot);
                    }
                }
                R[x] = heap_obj_read_slot(obj, (uint16_t)slot);
            } else {
                if (ctor || obj->aux != NULL || obj->proto_obj != NO_PROTO) {
                    return 0;
                }
                // An embedded host can install or change Object.prototype.
                // Recheck it before treating a missing property as undefined.
                uint32_t proto = iso->object_proto_obj;
                if (proto != NO_PROTO) {
                    JsObject *parent = &heap->objs[proto];
                    if (parent->special_kind != OBJ_KIND_NORMAL || parent->proto_obj != NO_PROTO ||
                        (parent->aux != NULL && parent->aux->aux_val2 != JS_UNDEFINED) ||
                        heap_obj_has_own_prop(heap, proto, atom)) {
                        return 0;
                    }
                }
                R[x] = JS_UNDEFINED;
            }
        } else if (op == OP_SET_PROP) {
            // Guard a cached transition. A setter may have appeared on
            // Object.prototype since this site first created the property.
            const SharedModule *m = iso->mod;
            if (heap_obj_has_own_prop(heap, iso->object_proto_obj, m->ic_atoms[site])) {
                return 0;
            }
        } else if (op == OP_TYPEOF) {
            JsVal v = R[y];
            if (val_is_symbol(v) || val_is_bigint(v)) {
                return 0;
            }
            R[x] = vm_type_of(iso, v);
        } else if (op == OP_CALL || op == OP_CALL_METHOD) {
            // The caller has checked arity. Guard the resolved function,
            // so a replacement or a getter still follows normal dispatch.
            JsVal arg = R[x + 1];
            if (R[x] == val_native_func(NATIVE_ARRAY_IS_ARRAY) && !vm_is_proxy(iso, arg)) {
                R[x] = val_bool(vm_is_array(iso, arg));
            } else if (R[x] == val_native_func(NATIVE_MATH_SQRT) && val_is_num(arg)) {
                R[x] = val_f64(sqrt(val_as_f64(arg)));
            } else {
                return 0;
            }
        } else if (op == OP_IS_ARRAY) {
            if (vm_is_proxy(iso, R[y])) {
                return 0;
            }
            R[x] = val_bool(vm_is_array(iso, R[y]));
        } else if (op == OP_EQ || op == OP_NE) {
            if (vm_wide_text(iso, R[y]) != NULL || vm_wide_text(iso, R[z]) != NULL) {
                return 0;
            }
            R[x] = val_bool(vm_val_equals(iso, R[y], R[z]) == (op == OP_EQ));
        } else if (op == OP_MOD) {
            if (!val_is_i32(R[y]) || !val_is_i32(R[z])) {
                return 0;
            }
            int32_t dividend = val_as_i32(R[y]);
            int32_t divisor = val_as_i32(R[z]);
            if (divisor == 0 || dividend < 0) {
                return 0;
            }
            R[x] = val_i32(dividend % divisor);
        } else if (op == OP_DEF_FIELD) {
            // The standard-library host emits field definitions for object
            // literals. Only interned string keys can skip ToPropertyKey.
            if (!val_is_obj(R[x]) || !val_is_str(R[z]) || (val_as_u32(R[z]) & STR_SHARED_BIT) == 0) {
                return 0;
            }
            JsObject *obj = &heap->objs[val_as_u32(R[x])];
            if (obj->special_kind != OBJ_KIND_NORMAL || obj->integrity != INTEGRITY_OPEN || obj->aux != NULL ||
                obj->hidden_slots != 0 || heap->mem.oom) {
                return 0;
            }
            heap_obj_set_prop_direct(heap, val_as_u32(R[x]), val_as_u32(R[z]) & ~STR_SHARED_BIT, R[y]);
            if (heap->mem.oom) {
                return 0;
            }
        } else if (op == OP_NEW_ARR) {
            if (heap->mem.oom || heap->alloc_since_gc >= heap->gc_threshold ||
                (heap->free_arr == FREE_NONE && heap->arrs_len >= heap->arrs_cap)) {
                return 0;
            }
            uint32_t id = heap_new_array(heap, y);
            if (heap->mem.oom) {
                return 0;
            }
            R[x] = val_arr(id);
        } else if (op == OP_ARR_PUSH) {
            if (!val_is_arr(R[x])) {
                return 0;
            }
            JsArray *arr = &heap->arrs[val_as_u32(R[x])];
            if (arr->sparse != 0 || arr->len >= arr->cap) {
                return 0;
            }
            arr->data[arr->len] = R[y];
            arr->len += 1;
        } else if (op == OP_SET_ELEM) {
            if (!val_is_arr(R[x]) || !val_is_i32(R[y])) {
                return 0;
            }
            uint32_t id = val_as_u32(R[x]);
            uint32_t idx = val_as_u32(R[y]);
            JsArray *arr = &heap->arrs[id];
            if (arr->indexed_props != 0 || arr->fixed_length != 0 || idx >= arr->len ||
                (!array_has(arr, idx) && vm_indexed_parent(iso, id))) {
                return 0;
            }
            arr->data[idx] = R[z];
        } else if (op == OP_ADD) {
            JsVal b = R[y];
            JsVal c = R[z];
            if (!((val_is_str(b) && val_is_i32(c)) || (val_is_i32(b) && val_is_str(c))) ||
                vm_wide_text(iso, b) != NULL || vm_wide_text(iso, c) != NULL || heap->mem.oom ||
                heap->alloc_since_gc >= heap->gc_threshold) {
                return 0;
            }
            JsVal result = vm_concat_strings(iso, b, c);
            if (heap->mem.oom) {
                return 0;
            }
            R[x] = result;
        } else {
            return 0;
        }
    }
    return 1;
}

static uint32_t a64_emit(A64Buf *self, uint32_t w) {
    if (self->oom || self->len >= self->cap) {
        self->oom = true;
        return 0;
    }
    uint32_t idx = self->len;
    self->code[idx] = w;
    self->len += 1;
    return idx;
}

// Stack & control
static void a64_stp_pre(A64Buf *self, uint32_t rt1, uint32_t rt2, int32_t imm7) {
    a64_emit(self, (((0xA9800000u | ((uint32_t)imm7 & 0x7Fu) << 15) | rt2 << 10) | 31u << 5) | rt1);
}

static void a64_stp_off(A64Buf *self, uint32_t rt1, uint32_t rt2, int32_t imm7) {
    a64_emit(self, (((0xA9000000u | ((uint32_t)imm7 & 0x7Fu) << 15) | rt2 << 10) | 31u << 5) | rt1);
}

static void a64_ldp_off(A64Buf *self, uint32_t rt1, uint32_t rt2, int32_t imm7) {
    a64_emit(self, (((0xA9400000u | ((uint32_t)imm7 & 0x7Fu) << 15) | rt2 << 10) | 31u << 5) | rt1);
}

static void a64_ldp_post(A64Buf *self, uint32_t rt1, uint32_t rt2, int32_t imm7) {
    a64_emit(self, (((0xA8C00000u | ((uint32_t)imm7 & 0x7Fu) << 15) | rt2 << 10) | 31u << 5) | rt1);
}

static void a64_sub_sp(A64Buf *self, uint32_t imm12) {
    a64_emit(self, 0xD10003FFu | (imm12 & 0xFFFu) << 10);
}

static void a64_add_sp(A64Buf *self, uint32_t imm12) {
    a64_emit(self, 0x910003FFu | (imm12 & 0xFFFu) << 10);
}

static void a64_ret(A64Buf *self) {
    a64_emit(self, 0xD65F03C0u);
}

static void a64_blr(A64Buf *self, uint32_t rn) {
    a64_emit(self, 0xD63F0000u | rn << 5);
}

static uint32_t a64_emit_b(A64Buf *self, int32_t imm26) {
    return a64_emit(self, 0x14000000u | ((uint32_t)imm26 & 0x03FFFFFFu));
}

static uint32_t a64_emit_bl(A64Buf *self, int32_t imm26) {
    return a64_emit(self, 0x94000000u | ((uint32_t)imm26 & 0x03FFFFFFu));
}

static uint32_t a64_emit_bcond(A64Buf *self, uint32_t cond, int32_t imm19) {
    return a64_emit(self, (0x54000000u | ((uint32_t)imm19 & 0x7FFFFu) << 5) | (cond & 0xFu));
}

static void a64_branch_to(A64Buf *self, uint32_t cond, uint32_t target) {
    a64_emit_bcond(self, cond, (int32_t)target - (int32_t)self->len);
}

static uint32_t a64_emit_cbz(A64Buf *self, uint32_t rt, int32_t imm19) {
    return a64_emit(self, (0x34000000u | ((uint32_t)imm19 & 0x7FFFFu) << 5) | rt);
}

static uint32_t a64_emit_cbz_x(A64Buf *self, uint32_t rt, int32_t imm19) {
    return a64_emit(self, (0xB4000000u | ((uint32_t)imm19 & 0x7FFFFu) << 5) | rt);
}

static uint32_t a64_emit_cbnz(A64Buf *self, uint32_t rt, int32_t imm19) {
    return a64_emit(self, (0x35000000u | ((uint32_t)imm19 & 0x7FFFFu) << 5) | rt);
}

static uint32_t a64_emit_cbnz_x(A64Buf *self, uint32_t rt, int32_t imm19) {
    return a64_emit(self, (0xB5000000u | ((uint32_t)imm19 & 0x7FFFFu) << 5) | rt);
}

static void a64_patch_b(A64Buf *self, uint32_t at, uint32_t target) {
    if (self->oom) {
        return;
    }
    int32_t off = (int32_t)target - (int32_t)at;
    self->code[at] = 0x14000000u | ((uint32_t)off & 0x03FFFFFFu);
}

static void a64_finish_read(A64Buf *self, uint32_t rel, uint32_t dst, uint32_t jump, uint32_t alt) {
    a64_patch_b(self, jump, self->len);
    if (alt != 0) {
        a64_patch_b(self, alt, self->len);
    }
    self->next_pc = rel + 1;
    self->read_reg = dst;
    self->read_jump = jump;
    self->read_alt = alt;
}

static void a64_load_receiver(A64Buf *self, uint32_t rel, uint32_t src) {
    // Only the preceding read's success edges can skip the reload.
    // OSR and explicit branches enter at the load, as usual.
    a64_ldr_x(self, 0, 19, src * 8);
    if (self->next_pc == rel && self->read_reg == src) {
        a64_patch_b(self, self->read_jump, self->len);
        if (self->read_alt != 0) {
            a64_patch_b(self, self->read_alt, self->len);
        }
    }
}

static void a64_patch_bcond(A64Buf *self, uint32_t at, uint32_t cond, uint32_t target) {
    if (self->oom) {
        return;
    }
    int32_t off = (int32_t)target - (int32_t)at;
    self->code[at] = (0x54000000u | ((uint32_t)off & 0x7FFFFu) << 5) | (cond & 0xFu);
}

static void a64_patch_cbz(A64Buf *self, uint32_t at, uint32_t rt, uint32_t target) {
    if (self->oom) {
        return;
    }
    int32_t off = (int32_t)target - (int32_t)at;
    self->code[at] = (0x34000000u | ((uint32_t)off & 0x7FFFFu) << 5) | rt;
}

static void a64_patch_cbz_x(A64Buf *self, uint32_t at, uint32_t rt, uint32_t target) {
    if (self->oom) {
        return;
    }
    int32_t off = (int32_t)target - (int32_t)at;
    self->code[at] = (0xB4000000u | ((uint32_t)off & 0x7FFFFu) << 5) | rt;
}

static void a64_patch_cbnz(A64Buf *self, uint32_t at, uint32_t rt, uint32_t target) {
    if (self->oom) {
        return;
    }
    int32_t off = (int32_t)target - (int32_t)at;
    self->code[at] = (0x35000000u | ((uint32_t)off & 0x7FFFFu) << 5) | rt;
}

static void a64_patch_cbnz_x(A64Buf *self, uint32_t at, uint32_t rt, uint32_t target) {
    if (self->oom) {
        return;
    }
    int32_t off = (int32_t)target - (int32_t)at;
    self->code[at] = (0xB5000000u | ((uint32_t)off & 0x7FFFFu) << 5) | rt;
}

static void a64_adr_patch(A64Buf *self, uint32_t at, uint32_t rd, uint32_t target) {
    if (self->oom) {
        return;
    }
    int32_t bytes = ((int32_t)target - (int32_t)at) * 4;
    uint32_t u = (uint32_t)bytes;
    uint32_t immlo = u & 3u;
    uint32_t immhi = u >> 2 & 0x7FFFFu;
    self->code[at] = ((0x10000000u | immlo << 29) | immhi << 5) | rd;
}

// Moves & immediates
static void a64_mov_x(A64Buf *self, uint32_t rd, uint32_t rm) {
    // Moves & immediates
    a64_emit(self, (0xAA0003E0u | rm << 16) | rd);
}

static void a64_mov_w(A64Buf *self, uint32_t rd, uint32_t rm) {
    a64_emit(self, (0x2A0003E0u | rm << 16) | rd);
}

static void a64_movz_x(A64Buf *self, uint32_t rd, uint32_t imm16, uint32_t hw) {
    a64_emit(self, ((0xD2800000u | (hw & 3u) << 21) | (imm16 & 0xFFFFu) << 5) | rd);
}

static void a64_movk_x(A64Buf *self, uint32_t rd, uint32_t imm16, uint32_t hw) {
    a64_emit(self, ((0xF2800000u | (hw & 3u) << 21) | (imm16 & 0xFFFFu) << 5) | rd);
}

static void a64_movz_w(A64Buf *self, uint32_t rd, uint32_t imm16, uint32_t hw) {
    a64_emit(self, ((0x52800000u | (hw & 1u) << 21) | (imm16 & 0xFFFFu) << 5) | rd);
}

static void a64_movk_w(A64Buf *self, uint32_t rd, uint32_t imm16, uint32_t hw) {
    a64_emit(self, ((0x72800000u | (hw & 1u) << 21) | (imm16 & 0xFFFFu) << 5) | rd);
}

static void a64_load_u64(A64Buf *self, uint32_t rd, uint64_t val) {
    uint32_t p0 = (uint32_t)(val & 0xFFFFull);
    uint32_t p1 = (uint32_t)(val >> 16 & 0xFFFFull);
    uint32_t p2 = (uint32_t)(val >> 32 & 0xFFFFull);
    uint32_t p3 = (uint32_t)(val >> 48 & 0xFFFFull);
    a64_movz_x(self, rd, p0, 0);
    if (p1 != 0) {
        a64_movk_x(self, rd, p1, 1);
    }
    if (p2 != 0) {
        a64_movk_x(self, rd, p2, 2);
    }
    if (p3 != 0) {
        a64_movk_x(self, rd, p3, 3);
    }
}

static void a64_load_u32(A64Buf *self, uint32_t rd, uint32_t val) {
    a64_movz_w(self, rd, val & 0xFFFFu, 0);
    if (val >> 16 != 0) {
        a64_movk_w(self, rd, val >> 16 & 0xFFFFu, 1);
    }
}

// Loads & Stores
static void a64_ldr_x(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t byte_off) {
    // Loads & Stores
    a64_emit(self, ((0xF9400000u | (byte_off >> 3 & 0xFFFu) << 10) | rn << 5) | rt);
}

static void a64_str_w(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t byte_off) {
    a64_emit(self, ((0xB9000000u | (byte_off >> 2 & 0xFFFu) << 10) | rn << 5) | rt);
}

static void a64_str_x(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t byte_off) {
    a64_emit(self, ((0xF9000000u | (byte_off >> 3 & 0xFFFu) << 10) | rn << 5) | rt);
}

static void a64_ldr_w(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t byte_off) {
    a64_emit(self, ((0xB9400000u | (byte_off >> 2 & 0xFFFu) << 10) | rn << 5) | rt);
}

static void a64_ldr_h(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t byte_off) {
    a64_emit(self, ((0x79400000u | (byte_off >> 1 & 0xFFFu) << 10) | rn << 5) | rt);
}

static void a64_ldr_b(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t byte_off) {
    a64_emit(self, ((0x39400000u | (byte_off & 0xFFFu) << 10) | rn << 5) | rt);
}

static void a64_ldr_x_idx8(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0xF8607800u | rm << 16) | rn << 5) | rt);
}

static void a64_str_x_idx8(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0xF8207800u | rm << 16) | rn << 5) | rt);
}

static void a64_ldr_b_idx(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x38606800u | rm << 16) | rn << 5) | rt);
}

static void a64_str_b_idx(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x38206800u | rm << 16) | rn << 5) | rt);
}

static void a64_ldr_h_idx2(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x78607800u | rm << 16) | rn << 5) | rt);
}

static void a64_str_h_idx2(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x78207800u | rm << 16) | rn << 5) | rt);
}

static void a64_ldr_w_idx4(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0xB8607800u | rm << 16) | rn << 5) | rt);
}

static void a64_str_w_idx4(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0xB8207800u | rm << 16) | rn << 5) | rt);
}

static void a64_ldr_s_idx4(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0xBC607800u | rm << 16) | rn << 5) | rt);
}

static void a64_str_s_idx4(A64Buf *self, uint32_t rt, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0xBC207800u | rm << 16) | rn << 5) | rt);
}

static void a64_fcvt_d_s(A64Buf *self, uint32_t dd, uint32_t sn) {
    a64_emit(self, (0x1E22C000u | sn << 5) | dd);
}

static void a64_fcvt_s_d(A64Buf *self, uint32_t sd, uint32_t dn) {
    a64_emit(self, (0x1E624000u | dn << 5) | sd);
}

// Integer ALU
static void a64_add_x_imm(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t imm12) {
    // Integer ALU
    a64_emit(self, ((0x91000000u | (imm12 & 0xFFFu) << 10) | rn << 5) | rd);
}

static void a64_add_x(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x8B000000u | rm << 16) | rn << 5) | rd);
}

static void a64_add_w_imm(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t imm12) {
    a64_emit(self, ((0x11000000u | (imm12 & 0xFFFu) << 10) | rn << 5) | rd);
}

static void a64_sub_w_imm(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t imm12) {
    a64_emit(self, ((0x51000000u | (imm12 & 0xFFFu) << 10) | rn << 5) | rd);
}

static void a64_adds_w_imm(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t imm12) {
    a64_emit(self, ((0x31000000u | (imm12 & 0xFFFu) << 10) | rn << 5) | rd);
}

static void a64_subs_w_imm(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t imm12) {
    a64_emit(self, ((0x71000000u | (imm12 & 0xFFFu) << 10) | rn << 5) | rd);
}

static void a64_adds_w(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x2B000000u | rm << 16) | rn << 5) | rd);
}

static void a64_subs_w(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x6B000000u | rm << 16) | rn << 5) | rd);
}

static void a64_smull(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x9B207C00u | rm << 16) | rn << 5) | rd);
}

// Pool indices occupy the low 32 bits of a tagged value.
static void a64_umaddl(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm, uint32_t base) {
    a64_emit(self, (((0x9BA00000u | rm << 16) | base << 10) | rn << 5) | rd);
}

static void a64_sxtw(A64Buf *self, uint32_t rd, uint32_t rn) {
    a64_emit(self, (0x93407C00u | rn << 5) | rd);
}

static void a64_and_x(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x8A000000u | rm << 16) | rn << 5) | rd);
}

static void a64_orr_x(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0xAA000000u | rm << 16) | rn << 5) | rd);
}

static void a64_and_w(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x0A000000u | rm << 16) | rn << 5) | rd);
}

static void a64_bic_w(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x0A200000u | rm << 16) | rn << 5) | rd);
}

static void a64_tst_w(A64Buf *self, uint32_t rn, uint32_t rm) {
    a64_emit(self, (0x6A00001Fu | rm << 16) | rn << 5);
}

static void a64_orr_w(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x2A000000u | rm << 16) | rn << 5) | rd);
}

static void a64_eor_w(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x4A000000u | rm << 16) | rn << 5) | rd);
}

static void a64_lslv_w(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x1AC02000u | rm << 16) | rn << 5) | rd);
}

static void a64_asrv_w(A64Buf *self, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_emit(self, ((0x1AC02800u | rm << 16) | rn << 5) | rd);
}

static void a64_cmp_x(A64Buf *self, uint32_t rn, uint32_t rm) {
    a64_emit(self, (0xEB00001Fu | rm << 16) | rn << 5);
}

static void a64_cmp_w(A64Buf *self, uint32_t rn, uint32_t rm) {
    a64_emit(self, (0x6B00001Fu | rm << 16) | rn << 5);
}

static void a64_cmp_w_imm(A64Buf *self, uint32_t rn, uint32_t imm12) {
    a64_emit(self, (0x7100001Fu | (imm12 & 0xFFFu) << 10) | rn << 5);
}

static void a64_cmn_w_imm(A64Buf *self, uint32_t rn, uint32_t imm12) {
    a64_emit(self, (0x3100001Fu | (imm12 & 0xFFFu) << 10) | rn << 5);
}

// Floating-point (f64)
static void a64_fmov_d(A64Buf *self, uint32_t dd, uint32_t dn) {
    // Floating-point (f64)
    a64_emit(self, (0x1E604000u | dn << 5) | dd);
}

static void a64_fmov_d_x(A64Buf *self, uint32_t dd, uint32_t rn) {
    a64_emit(self, (0x9E670000u | rn << 5) | dd);
}

static void a64_fmov_x_d(A64Buf *self, uint32_t rd, uint32_t dn) {
    a64_emit(self, (0x9E660000u | dn << 5) | rd);
}

static void a64_scvtf_d_w(A64Buf *self, uint32_t dd, uint32_t rn) {
    a64_emit(self, (0x1E620000u | rn << 5) | dd);
}

static void a64_fcvtzs_w_d(A64Buf *self, uint32_t rd, uint32_t dn) {
    a64_emit(self, (0x1E780000u | dn << 5) | rd);
}

static void a64_fadd_d(A64Buf *self, uint32_t dd, uint32_t dn, uint32_t dm) {
    a64_emit(self, ((0x1E602800u | dm << 16) | dn << 5) | dd);
}

static void a64_fsub_d(A64Buf *self, uint32_t dd, uint32_t dn, uint32_t dm) {
    a64_emit(self, ((0x1E603800u | dm << 16) | dn << 5) | dd);
}

static void a64_fmul_d(A64Buf *self, uint32_t dd, uint32_t dn, uint32_t dm) {
    a64_emit(self, ((0x1E600800u | dm << 16) | dn << 5) | dd);
}

static void a64_fdiv_d(A64Buf *self, uint32_t dd, uint32_t dn, uint32_t dm) {
    a64_emit(self, ((0x1E601800u | dm << 16) | dn << 5) | dd);
}

static void a64_fsqrt_d(A64Buf *self, uint32_t dd, uint32_t dn) {
    a64_emit(self, (0x1E61C000u | dn << 5) | dd);
}

static void a64_fabs_d(A64Buf *self, uint32_t dd, uint32_t dn) {
    a64_emit(self, (0x1E60C000u | dn << 5) | dd);
}

static void a64_fneg_d(A64Buf *self, uint32_t dd, uint32_t dn) {
    a64_emit(self, (0x1E614000u | dn << 5) | dd);
}

static void a64_frintm_d(A64Buf *self, uint32_t dd, uint32_t dn) {
    a64_emit(self, (0x1E654000u | dn << 5) | dd);
}

static void a64_fcmp_d(A64Buf *self, uint32_t dn, uint32_t dm) {
    a64_emit(self, (0x1E602000u | dm << 16) | dn << 5);
}

static void a64_fcmp_d_zero(A64Buf *self, uint32_t dn) {
    a64_emit(self, 0x1E602008u | dn << 5);
}

// Helpers for NaN-boxed JsVal in ARM64
static void a64_store_bool(A64Buf *self, uint32_t dst, uint32_t cond) {
    a64_load_u64(self, 0, JS_FALSE);
    a64_emit(self, 0x9A800400u | (cond ^ 1u) << 12); // CINC x0, x0, cond
    a64_str_x(self, 0, 19, dst * 8);
}

static void a64_save_child(A64Buf *self, uint32_t offset) {
    a64_ldr_x(self, 9, 28, offset);
    a64_ldr_w(self, 10, 9, 0);
    a64_add_w_imm(self, 10, 10, 1);
    a64_str_w(self, 10, 9, 0);
    a64_str_w_idx4(self, 0, 9, 10);
}

static void a64_emit_bail(A64Buf *self, uint32_t rel_pc) {
    a64_load_u32(self, 0, rel_pc + 1);
    a64_ret(self);
}

static uint32_t a64_bail_target(A64Buf *self, uint32_t rel_pc) {
    uint32_t skip = a64_emit_b(self, 0);
    uint32_t miss = self->len;
    a64_emit_bail(self, rel_pc);
    a64_patch_b(self, skip, self->len);
    return miss;
}

// Store f64 in d0 into R[dst] with NaN canonicalization (3 insns on normal path)
static void a64_store_f64_canon(A64Buf *self, uint32_t dst_reg) {
    a64_fcmp_d(self, 0, 0);
    uint32_t j_ok = a64_emit_bcond(self, CC_VC, 0);
    a64_movz_x(self, 0, 0x7FF8u, 3); // VAL_CANON_NAN
    uint32_t j_st = a64_emit_b(self, 0);
    a64_patch_bcond(self, j_ok, CC_VC, self->len);
    a64_fmov_x_d(self, 0, 0);
    a64_patch_b(self, j_st, self->len);
    a64_str_x(self, 0, 19, dst_reg * 8);
}

// Unbox JsVal in X(xreg) -> f64 in D(dreg), or branch to bail_patch if not i32/f64
// Clobbers x9. Returns patch index of the single bailout B.NE instruction!
static uint32_t a64_unbox_num_to_d(A64Buf *self, uint32_t xreg, uint32_t dreg) {
    a64_and_x(self, 9, xreg, 26); // v & VAL_QNAN_PREFIX
    a64_cmp_x(self, 9, 26);
    uint32_t j_f64 = a64_emit_bcond(self, CC_NE, 0);
    a64_and_x(self, 9, xreg, 27); // v & VAL_TAG_MASK
    a64_cmp_x(self, 9, 26);       // == VAL_TAG_INT32 ?
    uint32_t j_bail = a64_emit_bcond(self, CC_NE, 0);
    a64_scvtf_d_w(self, dreg, xreg);
    uint32_t j_done = a64_emit_b(self, 0);
    a64_patch_bcond(self, j_f64, CC_NE, self->len);
    a64_fmov_d_x(self, dreg, xreg);
    a64_patch_b(self, j_done, self->len);
    return j_bail;
}

// Load JsVal from X(xreg) -> i32 in W(wout), handling i32 fast path + bounded f64 truncation
// Clobbers x9, d3. Returns (bail1, bail2, bail3) where unused are 0xFFFFFFFFu.
static void a64_unbox_to_i32(A64Buf *self, uint32_t xreg, uint32_t wout, uint32_t *b1, uint32_t *b2,
                             uint32_t *b3) {
    *b1 = 0xFFFFFFFFu;
    *b2 = 0xFFFFFFFFu;
    *b3 = 0xFFFFFFFFu;
    a64_and_x(self, 9, xreg, 27);
    a64_cmp_x(self, 9, 26);
    uint32_t j_not_i32 = a64_emit_bcond(self, CC_NE, 0);
    a64_mov_w(self, wout, xreg);
    uint32_t j_done = a64_emit_b(self, 0);
    a64_patch_bcond(self, j_not_i32, CC_NE, self->len);
    a64_and_x(self, 9, xreg, 26);
    a64_cmp_x(self, 9, 26);
    *b1 = a64_emit_bcond(self, CC_EQ, 0); // not f64 -> bail
    a64_fmov_d_x(self, 3, xreg);
    a64_fcmp_d(self, 3, 3);
    *b2 = a64_emit_bcond(self, CC_VS, 0); // NaN -> bail
                                          // Check |d3| < 2147483647.0 (0x41DFFFFFFFC00000) so FCVTZS is exact
    a64_fabs_d(self, 4, 3);
    a64_load_u64(self, 9, 0x41DFFFFFFFC00000ull);
    a64_fmov_d_x(self, 5, 9);
    a64_fcmp_d(self, 4, 5);
    *b3 = a64_emit_bcond(self, CC_GE, 0); // out of i32 range -> bail
    a64_fcvtzs_w_d(self, wout, 3);
    a64_patch_b(self, j_done, self->len);
}

static void loop_reg_set_defaults(LoopReg *self) {
    self->global = NO_PROTO;
    self->shape = 0xFFFFFFFFu;
}

static void a64_loop_set_defaults(A64Loop *self) {
    for (size_t index = 0; index < 64u; index++) {
        loop_reg_set_defaults(&self->r[index]);
    }
    self->method_pc = NO_PROTO;
    self->method_root = NO_PROTO;
    self->integers = true;
    self->next_gp = 2;
    self->next_dp = 2;
}

static uint32_t a64_loop_gp(A64Loop *self, uint32_t v) {
    if (self->r[checked_index(v, 64)].gp == 0) {
        if (self->next_gp == 9) {
            self->next_gp = 10;
        }
        self->r[checked_index(v, 64)].gp = self->next_gp;
        self->next_gp += 1;
    }
    return self->r[checked_index(v, 64)].gp;
}

static uint32_t a64_loop_alloc_d(A64Loop *self) {
    if (self->next_dp == 8) {
        self->next_dp = 16;
    }
    self->next_dp += 1;
    return self->next_dp - 1;
}

// Only the fields and loop-carried values need fixed D registers.
// A temporary can borrow its source until the next write to that
// register. Copies never survive a back edge.
static uint32_t a64_loop_temp(A64Loop *self) {
    for (uint32_t d = self->next_dp; d < 32; d++) {
        if (d >= 8 && d < 16) {
            continue;
        }
        bool used = false;
        for (uint32_t i = 0; i < self->nregs; i++) {
            if (self->r[checked_index(i, 64)].kind == LOOP_NUM && self->r[checked_index(i, 64)].dp == d) {
                used = true;
                break;
            }
        }
        if (!used) {
            return d;
        }
    }
    self->next_dp = 33; // Discard this trial on register exhaustion.
    return 0;
}

static void a64_loop_preserve(A64Loop *self, A64Buf *a, uint32_t d, uint32_t except) {
    uint32_t saved = 0;
    for (uint32_t i = 0; i < self->nregs; i++) {
        LoopReg *v = &self->r[checked_index(i, 64)];
        if (i == except || v->kind != LOOP_NUM || v->dp != d) {
            continue;
        }
        if (saved == 0) {
            saved = a64_loop_temp(self);
            a64_fmov_d(a, saved, d);
        }
        v->dp = saved;
    }
}

static uint32_t a64_loop_result(A64Loop *self, A64Buf *a, uint32_t x, uint32_t src) {
    LoopReg *dst = &self->r[checked_index(x, 64)];
    if (dst->entry == LOOP_NUM) {
        if (src != dst->dp) {
            a64_loop_preserve(self, a, dst->dp, x);
            if (src != 0) {
                a64_fmov_d(a, dst->dp, src);
            }
        }
    } else {
        dst->dp = src != 0 ? src : a64_loop_temp(self);
    }
    dst->kind = LOOP_NUM;
    return dst->dp;
}

static bool a64_loop_read(A64Loop *self, uint32_t v) {
    if (v >= self->nregs) {
        return false;
    }
    if (!self->r[checked_index(v, 64)].written) {
        self->r[checked_index(v, 64)].input = true;
    }
    return true;
}

static uint32_t a64_loop_field(A64Loop *self, uint32_t root, uint32_t slot) {
    for (uint32_t j = 0; j < self->count; j++) {
        if (self->fields[checked_index(j, 16)].root == root &&
            self->fields[checked_index(j, 16)].slot == slot) {
            return j;
        }
    }
    return self->count;
}

// Scripts evaluated by a host keep top-level lexical bindings outside
// the frame. Give each one a virtual register. The guards below reject
// pending declarations, property-backed globals and writes to const.
static uint32_t a64_loop_normalize(A64Loop *self, uint32_t ins, uint32_t pc) {
    uint8_t op = dec_op(ins);
    if (op == OP_CALL_METHOD && self->method_pc != NO_PROTO && pc == self->method_pc + 2) {
        return enc_abc(OP_SQRT, dec_a(ins), dec_a(ins) + 1, 0);
    }
    if (op != OP_GET_GLOBAL && op != OP_SET_GLOBAL) {
        return ins;
    }
    uint32_t idx = (uint32_t)dec_bx(ins);
    if (self->image != NULL) {
        idx = self->image->globals[idx];
    }
    uint32_t g = self->frame_regs;
    while (g < self->nregs && self->r[checked_index(g, 64)].global != idx) {
        g += 1;
    }
    if (g == self->nregs) {
        if (g >= 64) {
            return ins;
        }
        self->r[checked_index(g, 64)].global = idx;
        self->r[checked_index(g, 64)].root = g;
        self->nregs += 1;
    }
    if (op == OP_GET_GLOBAL) {
        return enc_abc(OP_MOV, dec_a(ins), (uint8_t)g, 0);
    }
    return enc_abc(OP_MOV, (uint8_t)g, dec_a(ins), 0);
}

// Track receiver copies back to a binding which the loop never
// changes. An own data slot needs a single shape check for the loop.
static bool a64_loop_analyze(A64Loop *self, const SharedModule *m, const FnProto *fp, const uint32_t *code,
                             const IcEntry *ics, uint32_t head, uint32_t tail) {
    self->nregs = (uint32_t)fp->max_regs;
    self->frame_regs = self->nregs;
    if (self->nregs > 64 || tail - head > 160) {
        return false;
    }
    self->iv = (uint32_t)dec_a(code[tail]);
    self->limit = self->iv + 1;
    uint32_t bound = self->limit;
    if (!a64_loop_read(self, self->iv) || !a64_loop_read(self, self->limit)) {
        return false;
    }
    for (uint32_t i = 0; i < self->nregs; i++) {
        self->r[checked_index(i, 64)].root = i;
    }
    for (uint32_t pc = head; pc < tail; pc++) {
        uint32_t ins = a64_loop_normalize(self, code[pc], pc);
        uint8_t op = dec_op(ins);
        uint32_t x = (uint32_t)dec_a(ins);
        uint32_t y = (uint32_t)dec_b(ins);
        uint32_t z = (uint32_t)dec_c(ins);
        if (x >= self->nregs) {
            return false;
        }
        {
            if (op == OP_MOV || op == OP_ADDI || op == OP_JS_ADDI || op == OP_SUBI) {
                if (!a64_loop_read(self, y)) {
                    return false;
                }
            } else if (op == OP_LOADI) {
                (void)0;
            } else if (op == OP_LOADK) {
                uint32_t k = (uint32_t)dec_bx(ins);
                if (k >= (self->image != NULL ? self->image->constants_len : m->consts_len)) {
                    return false;
                }
                JsVal literal = self->image != NULL ? image_constant((XjbImage *)self->image, k) : m->consts[k];
                if (!val_is_num(literal)) {
                    return false;
                }
                if (!val_is_i32(literal)) {
                    self->integers = false;
                }
            } else if (op == OP_SQRT || op == OP_NEG || op == OP_ABS) {
                if (!a64_loop_read(self, y)) {
                    return false;
                }
                self->integers = false;
            } else if (op == OP_ADD || op == OP_SUB || op == OP_MUL || op == OP_DIV || op == OP_BIT_AND ||
                       op == OP_BIT_OR || op == OP_BIT_XOR || op == OP_SHL || op == OP_SHR) {
                if (!a64_loop_read(self, y) || !a64_loop_read(self, z)) {
                    return false;
                }
                if (op == OP_MUL || op == OP_DIV) {
                    self->integers = false;
                }
            } else if (op == OP_GET_PROP || op == OP_SET_PROP) {
                if (ics == NULL || z >= (uint32_t)fp->ic_count || !a64_loop_read(self, y)) {
                    return false;
                }
                if (op == OP_SET_PROP && !a64_loop_read(self, x)) {
                    return false;
                }
                uint32_t root = self->r[checked_index((op == OP_GET_PROP ? y : x), 64)].root;
                if (root >= self->nregs || root == self->iv || root == self->limit) {
                    return false;
                }
                if (root == self->method_root) {
                    return false;
                }
                // A dynamic unary method call can use the same lowering
                // as OP_SQRT if the global target is invariant. The
                // argument move must not observe the method temporary.
                if (op == OP_GET_PROP && root >= self->frame_regs && pc + 2 < tail &&
                    dec_op(code[pc + 2]) == OP_CALL_METHOD) {
                    uint32_t arg = code[pc + 1];
                    uint32_t call = code[pc + 2];
                    if (self->method_pc != NO_PROTO || self->r[checked_index(root, 64)].kind != 0 || x == y ||
                        dec_op(arg) != OP_MOV || dec_a(arg) != x + 1 || dec_b(arg) == x || dec_a(call) != x ||
                        dec_b(call) != y || dec_c(call) != 1) {
                        return false;
                    }
                    self->method_root = root;
                    self->method_pc = pc;
                    self->method_atom = m->ic_atoms[fp->ic_base + z];
                    self->r[checked_index(root, 64)].kind = LOOP_OBJ;
                    continue;
                }
                const IcEntry *ic = &ics[z];
                if (ic->shape_id == 0xFFFFFFFFu || ic->holder_obj != NO_PROTO ||
                    (uint32_t)ic->slot_idx >= OBJ_INLINE_SLOTS) {
                    return false;
                }
                if (self->r[checked_index(root, 64)].kind == LOOP_OBJ &&
                    self->r[checked_index(root, 64)].shape != ic->shape_id) {
                    return false;
                }
                self->r[checked_index(root, 64)].kind = LOOP_OBJ;
                self->r[checked_index(root, 64)].shape = ic->shape_id;
                uint32_t f = a64_loop_field(self, root, (uint32_t)ic->slot_idx);
                if (f == self->count) {
                    if (f == 16) {
                        return false;
                    }
                    self->fields[checked_index(f, 16)].root = root;
                    self->fields[checked_index(f, 16)].slot = (uint32_t)ic->slot_idx;
                    self->fields[checked_index(f, 16)].dp = a64_loop_alloc_d(self);
                    self->count += 1;
                }
                self->integers = false;
                if (op == OP_SET_PROP) {
                    self->fields[checked_index(f, 16)].written = true;
                    continue;
                }
            } else {
                return false;
            }
        }
        if (x == self->iv) {
            return false;
        }
        // Parameter-bound loops may refresh the cached bound at the step.
        if (x == self->limit) {
            if (op != OP_MOV || pc + 1 != tail) {
                return false;
            }
            bound = y;
        }
        self->r[checked_index(x, 64)].written = true;
        self->r[checked_index(x, 64)].root = op == OP_MOV ? self->r[checked_index(y, 64)].root : 0xFFFFFFFFu;
    }
    for (uint32_t i = 0; i < self->nregs; i++) {
        LoopReg *v = &self->r[checked_index(i, 64)];
        if (v->kind == LOOP_OBJ && v->written) {
            return false;
        }
        if (v->input && v->kind == 0) {
            v->kind = (self->integers || i == self->iv || i == self->limit || i == bound) ? LOOP_INT : LOOP_NUM;
        }
        v->entry = v->kind;
    }
    return true;
}

static void a64_loop_load_slot(A64Loop *self, A64Buf *a, const JitState *js, uint32_t i) {
    if (i < self->frame_regs) {
        a64_ldr_x(a, 0, 19, i * 8);
    } else {
        a64_ldr_x(a, 9, 28, js->off_env_globals);
        a64_load_u32(a, 1, self->r[checked_index(i, 64)].global);
        a64_ldr_x_idx8(a, 0, 9, 1);
    }
}

static void a64_loop_guard(A64Loop *self, A64Buf *a, const JitState *js, uint32_t fail) {
    // Check the function identity before any unboxing. Numeric field
    // guards also prevent an aliased write to the method's own slot.
    if (self->method_root != NO_PROTO) {
        a64_ldr_x(a, 0, 28, js->off_env_iso);
        a64_load_u32(a, 1, self->r[checked_index(self->method_root, 64)].global);
        a64_load_u32(a, 2, self->method_atom);
        a64_ldr_x(a, 9, 28, js->off_env_intrinsic);
        a64_stp_pre(a, 29, 30, -2);
        a64_blr(a, 9);
        a64_ldp_post(a, 29, 30, 2);
        a64_load_u64(a, 1, val_native_func(NATIVE_MATH_SQRT));
        a64_cmp_x(a, 0, 1);
        a64_branch_to(a, CC_NE, fail);
    }
    for (uint32_t i = self->frame_regs; i < self->nregs; i++) {
        if (i == self->method_root) {
            continue;
        }
        a64_load_u32(a, 1, self->r[checked_index(i, 64)].global);
        a64_ldr_w(a, 0, 28, js->off_env_globals_len);
        a64_cmp_w(a, 1, 0);
        a64_branch_to(a, CC_HS, fail);
        a64_ldr_x(a, 9, 28, js->off_env_global_flags);
        a64_ldr_b_idx(a, 0, 9, 1);
        a64_cmp_w_imm(a, 0, BIND_LET);
        if (!self->r[checked_index(i, 64)].written) {
            a64_emit_bcond(a, CC_EQ, 2);
            a64_cmp_w_imm(a, 0, BIND_CONST);
        }
        a64_branch_to(a, CC_NE, fail);
    }
    for (uint32_t i = 0; i < self->nregs; i++) {
        LoopReg *v = &self->r[checked_index(i, 64)];
        if (!v->input || i == self->method_root) {
            continue;
        }
        a64_loop_load_slot(self, a, js, i);
        if (v->kind == LOOP_NUM) {
            v->dp = a64_loop_alloc_d(self);
            a64_patch_bcond(a, a64_unbox_num_to_d(a, 0, v->dp), CC_NE, fail);
            continue;
        }
        a64_and_x(a, 1, 0, 27);
        if (v->kind == LOOP_INT) {
            a64_cmp_x(a, 1, 26);
            a64_branch_to(a, CC_NE, fail);
            a64_mov_w(a, a64_loop_gp(self, i), 0);
            continue;
        }
        a64_movz_x(a, 9, 0xFFFAu, 3);
        a64_cmp_x(a, 1, 9);
        a64_branch_to(a, CC_NE, fail);
        a64_ldr_w(a, 1, 28, js->off_env_global_obj);
        a64_cmp_w(a, 0, 1);
        a64_branch_to(a, CC_EQ, fail);
        uint32_t base = a64_loop_gp(self, i);
        a64_load_u32(a, 1, js->sz_obj);
        a64_umaddl(a, base, 0, 1, 21);
        // Different source variables can point at the very same object.
        for (uint32_t j = 0; j < i; j++) {
            if (j != self->method_root && self->r[checked_index(j, 64)].kind == LOOP_OBJ) {
                a64_cmp_x(a, base, self->r[checked_index(j, 64)].gp);
                a64_branch_to(a, CC_EQ, fail);
            }
        }
        a64_ldr_x(a, 1, base, js->off_obj_aux);
        a64_patch_cbnz_x(a, a64_emit_cbnz_x(a, 1, 0), 1, fail);
        a64_ldr_b(a, 1, base, js->off_obj_special);
        a64_patch_cbnz(a, a64_emit_cbnz(a, 1, 0), 1, fail);
        a64_ldr_b(a, 1, base, js->off_obj_integrity);
        a64_patch_cbnz(a, a64_emit_cbnz(a, 1, 0), 1, fail);
        a64_ldr_w(a, 1, base, js->off_obj_shape);
        a64_load_u32(a, 0, v->shape);
        a64_cmp_w(a, 1, 0);
        a64_branch_to(a, CC_NE, fail);
    }
    for (uint32_t i = 0; i < self->count; i++) {
        LoopField *f = &self->fields[checked_index(i, 16)];
        a64_ldr_x(a, 0, self->r[checked_index(f->root, 64)].gp, js->off_obj_slots + f->slot * 8);
        a64_patch_bcond(a, a64_unbox_num_to_d(a, 0, f->dp), CC_NE, fail);
    }
    // Both bounds are signed int32. Strict comparison guarantees that
    // every increment including the final one is representable.
    a64_cmp_w(a, self->r[checked_index(self->iv, 64)].gp, self->r[checked_index(self->limit, 64)].gp);
    a64_branch_to(a, CC_GE, fail);
}

static uint32_t a64_loop_number(A64Loop *self, A64Buf *a, uint32_t src, uint32_t scratch) {
    if (self->r[checked_index(src, 64)].kind == LOOP_INT) {
        a64_scvtf_d_w(a, scratch, self->r[checked_index(src, 64)].gp);
        return scratch;
    }
    return self->r[checked_index(src, 64)].dp;
}

// NaNs may carry any payload while unboxed. Never expose a negative
// quiet NaN as a tagged value, including in a property or temporary.
static void a64_loop_box(A64Buf *a, uint32_t d) {
    a64_fcmp_d(a, d, d);
    a64_fmov_x_d(a, 0, d);
    a64_emit_bcond(a, CC_VC, 2);
    a64_movz_x(a, 0, 0x7FF8u, 3);
}

static void a64_loop_flush(A64Loop *self, A64Buf *a, const JitState *js) {
    for (uint32_t i = 0; i < self->nregs; i++) {
        LoopReg *v = &self->r[checked_index(i, 64)];
        if ((!v->written && i != self->iv) || v->kind == 0) {
            continue;
        }
        if (v->kind == LOOP_INT) {
            a64_orr_x(a, 0, 26, v->gp);
        } else if (v->kind == LOOP_NUM) {
            a64_loop_box(a, v->dp);
        } else {
            a64_loop_load_slot(self, a, js, v->root);
        }
        if (i < self->frame_regs) {
            a64_str_x(a, 0, 19, i * 8);
        } else {
            a64_ldr_x(a, 9, 28, js->off_env_globals);
            a64_load_u32(a, 1, v->global);
            a64_str_x_idx8(a, 0, 9, 1);
        }
    }
    for (uint32_t i = 0; i < self->count; i++) {
        LoopField *f = &self->fields[checked_index(i, 16)];
        if (!f->written) {
            continue;
        }
        a64_loop_box(a, f->dp);
        a64_str_x(a, 0, self->r[checked_index(f->root, 64)].gp, js->off_obj_slots + f->slot * 8);
    }
}

static bool a64_loop_emit_body(A64Loop *self, A64Buf *a, const JitState *js, const SharedModule *m,
                               const uint32_t *code, const IcEntry *ics, uint32_t head, uint32_t tail) {
    uint32_t checks = 0;
    for (uint32_t pc = head; pc < tail; pc++) {
        if (pc == self->method_pc) {
            continue;
        }
        uint32_t ins = a64_loop_normalize(self, code[pc], pc);
        uint8_t op = dec_op(ins);
        uint32_t x = (uint32_t)dec_a(ins);
        uint32_t y = (uint32_t)dec_b(ins);
        uint32_t z = (uint32_t)dec_c(ins);
        LoopReg *dst = &self->r[checked_index(x, 64)];
        if (op == OP_LOADI || op == OP_LOADK) {
            JsVal k = op == OP_LOADI
                          ? val_i32(dec_sbx(ins))
                          : (self->image != NULL ? image_constant((XjbImage *)self->image, dec_bx(ins))
                                                 : m->consts[dec_bx(ins)]);
            if (val_is_i32(k)) {
                a64_load_u32(a, a64_loop_gp(self, x), val_as_u32(k));
                dst->kind = LOOP_INT;
            } else {
                a64_load_u64(a, 0, k);
                a64_fmov_d_x(a, a64_loop_result(self, a, x, 0), 0);
            }
            continue;
        }
        LoopReg *left = &self->r[checked_index(y, 64)];
        if (op == OP_MOV) {
            if (left->kind == LOOP_OBJ) {
                dst->root = left->root;
            } else if (left->kind == LOOP_INT) {
                a64_mov_w(a, a64_loop_gp(self, x), left->gp);
            } else {
                a64_loop_result(self, a, x, left->dp);
            }
            dst->kind = left->kind;
            continue;
        }
        if (op == OP_GET_PROP || op == OP_SET_PROP) {
            uint32_t root = op == OP_GET_PROP ? left->root : dst->root;
            uint32_t fi = a64_loop_field(self, root, (uint32_t)ics[z].slot_idx);
            if (fi >= self->count) {
                return false;
            }
            if (op == OP_GET_PROP) {
                a64_loop_result(self, a, x, self->fields[checked_index(fi, 16)].dp);
            } else {
                if (left->kind == LOOP_OBJ) {
                    return false;
                }
                uint32_t d = self->fields[checked_index(fi, 16)].dp;
                uint32_t b = a64_loop_number(self, a, y, 0);
                if (d != b) {
                    a64_loop_preserve(self, a, d, self->nregs);
                    a64_fmov_d(a, d, b);
                }
            }
            continue;
        }
        if (left->kind == LOOP_OBJ) {
            return false;
        }
        bool imm = op == OP_ADDI || op == OP_JS_ADDI || op == OP_SUBI;
        bool unary = op == OP_SQRT || op == OP_NEG || op == OP_ABS;
        if (!imm && !unary && self->r[checked_index(z, 64)].kind == LOOP_OBJ) {
            return false;
        }
        if (op == OP_BIT_AND || op == OP_BIT_OR || op == OP_BIT_XOR || op == OP_SHL || op == OP_SHR) {
            if (left->kind != LOOP_INT || self->r[checked_index(z, 64)].kind != LOOP_INT) {
                return false;
            }
            uint32_t d = a64_loop_gp(self, x);
            uint32_t b = left->gp;
            uint32_t c = self->r[checked_index(z, 64)].gp;
            if (op == OP_BIT_AND) {
                a64_and_w(a, d, b, c);
            } else if (op == OP_BIT_OR) {
                a64_orr_w(a, d, b, c);
            } else if (op == OP_BIT_XOR) {
                a64_eor_w(a, d, b, c);
            } else if (op == OP_SHL) {
                a64_lslv_w(a, d, b, c);
            } else {
                a64_asrv_w(a, d, b, c);
            }
            dst->kind = LOOP_INT;
            continue;
        }
        int32_t delta = (int32_t)(int8_t)z;
        if (self->integers) {
            if (checks >= 4) {
                return false;
            }
            checks += 1;
            if (imm) {
                if (delta >= 0) {
                    a64_adds_w_imm(a, 0, left->gp, (uint32_t)delta);
                } else {
                    a64_subs_w_imm(a, 0, left->gp, (uint32_t)-delta);
                }
            } else if (op == OP_ADD) {
                a64_adds_w(a, 0, left->gp, self->r[checked_index(z, 64)].gp);
            } else if (op == OP_SUB) {
                a64_subs_w(a, 0, left->gp, self->r[checked_index(z, 64)].gp);
            } else {
                return false;
            }
            // Keep the old destination until the checked operation
            // succeeds. Overflow resumes in the VM at this instruction.
            uint32_t ok = a64_emit_bcond(a, CC_VC, 0);
            a64_loop_flush(self, a, js);
            a64_emit_bail(a, pc);
            a64_patch_bcond(a, ok, CC_VC, a->len);
            a64_mov_w(a, a64_loop_gp(self, x), 0);
            dst->kind = LOOP_INT;
            continue;
        }
        uint32_t b = a64_loop_number(self, a, y, 0);
        uint32_t c = (imm || unary) ? 1u : a64_loop_number(self, a, z, 1);
        uint32_t d = 0;
        // Lower a result immediately stored into an own numeric field
        // directly into the field's register. Keep the temporary live.
        uint32_t next = code[pc + 1];
        if (!dst->input && dec_op(next) == OP_SET_PROP && dec_b(next) == x) {
            uint32_t receiver = (uint32_t)dec_a(next);
            if (receiver == x || self->r[checked_index(receiver, 64)].kind != LOOP_OBJ) {
                return false;
            }
            uint32_t fi = a64_loop_field(self, self->r[checked_index(receiver, 64)].root,
                                         (uint32_t)ics[dec_c(next)].slot_idx);
            if (fi >= self->count) {
                return false;
            }
            d = self->fields[checked_index(fi, 16)].dp;
            a64_loop_preserve(self, a, d, x);
            dst->dp = d;
            pc += 1;
        } else {
            d = a64_loop_result(self, a, x, 0);
        }
        if (unary) {
            if (op == OP_NEG) {
                a64_fneg_d(a, d, b);
            } else if (op == OP_ABS) {
                a64_fabs_d(a, d, b);
            } else {
                a64_fsqrt_d(a, d, b);
            }
        } else {
            if (imm) {
                a64_load_u32(a, 0, (uint32_t)delta);
                a64_scvtf_d_w(a, 1, 0);
            }
            if (op == OP_ADD || imm) {
                a64_fadd_d(a, d, b, c);
            } else if (op == OP_SUB) {
                a64_fsub_d(a, d, b, c);
            } else if (op == OP_MUL) {
                a64_fmul_d(a, d, b, c);
            } else if (op == OP_DIV) {
                a64_fdiv_d(a, d, b, c);
            } else {
                return false;
            }
        }
        dst->kind = LOOP_NUM;
    }
    // Values carried around the back edge must still be in the
    // registers, and the representation, assumed by the first read.
    for (uint32_t i = 0; i < self->nregs; i++) {
        if (self->r[checked_index(i, 64)].input &&
            self->r[checked_index(i, 64)].kind != self->r[checked_index(i, 64)].entry) {
            return false;
        }
    }
    return self->next_gp <= 18 && self->next_dp <= 32;
}

static bool a64_loop_emit(A64Loop *self, A64Buf *a, const JitState *js, const SharedModule *m,
                          const FnProto *fp, const uint32_t *code, const IcEntry *ics, uint32_t head,
                          uint32_t tail) {
    if (!a64_loop_analyze(self, m, fp, code, ics, head, tail)) {
        return false;
    }
    // Share one guard failure branch to the ordinary body. The caller
    // appends the successful loop's exit branch after this prefix.
    a64_emit_b(a, 2);
    uint32_t fail = a64_emit_b(a, 0);
    a64_loop_guard(self, a, js, fail);
    uint32_t start = a->len;
    if (!a64_loop_emit_body(self, a, js, m, code, ics, head, tail)) {
        return false;
    }
    if (js->guarded) {
        a64_sub_w_imm(a, 23, 23, 1);
        uint32_t run = a64_emit_cbnz(a, 23, 0);
        a64_loop_flush(self, a, js);
        a64_emit_bail(a, tail);
        a64_patch_cbnz(a, run, 23, a->len);
    }
    uint32_t i = self->r[checked_index(self->iv, 64)].gp;
    a64_add_w_imm(a, i, i, 1);
    a64_cmp_w(a, i, self->r[checked_index(self->limit, 64)].gp);
    a64_branch_to(a, CC_LT, start);
    a64_loop_flush(self, a, js);
    a64_patch_b(a, fail, a->len + 1);
    return !a->oom;
}

static void arm64_init(JitState *self) {
    self->protos = NULL;
    self->fn_entries = NULL;
    self->fn_signatures = NULL;
    self->protos_len = 0;
    self->enabled = true;
    JsObject o = {.proto_obj = NO_PROTO, .gc_state = SLOT_FREE, .integrity = INTEGRITY_OPEN};
    size_t ob = (size_t)&o;
    self->sz_obj = (uint32_t)sizeof(JsObject);
    self->off_obj_shape = (uint32_t)((size_t)&o.shape_id - ob);
    self->off_obj_proto = (uint32_t)((size_t)&o.proto_obj - ob);
    self->off_obj_integrity = (uint32_t)((size_t)&o.integrity - ob);
    self->off_obj_special = (uint32_t)((size_t)&o.special_kind - ob);
    self->off_obj_aux = (uint32_t)((size_t)&o.aux - ob);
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
    self->off_uv_closed = (uint32_t)((size_t)&uv.closed_val - uvb);
    self->off_uv_slot = (uint32_t)((size_t)&uv.stack_slot - uvb);
    IcEntry entry = {.shape_id = 0xFFFFFFFFu,
                     .proto_guard = 0xFFFFFFFFu,
                     .holder_obj = 0xFFFFFFFFu,
                     .trans_from = 0xFFFFFFFFu};
    size_t icb = (size_t)&entry;
    self->off_ic_second_shape = (uint32_t)((size_t)&entry.trans_from - icb);
    self->off_ic_second_slot = (uint32_t)((size_t)&entry.trans_slot - icb);
    JsClass klass = {.parent_class = 0xFFFFFFFFu, .proto_obj = 0xFFFFFFFFu, .static_obj = 0xFFFFFFFFu};
    self->off_class_proto = (uint32_t)((size_t)&klass.proto_obj - (size_t)&klass);
    JitEnv ev = {.global_obj = NO_PROTO, .object_proto = NO_PROTO};
    size_t evb = (size_t)&ev;
    self->off_env_root = (uint32_t)((size_t)&ev.root - evb);
    self->off_env_child_pc = (uint32_t)((size_t)&ev.child_pc - evb);
    self->off_env_classes = (uint32_t)((size_t)&ev.classes - evb);
    self->guarded = false;
    self->off_env_remaining = (uint32_t)((size_t)&ev.remaining - evb);
    self->off_env_consts = (uint32_t)((size_t)&ev.consts - evb);
    self->off_env_objs = (uint32_t)((size_t)&ev.objs - evb);
    self->off_env_typeds = (uint32_t)((size_t)&ev.typeds - evb);
    self->off_env_arrs = (uint32_t)((size_t)&ev.arrs - evb);
    self->off_env_closures = (uint32_t)((size_t)&ev.closures - evb);
    self->off_env_upvals = (uint32_t)((size_t)&ev.upvals - evb);
    self->off_env_entries = (uint32_t)((size_t)&ev.fn_entries - evb);
    self->off_env_signatures = (uint32_t)((size_t)&ev.fn_signatures - evb);
    self->off_env_globals = (uint32_t)((size_t)&ev.globals - evb);
    self->off_env_global_flags = (uint32_t)((size_t)&ev.global_flags - evb);
    self->off_env_global_obj = (uint32_t)((size_t)&ev.global_obj - evb);
    self->off_env_object_proto = (uint32_t)((size_t)&ev.object_proto - evb);
    self->off_env_globals_len = (uint32_t)((size_t)&ev.globals_len - evb);
    self->off_env_typed_length_custom = (uint32_t)((size_t)&ev.typed_length_custom - evb);
    self->off_env_this = (uint32_t)((size_t)&ev.this_val - evb);
    self->off_env_iso = (uint32_t)((size_t)&ev.iso - evb);
    self->off_env_leaf = (uint32_t)((size_t)&ev.leaf - evb);
    self->off_env_intrinsic = (uint32_t)((size_t)&ev.intrinsic - evb);
    self->off_env_heap = (uint32_t)((size_t)&ev.heap - evb);
    self->off_env_new_obj = (uint32_t)((size_t)&ev.new_obj - evb);
    self->off_env_regs = (uint32_t)((size_t)&ev.regs - evb);
    self->off_env_ics = (uint32_t)((size_t)&ev.ics - evb);
}

static void arm64_destroy(JitState *self) {
    {
        JitProto *ps = self->protos;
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
        uint32_t *fa = self->fn_signatures;
        if (fa) {
            free(fa);
            self->fn_signatures = NULL;
        }
    }
    self->protos_len = 0;
}

static void arm64_ensure_protos(JitState *self, uint32_t n) {
    if (n <= self->protos_len) {
        return;
    }
    void *np = realloc((void *)self->protos, (size_t)n * sizeof(JitProto));
    if (np == NULL) {
        return;
    }
    // realloc may invalidate the original pointer even if the next
    // allocation fails. Publish each pointer before attempting the next.
    self->protos = (JitProto *)np;
    void *ne = realloc((void *)self->fn_entries, (size_t)n * sizeof(size_t));
    if (ne == NULL) {
        return;
    }
    self->fn_entries = (size_t *)ne;
    void *na = realloc((void *)self->fn_signatures, (size_t)n * sizeof(uint32_t));
    if (na == NULL) {
        return;
    }
    self->fn_signatures = (uint32_t *)na;
    JitProto empty = {.last_bail_pc = 0xFFFFFFFFu};
    for (uint32_t i = self->protos_len; i < n; i++) {
        self->protos[i] = empty;
        self->fn_entries[i] = 0;
        self->fn_signatures[i] = 0xFFFFFFFFu;
    }
    self->protos_len = n;
}

// Only root calls may allocate or publish writes through leaf helpers.
static bool arm64_supports(uint8_t op, bool nested) {
    {
        if (op == OP_SET_UPVAL || op == OP_SET_PROP || op == OP_SET_ELEM || op == OP_NEW_OBJ ||
            op == OP_NEW_ARR || op == OP_ARR_PUSH || op == OP_DEF_FIELD || op == OP_SET_GLOBAL) {
            return !nested;
        } else if (op == OP_NOP || op == OP_MOV || op == OP_LOADK || op == OP_LOADI || op == OP_LOAD_PRIM ||
                   op == OP_GET_GLOBAL || op == OP_THIS || op == OP_SUPER_METHOD || op == OP_ADD ||
                   op == OP_SUB || op == OP_MUL || op == OP_DIV || op == OP_ADDI || op == OP_JS_ADDI ||
                   op == OP_SUBI || op == OP_NEG || op == OP_BIT_AND || op == OP_BIT_OR || op == OP_BIT_XOR ||
                   op == OP_BIT_NOT || op == OP_SHL || op == OP_SHR || op == OP_LT || op == OP_LE ||
                   op == OP_EQ || op == OP_NE || op == OP_LOOSE_EQ || op == OP_LOOSE_NE || op == OP_JMP ||
                   op == OP_JMP_FALSE || op == OP_JMP_TRUE || op == OP_FOR_LT_INC || op == OP_GET_PROP ||
                   op == OP_GET_ELEM || op == OP_LEN || op == OP_GET_UPVAL || op == OP_TYPEOF ||
                   op == OP_IS_ARRAY || op == OP_MOD || op == OP_CALL_DIRECT || op == OP_CALL ||
                   op == OP_CALL_METHOD || op == OP_SQRT || op == OP_ROUND || op == OP_FLOOR || op == OP_ABS ||
                   op == OP_RET || op == OP_RET_UNDEF) {
            return true;
        } else {
            return false;
        }
    }
}

// Keep nested entries read-only while their windows overlap the caller.
static bool arm64_check_entry(const FnProto *fp, const uint32_t *code, bool nested) {
    if ((fp->flags & ~((FN_FLAG_STRICT | FN_FLAG_ARROW) | FN_METADATA)) != 0) {
        return false;
    }
    if (fp->code_len == 0 || fp->code_len > 2048 || fp->arity >= 250) {
        return false;
    }
    for (uint32_t i = 0; i < fp->code_len; i++) {
        uint32_t ins = code[fp->code_off + i];
        uint8_t op = (uint8_t)(ins & 0xFFu);
        // Preserve the caller's arguments while restoring a native chain.
        if (nested && dec_a(ins) < fp->arity && op != OP_NOP && op != OP_JMP && op != OP_JMP_FALSE &&
            op != OP_JMP_TRUE && op != OP_RET && op != OP_RET_UNDEF) {
            return false;
        }
        if (!arm64_supports(op, nested)) {
            return false;
        }
    }
    return true;
}

static void arm64_leaf(JitState *self, A64Buf *a, uint32_t ins, uint32_t rel, uint32_t site) {
    a64_ldr_x(a, 0, 28, self->off_env_iso);
    a64_mov_x(a, 1, 19);
    a64_load_u32(a, 2, ins);
    if (dec_op(ins) == OP_GET_PROP || dec_op(ins) == OP_SET_PROP) {
        a64_load_u32(a, 3, site);
    }
    a64_ldr_x(a, 9, 28, self->off_env_leaf);
    a64_stp_pre(a, 29, 30, -2);
    a64_blr(a, 9);
    a64_ldp_post(a, 29, 30, 2);
    uint32_t ok = a64_emit_cbnz(a, 0, 0);
    a64_emit_bail(a, rel);
    a64_patch_cbnz(a, ok, 0, a->len);
}

// Check an ordinary object at x9. A matching shape without descriptors
// guarantees that the cached key still names the same data slot.
static void arm64_guard_shape(JitState *self, A64Buf *a, uint32_t shape, uint32_t miss) {
    a64_ldr_x(a, 11, 9, self->off_obj_aux);
    a64_patch_cbnz_x(a, a64_emit_cbnz_x(a, 11, 0), 11, miss);
    a64_ldr_b(a, 11, 9, self->off_obj_special);
    a64_patch_cbnz(a, a64_emit_cbnz(a, 11, 0), 11, miss);
    a64_ldr_w(a, 11, 9, self->off_obj_shape);
    if (shape < 4096) {
        a64_cmp_w_imm(a, 11, shape);
    } else {
        a64_load_u32(a, 10, shape);
        a64_cmp_w(a, 11, 10);
    }
    a64_branch_to(a, CC_NE, miss);
}

static void arm64_guard_parent(JitState *self, A64Buf *a, uint32_t oid, uint32_t miss) {
    a64_ldr_w(a, 11, 9, self->off_obj_proto);
    a64_load_u32(a, 12, oid);
    a64_cmp_w(a, 11, 12);
    a64_branch_to(a, CC_NE, miss);
    a64_load_u32(a, 9, self->sz_obj);
    a64_umaddl(a, 9, 12, 9, 21);
}

static bool arm64_compile_proto(JitState *self, const SharedModule *m, uint32_t proto_idx,
                                const IcEntry *ic_base) {
    arm64_ensure_protos(self, m->protos_len);
    if (proto_idx >= self->protos_len) {
        return false;
    }
    JitProto *jp = &self->protos[proto_idx];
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
    // Allocate executable page(s) — generous 512 bytes per bytecode insn max, page-aligned
    size_t est_bytes = (size_t)fp->code_len * 512 + 4096 & ~((size_t)4095);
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
    A64JumpPatch *patches = malloc((size_t)max_patches * sizeof(A64JumpPatch));
    uint32_t patch_cnt = 0;
    if (patches == NULL) {
        free(pc_offs);
        xjs_jit_free(exec_mem, est_bytes);
        jp->state = 2;
        return false;
    }
    XjbImage *image = module_image_at((SharedModule *)m, proto_idx);
    const uint32_t *bc = module_code_for((SharedModule *)m, proto_idx);
    bool nested_ok = arm64_check_entry(fp, bc, true);
    bool entry_ok = nested_ok || arm64_check_entry(fp, bc, false);
    bool needs_this = false;
    for (uint32_t i = 0; i < fp->code_len; i++) {
        if (dec_op(bc[fp->code_off + i]) == OP_THIS) {
            needs_this = true;
            break;
        }
    }
    // A sloppy receiver may need boxing, which stays in the VM.
    bool publish = entry_ok && (!needs_this || (fp->flags & FN_FLAG_STRICT) != 0);
    xjs_jit_begin_write();
    A64Buf a = {.next_pc = 0xFFFFFFFFu, .bool_pc = 0xFFFFFFFFu};
    a.code = (uint32_t *)exec_mem;
    a.len = 0;
    a.cap = (uint32_t)(est_bytes / 4);
    a.oom = false;
    // ─── Outer C-ABI Entry Wrapper ────────────────────────────────────────
    // Args: x0=R, x1=out_ret, x2=env, x3=cur_upvals, w4=entry_offset, w5=stack_budget
    a64_sub_sp(&a, 96);
    a64_stp_off(&a, 29, 30, 0);
    a64_stp_off(&a, 19, 20, 2);
    a64_stp_off(&a, 21, 22, 4);
    a64_stp_off(&a, 23, 24, 6);
    a64_stp_off(&a, 25, 26, 8);
    a64_stp_off(&a, 27, 28, 10);
    a64_mov_x(&a, 19, 0); // R
    a64_mov_x(&a, 24, 1); // out_ret
    a64_mov_x(&a, 28, 2); // JitEnv* env
    a64_mov_x(&a, 29, 3); // const u32* cur_upvals
    a64_mov_w(&a, 25, 5); // stack_budget
    a64_ldr_x(&a, 20, 28, self->off_env_consts);
    a64_ldr_x(&a, 21, 28, self->off_env_objs);
    a64_ldr_x(&a, 22, 28, self->off_env_typeds);
    // All native descendants share one register budget. Only the
    // outer C wrapper reads and publishes it to the interpreter.
    if (self->guarded) {
        a64_ldr_w(&a, 23, 28, self->off_env_remaining);
    } else {
        a64_ldr_x(&a, 23, 28, self->off_env_arrs);
    }
    a64_movz_x(&a, 26, 0xFFF8u, 3); // VAL_TAG_INT32 / VAL_QNAN_PREFIX
    a64_movz_x(&a, 27, 0xFFFFu, 3); // VAL_TAG_MASK
                                    // Compute body_start + entry_offset (w4) and call it!
    a64_mov_w(&a, 4, 4);
    uint32_t adr_idx = a64_emit(&a, 0x10000009u); // ADR x9, pc0 (patched below)
    a64_add_x(&a, 9, 9, 4);
    a64_blr(&a, 9);
    if (self->guarded) {
        a64_str_w(&a, 23, 28, self->off_env_remaining);
    }
    // Return zero on success or a one-based bailout PC in w0.
    a64_ldp_off(&a, 27, 28, 10);
    a64_ldp_off(&a, 25, 26, 8);
    a64_ldp_off(&a, 23, 24, 6);
    a64_ldp_off(&a, 21, 22, 4);
    a64_ldp_off(&a, 19, 20, 2);
    a64_ldp_off(&a, 29, 30, 0);
    a64_add_sp(&a, 96);
    a64_ret(&a);
    // ─── Bytecode Body Start (`pc0`) ──────────────────────────────────────
    // Resumable children need the same initial contents as a VM
    // register window. The VM's own entry skips this short prologue.
    uint32_t child_entry = a.len;
    if (publish && !nested_ok && fp->max_regs > fp->arity) {
        a64_movz_x(&a, 0, 0xFFF9u, 3);
        for (uint32_t j = (uint32_t)fp->arity; j < (uint32_t)fp->max_regs; j++) {
            a64_str_x(&a, 0, 19, j * 8);
        }
    }
    uint32_t pc0_ins = a.len;
    a64_adr_patch(&a, adr_idx, 9, pc0_ins);
    // Use the offset table as a temporary head-to-tail index until
    // each bytecode PC receives its native address.
    memset(pc_offs, 0, (size_t)fp->code_len * sizeof(uint32_t));
    for (uint32_t t = 1; t + 1 < fp->code_len; t++) {
        uint32_t back = bc[fp->code_off + t];
        if (dec_op(back) == OP_FOR_LT_INC) {
            uint32_t h = (uint32_t)((int32_t)t + 1 + dec_sbx(back));
            if (h < t) {
                pc_offs[h] = t;
            }
        }
    }
    uint32_t fast_tail = 0xFFFFFFFFu;
    uint32_t fast_exit = 0;
    uint32_t ordinary = 0;
    for (uint32_t rel = 0; rel < fp->code_len && !a.oom; rel++) {
        uint32_t tail = pc_offs[rel];
        pc_offs[rel] = (a.len - pc0_ins) * 4;
        if (tail != 0) {
            A64Loop loop = {0};
            a64_loop_set_defaults(&loop);
            loop.image = image;
            A64Buf trial = {.next_pc = 0xFFFFFFFFu, .bool_pc = 0xFFFFFFFFu};
            trial = a;
            if (a64_loop_emit(&loop, &trial, self, m, fp, &bc[fp->code_off], ic_base, rel, tail)) {
                a.len = trial.len;
                fast_tail = tail;
                fast_exit = a64_emit_b(&a, 0);
                ordinary = a.len;
            }
        }
        uint32_t ins = bc[fp->code_off + rel];
        uint8_t op = (uint8_t)(ins & 0xFFu);
        uint32_t ra = ins >> 8 & 0xFFu;
        uint32_t rb = ins >> 16 & 0xFFu;
        uint32_t rc = ins >> 24 & 0xFFu;
        // Check before mutating the loop counter. A zero budget hands
        // this exact instruction back to the interpreter for polling.
        if (self->guarded && (rel == 0 || (op >= OP_JMP && op <= OP_FOR_LT_INC && dec_sbx(ins) < 0))) {
            a64_sub_w_imm(&a, 23, 23, 1);
            uint32_t run = a64_emit_cbnz(&a, 23, 0);
            a64_emit_bail(&a, rel);
            a64_patch_cbnz(&a, run, 23, a.len);
        }
        {
            if (op == OP_NOP) {
                (void)0;
            } else if (op == OP_MOV) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_str_x(&a, 0, 19, ra * 8);
            } else if (op == OP_LOADK) {
                uint32_t k = ins >> 16 & 0xFFFFu;
                if (image != NULL) {
                    a64_load_u64(&a, 0, image_constant(image, k));
                } else if (k < 4096) {
                    a64_ldr_x(&a, 0, 20, k * 8);
                } else {
                    a64_load_u32(&a, 9, k);
                    a64_ldr_x_idx8(&a, 0, 20, 9);
                }
                a64_str_x(&a, 0, 19, ra * 8);
            } else if (op == OP_LOADI) {
                int32_t imm = (int32_t)(ins >> 16 & 0xFFFFu) - SBX_BIAS;
                a64_load_u64(&a, 0, val_i32(imm));
                a64_str_x(&a, 0, 19, ra * 8);
            } else if (op == OP_LOAD_PRIM) {
                a64_load_u64(&a, 0, VAL_TAG_PRIM | (uint64_t)rb);
                a64_str_x(&a, 0, 19, ra * 8);
            } else if (op == OP_ADDI || op == OP_JS_ADDI || op == OP_SUBI) {
                int8_t imm = (int8_t)(ins >> 24 & 0xFFu);
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_and_x(&a, 9, 0, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t j_not_i32 = a64_emit_bcond(&a, CC_NE, 0);
                if (imm >= 0) {
                    a64_adds_w_imm(&a, 0, 0, (uint32_t)imm);
                } else {
                    a64_subs_w_imm(&a, 0, 0, (uint32_t)-((int32_t)imm));
                }
                uint32_t j_ov = a64_emit_bcond(&a, CC_VS, 0);
                a64_orr_x(&a, 0, 26, 0);
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_end = a64_emit_b(&a, 0);
                // Keep doubles and overflowing immediate additions in native code.
                a64_patch_bcond(&a, j_not_i32, CC_NE, a.len);
                a64_patch_bcond(&a, j_ov, CC_VS, a.len);
                a64_ldr_x(&a, 0, 19, rb * 8);
                uint32_t j_bad = a64_unbox_num_to_d(&a, 0, 0);
                a64_load_u32(&a, 1, (uint32_t)(int32_t)imm);
                a64_scvtf_d_w(&a, 1, 1);
                a64_fadd_d(&a, 0, 0, 1);
                a64_store_f64_canon(&a, ra);
                uint32_t j_num = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_bad, CC_NE, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_num, a.len);
                a64_patch_b(&a, j_end, a.len);
            } else if (op == OP_ADD || op == OP_SUB || op == OP_MUL) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_ldr_x(&a, 1, 19, rc * 8);
                // Fast path 1: both f64 (hits 100% in physics/affine loops!)
                a64_and_x(&a, 9, 0, 26);
                a64_cmp_x(&a, 9, 26);
                uint32_t j_a_not_f64 = a64_emit_bcond(&a, CC_EQ, 0);
                a64_and_x(&a, 10, 1, 26);
                a64_cmp_x(&a, 10, 26);
                uint32_t j_b_not_f64 = a64_emit_bcond(&a, CC_EQ, 0);
                a64_fmov_d_x(&a, 0, 0);
                a64_fmov_d_x(&a, 1, 1);
                if (op == OP_ADD) {
                    a64_fadd_d(&a, 0, 0, 1);
                } else if (op == OP_SUB) {
                    a64_fsub_d(&a, 0, 0, 1);
                } else {
                    a64_fmul_d(&a, 0, 0, 1);
                }
                a64_store_f64_canon(&a, ra);
                uint32_t j_done1 = a64_emit_b(&a, 0);
                // Fast path 2: both i32
                a64_patch_bcond(&a, j_a_not_f64, CC_EQ, a.len);
                a64_patch_bcond(&a, j_b_not_f64, CC_EQ, a.len);
                a64_and_x(&a, 9, 0, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t j_mixed1 = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 10, 1, 27);
                a64_cmp_x(&a, 10, 26);
                uint32_t j_mixed2 = a64_emit_bcond(&a, CC_NE, 0);
                uint32_t j_i32_ov = 0;
                uint32_t j_zero_product = 0;
                if (op == OP_ADD) {
                    a64_adds_w(&a, 2, 0, 1);
                    j_i32_ov = a64_emit_bcond(&a, CC_VS, 0);
                    a64_orr_x(&a, 2, 26, 2);
                } else if (op == OP_SUB) {
                    a64_subs_w(&a, 2, 0, 1);
                    j_i32_ov = a64_emit_bcond(&a, CC_VS, 0);
                    a64_orr_x(&a, 2, 26, 2);
                } else {
                    a64_smull(&a, 2, 0, 1);
                    j_zero_product = a64_emit_cbz_x(&a, 2, 0); // use fmul to preserve -0
                    a64_sxtw(&a, 3, 2);
                    a64_cmp_x(&a, 2, 3);
                    j_i32_ov = a64_emit_bcond(&a, CC_NE, 0);
                    a64_mov_w(&a, 2, 2);
                    a64_orr_x(&a, 2, 26, 2);
                }
                a64_str_x(&a, 2, 19, ra * 8);
                uint32_t j_done2 = a64_emit_b(&a, 0);
                // Path 3: mixed i32 + f64 (or i32 overflow -> f64)
                a64_patch_bcond(&a, j_mixed1, CC_NE, a.len);
                a64_patch_bcond(&a, j_mixed2, CC_NE, a.len);
                if (op == OP_MUL) {
                    a64_patch_cbz_x(&a, j_zero_product, 2, a.len);
                    a64_patch_bcond(&a, j_i32_ov, CC_NE, a.len);
                } else {
                    a64_patch_bcond(&a, j_i32_ov, CC_VS, a.len);
                }
                uint32_t jb1 = a64_unbox_num_to_d(&a, 0, 0);
                uint32_t jb2 = a64_unbox_num_to_d(&a, 1, 1);
                if (op == OP_ADD) {
                    a64_fadd_d(&a, 0, 0, 1);
                } else if (op == OP_SUB) {
                    a64_fsub_d(&a, 0, 0, 1);
                } else {
                    a64_fmul_d(&a, 0, 0, 1);
                }
                a64_store_f64_canon(&a, ra);
                uint32_t j_done3 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, jb1, CC_NE, a.len);
                a64_patch_bcond(&a, jb2, CC_NE, a.len);
                if (op == OP_ADD) {
                    // A nested call cannot allocate while its frames are hidden.
                    a64_ldr_x(&a, 9, 28, self->off_env_root);
                    a64_cmp_x(&a, 19, 9);
                    uint32_t root = a64_emit_bcond(&a, CC_EQ, 0);
                    a64_emit_bail(&a, rel);
                    a64_patch_bcond(&a, root, CC_EQ, a.len);
                    arm64_leaf(self, &a, ins, rel, 0);
                } else {
                    a64_emit_bail(&a, rel);
                }
                a64_patch_b(&a, j_done1, a.len);
                a64_patch_b(&a, j_done2, a.len);
                a64_patch_b(&a, j_done3, a.len);
            } else if (op == OP_DIV) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_ldr_x(&a, 1, 19, rc * 8);
                uint32_t jb1 = a64_unbox_num_to_d(&a, 0, 0);
                uint32_t jb2 = a64_unbox_num_to_d(&a, 1, 1);
                a64_fdiv_d(&a, 0, 0, 1);
                a64_store_f64_canon(&a, ra);
                uint32_t j_done = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, jb1, CC_NE, a.len);
                a64_patch_bcond(&a, jb2, CC_NE, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done, a.len);
            } else if (op == OP_SQRT) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                uint32_t jb1 = a64_unbox_num_to_d(&a, 0, 0);
                a64_fsqrt_d(&a, 0, 0);
                a64_store_f64_canon(&a, ra);
                uint32_t j_done = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, jb1, CC_NE, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done, a.len);
            } else if (op == OP_ABS) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                uint32_t jb1 = a64_unbox_num_to_d(&a, 0, 0);
                a64_fabs_d(&a, 0, 0);
                a64_store_f64_canon(&a, ra);
                uint32_t j_done = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, jb1, CC_NE, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done, a.len);
            } else if (op == OP_FLOOR || op == OP_ROUND) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_and_x(&a, 9, 0, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t j_not_i32 = a64_emit_bcond(&a, CC_NE, 0);
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_done1 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_not_i32, CC_NE, a.len);
                a64_and_x(&a, 9, 0, 26);
                a64_cmp_x(&a, 9, 26);
                uint32_t j_bail = a64_emit_bcond(&a, CC_EQ, 0);
                a64_fmov_d_x(&a, 0, 0);
                if (op == OP_ROUND) {
                    a64_load_u64(&a, 9, 0x3FE0000000000000ull); // 0.5
                    a64_fmov_d_x(&a, 1, 9);
                    a64_fadd_d(&a, 0, 0, 1);
                }
                a64_frintm_d(&a, 0, 0);
                // Convert to i32 if in safe range (matches val_num), else store f64
                a64_fabs_d(&a, 4, 0);
                a64_load_u64(&a, 9, 0x41DFFFFFFFC00000ull);
                a64_fmov_d_x(&a, 5, 9);
                a64_fcmp_d(&a, 4, 5);
                uint32_t j_big = a64_emit_bcond(&a, CC_GE, 0);
                a64_fcmp_d_zero(&a, 0);
                uint32_t j_is_zero = a64_emit_bcond(&a, CC_EQ, 0);
                a64_fcvtzs_w_d(&a, 0, 0);
                a64_orr_x(&a, 0, 26, 0);
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_done2 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_big, CC_GE, a.len);
                a64_patch_bcond(&a, j_is_zero, CC_EQ, a.len);
                a64_store_f64_canon(&a, ra);
                uint32_t j_done3 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_bail, CC_EQ, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done1, a.len);
                a64_patch_b(&a, j_done2, a.len);
                a64_patch_b(&a, j_done3, a.len);
            } else if (op == OP_NEG) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                uint32_t jb1 = a64_unbox_num_to_d(&a, 0, 0);
                a64_fneg_d(&a, 0, 0);
                a64_store_f64_canon(&a, ra);
                uint32_t j_done = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, jb1, CC_NE, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done, a.len);
            } else if (op == OP_BIT_AND || op == OP_BIT_OR || op == OP_BIT_XOR || op == OP_SHL ||
                       op == OP_SHR) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_ldr_x(&a, 1, 19, rc * 8);
                uint32_t b1 = 0;
                uint32_t b2 = 0;
                uint32_t b3 = 0;
                uint32_t c1 = 0;
                uint32_t c2 = 0;
                uint32_t c3 = 0;
                a64_unbox_to_i32(&a, 0, 2, &b1, &b2, &b3);
                a64_unbox_to_i32(&a, 1, 3, &c1, &c2, &c3);
                if (op == OP_BIT_AND) {
                    a64_and_w(&a, 2, 2, 3);
                } else if (op == OP_BIT_OR) {
                    a64_orr_w(&a, 2, 2, 3);
                } else if (op == OP_BIT_XOR) {
                    a64_eor_w(&a, 2, 2, 3);
                } else if (op == OP_SHL) {
                    a64_lslv_w(&a, 2, 2, 3);
                } else {
                    a64_asrv_w(&a, 2, 2, 3);
                }
                a64_orr_x(&a, 2, 26, 2);
                a64_str_x(&a, 2, 19, ra * 8);
                uint32_t j_done = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, b1, CC_EQ, a.len);
                a64_patch_bcond(&a, b2, CC_VS, a.len);
                a64_patch_bcond(&a, b3, CC_GE, a.len);
                a64_patch_bcond(&a, c1, CC_EQ, a.len);
                a64_patch_bcond(&a, c2, CC_VS, a.len);
                a64_patch_bcond(&a, c3, CC_GE, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done, a.len);
            } else if (op == OP_BIT_NOT) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_and_x(&a, 9, 0, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t j_b = a64_emit_bcond(&a, CC_NE, 0);
                a64_emit(&a, (0x2A2003E0u | 0u << 16) | 2u);
                a64_orr_x(&a, 2, 26, 2);
                a64_str_x(&a, 2, 19, ra * 8);
                uint32_t j_done = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_b, CC_NE, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done, a.len);
            } else if (op == OP_LOOSE_EQ || op == OP_LOOSE_NE) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_ldr_x(&a, 1, 19, rc * 8);
                uint32_t cc_eq = op == OP_LOOSE_EQ ? CC_EQ : CC_NE;
                a64_and_x(&a, 9, 0, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t j_ni1 = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 10, 1, 27);
                a64_cmp_x(&a, 10, 26);
                uint32_t j_ni2 = a64_emit_bcond(&a, CC_NE, 0);
                a64_cmp_w(&a, 0, 1);
                uint32_t j_it = a64_emit_bcond(&a, cc_eq, 0);
                a64_load_u64(&a, 0, JS_FALSE);
                uint32_t j_id = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_it, cc_eq, a.len);
                a64_load_u64(&a, 0, JS_TRUE);
                a64_patch_b(&a, j_id, a.len);
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_done1 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_ni1, CC_NE, a.len);
                a64_patch_bcond(&a, j_ni2, CC_NE, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done1, a.len);
            } else if (op == OP_EQ || op == OP_NE || op == OP_LT || op == OP_LE) {
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_ldr_x(&a, 1, 19, rc * 8);
                bool equality = op == OP_EQ || op == OP_NE;
                uint32_t cc = equality ? (op == OP_EQ ? CC_EQ : CC_NE) : (op == OP_LT ? CC_LT : CC_LE);
                uint32_t j_same = 0;
                if (equality) {
                    // Identical tagged values compare equal, including
                    // interned strings. NaNs must take the FP path.
                    a64_cmp_x(&a, 0, 26);
                    uint32_t j_float = a64_emit_bcond(&a, CC_LO, 0);
                    a64_cmp_x(&a, 0, 1);
                    j_same = a64_emit_bcond(&a, CC_EQ, 0);
                    a64_patch_bcond(&a, j_float, CC_LO, a.len);
                }
                a64_and_x(&a, 9, 0, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t j_ni1 = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 10, 1, 27);
                a64_cmp_x(&a, 10, 26);
                uint32_t j_ni2 = a64_emit_bcond(&a, CC_NE, 0);
                a64_cmp_w(&a, 0, 1);
                if (equality) {
                    a64_patch_bcond(&a, j_same, CC_EQ, a.len);
                }
                a64_store_bool(&a, ra, cc);
                uint32_t j_done1 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_ni1, CC_NE, a.len);
                a64_patch_bcond(&a, j_ni2, CC_NE, a.len);
                uint32_t jb1 = a64_unbox_num_to_d(&a, 0, 0);
                uint32_t jb2 = a64_unbox_num_to_d(&a, 1, 1);
                a64_fcmp_d(&a, 0, 1);
                // An unordered FCMP sets C and clears Z. LO and LS
                // therefore both reject NaN, as required by JS.
                a64_store_bool(&a, ra, equality ? cc : (op == OP_LT ? CC_LO : CC_LS));
                uint32_t j_done2 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, jb1, CC_NE, a.len);
                a64_patch_bcond(&a, jb2, CC_NE, a.len);
                if (equality) {
                    arm64_leaf(self, &a, ins, rel, 0);
                } else {
                    a64_emit_bail(&a, rel);
                }
                a64_finish_read(&a, rel, ra, j_done1, j_done2);
                a.bool_pc = rel + 1;
            } else if (op == OP_JMP) {
                int32_t off = dec_sbx(ins);
                uint32_t target_bc = (uint32_t)((int32_t)rel + 1 + off);
                uint32_t jidx = a64_emit_b(&a, 0);
                if (patch_cnt < max_patches) {
                    A64JumpPatch patch = {0};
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
                a64_ldr_x(&a, 0, 19, ra * 8);
                // Integer, primitive and reference truthiness. Strings
                // require their length and still go through the VM.
                a64_and_x(&a, 9, 0, 27);
                a64_cmp_x(&a, 9, 26); // i32?
                uint32_t j_not_i32 = a64_emit_bcond(&a, CC_NE, 0);
                a64_cmp_w_imm(&a, 0, 0);
                uint32_t j_i32_take = a64_emit_bcond(&a, op == OP_JMP_FALSE ? CC_EQ : CC_NE, 0);
                uint32_t j_done1 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_not_i32, CC_NE, a.len);
                a64_movz_x(&a, 10, 0xFFF9u, 3); // VAL_TAG_PRIM
                a64_cmp_x(&a, 9, 10);
                uint32_t j_bail = a64_emit_bcond(&a, CC_NE, 0);
                // Comparison success leaves a boxed boolean in x0.
                // All other edges must still load and classify R[ra].
                if (a.bool_pc == rel && a.read_reg == ra) {
                    a64_patch_b(&a, a.read_jump, a.len);
                    a64_patch_b(&a, a.read_alt, a.len);
                }
                a64_cmp_w_imm(&a, 0, 3); // JS_TRUE has low32 == 3; undef/null/false have 0/1/2
                uint32_t j_extended = a64_emit_bcond(&a, CC_HI, 0);
                uint32_t j_prim_take = a64_emit_bcond(&a, op == OP_JMP_FALSE ? CC_NE : CC_EQ, 0);
                uint32_t j_done2 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_bail, CC_NE, a.len);
                a64_movz_x(&a, 10, 0xFFFAu, 3);
                a64_cmp_x(&a, 9, 10);
                uint32_t j_double = a64_emit_bcond(&a, CC_LO, 0);
                a64_movz_x(&a, 10, 0xFFFCu, 3);
                a64_cmp_x(&a, 9, 10);
                uint32_t j_ref = a64_emit_bcond(&a, CC_NE, 0);
                a64_patch_bcond(&a, j_extended, CC_HI, a.len);
                a64_patch_bcond(&a, j_double, CC_LO, a.len);
                a64_emit_bail(&a, rel);
                // Target jump trampoline
                if (op == OP_JMP_TRUE) {
                    a64_patch_bcond(&a, j_ref, CC_NE, a.len);
                }
                a64_patch_bcond(&a, j_i32_take, op == OP_JMP_FALSE ? CC_EQ : CC_NE, a.len);
                a64_patch_bcond(&a, j_prim_take, op == OP_JMP_FALSE ? CC_NE : CC_EQ, a.len);
                uint32_t jidx = a64_emit_b(&a, 0);
                if (patch_cnt < max_patches) {
                    A64JumpPatch patch = {0};
                    patch.ins_idx = jidx;
                    patch.target_bc = target_bc;
                    patch.kind = 0;
                    patch.cond = 0;
                    patches[patch_cnt] = patch;
                    patch_cnt += 1;
                }
                a64_patch_b(&a, j_done1, a.len);
                a64_patch_b(&a, j_done2, a.len);
                if (op == OP_JMP_FALSE) {
                    a64_patch_bcond(&a, j_ref, CC_NE, a.len);
                }
            } else if (op == OP_FOR_LT_INC) {
                int32_t off = dec_sbx(ins);
                uint32_t target_bc = (uint32_t)((int32_t)rel + 1 + off);
                a64_ldr_x(&a, 0, 19, ra * 8);
                a64_ldr_x(&a, 1, 19, (ra + 1) * 8);
                a64_and_x(&a, 9, 0, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t j_b1 = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 10, 1, 27);
                a64_cmp_x(&a, 10, 26);
                uint32_t j_b2 = a64_emit_bcond(&a, CC_NE, 0);
                a64_adds_w_imm(&a, 0, 0, 1);
                uint32_t j_ov = a64_emit_bcond(&a, CC_VS, 0);
                a64_orr_x(&a, 2, 26, 0);
                a64_str_x(&a, 2, 19, ra * 8);
                a64_cmp_w(&a, 0, 1);
                uint32_t j_loop = a64_emit_bcond(&a, CC_LT, 0);
                if (rel == fast_tail) {
                    // A failed entry guard only pays once per loop invocation.
                    a64_patch_bcond(&a, j_loop, CC_LT, ordinary);
                } else if (patch_cnt < max_patches) {
                    A64JumpPatch patch = {0};
                    patch.ins_idx = j_loop;
                    patch.target_bc = target_bc;
                    patch.kind = 1;
                    patch.cond = (uint8_t)CC_LT;
                    patches[patch_cnt] = patch;
                    patch_cnt += 1;
                }
                uint32_t j_done = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, j_b1, CC_NE, a.len);
                a64_patch_bcond(&a, j_b2, CC_NE, a.len);
                a64_patch_bcond(&a, j_ov, CC_VS, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done, a.len);
                if (rel == fast_tail) {
                    a64_patch_b(&a, fast_exit, a.len);
                }
            } else if (op == OP_THIS) {
                a64_ldr_x(&a, 0, 28, self->off_env_this);
                a64_str_x(&a, 0, 19, ra * 8);
            } else if (op == OP_GET_GLOBAL || op == OP_SET_GLOBAL) {
                uint32_t gidx = (uint32_t)dec_bx(ins);
                if (image != NULL) {
                    gidx = image->globals[gidx];
                }
                uint32_t miss = a64_bail_target(&a, rel);
                a64_ldr_w(&a, 10, 28, self->off_env_globals_len);
                a64_load_u32(&a, 11, gidx);
                a64_cmp_w(&a, 11, 10);
                a64_branch_to(&a, CC_HS, miss);
                a64_ldr_x(&a, 9, 28, self->off_env_globals);
                if (op == OP_SET_GLOBAL) {
                    // Only initialized, mutable lexical slots are direct
                    // stores. A var binding can have a property setter.
                    a64_ldr_x(&a, 10, 28, self->off_env_global_flags);
                    a64_ldr_b_idx(&a, 10, 10, 11);
                    a64_cmp_w_imm(&a, 10, BIND_LET);
                    a64_branch_to(&a, CC_NE, miss);
                    a64_ldr_x(&a, 0, 19, ra * 8);
                    a64_str_x_idx8(&a, 0, 9, 11);
                } else {
                    // Pending declarations have undefined in their slot.
                    a64_ldr_x_idx8(&a, 0, 9, 11);
                    a64_load_u64(&a, 10, JS_UNDEFINED);
                    a64_cmp_x(&a, 0, 10);
                    a64_branch_to(&a, CC_EQ, miss);
                    a64_str_x(&a, 0, 19, ra * 8);
                }
            } else if (op == OP_NEW_ARR || op == OP_ARR_PUSH || op == OP_TYPEOF || op == OP_IS_ARRAY ||
                       op == OP_MOD || op == OP_DEF_FIELD) {
                arm64_leaf(self, &a, ins, rel, 0);
            } else if (op == OP_NEW_OBJ) {
                if (rb != 0) {
                    a64_emit_bail(&a, rel);
                    continue;
                }
                a64_ldr_x(&a, 0, 28, self->off_env_heap);
                a64_ldr_x(&a, 9, 28, self->off_env_new_obj);
                a64_stp_pre(&a, 29, 30, -2);
                a64_blr(&a, 9);
                a64_ldp_post(&a, 29, 30, 2);
                uint32_t j_ok = a64_emit_cbnz_x(&a, 0, 0);
                a64_emit_bail(&a, rel);
                a64_patch_cbnz_x(&a, j_ok, 0, a.len);
                a64_str_x(&a, 0, 19, ra * 8);
            } else if (op == OP_SUPER_METHOD) {
                if (ic_base == NULL || rc >= (uint32_t)fp->ic_count || ic_base[rc].shape_id == NO_PROTO ||
                    (uint32_t)ic_base[rc].slot_idx >= OBJ_INLINE_SLOTS) {
                    a64_emit_bail(&a, rel);
                } else {
                    const IcEntry *ic = &ic_base[rc];
                    uint32_t miss = a64_bail_target(&a, rel);
                    a64_ldr_x(&a, 0, 19, rb * 8);
                    a64_load_u64(&a, 9, VAL_TAG_MASK | (uint64_t)FUNC_KIND_MASK);
                    a64_and_x(&a, 10, 0, 9);
                    a64_load_u64(&a, 9, VAL_TAG_FUNC | (uint64_t)FUNC_CLASS_BIT);
                    a64_cmp_x(&a, 10, 9);
                    a64_branch_to(&a, CC_NE, miss);
                    // Resolve the actual superclass of this closure on every
                    // invocation. Two instances of a class factory may differ.
                    a64_bic_w(&a, 0, 0, 9);
                    a64_ldr_x(&a, 10, 28, self->off_env_classes);
                    a64_load_u32(&a, 9, (uint32_t)sizeof(JsClass));
                    a64_umaddl(&a, 9, 0, 9, 10);
                    a64_ldr_w(&a, 12, 9, self->off_class_proto);
                    a64_load_u32(&a, 9, self->sz_obj);
                    a64_umaddl(&a, 9, 12, 9, 21);
                    arm64_guard_shape(self, &a, ic->shape_id, miss);
                    a64_ldr_x(&a, 0, 9, self->off_obj_slots + (uint32_t)ic->slot_idx * 8);
                    a64_str_x(&a, 0, 19, ra * 8);
                }
            } else if (op == OP_GET_PROP) {
                // Own inline slot or one of the first two prototype levels.
                if (ic_base != NULL && rc < (uint32_t)fp->ic_count) {
                    const IcEntry *ic = &ic_base[rc];
                    if (ic->shape_id != 0xFFFFFFFFu && ic->holder_obj == NO_PROTO &&
                        (uint32_t)ic->slot_idx < OBJ_INLINE_SLOTS) {
                        a64_load_receiver(&a, rel, rb);
                        a64_and_x(&a, 9, 0, 27);
                        a64_movz_x(&a, 10, 0xFFFAu, 3);
                        a64_cmp_x(&a, 9, 10); // == VAL_TAG_OBJ
                        uint32_t jb1 = a64_emit_bcond(&a, CC_NE, 0);
                        a64_load_u32(&a, 9, self->sz_obj);
                        a64_umaddl(&a, 9, 0, 9, 21); // x9 = &objs[oid]
                        a64_ldr_x(&a, 11, 9, self->off_obj_aux);
                        uint32_t jb_aux = a64_emit_cbnz_x(&a, 11, 0);
                        a64_ldr_b(&a, 11, 9, self->off_obj_special);
                        uint32_t jb_spc = a64_emit_cbnz(&a, 11, 0);
                        a64_ldr_w(&a, 11, 9, self->off_obj_shape);
                        if (ic->shape_id < 4096) {
                            a64_cmp_w_imm(&a, 11, ic->shape_id);
                        } else {
                            a64_load_u32(&a, 12, ic->shape_id);
                            a64_cmp_w(&a, 11, 12);
                        }
                        uint32_t jb2 = a64_emit_bcond(&a, CC_NE, 0);
                        uint32_t slot_off = self->off_obj_slots + (uint32_t)ic->slot_idx * 8;
                        a64_ldr_x(&a, 0, 9, slot_off);
                        a64_str_x(&a, 0, 19, ra * 8);
                        uint32_t j_done = a64_emit_b(&a, 0);
                        // Only the first shape is baked into the code. The
                        // second may be populated later, or the IC table may
                        // move on eval. Both slots are own data properties.
                        a64_patch_bcond(&a, jb2, CC_NE, a.len);
                        a64_ldr_x(&a, 10, 28, self->off_env_ics);
                        uint32_t jb_null = a64_emit_cbz_x(&a, 10, 0);
                        a64_load_u32(&a, 12, (fp->ic_base + rc) * (uint32_t)sizeof(IcEntry));
                        a64_add_x(&a, 10, 10, 12);
                        a64_movz_w(&a, 12, IC_SECOND_SHAPE >> 16, 1);
                        a64_orr_w(&a, 11, 11, 12);
                        a64_ldr_w(&a, 12, 10, self->off_ic_second_shape);
                        a64_cmp_w(&a, 11, 12);
                        uint32_t jb_shape = a64_emit_bcond(&a, CC_NE, 0);
                        a64_ldr_h(&a, 12, 10, self->off_ic_second_slot);
                        a64_cmp_w_imm(&a, 12, OBJ_INLINE_SLOTS);
                        uint32_t jb_slot = a64_emit_bcond(&a, CC_HS, 0);
                        a64_add_x_imm(&a, 9, 9, self->off_obj_slots);
                        a64_ldr_x_idx8(&a, 0, 9, 12);
                        a64_str_x(&a, 0, 19, ra * 8);
                        uint32_t jd_second = a64_emit_b(&a, 0);
                        a64_patch_bcond(&a, jb1, CC_NE, a.len);
                        a64_patch_cbnz_x(&a, jb_aux, 11, a.len);
                        a64_patch_cbnz(&a, jb_spc, 11, a.len);
                        a64_patch_cbz_x(&a, jb_null, 10, a.len);
                        a64_patch_bcond(&a, jb_shape, CC_NE, a.len);
                        a64_patch_bcond(&a, jb_slot, CC_HS, a.len);
                        arm64_leaf(self, &a, ins, rel, fp->ic_base + rc);
                        a64_finish_read(&a, rel, ra, j_done, jd_second);
                    } else if (ic->shape_id != NO_PROTO && ic->holder_obj != NO_PROTO &&
                               ic->proto_guard != NO_PROTO && (uint32_t)ic->slot_idx < OBJ_INLINE_SLOTS) {
                        uint32_t miss = a64_bail_target(&a, rel);
                        a64_load_receiver(&a, rel, rb);
                        a64_and_x(&a, 9, 0, 27);
                        a64_movz_x(&a, 10, 0xFFFAu, 3);
                        a64_cmp_x(&a, 9, 10);
                        a64_branch_to(&a, CC_NE, miss);
                        a64_load_u32(&a, 9, self->sz_obj);
                        a64_umaddl(&a, 9, 0, 9, 21);
                        arm64_guard_shape(self, &a, ic->shape_id, miss);
                        arm64_guard_parent(self, &a, ic->proto_guard, miss);
                        if (ic->proto_guard != ic->holder_obj) {
                            arm64_guard_shape(self, &a, ic->trans_from, miss);
                            arm64_guard_parent(self, &a, ic->holder_obj, miss);
                        }
                        arm64_guard_shape(self, &a, ic->trans_to, miss);
                        a64_ldr_x(&a, 0, 9, self->off_obj_slots + (uint32_t)ic->slot_idx * 8);
                        a64_str_x(&a, 0, 19, ra * 8);
                    } else {
                        arm64_leaf(self, &a, ins, rel, fp->ic_base + rc);
                    }
                } else {
                    a64_emit_bail(&a, rel);
                }
            } else if (op == OP_SET_PROP) {
                // A new property changes shape. Only replay a known transition
                // on an ordinary object without a prototype or descriptors.
                if (ic_base != NULL && rc < (uint32_t)fp->ic_count) {
                    const IcEntry *ic = &ic_base[rc];
                    bool own = ic->shape_id != 0xFFFFFFFFu && (uint32_t)ic->slot_idx < OBJ_INLINE_SLOTS;
                    bool transition =
                        (ic->trans_from & IC_SECOND_SHAPE) == 0 && (uint32_t)ic->trans_slot < OBJ_INLINE_SLOTS;
                    if (ic->holder_obj == NO_PROTO && (own || transition)) {
                        uint32_t shape = own ? ic->shape_id : ic->trans_from;
                        uint32_t slot = own ? (uint32_t)ic->slot_idx : (uint32_t)ic->trans_slot;
                        if (!own) {
                            a64_ldr_w(&a, 11, 28, self->off_env_object_proto);
                            a64_cmn_w_imm(&a, 11, 1); // NO_PROTO
                            uint32_t no_parent = a64_emit_bcond(&a, CC_EQ, 0);
                            arm64_leaf(self, &a, ins, rel, fp->ic_base + rc);
                            a64_patch_bcond(&a, no_parent, CC_EQ, a.len);
                        }
                        a64_ldr_x(&a, 0, 19, ra * 8);
                        a64_and_x(&a, 9, 0, 27);
                        a64_movz_x(&a, 10, 0xFFFAu, 3);
                        a64_cmp_x(&a, 9, 10); // == VAL_TAG_OBJ
                        uint32_t jb1 = a64_emit_bcond(&a, CC_NE, 0);
                        a64_load_u32(&a, 9, self->sz_obj);
                        a64_umaddl(&a, 9, 0, 9, 21); // x9 = &objs[oid]
                        // Global assignments also update identifier bindings in the VM.
                        a64_ldr_w(&a, 11, 28, self->off_env_global_obj);
                        a64_cmp_w(&a, 0, 11);
                        uint32_t jb_global = a64_emit_bcond(&a, CC_EQ, 0);
                        a64_ldr_b(&a, 11, 9, self->off_obj_integrity);
                        uint32_t jb_frz = a64_emit_cbnz(&a, 11, 0);
                        a64_ldr_x(&a, 11, 9, self->off_obj_aux);
                        uint32_t jb_aux = a64_emit_cbnz_x(&a, 11, 0);
                        a64_ldr_b(&a, 11, 9, self->off_obj_special);
                        uint32_t jb_spc = a64_emit_cbnz(&a, 11, 0);
                        a64_ldr_w(&a, 11, 9, self->off_obj_shape);
                        if (shape < 4096) {
                            a64_cmp_w_imm(&a, 11, shape);
                        } else {
                            a64_load_u32(&a, 12, shape);
                            a64_cmp_w(&a, 11, 12);
                        }
                        uint32_t jb2 = a64_emit_bcond(&a, CC_NE, 0);
                        uint32_t jb_proto = 0;
                        if (!own) {
                            a64_ldr_w(&a, 11, 9, self->off_obj_proto);
                            a64_load_u32(&a, 12, NO_PROTO);
                            a64_cmp_w(&a, 11, 12);
                            jb_proto = a64_emit_bcond(&a, CC_NE, 0);
                            a64_load_u32(&a, 11, ic->trans_to);
                            a64_str_w(&a, 11, 9, self->off_obj_shape);
                        }
                        a64_ldr_x(&a, 1, 19, rb * 8);
                        uint32_t slot_off = self->off_obj_slots + slot * 8;
                        a64_str_x(&a, 1, 9, slot_off);
                        uint32_t j_done = a64_emit_b(&a, 0);
                        a64_patch_bcond(&a, jb1, CC_NE, a.len);
                        a64_patch_bcond(&a, jb_global, CC_EQ, a.len);
                        a64_patch_cbnz(&a, jb_frz, 11, a.len);
                        a64_patch_cbnz_x(&a, jb_aux, 11, a.len);
                        a64_patch_cbnz(&a, jb_spc, 11, a.len);
                        a64_patch_bcond(&a, jb2, CC_NE, a.len);
                        if (!own) {
                            a64_patch_bcond(&a, jb_proto, CC_NE, a.len);
                        }
                        a64_emit_bail(&a, rel);
                        a64_patch_b(&a, j_done, a.len);
                    } else {
                        a64_emit_bail(&a, rel);
                    }
                } else {
                    a64_emit_bail(&a, rel);
                }
            } else if (op == OP_LEN) {
                // Only ordinary length reads on arrays and typed arrays.
                // Other receivers and accessors resume at this instruction.
                if (rc != 0) {
                    a64_emit_bail(&a, rel);
                } else {
                    a64_ldr_x(&a, 0, 19, rb * 8);
                    a64_and_x(&a, 9, 0, 27);
                    a64_movz_x(&a, 10, 0xFFFBu, 3);
                    a64_cmp_x(&a, 9, 10);
                    uint32_t j_typed = a64_emit_bcond(&a, CC_NE, 0);
                    a64_load_u32(&a, 10, self->sz_arr);
                    if (self->guarded) {
                        a64_ldr_x(&a, 11, 28, self->off_env_arrs);
                    }
                    a64_umaddl(&a, 10, 0, 10, self->guarded ? 11u : 23u);
                    a64_ldr_w(&a, 0, 10, self->off_arr_len);
                    uint32_t j_box = a64_emit_b(&a, 0);
                    a64_patch_bcond(&a, j_typed, CC_NE, a.len);
                    a64_movz_x(&a, 10, 0xFFFEu, 3);
                    a64_cmp_x(&a, 9, 10);
                    uint32_t j_other = a64_emit_bcond(&a, CC_NE, 0);
                    a64_load_u32(&a, 10, self->sz_ta);
                    a64_umaddl(&a, 10, 0, 10, 22);
                    a64_ldr_b(&a, 9, 10, self->off_ta_kind);
                    a64_cmp_w_imm(&a, 9, (uint32_t)TYPED_DATAVIEW);
                    uint32_t j_buffer = a64_emit_bcond(&a, CC_HS, 0);
                    a64_ldr_w(&a, 9, 28, self->off_env_typed_length_custom);
                    a64_cmp_w_imm(&a, 9, 0);
                    uint32_t j_custom = a64_emit_bcond(&a, CC_NE, 0);
                    a64_ldr_w(&a, 0, 10, self->off_ta_len);
                    a64_patch_b(&a, j_box, a.len);
                    // Large sparse lengths need a double, not a signed payload.
                    a64_cmp_w_imm(&a, 0, 0);
                    uint32_t j_large = a64_emit_bcond(&a, CC_LT, 0);
                    a64_orr_x(&a, 0, 26, 0);
                    a64_str_x(&a, 0, 19, ra * 8);
                    uint32_t j_done = a64_emit_b(&a, 0);
                    a64_patch_bcond(&a, j_other, CC_NE, a.len);
                    a64_patch_bcond(&a, j_buffer, CC_HS, a.len);
                    a64_patch_bcond(&a, j_custom, CC_NE, a.len);
                    a64_patch_bcond(&a, j_large, CC_LT, a.len);
                    a64_emit_bail(&a, rel);
                    a64_patch_b(&a, j_done, a.len);
                }
            } else if (op == OP_GET_ELEM) {
                // Inline fast paths for BOTH JsArray (0xFFFB) AND TypedArray (0xFFFE: Uint8/Int32/Float32/Float64)!
                a64_ldr_x(&a, 0, 19, rb * 8); // container
                a64_ldr_x(&a, 1, 19, rc * 8); // idx
                a64_and_x(&a, 9, 1, 27);
                a64_cmp_x(&a, 9, 26); // idx is i32
                uint32_t jb_idx = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 9, 0, 27);
                a64_movz_x(&a, 10, 0xFFFBu, 3); // VAL_TAG_ARR
                a64_cmp_x(&a, 9, 10);
                uint32_t j_not_arr = a64_emit_bcond(&a, CC_NE, 0);
                // Path A: JsArray
                a64_load_u32(&a, 9, self->sz_arr);
                if (self->guarded) {
                    a64_ldr_x(&a, 11, 28, self->off_env_arrs);
                }
                a64_umaddl(&a, 9, 0, 9, self->guarded ? 11u : 23u);
                a64_ldr_b(&a, 11, 9, self->off_arr_indexed);
                uint32_t jb_arr_desc = a64_emit_cbnz(&a, 11, 0);
                a64_ldr_w(&a, 10, 9, self->off_arr_len);
                a64_cmp_w(&a, 1, 10);
                uint32_t jb_arr_oob = a64_emit_bcond(&a, CC_HS, 0);
                a64_ldr_x(&a, 11, 9, self->off_arr_data);
                a64_mov_w(&a, 1, 1);
                a64_ldr_x_idx8(&a, 0, 11, 1);
                a64_load_u64(&a, 10, JS_HOLE_V);
                a64_cmp_x(&a, 0, 10);
                uint32_t jb_hole = a64_emit_bcond(&a, CC_EQ, 0); // may inherit an indexed property
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_done_arr = a64_emit_b(&a, 0);
                // Path B: JsTypedArray (Uint8 / Int32 / Float32 / Float64)
                a64_patch_bcond(&a, j_not_arr, CC_NE, a.len);
                a64_movz_x(&a, 10, 0xFFFEu, 3); // VAL_TAG_TYPED
                a64_cmp_x(&a, 9, 10);
                uint32_t jb_tag = a64_emit_bcond(&a, CC_NE, 0);
                a64_load_u32(&a, 9, self->sz_ta);
                a64_umaddl(&a, 9, 0, 9, 22); // x9 = &typeds[tid]
                a64_ldr_w(&a, 10, 9, self->off_ta_len);
                a64_cmp_w(&a, 1, 10);
                uint32_t jb_ta_oob = a64_emit_bcond(&a, CC_HS, 0);
                a64_ldr_x(&a, 11, 9, self->off_ta_data);
                a64_ldr_b(&a, 12, 9, self->off_ta_kind);
                a64_mov_w(&a, 1, 1); // zero-extend idx
                                     // kind == TYPED_UINT8 or TYPED_UINT8C
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_UINT8);
                uint32_t j_is_u8 = a64_emit_bcond(&a, CC_EQ, 0);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_UINT8C);
                uint32_t j_not_u8 = a64_emit_bcond(&a, CC_NE, 0);
                a64_patch_bcond(&a, j_is_u8, CC_EQ, a.len);
                a64_ldr_b_idx(&a, 0, 11, 1);
                a64_orr_x(&a, 0, 26, 0);
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_done_u8 = a64_emit_b(&a, 0);
                // kind == TYPED_UINT16
                a64_patch_bcond(&a, j_not_u8, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_UINT16);
                uint32_t j_not_u16 = a64_emit_bcond(&a, CC_NE, 0);
                a64_ldr_h_idx2(&a, 0, 11, 1);
                a64_orr_x(&a, 0, 26, 0);
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_done_u16 = a64_emit_b(&a, 0);
                // kind == 2 (Float32Array)
                a64_patch_bcond(&a, j_not_u16, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_FLOAT32);
                uint32_t j_not_f32 = a64_emit_bcond(&a, CC_NE, 0);
                a64_ldr_s_idx4(&a, 0, 11, 1);
                a64_fcvt_d_s(&a, 0, 0);
                a64_store_f64_canon(&a, ra);
                uint32_t j_done_f32 = a64_emit_b(&a, 0);
                // kind == 1 (Int32Array)
                a64_patch_bcond(&a, j_not_f32, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_INT32);
                uint32_t j_not_i32 = a64_emit_bcond(&a, CC_NE, 0);
                a64_ldr_w_idx4(&a, 0, 11, 1);
                a64_orr_x(&a, 0, 26, 0);
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_done_i32 = a64_emit_b(&a, 0);
                // kind == 3 (Float64Array)
                a64_patch_bcond(&a, j_not_i32, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_FLOAT64);
                uint32_t j_not_f64 = a64_emit_bcond(&a, CC_NE, 0);
                a64_ldr_x_idx8(&a, 0, 11, 1);
                a64_fmov_d_x(&a, 0, 0);
                a64_store_f64_canon(&a, ra);
                uint32_t j_done_f64 = a64_emit_b(&a, 0);
                // kind == 4 (Uint32Array)
                a64_patch_bcond(&a, j_not_f64, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_UINT32);
                uint32_t jb_not_u32 = a64_emit_bcond(&a, CC_NE, 0);
                a64_ldr_w_idx4(&a, 0, 11, 1);
                a64_cmp_w_imm(&a, 0, 0);
                uint32_t jb_u32_hi = a64_emit_bcond(&a, CC_LT, 0);
                a64_orr_x(&a, 0, 26, 0);
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_done_u32 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, jb_idx, CC_NE, a.len);
                a64_patch_cbnz(&a, jb_arr_desc, 11, a.len);
                a64_patch_bcond(&a, jb_arr_oob, CC_HS, a.len);
                a64_patch_bcond(&a, jb_hole, CC_EQ, a.len);
                a64_patch_bcond(&a, jb_tag, CC_NE, a.len);
                a64_patch_bcond(&a, jb_ta_oob, CC_HS, a.len);
                a64_patch_bcond(&a, jb_not_u32, CC_NE, a.len);
                a64_patch_bcond(&a, jb_u32_hi, CC_LT, a.len);
                a64_emit_bail(&a, rel);
                a64_finish_read(&a, rel, ra, j_done_arr, 0);
                a64_patch_b(&a, j_done_u8, a.len);
                a64_patch_b(&a, j_done_u16, a.len);
                a64_patch_b(&a, j_done_f32, a.len);
                a64_patch_b(&a, j_done_i32, a.len);
                a64_patch_b(&a, j_done_f64, a.len);
                a64_patch_b(&a, j_done_u32, a.len);
            } else if (op == OP_SET_ELEM) {
                // Inline fast paths for BOTH JsArray (0xFFFB) AND TypedArray (0xFFFE: Uint8/Int32/Float32/Float64)!
                a64_ldr_x(&a, 0, 19, ra * 8); // container
                a64_ldr_x(&a, 1, 19, rb * 8); // idx
                a64_and_x(&a, 9, 1, 27);
                a64_cmp_x(&a, 9, 26); // idx is i32
                uint32_t jb_idx = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 9, 0, 27);
                a64_movz_x(&a, 10, 0xFFFBu, 3); // VAL_TAG_ARR
                a64_cmp_x(&a, 9, 10);
                uint32_t j_not_arr = a64_emit_bcond(&a, CC_NE, 0);
                // Path A: JsArray
                a64_load_u32(&a, 9, self->sz_arr);
                if (self->guarded) {
                    a64_ldr_x(&a, 11, 28, self->off_env_arrs);
                }
                a64_umaddl(&a, 9, 0, 9, self->guarded ? 11u : 23u);
                a64_ldr_b(&a, 11, 9, self->off_arr_indexed);
                uint32_t jb_arr_desc = a64_emit_cbnz(&a, 11, 0);
                a64_ldr_w(&a, 10, 9, self->off_arr_len);
                a64_cmp_w(&a, 1, 10);
                uint32_t jb_arr_oob = a64_emit_bcond(&a, CC_HS, 0);
                a64_ldr_x(&a, 11, 9, self->off_arr_data);
                a64_ldr_x(&a, 2, 19, rc * 8);
                a64_mov_w(&a, 1, 1);
                a64_ldr_x_idx8(&a, 10, 11, 1);
                a64_load_u64(&a, 9, JS_HOLE_V);
                a64_cmp_x(&a, 10, 9);
                uint32_t jb_hole = a64_emit_bcond(&a, CC_EQ, 0);
                a64_str_x_idx8(&a, 2, 11, 1);
                uint32_t j_done_arr = a64_emit_b(&a, 0);
                // Path B: JsTypedArray
                a64_patch_bcond(&a, j_not_arr, CC_NE, a.len);
                a64_movz_x(&a, 10, 0xFFFEu, 3); // VAL_TAG_TYPED
                a64_cmp_x(&a, 9, 10);
                uint32_t jb_tag = a64_emit_bcond(&a, CC_NE, 0);
                a64_load_u32(&a, 9, self->sz_ta);
                a64_umaddl(&a, 9, 0, 9, 22);
                a64_ldr_w(&a, 10, 9, self->off_ta_len);
                a64_cmp_w(&a, 1, 10);
                uint32_t jb_ta_oob = a64_emit_bcond(&a, CC_HS, 0);
                a64_ldr_w(&a, 11, 9, self->off_ta_flags);
                uint32_t jb_special_view = a64_emit_cbnz(&a, 11, 0);
                a64_ldr_x(&a, 11, 9, self->off_ta_data);
                a64_ldr_b(&a, 12, 9, self->off_ta_kind);
                a64_ldr_x(&a, 2, 19, rc * 8); // value
                a64_mov_w(&a, 1, 1);
                // kind == 0 (Uint8Array)
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_UINT8);
                uint32_t j_not_u8 = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 9, 2, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t jb_u8_v = a64_emit_bcond(&a, CC_NE, 0);
                a64_str_b_idx(&a, 2, 11, 1);
                uint32_t j_done_u8 = a64_emit_b(&a, 0);
                // kind == TYPED_UINT16
                a64_patch_bcond(&a, j_not_u8, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_UINT16);
                uint32_t j_not_u16 = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 9, 2, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t jb_u16_v = a64_emit_bcond(&a, CC_NE, 0);
                a64_str_h_idx2(&a, 2, 11, 1);
                uint32_t j_done_u16 = a64_emit_b(&a, 0);
                // kind == 2 (Float32Array)
                a64_patch_bcond(&a, j_not_u16, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_FLOAT32);
                uint32_t j_not_f32 = a64_emit_bcond(&a, CC_NE, 0);
                uint32_t jb_f32_v = a64_unbox_num_to_d(&a, 2, 0);
                a64_fcvt_s_d(&a, 0, 0);
                a64_str_s_idx4(&a, 0, 11, 1);
                uint32_t j_done_f32 = a64_emit_b(&a, 0);
                // kind == 1 (Int32Array)
                a64_patch_bcond(&a, j_not_f32, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_INT32);
                uint32_t j_not_i32 = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 9, 2, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t jb_i32_v = a64_emit_bcond(&a, CC_NE, 0);
                a64_str_w_idx4(&a, 2, 11, 1);
                uint32_t j_done_i32 = a64_emit_b(&a, 0);
                // kind == 3 (Float64Array)
                a64_patch_bcond(&a, j_not_i32, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_FLOAT64);
                uint32_t j_not_f64 = a64_emit_bcond(&a, CC_NE, 0);
                uint32_t jb_f64_v = a64_unbox_num_to_d(&a, 2, 0);
                a64_fmov_x_d(&a, 2, 0);
                a64_str_x_idx8(&a, 2, 11, 1);
                uint32_t j_done_f64 = a64_emit_b(&a, 0);
                // kind == 4 (Uint32Array)
                a64_patch_bcond(&a, j_not_f64, CC_NE, a.len);
                a64_cmp_w_imm(&a, 12, (uint32_t)TYPED_UINT32);
                uint32_t jb_not_u32 = a64_emit_bcond(&a, CC_NE, 0);
                a64_and_x(&a, 9, 2, 27);
                a64_cmp_x(&a, 9, 26);
                uint32_t jb_u32_v = a64_emit_bcond(&a, CC_NE, 0);
                a64_str_w_idx4(&a, 2, 11, 1);
                uint32_t j_done_u32 = a64_emit_b(&a, 0);
                a64_patch_bcond(&a, jb_idx, CC_NE, a.len);
                a64_patch_cbnz(&a, jb_arr_desc, 11, a.len);
                a64_patch_bcond(&a, jb_arr_oob, CC_HS, a.len);
                a64_patch_bcond(&a, jb_hole, CC_EQ, a.len);
                a64_patch_bcond(&a, jb_tag, CC_NE, a.len);
                a64_patch_bcond(&a, jb_ta_oob, CC_HS, a.len);
                a64_patch_bcond(&a, jb_not_u32, CC_NE, a.len);
                a64_patch_cbnz(&a, jb_special_view, 11, a.len);
                a64_patch_bcond(&a, jb_u8_v, CC_NE, a.len);
                a64_patch_bcond(&a, jb_u16_v, CC_NE, a.len);
                a64_patch_bcond(&a, jb_f32_v, CC_NE, a.len);
                a64_patch_bcond(&a, jb_i32_v, CC_NE, a.len);
                a64_patch_bcond(&a, jb_f64_v, CC_NE, a.len);
                a64_patch_bcond(&a, jb_u32_v, CC_NE, a.len);
                arm64_leaf(self, &a, ins, rel, 0);
                a64_patch_b(&a, j_done_arr, a.len);
                a64_patch_b(&a, j_done_u8, a.len);
                a64_patch_b(&a, j_done_u16, a.len);
                a64_patch_b(&a, j_done_f32, a.len);
                a64_patch_b(&a, j_done_i32, a.len);
                a64_patch_b(&a, j_done_f64, a.len);
                a64_patch_b(&a, j_done_u32, a.len);
            } else if (op == OP_GET_UPVAL) {
                // stack_slot is absolute in the isolate, even for an
                // upvalue captured several native frames above this one.
                uint32_t jb_null = a64_emit_cbz_x(&a, 29, 0);
                a64_ldr_w(&a, 9, 29, rb * 4);                // w9 = uid
                a64_ldr_x(&a, 10, 28, self->off_env_upvals); // x10 = upvals*
                a64_load_u32(&a, 11, self->sz_uv);
                a64_umaddl(&a, 9, 9, 11, 10); // x9 = &upvals[uid]
                a64_ldr_b(&a, 11, 9, self->off_uv_open);
                uint32_t jb_open = a64_emit_cbnz(&a, 11, 0);
                a64_ldr_x(&a, 0, 9, self->off_uv_closed);
                uint32_t j_store = a64_emit_b(&a, 0);
                a64_patch_cbnz(&a, jb_open, 11, a.len);
                a64_ldr_w(&a, 11, 9, self->off_uv_slot);
                a64_ldr_x(&a, 10, 28, self->off_env_regs);
                a64_ldr_x_idx8(&a, 0, 10, 11);
                a64_patch_b(&a, j_store, a.len);
                a64_str_x(&a, 0, 19, ra * 8);
                uint32_t j_done = a64_emit_b(&a, 0);
                a64_patch_cbz_x(&a, jb_null, 29, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done, a.len);
            } else if (op == OP_SET_UPVAL) {
                uint32_t jb_null = a64_emit_cbz_x(&a, 29, 0);
                a64_ldr_w(&a, 9, 29, ra * 4);                // w9 = uid (a is upval idx!)
                a64_ldr_x(&a, 10, 28, self->off_env_upvals); // x10 = upvals*
                a64_load_u32(&a, 11, self->sz_uv);
                a64_umaddl(&a, 9, 9, 11, 10); // x9 = &upvals[uid]
                a64_ldr_b(&a, 11, 9, self->off_uv_open);
                uint32_t jb_open = a64_emit_cbnz(&a, 11, 0);
                a64_ldr_x(&a, 0, 19, rb * 8);
                a64_str_x(&a, 0, 9, self->off_uv_closed);
                uint32_t j_done = a64_emit_b(&a, 0);
                a64_patch_cbz_x(&a, jb_null, 29, a.len);
                a64_patch_cbnz(&a, jb_open, 11, a.len);
                a64_emit_bail(&a, rel);
                a64_patch_b(&a, j_done, a.len);
            } else if (op == OP_CALL_DIRECT) {
                if (image != NULL) {
                    rb += image->proto_base;
                }
                if (nested_ok && !needs_this && rb == proto_idx && rc == (uint32_t)fp->arity) {
                    // Direct self-recursive native BL (`fib(n-1)`)
                    uint32_t j_budget = a64_emit_cbz(&a, 25, 0);
                    a64_sub_w_imm(&a, 25, 25, 1);
                    a64_stp_pre(&a, 19, 24, -2);
                    a64_stp_pre(&a, 29, 30, -2);
                    a64_add_x_imm(&a, 24, 19, ra * 8);
                    a64_add_x_imm(&a, 19, 19, (ra + 1) * 8);
                    a64_movz_x(&a, 29, 0, 0);
                    int32_t bl_off = (int32_t)pc0_ins - (int32_t)a.len;
                    a64_emit_bl(&a, bl_off);
                    a64_ldp_post(&a, 29, 30, 2);
                    a64_ldp_post(&a, 19, 24, 2);
                    a64_add_w_imm(&a, 25, 25, 1);
                    uint32_t j_done = a64_emit_cbz(&a, 0, 0);
                    a64_save_child(&a, self->off_env_child_pc);
                    a64_patch_cbz(&a, j_budget, 25, a.len);
                    a64_emit_bail(&a, rel);
                    a64_patch_cbz(&a, j_done, 0, a.len);
                } else {
                    // Cross-proto native BLR via env->fn_signatures[rb] & env->fn_entries[rb]
                    uint32_t j_budget = a64_emit_cbz(&a, 25, 0);
                    a64_ldr_x(&a, 9, 28, self->off_env_signatures);
                    a64_load_u32(&a, 12, rb);
                    a64_ldr_w_idx4(&a, 10, 9, 12);
                    a64_cmp_w_imm(&a, 10, rc);
                    uint32_t j_arity = a64_emit_bcond(&a, CC_NE, 0);
                    a64_ldr_x(&a, 9, 28, self->off_env_entries);
                    a64_ldr_x_idx8(&a, 11, 9, 12);
                    a64_sub_w_imm(&a, 25, 25, 1);
                    a64_stp_pre(&a, 19, 24, -2);
                    a64_stp_pre(&a, 29, 30, -2);
                    a64_add_x_imm(&a, 24, 19, ra * 8);
                    a64_add_x_imm(&a, 19, 19, (ra + 1) * 8);
                    a64_movz_x(&a, 29, 0, 0);
                    a64_blr(&a, 11);
                    a64_ldp_post(&a, 29, 30, 2);
                    a64_ldp_post(&a, 19, 24, 2);
                    a64_add_w_imm(&a, 25, 25, 1);
                    uint32_t j_done = a64_emit_cbz(&a, 0, 0);
                    a64_save_child(&a, self->off_env_child_pc);
                    a64_patch_cbz(&a, j_budget, 25, a.len);
                    a64_patch_bcond(&a, j_arity, CC_NE, a.len);
                    a64_emit_bail(&a, rel);
                    a64_patch_cbz(&a, j_done, 0, a.len);
                }
            } else if (op == OP_CALL || op == OP_CALL_METHOD) {
                // A resumed method must still find the receiver in
                // its caller, outside the overlapping child window.
                if (op == OP_CALL_METHOD && rb > ra) {
                    a64_emit_bail(&a, rel);
                    continue;
                }
                uint32_t argc_v = op == OP_CALL ? rb : rc;
                uint32_t j_budget = a64_emit_cbz(&a, 25, 0);
                a64_ldr_x(&a, 0, 19, ra * 8);
                a64_and_x(&a, 9, 0, 27);
                a64_movz_x(&a, 10, 0xFFFDu, 3); // VAL_TAG_FUNC
                a64_cmp_x(&a, 9, 10);
                uint32_t j_nfunc = a64_emit_bcond(&a, CC_NE, 0);
                a64_movz_w(&a, 9, 0xB000u, 1); // NATIVE | CLASS | RESOLVER
                a64_tst_w(&a, 0, 9);
                uint32_t j_special = a64_emit_bcond(&a, CC_NE, 0);
                // Check FUNC_CLOSURE_BIT (0x40000000)
                a64_movz_w(&a, 9, 0x4000u, 1);
                a64_tst_w(&a, 0, 9);
                uint32_t j_plain = a64_emit_bcond(&a, CC_EQ, 0);
                // Closure path: x12 = child_proto, x13 = &closures[cid].inline_upvals[0]
                a64_bic_w(&a, 0, 0, 9);
                a64_ldr_x(&a, 10, 28, self->off_env_closures);
                a64_load_u32(&a, 11, self->sz_clo);
                a64_umaddl(&a, 10, 0, 11, 10); // x10 = &closures[cid]
                a64_ldr_h(&a, 11, 10, self->off_clo_ucnt);
                a64_cmp_w_imm(&a, 11, CLO_INLINE_UPVALS);
                uint32_t j_biguv = a64_emit_bcond(&a, CC_GT, 0);
                a64_ldr_w(&a, 12, 10, self->off_clo_proto);
                a64_add_x_imm(&a, 13, 10, self->off_clo_inline);
                uint32_t j_have_target = a64_emit_b(&a, 0);
                // Plain 0-upval function path
                a64_patch_bcond(&a, j_plain, CC_EQ, a.len);
                a64_mov_w(&a, 12, 0);
                a64_movz_x(&a, 13, 0, 0);
                a64_patch_b(&a, j_have_target, a.len);
                a64_ldr_x(&a, 9, 28, self->off_env_signatures);
                a64_ldr_w_idx4(&a, 10, 9, 12);
                if (op == OP_CALL_METHOD) {
                    a64_load_u32(&a, 11, JIT_RECEIVER);
                    a64_bic_w(&a, 10, 10, 11);
                }
                a64_cmp_w_imm(&a, 10, argc_v);
                uint32_t j_pure = a64_emit_bcond(&a, CC_EQ, 0);
                // Keep callers of a writing child at the native root.
                a64_cmp_w_imm(&a, 10, JIT_WRITES | argc_v);
                uint32_t j_arity = a64_emit_bcond(&a, CC_NE, 0);
                a64_ldr_x(&a, 11, 28, self->off_env_root);
                a64_cmp_x(&a, 11, 19);
                uint32_t j_nested = a64_emit_bcond(&a, CC_NE, 0);
                a64_patch_bcond(&a, j_pure, CC_EQ, a.len);
                a64_ldr_x(&a, 9, 28, self->off_env_entries);
                a64_ldr_x_idx8(&a, 11, 9, 12);
                if (op == OP_CALL_METHOD) {
                    a64_ldr_x(&a, 14, 28, self->off_env_this);
                    a64_ldr_x(&a, 15, 19, rb * 8);
                    a64_str_x(&a, 15, 28, self->off_env_this);
                    a64_stp_pre(&a, 14, 15, -2);
                }
                a64_sub_w_imm(&a, 25, 25, 1);
                a64_stp_pre(&a, 19, 24, -2);
                a64_stp_pre(&a, 29, 30, -2);
                a64_add_x_imm(&a, 24, 19, ra * 8);
                a64_add_x_imm(&a, 19, 19, (ra + 1) * 8);
                a64_mov_x(&a, 29, 13);
                a64_blr(&a, 11);
                a64_ldp_post(&a, 29, 30, 2);
                a64_ldp_post(&a, 19, 24, 2);
                a64_add_w_imm(&a, 25, 25, 1);
                if (op == OP_CALL_METHOD) {
                    a64_ldp_post(&a, 14, 15, 2);
                    a64_str_x(&a, 14, 28, self->off_env_this);
                }
                uint32_t j_done = a64_emit_cbz(&a, 0, 0);
                a64_save_child(&a, self->off_env_child_pc);
                a64_patch_cbz(&a, j_budget, 25, a.len);
                a64_patch_bcond(&a, j_nfunc, CC_NE, a.len);
                if (argc_v != 1) {
                    a64_patch_bcond(&a, j_special, CC_NE, a.len);
                }
                a64_patch_bcond(&a, j_biguv, CC_GT, a.len);
                a64_patch_bcond(&a, j_arity, CC_NE, a.len);
                a64_patch_bcond(&a, j_nested, CC_NE, a.len);
                a64_emit_bail(&a, rel);
                if (argc_v == 1) {
                    a64_patch_bcond(&a, j_special, CC_NE, a.len);
                    arm64_leaf(self, &a, ins, rel, 0);
                }
                a64_patch_cbz(&a, j_done, 0, a.len);
            } else if (op == OP_RET) {
                a64_ldr_x(&a, 0, 19, ra * 8);
                a64_str_x(&a, 0, 24, 0);
                a64_movz_w(&a, 0, 0, 0);
                a64_ret(&a);
            } else if (op == OP_RET_UNDEF) {
                a64_load_u64(&a, 0, JS_UNDEFINED);
                a64_str_x(&a, 0, 24, 0);
                a64_movz_w(&a, 0, 0, 0);
                a64_ret(&a);
            } else {
                a64_emit_bail(&a, rel);
            }
        }
    }
    // Resolve all bytecode jump patches
    for (uint32_t pi = 0; pi < patch_cnt && !a.oom; pi++) {
        A64JumpPatch *p = &patches[pi];
        if (p->target_bc < fp->code_len) {
            uint32_t target_ins = pc0_ins + pc_offs[p->target_bc] / 4;
            if (p->kind == 0) {
                a64_patch_b(&a, p->ins_idx, target_ins);
            } else {
                a64_patch_bcond(&a, p->ins_idx, (uint32_t)p->cond, target_ins);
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
    jp->entry_ok = entry_ok ? 1 : 0;
    jp->state = 1;
    if (publish && self->fn_entries != NULL && self->fn_signatures != NULL) {
        self->fn_entries[proto_idx] = (size_t)exec_mem + (size_t)child_entry * 4;
        self->fn_signatures[proto_idx] =
            ((uint32_t)fp->arity | (needs_this ? JIT_RECEIVER : 0u)) | (nested_ok ? 0u : JIT_WRITES);
    }
    return true;
}

// Try executing `proto_idx` natively from `rel_pc` (0 for fn entry, >0 for OSR loop).
// Returns:
//   JIT_SKIP_SITE -> permanently unsupported at this PC
//   -1 -> not compiled yet / skipped
//    0 -> finished via OP_RET / OP_RET_UNDEF (*out_ret holds return value)
//   >0 -> bailed out cleanly at relative bytecode PC = (rc - 1)
// Check if an OSR loop starting at `start_rel` has any statically unsupported op before its back-edge
static uint32_t arm64_find_osr_loop_end(const uint32_t *code, uint32_t code_off, uint32_t code_len,
                                        uint32_t start_rel) {
    // Find the furthest backward branch targeting `start_rel`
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
        if (!arm64_supports(dec_op(code[code_off + i]), false)) {
            return 0;
        }
    }
    return loop_end;
}

static bool arm64_is_bad_osr(JitProto *jp, uint32_t rel_pc) {
    for (uint32_t i = 0; i < jp->bad_osr_cnt; i++) {
        if (jp->bad_osr_pcs[checked_index(i, 8)] == rel_pc) {
            return true;
        }
    }
    return false;
}

static void arm64_mark_bad_osr(JitProto *jp, uint32_t rel_pc) {
    if (jp->bad_osr_cnt < 8 && !arm64_is_bad_osr(jp, rel_pc)) {
        jp->bad_osr_pcs[checked_index(jp->bad_osr_cnt, 8)] = rel_pc;
        jp->bad_osr_cnt += 1;
    }
}

static int32_t arm64_try_exec(JitState *self, VmIsolate *iso, uint32_t proto_idx, uint32_t rel_pc, JsVal *R,
                              uint32_t cur_closure_id, JsVal cur_this, JsVal *out_ret, uint32_t stack_budget,
                              uint32_t *child_pc) {
    const SharedModule *m = iso->mod;
    IsolateHeap *heap = &iso->heap;
    IcEntry *ic_all = iso->ic_cache;
    if (!self->enabled) {
        return -1;
    }
    // A new handler must cover previously compiled code, including all
    // published child entries. Switch at dispatch, outside native frames.
    bool guarded = iso->interrupt_fn != NULL;
    if (guarded != self->guarded) {
        arm64_destroy(self);
        self->guarded = guarded;
    }
    arm64_ensure_protos(self, m->protos_len);
    if (proto_idx >= self->protos_len) {
        return -1;
    }
    JitProto *jp = &self->protos[proto_idx];
    if (jp->state == 2) {
        return JIT_SKIP_SITE;
    }
    if (rel_pc == 0 && jp->entry_skip != 0) {
        return JIT_SKIP_SITE;
    }
    uint32_t loop_end = 0;
    uint32_t loop_iv_reg = 0xFFFFFFFFu;
    if (rel_pc > 0) {
        if (arm64_is_bad_osr(jp, rel_pc)) {
            return JIT_SKIP_SITE;
        }
        const FnProto *fp = &m->protos[proto_idx];
        loop_end = arm64_find_osr_loop_end(module_code_for((SharedModule *)m, proto_idx), fp->code_off,
                                           fp->code_len, rel_pc);
        if (loop_end == 0) {
            arm64_mark_bad_osr(jp, rel_pc);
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
            if (!arm64_check_entry(fp, module_code_for((SharedModule *)m, proto_idx), false)) {
                jp->entry_skip = 1;
                return JIT_SKIP_SITE;
            }
        }
        IcEntry *ic_base = ic_all != NULL ? &ic_all[m->protos[proto_idx].ic_base] : NULL;
        if (!arm64_compile_proto(self, m, proto_idx, ic_base)) {
            return -1;
        }
    }
    if (rel_pc == 0 && jp->entry_ok == 0) {
        jp->entry_skip = 1;
        return JIT_SKIP_SITE;
    }
    if (rel_pc >= jp->code_len) {
        return -1;
    }
    const uint32_t *cur_uv = NULL;
    if (cur_closure_id != 0xFFFFFFFFu && heap->closures != NULL) {
        JsClosure *cl = &heap->closures[cur_closure_id];
        if (cl->upval_count > 0) {
            cur_uv = (const uint32_t *)closure_upval_ptr(cl);
        }
    }
    JitEnv env = {.global_obj = NO_PROTO, .object_proto = NO_PROTO};
    env.remaining = 4096 - iso->interrupt_tick;
    env.consts = m->consts;
    env.objs = heap->objs;
    env.typeds = heap->typeds;
    env.arrs = heap->arrs;
    env.closures = heap->closures;
    env.upvals = heap->upvals;
    env.fn_entries = self->fn_entries;
    env.fn_signatures = self->fn_signatures;
    env.globals = iso->globals;
    env.global_flags = iso->global_flags;
    env.globals_len = iso->globals_len;
    env.global_obj = iso->global_obj;
    env.object_proto = iso->object_proto_obj;
    env.root = R;
    env.child_pc = child_pc;
    env.classes = heap->classes;
    env.typed_length_custom = heap->typed_length_custom;
    env.this_val = cur_this;
    env.heap = heap;
    env.iso = iso;
    env.leaf = try_leaf;
    env.intrinsic = lookup_intrinsic;
    env.new_obj = try_new_object;
    env.regs = iso->regs;
    env.ics = ic_all;
    JsVal prev_iv = loop_iv_reg != 0xFFFFFFFFu ? R[loop_iv_reg] : 0;
    int32_t (*fn_ptr)(uint64_t *, uint64_t *, JitEnv *, const uint32_t *, uint32_t, uint32_t) =
        (JitCodeFn)jp->mem;
    int32_t rc = fn_ptr(R, out_ret, &env, cur_uv, jp->pc_offsets[rel_pc], stack_budget);
    if (vm_jit_return(iso, rel_pc, rc, env.remaining)) {
        jp->bail_streak = 0;
        return rc;
    }
    if (rc > 0 && rel_pc > 0) {
        uint32_t bail_pc = (uint32_t)(rc - 1);
        // Generic for-loops put their step before the body. A later
        // bailout PC alone does not prove the loop ran an iteration.
        bool made_progress = loop_iv_reg != 0xFFFFFFFFu && (bail_pc > loop_end || R[loop_iv_reg] != prev_iv);
        // A pool refill or GC is temporary, even in loops with no known IV.
        bool refill = bail_pc < jp->code_len &&
                      (module_code_for((SharedModule *)m, proto_idx)[m->protos[proto_idx].code_off + bail_pc] &
                       0xFFu) == OP_NEW_OBJ;
        if (made_progress || refill) {
            jp->bail_streak = 0;
        } else if (jp->last_bail_pc == rel_pc) {
            jp->bail_streak += 1;
            if (jp->bail_streak >= 4) {
                arm64_mark_bad_osr(jp, rel_pc);
            }
        } else {
            jp->last_bail_pc = rel_pc;
            jp->bail_streak = 1;
        }
    }
    return rc;
}

XJS_LOCAL void *jit_arm64_create(void) {
    if (xjs_jit_can_arm64() == 0) {
        return NULL;
    }
    void *p = malloc(sizeof(JitState));
    if (p == NULL) {
        return NULL;
    }
    JitState *js = (JitState *)p;
    arm64_init(js);
    return p;
}

XJS_LOCAL void jit_arm64_destroy(void *ctx) {
    {
        void *p = ctx;
        if (p) {
            JitState *js = (JitState *)p;
            arm64_destroy(js);
            free(p);
        }
    }
}

XJS_LOCAL int32_t jit_arm64_dispatch(void *ctx, VmIsolate *iso, uint32_t proto_idx, uint32_t rel_pc, JsVal *R,
                                     uint32_t cur_closure_id, JsVal cur_this, JsVal *out_ret,
                                     uint32_t stack_budget, uint32_t *child_pc) {
    {
        void *p = ctx;
        if (p) {
            JitState *js = (JitState *)p;
            return arm64_try_exec(js, iso, proto_idx, rel_pc, R, cur_closure_id, cur_this, out_ret,
                                  stack_budget, child_pc);
        }
    }
    return -1;
}
#endif
