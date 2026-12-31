/*
 * XJS Engine
 * src/core/value.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_VALUE_H
#define XJS_CORE_VALUE_H

#define VAL_TAG_MASK    0xFFFF000000000000ull
#define VAL_QNAN_PREFIX 0xFFF8000000000000ull
#define VAL_CANON_NAN   0x7FF8000000000000ull
#define VAL_TAG_INT32   0xFFF8000000000000ull
#define VAL_TAG_PRIM    0xFFF9000000000000ull
#define VAL_TAG_OBJ     0xFFFA000000000000ull
#define VAL_TAG_ARR     0xFFFB000000000000ull
#define VAL_TAG_STR     0xFFFC000000000000ull
#define VAL_TAG_FUNC    0xFFFD000000000000ull
#define VAL_TAG_TYPED   0xFFFE000000000000ull
#define VAL_TAG_PROMISE 0xFFFF000000000000ull
#define JS_UNDEFINED    UINT64_C(0xFFF9000000000000)
#define JS_NULL         UINT64_C(0xFFF9000000000001)
#define JS_FALSE        UINT64_C(0xFFF9000000000002)
#define JS_TRUE         UINT64_C(0xFFF9000000000003)
#define JS_EXCEPTION_V  0xFFF9000000000004ull
#define JS_UNINIT_V     0xFFF9000000000005ull
#define JS_HOLE_V       0xFFF9000000000006ull // internal to JsArray storage
#define PRIM_SYMBOL_BIT 0x80000000u
#define PRIM_BIGINT_BIT 0x40000000u
#define PRIM_ID_MASK    0x3FFFFFFFu
// BigInt uses a sign bit and either a small magnitude or a pool index.
#define JS_BIGINT_ZERO        0xFFF9000040000000ull
#define BIG_SIGN_BIT          0x20000000u
#define BIG_DIGITS_BIT        0x10000000u
#define BIG_MAG_MASK          0x0FFFFFFFu
#define STR_SHARED_BIT        0x80000000u
#define FUNC_NATIVE_BIT       0x80000000u
#define FUNC_CLOSURE_BIT      0x40000000u
#define FUNC_CLASS_BIT        0x20000000u
#define FUNC_RESOLVER_BIT     0x10000000u
#define FUNC_RESOLVER_REJ_BIT 0x08000000u
#define FUNC_RESOLVER_ID_MASK 0x07FFFFFFu
#define FUNC_REACTION_BIT     0x04000000u // Resolving pair for one thenable adoption.
#define FUNC_KIND_MASK        0xF0000000u
// Buffer properties are mirrored on views, so bounds and write checks
// never need to chase a backing store on the indexed access path.
#define BUF_DETACHED  1u
#define BUF_RESIZABLE 2u
#define BUF_IMMUTABLE 4u
#define VIEW_OOB      8u
#define VIEW_TRACKING 16u
#define VIEW_INVALID  9u // BUF_DETACHED | VIEW_OOB

enum {
    TYPED_UINT8 = 0,
    TYPED_INT32 = 1,
    TYPED_FLOAT32 = 2,
    TYPED_FLOAT64 = 3,
    TYPED_UINT32 = 4,
    TYPED_INT8 = 5,
    TYPED_UINT8C = 6,
    TYPED_INT16 = 7,
    TYPED_UINT16 = 8,
    TYPED_BIGINT64 = 9,
    TYPED_BIGUINT64 = 10,
    TYPED_DATAVIEW = 11,
    TYPED_ARRAYBUF = 12,
    TYPED_FLOAT16 = 13,
    TYPED_SHARED = 14,
};

XJS_LOCAL bool typed_buffer_kind(uint8_t kind);
XJS_LOCAL bool typed_elements(uint8_t kind);
uint16_t xjs_float_to_half(double value);
double xjs_half_to_float(uint16_t word);
XJS_LOCAL uint32_t js_number_text(char *out, double d);
XJS_LOCAL JsVal radix_number(const uint8_t *p, uint32_t n, uint32_t bits, bool literal);
XJS_LOCAL JsVal val_num(double d);
XJS_LOCAL JsVal val_typed(uint32_t idx);
XJS_LOCAL JsVal val_promise_resolver(uint32_t promise_id, bool is_reject);
XJS_LOCAL JsVal val_shared_str(uint32_t atom_idx);
XJS_LOCAL JsVal val_local_str(uint32_t local_idx);
XJS_LOCAL JsVal val_func(uint32_t proto_idx);
XJS_LOCAL JsVal val_closure(uint32_t closure_idx);
XJS_LOCAL JsVal val_class(uint32_t class_id);
XJS_LOCAL JsVal val_native_func(uint32_t native_id);
XJS_LOCAL JsVal val_symbol(uint32_t sym_id);
XJS_LOCAL JsVal val_bigint(uint32_t bi_id);
XJS_LOCAL bool val_is_symbol(JsVal v);
XJS_LOCAL bool val_is_bigint(JsVal v);
XJS_LOCAL bool val_is_heap_bigint(JsVal v);
XJS_LOCAL JsVal val_big_negate(JsVal v);
XJS_LOCAL uint32_t val_symbol_id(JsVal v);
XJS_LOCAL uint32_t val_bigint_id(JsVal v);
XJS_LOCAL bool val_is_resolver(JsVal v);
XJS_LOCAL bool val_is_closure(JsVal v);
XJS_LOCAL bool val_is_class(JsVal v);
XJS_LOCAL double val_as_f64(JsVal v);
XJS_LOCAL int32_t val_to_i32(JsVal v);
XJS_LOCAL bool val_truthy(JsVal v);

XJS_HOT_INLINE JsVal val_i32(int32_t n) {
    return VAL_TAG_INT32 | (uint64_t)(uint32_t)n;
}

XJS_HOT_INLINE JsVal val_bool(bool b) {
    return b ? JS_TRUE : JS_FALSE;
}

XJS_HOT_INLINE JsVal val_f64(double d) {
    union {
        uint64_t u;
        double d;
    } pun = {.d = d};
    return XJS_UNLIKELY((pun.u << 1) > UINT64_C(0xFFE0000000000000)) ? VAL_CANON_NAN : pun.u;
}

XJS_HOT_INLINE JsVal val_u32(uint32_t n) {
    return n <= 0x7FFFFFFFu ? val_i32((int32_t)n) : val_f64((double)n);
}

XJS_HOT_INLINE JsVal val_obj(uint32_t idx) {
    return VAL_TAG_OBJ | (uint64_t)idx;
}

XJS_HOT_INLINE JsVal val_arr(uint32_t idx) {
    return VAL_TAG_ARR | (uint64_t)idx;
}

XJS_HOT_INLINE JsVal val_promise(uint32_t idx) {
    return VAL_TAG_PROMISE | (uint64_t)idx;
}

XJS_HOT_INLINE bool val_is_f64(JsVal v) {
    return v < VAL_QNAN_PREFIX;
}

XJS_HOT_INLINE bool val_is_i32(JsVal v) {
    return (v & VAL_TAG_MASK) == VAL_TAG_INT32;
}

XJS_HOT_INLINE bool val_is_num(JsVal v) {
    return v < VAL_TAG_PRIM;
}

XJS_HOT_INLINE bool val_is_obj(JsVal v) {
    return (v & VAL_TAG_MASK) == VAL_TAG_OBJ;
}

XJS_HOT_INLINE bool val_is_arr(JsVal v) {
    return (v & VAL_TAG_MASK) == VAL_TAG_ARR;
}

XJS_HOT_INLINE bool val_is_typed(JsVal v) {
    return (v & VAL_TAG_MASK) == VAL_TAG_TYPED;
}

XJS_HOT_INLINE bool val_is_promise(JsVal v) {
    return (v & VAL_TAG_MASK) == VAL_TAG_PROMISE;
}

XJS_HOT_INLINE bool val_is_str(JsVal v) {
    return (v & VAL_TAG_MASK) == VAL_TAG_STR;
}

XJS_HOT_INLINE bool val_is_func(JsVal v) {
    return (v & VAL_TAG_MASK) == VAL_TAG_FUNC;
}

XJS_HOT_INLINE int32_t val_as_i32(JsVal v) {
    return (int32_t)(uint32_t)v;
}

XJS_HOT_INLINE uint32_t val_as_u32(JsVal v) {
    return (uint32_t)v;
}

XJS_HOT_INLINE double val_raw_f64(JsVal v) {
    union {
        uint64_t u;
        double d;
    } pun = {.u = v};
    return pun.d;
}

XJS_HOT_INLINE double val_number_f64(JsVal v) {
    return val_is_i32(v) ? (double)val_as_i32(v) : val_raw_f64(v);
}

XJS_HOT_INLINE bool val_both_i32(JsVal a, JsVal b) {
    return (((a ^ VAL_TAG_INT32) | (b ^ VAL_TAG_INT32)) >> 32) == 0;
}

XJS_HOT_INLINE bool val_both_f64(JsVal a, JsVal b) {
    return a < VAL_TAG_INT32 && b < VAL_TAG_INT32;
}

#endif
