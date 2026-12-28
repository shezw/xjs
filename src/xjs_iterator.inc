// XJS Engine
// src/xjs_iterator.inc    2026-12-28
//  ______     __  __     ______     ______     __     __
// /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
// \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
//  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
//   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
//
// @link    : https://github.com/shezw/xjs
// @author  : shezw
// @email   : hello@shezw.com

/* Included by xjs_stdlib.c to keep the optional standard library in two
   translation units. Internal iterator records live in traced VM arrays.
   User code cannot observe or change these slots through property access. */

enum { ITER_WRAPPER = 20, ITER_HELPER = 21 };
enum {
    IT_MAP, IT_FILTER, IT_TAKE, IT_DROP, IT_FLAT_MAP, IT_CHUNKS, IT_WINDOWS,
    IT_CONCAT, IT_ZIP, IT_ZIP_KEYED,
    IT_REDUCE, IT_SOME, IT_EVERY, IT_FIND, IT_EACH, IT_ARRAY, IT_JOIN, IT_INCLUDES
};
enum { IT_START, IT_RUNNING, IT_YIELDED, IT_DONE };
enum {
    I_SOURCE, I_NEXT, I_KIND, I_STATE, I_ARGUMENT, I_COUNT, I_LIMIT,
    I_INNER, I_INNER_NEXT, I_BUFFER, I_PARTIAL, I_DATA, I_FIELDS
};

static bool it_absent(XjsVal value) {
    return xjs_is_undefined(value) || xjs_is_null(value);
}

static bool it_string(XjsVm *vm, XjsVal v, const char *name) {
    size_t n = 0;
    const char *s = xjs_as_cstr(vm, v, &n);
    return s && n == strlen(name) && !memcmp(s, name, n);
}

static XjsVal it_call(XjsVm *vm, XjsVal fn, XjsVal receiver, int argc, const XjsVal *argv) {
    if (!is_callable(vm, fn)) return throw_te(vm, "Invalid iterator method");
    XjsVal out = xjs_undefined();
    xjs_call(vm, fn, receiver, argc, argv, &out);
    return out;
}

/* An abrupt completion from the loop body wins over a second abrupt
   completion from return(). A failed next/done/value never closes itself. */
static void it_close(XjsVm *vm, XjsVal source) {
    if (it_absent(source)) return;
    bool abrupt = xjs_has_exception(vm);
    XjsVal saved = xjs_undefined();
    if (abrupt) {
        saved = xjs_get_exception(vm);
        xjs_pin(vm, saved);
        xjs_clear_exception(vm);
    }
    XjsVal method = xjs_obj_get(vm, source, "return");
    if (!xjs_has_exception(vm) && !it_absent(method)) {
        XjsVal out = it_call(vm, method, source, 0, NULL);
        if (!xjs_has_exception(vm) && !is_object_value(out)) throw_te(vm, "Invalid iterator return result");
    }
    if (abrupt) {
        xjs_throw(vm, saved);
        xjs_unpin(vm, saved);
    }
}

static bool it_step(XjsVm *vm, XjsVal source, XjsVal next, XjsVal *value) {
    if (!xjs_iteration_poll(vm)) return false;
    XjsVal result = it_call(vm, next, source, 0, NULL);
    if (xjs_has_exception(vm)) return false;
    if (!is_object_value(result)) {
        throw_te(vm, "Iterator result must be an object");
        return false;
    }
    xjs_pin(vm, result);
    XjsVal done = xjs_obj_get(vm, result, "done");
    bool more = !xjs_has_exception(vm) && !xjs_to_boolean(vm, done);
    if (more && value) *value = xjs_obj_get(vm, result, "value");
    xjs_unpin(vm, result);
    return more && !xjs_has_exception(vm);
}

static XjsVal it_open(XjsVm *vm, XjsVal input, XjsVal method) {
    XjsVal obj = it_call(vm, method, input, 0, NULL);
    if (!xjs_has_exception(vm) && !is_object_value(obj)) return throw_te(vm, "Expected an iterator");
    return obj;
}

static XjsVal it_flattenable(XjsVm *vm, XjsVal input, bool strings) {
    if (!is_object_value(input) && !(strings && xjs_is_string(input)))
        return throw_te(vm, "Invalid iterator source");
    XjsVal method = xjs_obj_get_val(vm, input, xjs_well_known_symbol(0));
    if (xjs_has_exception(vm) || it_absent(method)) return input;
    return it_open(vm, input, method);
}

static XjsVal it_constructor(XjsVm *vm) {
    XjsVal ctor = xjs_undefined();
    xjs_obj_get_special(vm, xjs_iterator_prototype(vm, XJS_ITER_BASE), NULL, &ctor, NULL, NULL, NULL);
    return ctor;
}

static XjsVal fn_Iterator(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)self; (void)argc; (void)argv;
    XjsVal target = xjs_get_new_target(vm);
    if (xjs_is_undefined(target) || target == it_constructor(vm)) return throw_te(vm, "Iterator is abstract");
    XjsVal proto = constructor_prototype(vm, target, xjs_iterator_prototype(vm, XJS_ITER_BASE));
    return xjs_has_exception(vm) ? xjs_undefined() : xjs_new_object_proto(vm, proto);
}

static XjsVal it_getter(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self; (void)argc; (void)argv;
    return ud ? mk_str(vm, "Iterator") : it_constructor(vm);
}

static XjsVal it_setter(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    if (!is_object_value(self) || self == xjs_iterator_prototype(vm, XJS_ITER_BASE))
        return throw_te(vm, "Cannot replace Iterator intrinsic");
    XjsVal key = ud ? xjs_well_known_symbol(2) : mk_str(vm, "constructor");
    XjsVal value = argc ? argv[0] : xjs_undefined();
    bool own = xjs_obj_has_own(vm, self, key);
    if (!xjs_has_exception(vm)) {
        bool ok = own ? xjs_reflect_set(vm, self, key, value, self) : xjs_create_data(vm, self, key, value);
        if (!ok && !xjs_has_exception(vm)) throw_te(vm, "Cannot define iterator property");
    }
    return xjs_undefined();
}

static XjsVal it_from(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)self;
    XjsVal source = it_flattenable(vm, argc ? argv[0] : xjs_undefined(), true);
    if (xjs_has_exception(vm)) return xjs_undefined();
    xjs_pin(vm, source);
    XjsVal next = xjs_obj_get(vm, source, "next");
    xjs_pin(vm, next);
    XjsVal out = source;
    if (!xjs_has_exception(vm) && !xjs_instanceof(vm, source, it_constructor(vm)) && !xjs_has_exception(vm)) {
        out = xjs_new_object_proto(vm, xjs_iterator_prototype(vm, XJS_ITER_WRAP));
        xjs_obj_set_special(vm, out, ITER_WRAPPER, source, next, xjs_undefined(), 0);
    }
    xjs_unpin(vm, next);
    xjs_unpin(vm, source);
    return out;
}

static XjsVal it_wrap_method(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    uint8_t kind;
    XjsVal source, fn;
    if (!xjs_obj_get_special(vm, self, &kind, &source, &fn, NULL, NULL) || kind != ITER_WRAPPER)
        return throw_te(vm, "Invalid wrapped iterator");
    if (ud) {
        fn = xjs_obj_get(vm, source, "return");
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (it_absent(fn)) return xjs_iterator_result(vm, xjs_undefined(), true);
    }
    return it_call(vm, fn, source, 0, NULL);
}

static XjsVal it_record(XjsVm *vm, int op) {
    XjsVal state = xjs_new_array(vm);
    xjs_arr_set_len(vm, state, I_FIELDS);
    xjs_arr_set(vm, state, I_KIND, xjs_i32(op));
    xjs_arr_set(vm, state, I_STATE, xjs_i32(IT_START));
    xjs_arr_set(vm, state, I_COUNT, xjs_i32(0));
    return state;
}

static XjsVal it_helper(XjsVm *vm, XjsVal state) {
    XjsVal helper = xjs_new_object_proto(vm, xjs_iterator_prototype(vm, XJS_ITER_HELPER));
    xjs_obj_set_special(vm, helper, ITER_HELPER, state, xjs_undefined(), xjs_undefined(), 0);
    return helper;
}

static void it_validate(XjsVm *vm, XjsVal state, int op, int argc, const XjsVal *argv) {
    XjsVal arg = argc ? argv[0] : xjs_undefined();
    XjsVal extra = argc > 1 ? argv[1] : xjs_undefined();
    xjs_arr_set(vm, state, I_ARGUMENT, arg);
    if (op == IT_ARRAY) return;
    if (op == IT_JOIN) {
        if (!xjs_is_undefined(arg)) xjs_arr_set(vm, state, I_ARGUMENT, xjs_coerce_string(vm, arg));
        return;
    }
    if (op == IT_TAKE || op == IT_DROP) {
        double n = trunc(xjs_coerce_number(vm, arg));
        if (xjs_has_exception(vm)) return;
        if (isnan(n) || n < 0 || (isfinite(n) && n > 9007199254740991.0))
            throw_re(vm, "Invalid iterator limit");
        else xjs_arr_set(vm, state, I_LIMIT, xjs_f64(n));
        return;
    }
    if (op == IT_CHUNKS || op == IT_WINDOWS || op == IT_INCLUDES) {
        XjsVal size = op == IT_INCLUDES ? (xjs_is_undefined(extra) ? xjs_i32(0) : extra) : arg;
        if (!xjs_is_number(size)) {
            throw_te(vm, "Expected an integer size");
            return;
        }
        double n = xjs_as_f64(size);
        if (isnan(n) || trunc(n) != n || (op != IT_INCLUDES && !isfinite(n))) {
            throw_te(vm, "Expected an integer size");
            return;
        }
        if (op == IT_INCLUDES ? n < 0 || (n > 9007199254740991.0 && isfinite(n))
                              : n < 1 || n > UINT32_MAX) {
            throw_re(vm, "Invalid iterator size");
            return;
        }
        xjs_arr_set(vm, state, I_LIMIT, size);
        if (op == IT_WINDOWS) {
            bool partial = it_string(vm, extra, "allow-partial");
            if (!partial && !xjs_is_undefined(extra) && !it_string(vm, extra, "only-full"))
                throw_te(vm, "Invalid window option");
            xjs_arr_set(vm, state, I_PARTIAL, xjs_bool(partial));
        }
        return;
    }
    if (!is_callable(vm, arg)) throw_te(vm, "Expected an iterator callback");
}

static XjsVal it_consume(XjsVm *vm, XjsVal state, int op, int argc, const XjsVal *argv) {
    XjsVal source = xjs_arr_get(vm, state, I_SOURCE);
    XjsVal next = xjs_arr_get(vm, state, I_NEXT);
    XjsVal arg = xjs_arr_get(vm, state, I_ARGUMENT);
    XjsVal acc = xjs_undefined();
    double skip = op == IT_INCLUDES ? xjs_as_f64(xjs_arr_get(vm, state, I_LIMIT)) : 0;
    double index = 0;
    bool initial = argc > 1;
    if (op == IT_ARRAY || op == IT_JOIN) acc = xjs_new_array(vm);
    else if (op == IT_REDUCE && initial) acc = argv[1];
    xjs_arr_set(vm, state, I_BUFFER, acc);
    XjsVal value;
    while (it_step(vm, source, next, &value)) {
        if (op == IT_ARRAY || op == IT_JOIN) {
            if (op == IT_JOIN && !it_absent(value)) {
                xjs_pin(vm, value);
                XjsVal string = xjs_coerce_string(vm, value);
                xjs_unpin(vm, value);
                if (xjs_has_exception(vm)) { it_close(vm, source); return xjs_undefined(); }
                value = string;
            }
            if (!xjs_arr_push(vm, acc, value)) return xjs_undefined();
            continue;
        }
        if (op == IT_INCLUDES) {
            if (index++ < skip) continue;
            if (same_value(vm, arg, value) || xjs_strict_eq(vm, arg, value)) {
                it_close(vm, source);
                return xjs_bool(true);
            }
            continue;
        }
        if (op == IT_REDUCE && !initial) {
            initial = true;
            acc = value;
            xjs_arr_set(vm, state, I_BUFFER, acc);
            index++;
            continue;
        }
        xjs_arr_set(vm, state, I_DATA, value);
        XjsVal params[] = {acc, value, xjs_f64(index++)};
        int start = op == IT_REDUCE ? 0 : 1;
        XjsVal answer = it_call(vm, arg, xjs_undefined(), 3 - start, params + start);
        if (xjs_has_exception(vm)) { it_close(vm, source); return xjs_undefined(); }
        if (op == IT_REDUCE) {
            acc = answer;
            xjs_arr_set(vm, state, I_BUFFER, acc);
        } else if (op != IT_EACH && xjs_to_boolean(vm, answer) != (op == IT_EVERY)) {
            it_close(vm, source);
            return op == IT_FIND ? value : xjs_bool(op == IT_SOME);
        }
    }
    if (xjs_has_exception(vm)) return xjs_undefined();
    if (op == IT_REDUCE && !initial) return throw_te(vm, "Empty iterator without initial value");
    if (op == IT_JOIN) return xjs_join_list(vm, acc, arg, false, false);
    if (op == IT_EVERY || op == IT_SOME || op == IT_INCLUDES) return xjs_bool(op == IT_EVERY);
    return acc;
}

static XjsVal it_method(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    if (!is_object_value(self)) return throw_te(vm, "Expected an iterator object");
    int op = (int)(uintptr_t)ud;
    XjsVal state = it_record(vm, op);
    xjs_pin(vm, state);
    xjs_arr_set(vm, state, I_SOURCE, self);
    it_validate(vm, state, op, argc, argv);
    XjsVal result = xjs_undefined();
    if (xjs_has_exception(vm)) it_close(vm, self);
    else {
        XjsVal next = xjs_obj_get(vm, self, "next");
        if (!xjs_has_exception(vm)) {
            xjs_arr_set(vm, state, I_NEXT, next);
            result = op >= IT_REDUCE ? it_consume(vm, state, op, argc, argv) : it_helper(vm, state);
        }
    }
    xjs_unpin(vm, state);
    return result;
}

static bool it_batch(XjsVm *vm, XjsVal state, int op, XjsVal *out) {
    XjsVal source = xjs_arr_get(vm, state, I_SOURCE);
    if (xjs_is_undefined(source)) return false;
    XjsVal next = xjs_arr_get(vm, state, I_NEXT);
    uint32_t size = (uint32_t)xjs_as_f64(xjs_arr_get(vm, state, I_LIMIT));
    XjsVal buffer = xjs_arr_get(vm, state, I_BUFFER);
    if (op == IT_CHUNKS || xjs_is_undefined(buffer)) {
        buffer = xjs_new_array(vm);
        xjs_arr_set(vm, state, I_BUFFER, buffer);
    }
    uint32_t filled = xjs_arr_len(vm, buffer);
    uint32_t start = (uint32_t)xjs_as_f64(xjs_arr_get(vm, state, I_COUNT));
    do {
        XjsVal v;
        if (!it_step(vm, source, next, &v)) {
            xjs_arr_set(vm, state, I_SOURCE, xjs_undefined());
            if (xjs_has_exception(vm) || filled == 0 || filled == size ||
                (op == IT_WINDOWS && !xjs_to_boolean(vm, xjs_arr_get(vm, state, I_PARTIAL)))) return false;
            break;
        }
        if (filled < size) {
            if (!xjs_arr_push(vm, buffer, v)) return false;
            filled++;
        } else {
            if (!xjs_arr_set(vm, buffer, start, v)) return false;
            if (++start == size) start = 0;
            xjs_arr_set(vm, state, I_COUNT, xjs_f64(start));
        }
    } while (filled < size);
    if (op == IT_CHUNKS) *out = buffer;
    else {
        *out = xjs_new_array(vm);
        for (uint32_t i = 0; i < filled; i++) {
            if (!xjs_arr_push(vm, *out, xjs_arr_get(vm, buffer, start))) return false;
            if (++start == size) start = 0;
        }
    }
    return true;
}

/* Concat reads each @@iterator once at construction. It opens the
   corresponding iterator only after its predecessor is exhausted. */
static XjsVal it_concat(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)self;
    XjsVal state = it_record(vm, IT_CONCAT);
    xjs_pin(vm, state);
    XjsVal pairs = xjs_new_array(vm);
    xjs_arr_set(vm, state, I_BUFFER, pairs);
    for (int i = 0; i < argc; i++) {
        if (!is_object_value(argv[i])) {
            throw_te(vm, "Expected iterable object");
            break;
        }
        XjsVal method = xjs_obj_get_val(vm, argv[i], xjs_well_known_symbol(0));
        if (xjs_has_exception(vm)) break;
        if (!is_callable(vm, method)) {
            throw_te(vm, "Invalid iterator method");
            break;
        }
        if (!xjs_arr_push(vm, pairs, argv[i]) || !xjs_arr_push(vm, pairs, method)) break;
    }
    XjsVal result = xjs_has_exception(vm) ? xjs_undefined() : it_helper(vm, state);
    xjs_unpin(vm, state);
    return result;
}

static bool it_concat_next(XjsVm *vm, XjsVal state, XjsVal *out) {
    XjsVal pairs = xjs_arr_get(vm, state, I_BUFFER);
    for (;;) {
        XjsVal source = xjs_arr_get(vm, state, I_SOURCE);
        if (xjs_is_undefined(source)) {
            uint32_t i = (uint32_t)xjs_as_f64(xjs_arr_get(vm, state, I_COUNT));
            if (i == xjs_arr_len(vm, pairs)) return false;
            source = it_open(vm, xjs_arr_get(vm, pairs, i), xjs_arr_get(vm, pairs, i + 1));
            if (xjs_has_exception(vm)) return false;
            xjs_arr_set(vm, state, I_SOURCE, source);
            xjs_arr_set(vm, state, I_NEXT, xjs_obj_get(vm, source, "next"));
            if (xjs_has_exception(vm)) return false;
            xjs_arr_set(vm, state, I_COUNT, xjs_f64(i + 2));
        }
        if (it_step(vm, source, xjs_arr_get(vm, state, I_NEXT), out)) return true;
        if (xjs_has_exception(vm)) return false;
        xjs_arr_set(vm, state, I_SOURCE, xjs_undefined());
    }
}

/* A single flat list keeps the iterator, its cached next method, the
   optional key and its padding value rooted. Completed inputs are removed
   before closing others, including when IteratorStepValue failed. */
enum { ZIP_SOURCE, ZIP_NEXT, ZIP_KEY, ZIP_PAD, ZIP_WIDTH };
enum { ZIP_SHORTEST, ZIP_LONGEST, ZIP_STRICT };

static void it_zip_close(XjsVm *vm, XjsVal list) {
    for (uint32_t i = xjs_arr_len(vm, list); i; i -= ZIP_WIDTH) {
        uint32_t at = i - ZIP_WIDTH;
        it_close(vm, xjs_arr_get(vm, list, at + ZIP_SOURCE));
        xjs_arr_set(vm, list, at + ZIP_SOURCE, xjs_undefined());
    }
}

static bool it_zip_add(XjsVm *vm, XjsVal list, XjsVal value, XjsVal key) {
    xjs_pin(vm, value);
    XjsVal source = it_flattenable(vm, value, false);
    xjs_unpin(vm, value);
    if (xjs_has_exception(vm)) return false;
    xjs_pin(vm, source);
    XjsVal next = xjs_obj_get(vm, source, "next");
    uint32_t at = xjs_arr_len(vm, list);
    bool ok = !xjs_has_exception(vm) && at <= UINT32_MAX - ZIP_WIDTH && xjs_arr_set_len(vm, list, at + ZIP_WIDTH);
    if (ok) {
        xjs_arr_set(vm, list, at + ZIP_SOURCE, source);
        xjs_arr_set(vm, list, at + ZIP_NEXT, next);
        xjs_arr_set(vm, list, at + ZIP_KEY, key);
    }
    xjs_unpin(vm, source);
    return ok;
}

static void it_zip_inputs(XjsVm *vm, XjsVal list, XjsVal inputs, bool padding) {
    XjsVal method = xjs_obj_get_val(vm, inputs, xjs_well_known_symbol(0));
    if (xjs_has_exception(vm)) return;
    XjsVal outer = it_open(vm, inputs, method);
    if (xjs_has_exception(vm)) return;
    xjs_pin(vm, outer);
    XjsVal next = xjs_obj_get(vm, outer, "next");
    xjs_pin(vm, next);
    if (!xjs_has_exception(vm)) {
        XjsVal value;
        if (padding) {
            uint32_t i = 0;
            while (i < xjs_arr_len(vm, list) && it_step(vm, outer, next, &value)) {
                xjs_arr_set(vm, list, i + ZIP_PAD, value);
                i += ZIP_WIDTH;
            }
            if (i == xjs_arr_len(vm, list)) it_close(vm, outer);
        } else {
            while (it_step(vm, outer, next, &value)) {
                if (!it_zip_add(vm, list, value, xjs_undefined())) {
                    it_zip_close(vm, list);
                    it_close(vm, outer);
                    break;
                }
            }
        }
    }
    xjs_unpin(vm, next);
    xjs_unpin(vm, outer);
}

static void it_zip_keyed_inputs(XjsVm *vm, XjsVal list, XjsVal inputs, XjsVal padding) {
    XjsVal keys = xjs_obj_own_keys(vm, inputs, 1, 1);
    if (xjs_has_exception(vm)) return;
    xjs_pin(vm, keys);
    for (uint32_t i = 0; i < xjs_arr_len(vm, keys); i++) {
        XjsVal key = xjs_arr_get(vm, keys, i);
        uint8_t flags = 0;
        bool own = xjs_obj_get_desc(vm, inputs, key, &flags, NULL, NULL, NULL);
        if (xjs_has_exception(vm)) break;
        if (!own || !(flags & XJS_PROP_ENUMERABLE)) continue;
        XjsVal value = xjs_obj_get_val(vm, inputs, key);
        if (xjs_has_exception(vm)) break;
        if (!xjs_is_undefined(value) && !it_zip_add(vm, list, value, key)) break;
    }
    xjs_unpin(vm, keys);
    if (!xjs_has_exception(vm) && !xjs_is_undefined(padding)) {
        for (uint32_t i = 0; i < xjs_arr_len(vm, list); i += ZIP_WIDTH) {
            XjsVal value = xjs_obj_get_val(vm, padding, xjs_arr_get(vm, list, i + ZIP_KEY));
            if (xjs_has_exception(vm)) break;
            xjs_arr_set(vm, list, i + ZIP_PAD, value);
        }
    }
}

static XjsVal it_zip(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    if (!argc || !is_object_value(argv[0])) return throw_te(vm, "Expected a collection of iterables");
    int mode = ZIP_SHORTEST;
    XjsVal pad = xjs_undefined();
    if (argc > 1 && !xjs_is_undefined(argv[1])) {
        if (!is_object_value(argv[1])) return throw_te(vm, "Expected zip options");
        XjsVal m = xjs_obj_get(vm, argv[1], "mode");
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (it_string(vm, m, "longest")) mode = ZIP_LONGEST;
        else if (it_string(vm, m, "strict")) mode = ZIP_STRICT;
        else if (!xjs_is_undefined(m) && !it_string(vm, m, "shortest")) return throw_te(vm, "Invalid zip mode");
        if (mode == ZIP_LONGEST) {
            pad = xjs_obj_get(vm, argv[1], "padding");
            if (xjs_has_exception(vm)) return xjs_undefined();
            if (!xjs_is_undefined(pad) && !is_object_value(pad)) return throw_te(vm, "Invalid padding object");
        }
    }
    XjsVal state = it_record(vm, ud ? IT_ZIP_KEYED : IT_ZIP);
    xjs_pin(vm, state);
    XjsVal list = xjs_new_array(vm);
    xjs_arr_set(vm, state, I_BUFFER, list);
    xjs_arr_set(vm, state, I_LIMIT, xjs_i32(mode));
    xjs_pin(vm, pad);
    if (ud) it_zip_keyed_inputs(vm, list, argv[0], pad);
    else {
        it_zip_inputs(vm, list, argv[0], false);
        if (!xjs_has_exception(vm) && !xjs_is_undefined(pad)) it_zip_inputs(vm, list, pad, true);
    }
    xjs_unpin(vm, pad);
    XjsVal result = xjs_undefined();
    if (xjs_has_exception(vm)) it_zip_close(vm, list);
    else result = it_helper(vm, state);
    xjs_unpin(vm, state);
    return result;
}

static bool it_zip_next(XjsVm *vm, XjsVal state, bool keyed, XjsVal *out) {
    XjsVal list = xjs_arr_get(vm, state, I_BUFFER);
    int mode = xjs_as_i32(xjs_arr_get(vm, state, I_LIMIT));
    bool any = false, check_done = false;
    XjsVal row = keyed ? xjs_new_object_proto(vm, xjs_null()) : xjs_new_array(vm);
    xjs_arr_set(vm, state, I_DATA, row);
    for (uint32_t i = 0; i < xjs_arr_len(vm, list); i += ZIP_WIDTH) {
        XjsVal source = xjs_arr_get(vm, list, i + ZIP_SOURCE);
        XjsVal value = xjs_arr_get(vm, list, i + ZIP_PAD);
        if (!xjs_is_undefined(source)) {
            bool more = it_step(vm, source, xjs_arr_get(vm, list, i + ZIP_NEXT), check_done ? NULL : &value);
            if (!more) {
                xjs_arr_set(vm, list, i + ZIP_SOURCE, xjs_undefined());
                xjs_arr_set(vm, list, i + ZIP_NEXT, xjs_undefined());
                if (xjs_has_exception(vm) || mode == ZIP_SHORTEST) goto close;
                if (mode == ZIP_STRICT) {
                    if (any) goto unequal;
                    check_done = true;
                    continue;
                }
            } else {
                if (check_done) goto unequal;
                any = true;
            }
        }
        if (keyed) {
            XjsVal key = xjs_arr_get(vm, list, i + ZIP_KEY);
            if (!xjs_create_data(vm, row, key, value)) goto close;
        } else if (!xjs_arr_push(vm, row, value)) goto close;
    }
    if (any) *out = row;
    return any;
unequal:
    throw_te(vm, "Unequal iterator lengths");
close:
    it_zip_close(vm, list);
    return false;
}

static bool it_advance(XjsVm *vm, XjsVal state, int op, XjsVal *out) {
    if (op == IT_ZIP || op == IT_ZIP_KEYED) return it_zip_next(vm, state, op == IT_ZIP_KEYED, out);
    if (op == IT_CONCAT) return it_concat_next(vm, state, out);
    if (op == IT_WINDOWS || op == IT_CHUNKS) return it_batch(vm, state, op, out);
    XjsVal source = xjs_arr_get(vm, state, I_SOURCE);
    XjsVal next = xjs_arr_get(vm, state, I_NEXT);
    if (op == IT_DROP || op == IT_TAKE) {
        double left = xjs_as_f64(xjs_arr_get(vm, state, I_LIMIT));
        if (op == IT_DROP) {
            while (left-- > 0) if (!it_step(vm, source, next, NULL)) return false;
            xjs_arr_set(vm, state, I_LIMIT, xjs_i32(0));
        } else {
            if (!left) { it_close(vm, source); return false; }
            xjs_arr_set(vm, state, I_LIMIT, xjs_f64(left - 1));
        }
        return it_step(vm, source, next, out);
    }
    XjsVal callback = xjs_arr_get(vm, state, I_ARGUMENT);
    double index = xjs_as_f64(xjs_arr_get(vm, state, I_COUNT));
    for (;;) {
        XjsVal inner = xjs_arr_get(vm, state, I_INNER);
        if (!xjs_is_undefined(inner)) {
            if (it_step(vm, inner, xjs_arr_get(vm, state, I_INNER_NEXT), out)) return true;
            if (xjs_has_exception(vm)) { it_close(vm, source); return false; }
            xjs_arr_set(vm, state, I_INNER, xjs_undefined());
            xjs_arr_set(vm, state, I_INNER_NEXT, xjs_undefined());
        }
        XjsVal value;
        if (!it_step(vm, source, next, &value)) return false;
        xjs_arr_set(vm, state, I_DATA, value);
        XjsVal args[] = {value, xjs_f64(index++)};
        xjs_arr_set(vm, state, I_COUNT, xjs_f64(index));
        XjsVal mapped = it_call(vm, callback, xjs_undefined(), 2, args);
        if (xjs_has_exception(vm)) { it_close(vm, source); return false; }
        if (op == IT_MAP) { *out = mapped; return true; }
        if (op == IT_FILTER) {
            if (xjs_to_boolean(vm, mapped)) { *out = value; return true; }
            continue;
        }
        xjs_arr_set(vm, state, I_DATA, mapped);
        inner = it_flattenable(vm, mapped, false);
        if (!xjs_has_exception(vm)) {
            xjs_arr_set(vm, state, I_INNER, inner);
            xjs_arr_set(vm, state, I_INNER_NEXT, xjs_obj_get(vm, inner, "next"));
        }
        if (xjs_has_exception(vm)) { it_close(vm, source); return false; }
    }
}

static XjsVal it_resume(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    uint8_t kind;
    XjsVal state;
    if (!xjs_obj_get_special(vm, self, &kind, &state, NULL, NULL, NULL) || kind != ITER_HELPER)
        return throw_te(vm, "Invalid iterator helper");
    int status = xjs_as_i32(xjs_arr_get(vm, state, I_STATE));
    if (status == IT_RUNNING) return throw_te(vm, "Iterator helper is already executing");
    if (status == IT_DONE) return xjs_iterator_result(vm, xjs_undefined(), true);
    int op = xjs_as_i32(xjs_arr_get(vm, state, I_KIND));
    bool more = false;
    XjsVal value = xjs_undefined();
    xjs_arr_set(vm, state, I_STATE, xjs_i32(ud && status == IT_START ? IT_DONE : IT_RUNNING));
    if (ud && (op == IT_ZIP || op == IT_ZIP_KEYED)) it_zip_close(vm, xjs_arr_get(vm, state, I_BUFFER));
    else if (ud) {
        it_close(vm, xjs_arr_get(vm, state, I_INNER));
        it_close(vm, xjs_arr_get(vm, state, I_SOURCE));
    } else more = it_advance(vm, state, op, &value);
    xjs_arr_set(vm, state, I_STATE, xjs_i32(more ? IT_YIELDED : IT_DONE));
    if (!more) {
        xjs_arr_set_len(vm, state, I_STATE + 1);
        xjs_arr_set(vm, state, I_SOURCE, xjs_undefined());
        xjs_arr_set(vm, state, I_NEXT, xjs_undefined());
    } else xjs_arr_set(vm, state, I_DATA, xjs_undefined());
    return xjs_has_exception(vm) ? xjs_undefined() : xjs_iterator_result(vm, value, !more);
}

static XjsVal it_dispose(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal method = xjs_obj_get(vm, self, "return");
    if (!xjs_has_exception(vm) && !it_absent(method)) it_call(vm, method, self, 0, NULL);
    return xjs_undefined();
}

static void install_iterators(XjsVm *vm) {
    XjsVal proto = xjs_iterator_prototype(vm, XJS_ITER_BASE);
    XjsVal ctor = xjs_stdlib_ctor(vm, "Iterator", 0, fn_Iterator, NULL);
    XjsVal undef = xjs_undefined(), tag = xjs_well_known_symbol(2);
    xjs_class_set_proto(vm, ctor, proto);
    xjs_obj_set_special(vm, proto, XJS_OBJ_NORMAL, ctor, undef, undef, 0);
    for (uintptr_t i = 0; i < 2; i++) {
        XjsVal get = xjs_native_info(vm, xjs_new_native_function(vm, it_getter, (void *)i),
                                     i ? "get [Symbol.toStringTag]" : "get constructor", 0);
        XjsVal set = xjs_native_info(vm, xjs_new_native_function(vm, it_setter, (void *)i),
                                     i ? "set [Symbol.toStringTag]" : "set constructor", 1);
        xjs_obj_define_prop(vm, proto, i ? tag : mk_str(vm, "constructor"),
                            XJS_PROP_CONFIGURABLE | XJS_PROP_ACCESSOR, undef, get, set);
    }
    def_fn(vm, ctor, "zip", 1, it_zip, NULL);
    def_fn(vm, ctor, "zipKeyed", 1, it_zip, (void *)1);
    def_fn(vm, ctor, "concat", 0, it_concat, NULL);
    def_fn(vm, ctor, "from", 1, it_from, NULL);
    static const struct { const char *name; uint8_t op, length; } methods[] = {
        {"map", IT_MAP, 1}, {"filter", IT_FILTER, 1}, {"flatMap", IT_FLAT_MAP, 1},
        {"drop", IT_DROP, 1}, {"take", IT_TAKE, 1}, {"chunks", IT_CHUNKS, 1},
        {"windows", IT_WINDOWS, 1}, {"every", IT_EVERY, 1}, {"some", IT_SOME, 1},
        {"find", IT_FIND, 1}, {"reduce", IT_REDUCE, 1}, {"forEach", IT_EACH, 1},
        {"toArray", IT_ARRAY, 0}, {"join", IT_JOIN, 1}, {"includes", IT_INCLUDES, 1},
    };
    for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++)
        def_fn(vm, proto, methods[i].name, methods[i].length, it_method, (void *)(uintptr_t)methods[i].op);
    XjsVal dispose = xjs_native_info(vm, xjs_new_native_function(vm, it_dispose, NULL), "[Symbol.dispose]", 0);
    xjs_obj_define_prop(vm, proto, xjs_well_known_symbol(13), XJS_PROP_CONFIGURABLE | XJS_PROP_WRITABLE,
                        dispose, undef, undef);
    XjsVal wrap = xjs_iterator_prototype(vm, XJS_ITER_WRAP);
    def_fn(vm, wrap, "next", 0, it_wrap_method, NULL);
    def_fn(vm, wrap, "return", 0, it_wrap_method, (void *)1);
    XjsVal helper = xjs_iterator_prototype(vm, XJS_ITER_HELPER);
    def_fn(vm, helper, "next", 0, it_resume, NULL);
    def_fn(vm, helper, "return", 0, it_resume, (void *)1);
    xjs_obj_define_prop(vm, helper, tag, XJS_PROP_CONFIGURABLE, mk_str(vm, "Iterator Helper"), undef, undef);
    /* Use an async function so a throwing return getter also rejects. */
    static const char async_dispose[] =
        "(function(apply){'use strict';return async function dispose(){"
        "const fn=this.return;if(fn!==undefined && fn!==null)await apply(fn,this,[]);"
        "};})(Reflect.apply)";
    XjsVal async_fn;
    if (xjs_eval(vm, async_dispose, sizeof async_dispose - 1, &async_fn) == XJS_OK) {
        def_val(vm, async_fn, "name", mk_str(vm, "[Symbol.asyncDispose]"), XJS_PROP_CONFIGURABLE);
        xjs_obj_define_prop(vm, xjs_iterator_prototype(vm, XJS_ASYNC_BASE), xjs_well_known_symbol(14),
                            XJS_PROP_CONFIGURABLE | XJS_PROP_WRITABLE, async_fn, undef, undef);
    }
    xjs_set_builtin_global(vm, "Iterator", ctor);
}
