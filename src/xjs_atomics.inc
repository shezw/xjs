/*
 * XJS Engine
 * src/xjs_atomics.inc    2026-12-28
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 *
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

/* This host runs one non-blocking agent per isolate. Atomic memory
   operations are sequentially consistent. A waiter is identified by the
   underlying SharedArrayBuffer and byte offset, not the JS view object. */
#include <stdatomic.h>

enum {
    AT_ADD, AT_AND, AT_COMPARE, AT_EXCHANGE, AT_LOAD, AT_OR, AT_STORE, AT_SUB, AT_XOR,
    AT_NOTIFY, AT_WAIT, AT_ASYNC, AT_LOCK_FREE, AT_PAUSE
};

/* The allocator and view constructor guarantee natural alignment. Use
   unsigned words for modular arithmetic, including the signed views. */
#define ATOMIC_WORD_OP(T) do { \
    _Atomic(T) *word = (_Atomic(T) *)(void *)address; \
    T expected = (T)value; \
    switch (op) { \
        case AT_ADD: return atomic_fetch_add(word, expected); \
        case AT_AND: return atomic_fetch_and(word, expected); \
        case AT_COMPARE: \
            atomic_compare_exchange_strong(word, &expected, (T)replacement); \
            return expected; \
        case AT_EXCHANGE: return atomic_exchange(word, expected); \
        case AT_OR: return atomic_fetch_or(word, expected); \
        case AT_STORE: atomic_store(word, expected); return expected; \
        case AT_SUB: return atomic_fetch_sub(word, expected); \
        case AT_XOR: return atomic_fetch_xor(word, expected); \
        default: return atomic_load(word); \
    } \
} while (0)

static uint64_t atomic_word(uint8_t *address, unsigned width, unsigned op,
                            uint64_t value, uint64_t replacement) {
    switch (width) {
        case 1: ATOMIC_WORD_OP(uint8_t);
        case 2: ATOMIC_WORD_OP(uint16_t);
        case 4: ATOMIC_WORD_OP(uint32_t);
        default: ATOMIC_WORD_OP(uint64_t);
    }
}
#undef ATOMIC_WORD_OP

static XjsVal atomic_result(XjsVm *vm, int kind, uint64_t word) {
    switch (kind) {
        case 1: return xjs_i32((int32_t)word);
        case 5: return xjs_i32((int8_t)word);
        case 7: return xjs_i32((int16_t)word);
        case 9: case 10: return xjs_bigint_from_bits(vm, word, kind == 9);
        default: return xjs_f64((double)word);
    }
}

static XjsVal atomic_input(XjsVm *vm, int kind, XjsVal v, uint64_t *bits) {
    if (xjs_typed_bigint(kind)) {
        XjsVal big = xjs_typed_value(vm, (uint8_t)kind, v);
        *bits = xjs_bigint_bits(vm, big);
        return big;
    }
    double n = trunc(xjs_coerce_number(vm, v));
    if (isnan(n) || n == 0) n = 0;
    double low = isfinite(n) ? fmod(n, 4294967296.0) : 0;
    *bits = (uint32_t)(low < 0 ? low + 4294967296.0 : low);
    return xjs_f64(n);
}

static XjsVal wait_result(XjsVm *vm, XjsVal value) {
    if (xjs_is_undefined(value)) return value;
    XjsVal result = xjs_new_object(vm);
    xjs_create_data(vm, result, mk_str(vm, "async"), xjs_bool(xjs_is_promise(value)));
    xjs_create_data(vm, result, mk_str(vm, "value"), value);
    return result;
}

static XjsVal atomics_call(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    unsigned op = (unsigned)(uintptr_t)ud;
    if (op == AT_PAUSE) {
        atomic_signal_fence(memory_order_seq_cst);
        return xjs_undefined();
    }
    XjsVal view = argc ? argv[0] : xjs_undefined();
    if (op == AT_LOCK_FREE) {
        double n = trunc(xjs_coerce_number(vm, view));
        if (xjs_has_exception(vm)) return xjs_undefined();
        return xjs_bool((n == 1 && ATOMIC_CHAR_LOCK_FREE == 2) ||
                        (n == 2 && ATOMIC_SHORT_LOCK_FREE == 2) || n == 4 ||
                        (n == 8 && ATOMIC_LLONG_LOCK_FREE == 2));
    }
    int kind = xjs_typed_kind(vm, view);
    bool sync = op >= AT_NOTIFY;
    if (kind != 1 && kind != 9 && (sync || (kind != 0 && kind != 4 && kind != 5 &&
                                            kind != 7 && kind != 8 && kind != 10)))
        return typed_error(vm, 1, "Expected an integer typed array");
    unsigned state = xjs_typed_state(vm, view, NULL);
    if ((state & XJS_INVALID_VIEW) || (op != AT_LOAD && op < AT_NOTIFY && (state & XJS_IMMUTABLE)))
        return typed_error(vm, 1, "Invalid atomic access");
    uint32_t length, offset;
    XjsVal buffer = xjs_undefined();
    xjs_typed_info(vm, view, NULL, &length, NULL, &offset, sync ? &buffer : NULL);
    bool shared = sync && xjs_typed_kind(vm, buffer) == 14;
    if (op >= AT_WAIT && !shared) return typed_error(vm, 1, "SharedArrayBuffer required");

    double index = 0;
    if (argc >= 2 && !view_index(vm, argv[1], &index)) return xjs_undefined();
    if (index >= length) return typed_error(vm, 2, "Invalid atomic index");
    unsigned width = xjs_typed_width((uint8_t)kind);
    uint32_t pos = (uint32_t)index * width;
    XjsVal input = argc > 2 ? argv[2] : xjs_undefined();
    if (op == AT_NOTIFY) {
        double n = xjs_is_undefined(input) ? INFINITY : trunc(xjs_coerce_number(vm, input));
        if (xjs_has_exception(vm)) return xjs_undefined();
        uint32_t count = !(n > 0) ? 0 : n >= UINT32_MAX ? UINT32_MAX : (uint32_t)n;
        return xjs_f64(shared ? xjs_notify_waiters(vm, buffer, offset + pos, count) : 0);
    }
    XjsVal converted = xjs_undefined();
    uint64_t value = 0, replacement = 0;
    double delay = INFINITY;
    if (op != AT_LOAD) {
        converted = atomic_input(vm, kind, input, &value);
        if (xjs_has_exception(vm)) return xjs_undefined();
        XjsVal next = argc > 3 ? argv[3] : xjs_undefined();
        if (op == AT_COMPARE) atomic_input(vm, kind, next, &replacement);
        if (op >= AT_WAIT) delay = xjs_coerce_number(vm, next);
        if (xjs_has_exception(vm)) return xjs_undefined();
    }
    if (op == AT_WAIT) return typed_error(vm, 1, "This agent cannot block");

    /* The index and both value conversions may have run user code. */
    if (xjs_typed_state(vm, view, NULL) & XJS_INVALID_VIEW) return typed_error(vm, 1, "View out of bounds");
    uint8_t *bytes = xjs_typed_info(vm, view, NULL, &length, NULL, NULL, NULL);
    if (!bytes || index >= length) return typed_error(vm, 2, "Invalid atomic index");
    uint64_t word = atomic_word(bytes + pos, width, op, value, replacement);
    if (op == AT_ASYNC) {
        if (word != value) return wait_result(vm, mk_str(vm, "not-equal"));
        if (delay <= 0) return wait_result(vm, mk_str(vm, "timed-out"));
        return wait_result(vm, xjs_wait_async(vm, buffer, offset + pos, isfinite(delay) ? delay : -1));
    }
    return op == AT_STORE ? converted : atomic_result(vm, kind, word);
}

static void install_atomics(XjsVm *vm, XjsVal proto) {
    static const struct { const char *name; uint8_t length; } methods[] = {
        {"add", 3}, {"and", 3}, {"compareExchange", 4}, {"exchange", 3},
        {"load", 2}, {"or", 3}, {"store", 3}, {"sub", 3}, {"xor", 3},
        {"notify", 3}, {"wait", 4}, {"waitAsync", 4}, {"isLockFree", 1}, {"pause", 0}
    };
    XjsVal obj = xjs_new_object_proto(vm, proto);
    for (uintptr_t i = 0; i < sizeof methods / sizeof *methods; ++i)
        def_fn(vm, obj, methods[i].name, methods[i].length, atomics_call, (void *)i);
    xjs_obj_define_prop(vm, obj, xjs_well_known_symbol(2), XJS_PROP_CONFIGURABLE,
                        mk_str(vm, "Atomics"), xjs_undefined(), xjs_undefined());
    xjs_set_builtin_global(vm, "Atomics", obj);
}
