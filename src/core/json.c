/*
 * XJS Engine
 * src/core/json.c    2026-12-30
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

static JsVal json_reader_value(JsonParser *self, int32_t depth);

XJS_LOCAL void json_init(JsonWriter *self, XjsMem *m, uint32_t init_cap) {
    self->mem = m;
    self->cap = init_cap < 64 ? 64 : init_cap;
    {
        void *p = mem_alloc(self->mem, (size_t)self->cap);
        if (p) {
            self->buf = (uint8_t *)p;
        } else {
            self->buf = NULL;
            self->cap = 0;
        }
    }
    self->len = 0;
}

// Reserve the trailing zero with every write. Large serialized strings
// keep this buffer after adoption, so bound their unused capacity.
XJS_LOCAL bool json_ensure(JsonWriter *self, uint64_t extra) {
    if (self->mem->oom || self->buf == NULL) {
        return false;
    }
    uint64_t need = (uint64_t)self->len + extra + 1;
    if (need <= (uint64_t)self->cap) {
        return true;
    }
    if (need > 0xFFFFFFFFull) {
        self->mem->oom = true;
        return false;
    }
    uint64_t next = (uint64_t)self->cap;
    while (next < need) {
        next += next < 65536 ? next : next / 4;
    }
    uint32_t ncap = (uint32_t)(next > 0xFFFFFFFFull ? need : next);
    {
        void *np = mem_realloc_sized(self->mem, self->buf, (size_t)self->cap, (size_t)ncap);
        if (np) {
            self->buf = (uint8_t *)np;
            self->cap = ncap;
            return true;
        }
    }
    return false;
}

XJS_LOCAL void json_push_byte(JsonWriter *self, uint8_t c) {
    if (!json_ensure(self, 1)) {
        return;
    }
    self->buf[self->len] = c;
    self->len += 1;
}

XJS_LOCAL void json_push_bytes(JsonWriter *self, const uint8_t *p, uint32_t n) {
    if (n == 0 || !json_ensure(self, (uint64_t)n)) {
        return;
    }
    memcpy(&self->buf[self->len], p, (size_t)n);
    self->len += n;
}

static void json_push_cstr(JsonWriter *self, StrView s) {
    json_push_bytes(self, s.ptr, (uint32_t)s.len);
}

static void json_push_i32(JsonWriter *self, int32_t n) {
    if (!json_ensure(self, 16)) {
        return;
    }
    if (n == 0) {
        self->buf[self->len] = (uint8_t)'0';
        self->len += 1;
        return;
    }
    int64_t v = (int64_t)n;
    if (v < 0) {
        self->buf[self->len] = (uint8_t)'-';
        self->len += 1;
        v = -v;
    }
    uint8_t tmp[16] = {0};
    uint32_t k = 0;
    while (v > 0) {
        tmp[checked_index(k, 16)] = (uint8_t)((int64_t)(uint8_t)'0' + v % 10);
        v /= 10;
        k += 1;
    }
    while (k > 0) {
        k -= 1;
        self->buf[self->len] = tmp[checked_index(k, 16)];
        self->len += 1;
    }
}

// JSON always needs four hex digits. RegExp.escape uses two for Latin-1.
XJS_LOCAL void json_push_hex_escape(JsonWriter *out, uint16_t unit, bool short_form) {
    static const uint8_t hex[] = "0123456789abcdef";
    uint8_t bytes[6] = {'\\', short_form ? 'x' : 'u'};
    unsigned len = short_form ? 4 : 6;
    for (unsigned i = len; i > 2; unit >>= 4) bytes[--i] = hex[unit & 15];
    json_push_bytes(out, bytes, len);
}

XJS_LOCAL void json_push_escaped_str(JsonWriter *self, const uint8_t *p, uint32_t n) {
    if (!json_ensure(self, (uint64_t)n + 2)) {
        return;
    }
    self->buf[self->len] = (uint8_t)'"';
    self->len += 1;
    // Fast scan: copy runs of clean ASCII bytes directly
    uint32_t start = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = p[i];
        bool surrogate = c == 0xEDu && n - i >= 3 && (p[i + 1] & 0xE0u) == 0xA0u;
        if (c == (uint8_t)'"' || c == (uint8_t)'\\' || c < 32 || surrogate) {
            if (i > start) {
                json_push_bytes(self, &p[start], i - start);
            }
            if (c == (uint8_t)'"') {
                json_push_cstr(self, STR("\\\""));
            } else if (c == (uint8_t)'\\') {
                json_push_cstr(self, STR("\\\\"));
            } else if (c == (uint8_t)'\n') {
                json_push_cstr(self, STR("\\n"));
            } else if (c == (uint8_t)'\r') {
                json_push_cstr(self, STR("\\r"));
            } else if (c == (uint8_t)'\t') {
                json_push_cstr(self, STR("\\t"));
            } else if (c == 8) {
                json_push_cstr(self, STR("\\b"));
            } else if (c == 12) {
                json_push_cstr(self, STR("\\f"));
            } else {
                uint32_t unit = (uint32_t)c;
                if (surrogate) {
                    unit = (0xD000u | (p[i + 1] & 63u) << 6) | (p[i + 2] & 63u);
                    i += 2;
                }
                json_push_hex_escape(self, (uint16_t)unit, false);
            }
            start = i + 1;
        }
    }
    if (start == 0) {
        // The initial reservation includes both quotes for a clean span.
        if (n != 0) {
            memcpy(&self->buf[self->len], p, (size_t)n);
        }
        self->len += n;
        self->buf[self->len] = (uint8_t)'"';
        self->len += 1;
        return;
    }
    if (n > start) {
        json_push_bytes(self, &p[start], n - start);
    }
    json_push_byte(self, (uint8_t)'"');
}

XJS_LOCAL void json_indent(JsonWriter *self, uint32_t depth) {
    if (self->gap_size == 0) {
        return;
    }
    json_push_byte(self, 10);
    for (uint32_t i = 0; i < depth; i++) {
        json_push_bytes(self, &self->gap[0], self->gap_size);
    }
}

XJS_LOCAL void json_write_scalar(JsonWriter *self, IsolateHeap *h, const SharedModule *m, JsVal v) {
    if (val_is_i32(v)) {
        json_push_i32(self, val_as_i32(v));
        return;
    }
    if (val_is_f64(v)) {
        double d = val_raw_f64(v);
        if ((v & 0x7FF0000000000000ull) == 0x7FF0000000000000ull) {
            json_push_cstr(self, STR("null"));
            return;
        }
        char nb[32] = {0};
        uint32_t n = js_number_text(nb, d);
        json_push_bytes(self, (const uint8_t *)nb, n);
        return;
    }
    if (v == JS_TRUE) {
        json_push_cstr(self, STR("true"));
        return;
    }
    if (v == JS_FALSE) {
        json_push_cstr(self, STR("false"));
        return;
    }
    if (v == JS_NULL || v == JS_UNDEFINED) {
        json_push_cstr(self, STR("null"));
        return;
    }
    if (val_is_str(v)) {
        uint32_t raw = val_as_u32(v);
        if ((raw & STR_SHARED_BIT) != 0) {
            uint32_t aid = raw & ~STR_SHARED_BIT;
            json_push_escaped_str(self, module_atom_ptr((SharedModule *)m, aid),
                                  module_atom_len((SharedModule *)m, aid));
        } else {
            LocalStr *ls = &h->strs[raw];
            json_push_escaped_str(self, (const uint8_t *)ls->data, ls->len);
        }
        return;
    }
    json_push_cstr(self, STR("null"));
}

XJS_LOCAL JsVal json_finish(JsonWriter *self, IsolateHeap *h) {
    if (self->buf == NULL || h->mem.oom) {
        return JS_UNDEFINED;
    }
    self->buf[self->len] = 0;
    uint32_t sid = heap_adopt_local_str(h, self->buf, self->len, self->cap);
    self->buf = NULL;
    return h->mem.oom ? JS_UNDEFINED : val_local_str(sid);
}

XJS_LOCAL void json_release(JsonWriter *self) {
    own_keys_release(&self->filter, self->mem);
    if (self->buf != NULL) {
        mem_free_sized(self->mem, self->buf, (size_t)self->cap);
    }
}

static JsVal json_reader_short_string(JsonParser *self, const uint8_t *bytes, uint32_t len) {
    IsolateHeap *h = self->heap;
    uint32_t index = fnv1a_32(bytes, len) & 127u;
    uint32_t prev = self->short_strings[checked_index(index, 128)];
    if (prev != 0) {
        LocalStr *s = &h->strs[prev - 1];
        if (s->len == len && memcmp(s->data, bytes, (size_t)len) == 0) {
            return val_local_str(prev - 1);
        }
    }
    uint32_t id = heap_new_local_str(h, bytes, len);
    if (h->mem.oom) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    self->short_strings[checked_index(index, 128)] = id + 1;
    return val_local_str(id);
}

static void json_reader_skip_ws(JsonParser *self) {
    while (self->pos < self->len) {
        uint8_t c = self->src[self->pos];
        if (c == (uint8_t)' ' || c == (uint8_t)'\t' || c == (uint8_t)'\n' || c == (uint8_t)'\r') {
            self->pos += 1;
        } else {
            break;
        }
    }
}

static bool json_reader_str_raw(JsonParser *self, uint8_t **out_buf, uint32_t *out_len, uint32_t *out_cap,
                                bool *out_owned) {
    if (self->pos >= self->len || self->src[self->pos] != (uint8_t)'"') {
        self->has_error = true;
        return false;
    }
    self->pos += 1;
    uint32_t start = self->pos;
    bool has_esc = false;
    while (self->pos < self->len) {
        uint8_t c = self->src[self->pos];
        if (c == (uint8_t)'"') {
            uint32_t raw_len = self->pos - start;
            self->pos += 1;
            if (!has_esc) {
                *out_buf = (uint8_t *)&self->src[start];
                *out_len = raw_len;
                *out_cap = 0;
                *out_owned = false;
                return true;
            }
            IsolateHeap *h = self->heap;
            uint32_t cap = raw_len + 1;
            void *dp = mem_alloc(&h->mem, (size_t)cap);
            if (dp == NULL) {
                self->has_error = true;
                return false;
            }
            uint8_t *dst = (uint8_t *)dp;
            uint32_t di = 0;
            uint32_t si = start;
            uint32_t end = start + raw_len;
            while (si < end) {
                uint8_t ch = self->src[si];
                if (ch == (uint8_t)'\\' && si + 1 < end) {
                    si += 1;
                    uint8_t e = self->src[si];
                    if (e == (uint8_t)'"') {
                        dst[di] = (uint8_t)'"';
                    } else if (e == (uint8_t)'\\') {
                        dst[di] = (uint8_t)'\\';
                    } else if (e == (uint8_t)'/') {
                        dst[di] = (uint8_t)'/';
                    } else if (e == (uint8_t)'n') {
                        dst[di] = (uint8_t)'\n';
                    } else if (e == (uint8_t)'r') {
                        dst[di] = (uint8_t)'\r';
                    } else if (e == (uint8_t)'t') {
                        dst[di] = (uint8_t)'\t';
                    } else if (e == (uint8_t)'b') {
                        dst[di] = 8;
                    } else if (e == (uint8_t)'f') {
                        dst[di] = 12;
                    } else {
                        bool valid = e == (uint8_t)'u' && end - si >= 5;
                        uint32_t cp = 0;
                        for (uint32_t j = 1; valid && j <= 4; j++) {
                            uint32_t digit = (uint32_t)self->src[si + j];
                            cp <<= 4;
                            if (digit >= 48 && digit <= 57) {
                                cp += digit - 48;
                            } else if (digit >= 65 && digit <= 70) {
                                cp += digit - 55;
                            } else if (digit >= 97 && digit <= 102) {
                                cp += digit - 87;
                            } else {
                                valid = false;
                            }
                        }
                        if (!valid) {
                            mem_free_sized(&h->mem, dst, (size_t)cap);
                            self->has_error = true;
                            return false;
                        }
                        utf8_append(dst, &di, cp);
                        si += 5;
                        continue;
                    }
                    di += 1;
                    si += 1;
                } else {
                    dst[di] = ch;
                    di += 1;
                    si += 1;
                }
            }
            dst[di] = 0;
            *out_buf = dst;
            *out_len = di;
            *out_cap = cap;
            *out_owned = true;
            return true;
        }
        if (c < 32) {
            self->has_error = true;
            return false;
        }
        if (c == (uint8_t)'\\') {
            if (self->len - self->pos < 2) {
                self->has_error = true;
                return false;
            }
            has_esc = true;
            self->pos += 2;
        } else {
            self->pos += 1;
        }
    }
    self->has_error = true;
    return false;
}

static JsVal json_reader_number(JsonParser *self) {
    uint32_t start = self->pos;
    bool neg = false;
    if (self->pos < self->len && self->src[self->pos] == (uint8_t)'-') {
        neg = true;
        self->pos += 1;
    }
    int64_t iv = 0;
    uint32_t digits = 0;
    while (self->pos < self->len && self->src[self->pos] >= (uint8_t)'0' &&
           self->src[self->pos] <= (uint8_t)'9') {
        if (digits < 15) {
            iv = iv * 10 + (int64_t)(self->src[self->pos] - (uint8_t)'0');
        }
        digits += 1;
        self->pos += 1;
    }
    if (digits == 0 || (digits > 1 && self->src[self->pos - digits] == 48)) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    bool is_float = digits >= 15;
    if (self->pos < self->len && self->src[self->pos] == (uint8_t)'.') {
        is_float = true;
        self->pos += 1;
        if (self->pos >= self->len || self->src[self->pos] < 48 || self->src[self->pos] > 57) {
            self->has_error = true;
            return JS_UNDEFINED;
        }
        while (self->pos < self->len && self->src[self->pos] >= (uint8_t)'0' &&
               self->src[self->pos] <= (uint8_t)'9') {
            self->pos += 1;
        }
    }
    if (self->pos < self->len &&
        (self->src[self->pos] == (uint8_t)'e' || self->src[self->pos] == (uint8_t)'E')) {
        is_float = true;
        self->pos += 1;
        if (self->pos < self->len &&
            (self->src[self->pos] == (uint8_t)'+' || self->src[self->pos] == (uint8_t)'-')) {
            self->pos += 1;
        }
        if (self->pos >= self->len || self->src[self->pos] < 48 || self->src[self->pos] > 57) {
            self->has_error = true;
            return JS_UNDEFINED;
        }
        while (self->pos < self->len && self->src[self->pos] >= (uint8_t)'0' &&
               self->src[self->pos] <= (uint8_t)'9') {
            self->pos += 1;
        }
    }
    if (!is_float) {
        if (neg && iv == 0) {
            return val_f64(-0.0);
        }
        if (neg) {
            iv = -iv;
        }
        if (iv >= -2147483648 && iv <= 2147483647) {
            return val_i32((int32_t)iv);
        }
        return val_f64((double)iv);
    }
    uint32_t nlen = self->pos - start;
    char nb[64] = {0};
    if (nlen >= 64) {
        IsolateHeap *h = self->heap;
        size_t size = (size_t)nlen + 1;
        {
            void *raw = mem_alloc(&h->mem, size);
            if (raw) {
                char *s = (char *)raw;
                memcpy(s, &self->src[start], (size_t)nlen);
                s[nlen] = '\0';
                double number = strtod(s, NULL);
                mem_free_sized(&h->mem, raw, size);
                return val_f64(number);
            }
        }
        self->has_error = true;
        return JS_UNDEFINED;
    }
    memcpy(nb, &self->src[start], (size_t)nlen);
    return val_f64(strtod(nb, NULL));
}

// The reviver may mutate later siblings and collect discarded values.
// Use a traced array of pre-order records so source spans survive both.
// Each entry is (key, original value, start, end, next sibling).
static JsVal json_reader_val(JsonParser *self, int32_t depth, uint32_t key) {
    if (self->trace == FREE_NONE) {
        return json_reader_value(self, depth);
    }
    IsolateHeap *h = self->heap;
    json_reader_skip_ws(self);
    uint32_t pos = h->arrs[self->trace].len;
    heap_arr_push(h, self->trace, val_i32((int32_t)key));
    heap_arr_push(h, self->trace, JS_UNDEFINED);
    heap_arr_push(h, self->trace, val_i32((int32_t)self->pos));
    heap_arr_push(h, self->trace, JS_UNDEFINED);
    heap_arr_push(h, self->trace, JS_UNDEFINED);
    if (h->mem.oom) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    JsVal parsed = json_reader_value(self, depth);
    if (self->has_error || h->mem.oom) {
        return JS_UNDEFINED;
    }
    JsArray *a = &h->arrs[self->trace];
    a->data[pos + 1] = parsed;
    a->data[pos + 3] = val_i32((int32_t)self->pos);
    a->data[pos + 4] = val_i32((int32_t)a->len);
    return parsed;
}

static JsVal json_reader_value(JsonParser *self, int32_t depth) {
    if (depth > 64 || self->has_error) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    json_reader_skip_ws(self);
    if (self->pos >= self->len) {
        self->has_error = true;
        return JS_UNDEFINED;
    }
    uint8_t c = self->src[self->pos];
    IsolateHeap *h = self->heap;
    const SharedModule *m = self->mod;
    if (c == (uint8_t)'"') {
        uint8_t *p = NULL;
        uint32_t sl = 0;
        uint32_t scap = 0;
        bool owned = false;
        if (!json_reader_str_raw(self, &p, &sl, &scap, &owned)) {
            return JS_UNDEFINED;
        }
        if (owned) {
            return val_local_str(heap_adopt_local_str(h, p, sl, scap));
        }
        if (sl <= 32) {
            return json_reader_short_string(self, (const uint8_t *)p, sl);
        }
        return val_local_str(heap_new_local_str(h, (const uint8_t *)p, sl));
    }
    if (c == (uint8_t)'{') {
        self->pos += 1;
        uint32_t oid = heap_new_object(h);
        uint32_t first = self->trace != FREE_NONE ? h->arrs[self->trace].len : 0;
        if (h->mem.oom) {
            self->has_error = true;
            return JS_UNDEFINED;
        }
        json_reader_skip_ws(self);
        if (self->pos < self->len && self->src[self->pos] == (uint8_t)'}') {
            self->pos += 1;
            return val_obj(oid);
        }
        while (!self->has_error && self->pos < self->len) {
            json_reader_skip_ws(self);
            uint8_t *kp = NULL;
            uint32_t klen = 0;
            uint32_t kcap = 0;
            bool owned = false;
            if (!json_reader_str_raw(self, &kp, &klen, &kcap, &owned)) {
                return JS_UNDEFINED;
            }
            // A C host can compile another script later. It must resolve
            // these keys through the same atom table as the next compiler.
            uint32_t atom = 0;
            {
                SharedModule *mm = self->mut_mod;
                if (mm) {
                    atom = module_intern_atom(mm, (const uint8_t *)kp, klen);
                } else {
                    atom = heap_find_or_intern_atom(h, m, (const uint8_t *)kp, klen);
                }
            }
            if (owned) {
                mem_free_sized(&h->mem, kp, (size_t)kcap);
            }
            json_reader_skip_ws(self);
            if (self->pos >= self->len || self->src[self->pos] != (uint8_t)':') {
                self->has_error = true;
                return JS_UNDEFINED;
            }
            self->pos += 1;
            if (self->trace != FREE_NONE && heap_obj_has_own_prop(h, oid, atom)) {
                // The last occurrence wins, even for equal values with
                // differently spelled source (e.g. 1 and 1.0).
                JsArray *a = &h->arrs[self->trace];
                for (uint32_t i = first; i < a->len; i = val_as_u32(a->data[i + 4])) {
                    if (a->data[i] == val_i32((int32_t)atom)) {
                        a->data[i] = JS_UNDEFINED;
                        break;
                    }
                }
            }
            JsVal val = json_reader_val(self, depth + 1, atom);
            if (self->has_error || h->mem.oom) {
                return JS_UNDEFINED;
            }
            heap_obj_set_prop_direct(h, oid, atom, val);
            if (h->mem.oom) {
                return JS_UNDEFINED;
            }
            json_reader_skip_ws(self);
            if (self->pos < self->len && self->src[self->pos] == (uint8_t)',') {
                self->pos += 1;
                continue;
            }
            if (self->pos < self->len && self->src[self->pos] == (uint8_t)'}') {
                self->pos += 1;
                return val_obj(oid);
            }
            self->has_error = true;
            return JS_UNDEFINED;
        }
        self->has_error = true;
        return JS_UNDEFINED;
    }
    if (c == (uint8_t)'[') {
        self->pos += 1;
        uint32_t aid = heap_new_array(h, 4);
        if (h->mem.oom) {
            return JS_UNDEFINED;
        }
        json_reader_skip_ws(self);
        if (self->pos < self->len && self->src[self->pos] == (uint8_t)']') {
            self->pos += 1;
            return val_arr(aid);
        }
        while (!self->has_error && self->pos < self->len) {
            JsVal ev = json_reader_val(self, depth + 1, h->arrs[aid].len);
            if (self->has_error || h->mem.oom) {
                return JS_UNDEFINED;
            }
            heap_arr_push(h, aid, ev);
            if (h->mem.oom) {
                return JS_UNDEFINED;
            }
            json_reader_skip_ws(self);
            if (self->pos < self->len && self->src[self->pos] == (uint8_t)',') {
                self->pos += 1;
                continue;
            }
            if (self->pos < self->len && self->src[self->pos] == (uint8_t)']') {
                self->pos += 1;
                return val_arr(aid);
            }
            self->has_error = true;
            return JS_UNDEFINED;
        }
        self->has_error = true;
        return JS_UNDEFINED;
    }
    if (c == (uint8_t)'t' && self->pos + 4 <= self->len && memcmp(&self->src[self->pos], "true", 4) == 0) {
        self->pos += 4;
        return JS_TRUE;
    }
    if (c == (uint8_t)'f' && self->pos + 5 <= self->len && memcmp(&self->src[self->pos], "false", 5) == 0) {
        self->pos += 5;
        return JS_FALSE;
    }
    if (c == (uint8_t)'n' && self->pos + 4 <= self->len && memcmp(&self->src[self->pos], "null", 4) == 0) {
        self->pos += 4;
        return JS_NULL;
    }
    if (c == (uint8_t)'-' || (c >= (uint8_t)'0' && c <= (uint8_t)'9')) {
        return json_reader_number(self);
    }
    self->has_error = true;
    return JS_UNDEFINED;
}

XJS_LOCAL JsVal xjs_json_parse(IsolateHeap *h, const SharedModule *m, SharedModule *mm, const uint8_t *src,
                               uint32_t len, uint32_t trace) {
    JsonParser p = {.trace = FREE_NONE};
    p.src = src;
    p.len = len;
    p.pos = 0;
    p.heap = h;
    p.mod = m;
    p.mut_mod = mm;
    p.trace = trace;
    p.has_error = false;
    JsVal result = json_reader_val(&p, 0, 0);
    json_reader_skip_ws(&p);
    if (p.has_error || p.pos != len) {
        return JS_EXCEPTION_V;
    }
    return result;
}
