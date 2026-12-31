/*
 * XJS Engine
 * src/core/jit_arm64.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_JIT_ARM64_H
#define XJS_CORE_JIT_ARM64_H

// ─── ARM64 Condition Codes ────────────────────────────────────────────────────
#define CC_EQ 0u
#define CC_NE 1u
#define CC_HS 2u // unsigned >=
#define CC_LO 3u // unsigned <
#define CC_VS 6u // overflow / NaN
#define CC_VC 7u // no overflow / ordered
#define CC_HI 8u // unsigned >
#define CC_LS 9u // unsigned <=
#define CC_GE 10u
#define CC_LT 11u
#define CC_GT 12u
#define CC_LE 13u
// Low byte is the arity. A method needs the call site's receiver. A
// function with writes can only be called one level below the VM entry.
#define JIT_RECEIVER 256u
#define JIT_WRITES   512u

enum {
    // Straight-line counted loops can run without visiting the boxed register
    // file on each iteration. Reject calls, nested branches, allocation and
    // shape changes. The ordinary body remains available for failed guards,
    // jumps into the middle and PCs restored by the interpreter.
    LOOP_INT = 1,
    LOOP_NUM = 2,
    LOOP_OBJ = 3,
};

typedef uint64_t (*JitNewObjectFn)(IsolateHeap *);
typedef uint32_t (*JitLeafFn)(VmIsolate *, uint64_t *, uint32_t, uint32_t);
typedef uint64_t (*JitIntrinsicFn)(VmIsolate *, uint32_t, uint32_t);
typedef int32_t (*JitCodeFn)(uint64_t *, uint64_t *, JitEnv *, const uint32_t *, uint32_t, uint32_t);

struct JitEnv {
    uint32_t remaining;
    VmIsolate *iso;
    JitLeafFn leaf;
    JitIntrinsicFn intrinsic;
    JsVal *root;
    uint32_t *child_pc;
    JsClass *classes;
    IsolateHeap *heap;
    JitNewObjectFn new_obj;
    const JsVal *consts;
    JsObject *objs;
    JsTypedArray *typeds;
    JsArray *arrs;
    JsClosure *closures;
    JsUpval *upvals;
    size_t *fn_entries;
    uint32_t *fn_signatures;
    JsVal *globals;
    const uint8_t *global_flags;
    uint32_t globals_len;
    uint32_t global_obj;
    uint32_t object_proto;
    uint32_t typed_length_custom;
    JsVal this_val;
    const JsVal *regs;
    const IcEntry *ics;
};

struct A64JumpPatch {
    uint32_t ins_idx;
    uint32_t target_bc; // relative bytecode index within proto
    uint8_t kind;       // 0=B, 1=B.cond
    uint8_t cond;
    uint16_t pad;
};

struct A64Buf {
    uint32_t *code;
    uint32_t len;
    uint32_t cap;
    bool oom;
    // A successful read leaves its value in x0 and in the VM register.
    uint32_t next_pc;
    uint32_t bool_pc;
    uint32_t read_reg;
    uint32_t read_jump;
    uint32_t read_alt;
};

struct LoopReg {
    bool input;
    bool written;
    uint8_t kind;
    uint8_t entry;
    uint32_t root;
    uint32_t global;
    uint32_t gp;
    uint32_t dp;
    uint32_t shape;
};

struct LoopField {
    uint32_t root;
    uint32_t slot;
    uint32_t dp;
    bool written;
};

struct A64Loop {
    const XjbImage *image;
    LoopReg r[64];
    LoopField fields[16];
    uint32_t count;
    uint32_t nregs;
    uint32_t frame_regs;
    uint32_t method_pc;
    uint32_t method_root;
    uint32_t method_atom;
    uint32_t iv;
    uint32_t limit;
    bool integers;
    // x0, x1, x9, d0 and d1 are scratch. Avoid the platform register
    // x18 and the callee-saved halves of v8 through v15.
    uint32_t next_gp;
    uint32_t next_dp;
};

struct JitProto {
    void *mem;
    size_t mem_size;
    uint32_t *pc_offsets; // native byte offset from pc0 for each bytecode insn
    uint32_t code_len;
    uint32_t hot_hits;
    uint32_t bad_osr_pcs[8];
    uint32_t bad_osr_cnt;
    uint32_t last_bail_pc;
    uint32_t bail_streak;
    uint8_t state;      // 0=cold, 1=compiled, 2=failed/skip
    uint8_t entry_ok;   // 1=safe for VM-to-JIT rel_pc==0 entry (resumes at bail_pc)
    uint8_t entry_skip; // 1=checked & rejected for rel_pc==0 entry
};

struct JitState {
    JitProto *protos;
    size_t *fn_entries;
    uint32_t *fn_signatures;
    uint32_t protos_len;
    bool enabled;
    // Runtime-computed exact struct field byte offsets (0 hardcoded layout assumptions!)
    uint32_t sz_obj;
    uint32_t off_obj_shape;
    uint32_t off_obj_proto;
    uint32_t off_obj_integrity;
    uint32_t off_obj_special;
    uint32_t off_obj_aux;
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
    uint32_t off_ic_second_shape;
    uint32_t off_ic_second_slot;
    uint32_t off_env_heap;
    uint32_t off_env_iso;
    uint32_t off_env_leaf;
    uint32_t off_env_intrinsic;
    uint32_t off_env_new_obj;
    uint32_t off_env_regs;
    uint32_t off_env_ics;
    bool guarded;
    uint32_t off_env_remaining;
    uint32_t off_env_consts;
    uint32_t off_env_objs;
    uint32_t off_env_typeds;
    uint32_t off_env_arrs;
    uint32_t off_env_closures;
    uint32_t off_env_upvals;
    uint32_t off_env_entries;
    uint32_t off_env_signatures;
    uint32_t off_env_globals;
    uint32_t off_env_global_flags;
    uint32_t off_env_root;
    uint32_t off_env_child_pc;
    uint32_t off_env_classes;
    uint32_t off_class_proto;
    uint32_t off_env_globals_len;
    uint32_t off_env_global_obj;
    uint32_t off_env_object_proto;
    uint32_t off_env_typed_length_custom;
    uint32_t off_env_this;
};

XJS_LOCAL void *jit_arm64_create(void);
XJS_LOCAL void jit_arm64_destroy(void *ctx);
XJS_LOCAL int32_t jit_arm64_dispatch(void *ctx, VmIsolate *iso, uint32_t proto_idx, uint32_t rel_pc, JsVal *R,
                                     uint32_t cur_closure_id, JsVal cur_this, JsVal *out_ret,
                                     uint32_t stack_budget, uint32_t *child_pc);

#endif
