/*
 * XJS Engine
 * src/core/jit_arm32.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_JIT_ARM32_H
#define XJS_CORE_JIT_ARM32_H

// ─── ARMv7 Condition Codes (bits 31..28) ──────────────────────────────────────
#define A32_EQ 0u
#define A32_NE 1u
#define A32_HS 2u // unsigned >=
#define A32_LO 3u // unsigned <
#define A32_VS 6u // overflow / NaN
#define A32_VC 7u // no overflow / ordered
#define A32_HI 8u // unsigned >
#define A32_GE 10u
#define A32_LT 11u
#define A32_GT 12u
#define A32_LE 13u

typedef uint64_t (*Arm32Remainder)(uint64_t, uint64_t);
typedef uint32_t (*Arm32Leaf)(VmIsolate *, uint64_t *, uint32_t, uint32_t);
typedef uint32_t (*Arm32OsrStep)(JitArm32Env *, uint64_t *, uint32_t, uint32_t);
typedef int32_t (*JitArm32CodeFn)(uint64_t *, uint64_t *, JitArm32Env *, const uint32_t *, uint32_t, uint32_t);

struct JitArm32Env {
    Arm32OsrStep step;
    JitArm32State *owner;
    JsVal *outer;
    JsVal receiver;
    uint32_t proto;
    uint32_t closure;
    uint32_t begin;
    uint32_t end;
    bool consumed;
    VmIsolate *iso;
    Arm32Leaf leaf;
    uint32_t *child_pc;
    Arm32Remainder rem;
    JsVal *regs;
    JsVal *globals;
    uint32_t global_obj;
    const uint8_t *flags;
    uint32_t remaining;
    uint32_t callable;
    JsVal *first_cell;
    JsObject *objs;
    JsTypedArray *typeds;
    JsArray *arrs;
    JsClosure *closures;
    JsUpval *upvals;
    size_t *fn_entries;
    uint8_t *fn_arities;
};

struct A32JumpPatch {
    uint32_t ins_idx;
    uint32_t target_bc;
    uint8_t kind; // 0=B, 1=B.cond, 2=watchdog exit
    uint8_t cond;
    uint16_t pad;
};

struct A32Buf {
    uint32_t *code;
    uint32_t len;
    uint32_t cap;
    bool oom;
};

struct JitArm32Proto {
    void *mem;
    size_t mem_size;
    uint32_t *pc_offsets;
    uint32_t code_len;
    uint32_t hot_hits;
    uint32_t bad_osr_pcs[8];
    uint32_t bad_osr_cnt;
    uint32_t last_bail_pc;
    uint32_t bail_streak;
    uint8_t state; // 0=cold, 1=compiled, 2=failed/skip
    uint8_t is_callable;
    uint8_t entry_skip;
    uint8_t entry_misses; // Count to 7, then count down from 38 for 31 skipped calls.
};

struct JitArm32State {
    JitArm32Proto *protos;
    size_t *fn_entries;
    uint8_t *fn_arities;
    uint32_t protos_len;
    bool enabled;
    uint32_t active_frames;
    // Runtime-computed exact struct field byte offsets (0 hardcoded layout assumptions!)
    uint32_t sz_obj;
    uint32_t off_obj_shape;
    uint32_t off_obj_integrity;
    uint32_t off_obj_aux;
    uint32_t off_obj_special;
    uint32_t off_obj_native;
    uint32_t off_obj_slots;
    uint32_t sz_arr;
    uint32_t off_arr_data;
    uint32_t off_arr_len;
    uint32_t off_arr_indexed;
    uint32_t sz_ta;
    uint32_t off_ta_data;
    uint32_t off_ta_len;
    uint32_t off_ta_kind;
    uint32_t off_ta_flags;
    uint32_t sz_clo;
    uint32_t off_clo_proto;
    uint32_t off_clo_ucnt;
    uint32_t off_clo_inline;
    uint32_t sz_uv;
    uint32_t off_uv_open;
    uint32_t off_uv_closed;
    uint32_t off_uv_slot;
    uint32_t off_env_regs;
    uint32_t off_env_globals;
    uint32_t off_env_global_obj;
    uint32_t off_env_flags;
    uint32_t off_env_step;
    uint32_t off_env_iso;
    uint32_t off_env_leaf;
    uint32_t off_env_rem;
    uint32_t off_env_child_pc;
    bool guarded;
    uint32_t off_env_remaining;
    uint32_t off_env_callable;
    uint32_t off_env_first_cell;
    uint32_t off_env_objs;
    uint32_t off_env_typeds;
    uint32_t off_env_arrs;
    uint32_t off_env_closures;
    uint32_t off_env_upvals;
    uint32_t off_env_entries;
    uint32_t off_env_arities;
};

XJS_LOCAL void *jit_arm32_create(void);
XJS_LOCAL void jit_arm32_destroy(void *ctx);
XJS_LOCAL int32_t jit_arm32_dispatch(void *ctx, VmIsolate *iso, uint32_t proto_idx, uint32_t rel_pc, JsVal *R,
                                     uint32_t cur_closure_id, JsVal cur_this, JsVal *out_ret,
                                     uint32_t stack_budget, uint32_t *child_pc);

#endif
