/*
 * XJS Engine
 * src/core/regexp.c    2026-12-30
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

XJS_LOCAL void *regex_resize(void *opaque, void *ptr, size_t old_size, size_t new_size) {
    XjsMem *mem = (XjsMem *)opaque;
    return mem_realloc_sized(mem, ptr, old_size, new_size);
}

XJS_LOCAL bool regex_input_init(RegexInput *self, XjsMem *mem, void *code, const uint8_t *p, uint32_t n,
                                bool stable_copy) {
    self->bytes = p;
    self->len = utf16_length(p, n);
    if (self->len >= 0x40000000u) {
        mem->oom = true;
        return false;
    }
    if (self->len != n || stable_copy) {
        self->wide = 1;
        self->wide_buf = mem_alloc(mem, ((size_t)self->len + 1) * 2);
        if (self->wide_buf == NULL) {
            return false;
        }
        uint16_t *data = (uint16_t *)self->wide_buf;
        Utf16Cursor cursor = {0};
        utf16_init(&cursor, p, n);
        for (uint32_t i = 0; i < self->len; i++) {
            data[i] = (uint16_t)utf16_next(&cursor);
        }
        data[self->len] = 0;
        self->bytes = (const uint8_t *)data;
    }
    if (code == NULL) {
        return true;
    }
    self->cap_bytes = xjs_rx_bytes(code);
    if (self->cap_bytes <= sizeof(self->inline_caps)) {
        self->caps = &self->inline_caps[0];
        return true;
    }
    self->caps = mem_alloc(mem, self->cap_bytes);
    return self->caps != NULL;
}

XJS_LOCAL void regex_input_release(RegexInput *self, XjsMem *mem) {
    if (self->caps != NULL && self->caps != (void *)&self->inline_caps[0]) {
        mem_free_sized(mem, self->caps, self->cap_bytes);
    }
    if (self->wide_buf != NULL) {
        mem_free_sized(mem, self->wide_buf, ((size_t)self->len + 1) * 2);
    }
}

XJS_LOCAL int32_t regex_input_run(RegexInput *self, void *code, uint32_t start) {
    if (start > self->len) {
        return 0;
    }
    return xjs_rx_run(code, self->caps, self->bytes, start, self->len, self->wide);
}

XJS_LOCAL uint32_t regex_input_offset(RegexInput *self, uint32_t slot) {
    return xjs_rx_offset(self->caps, self->bytes, slot, self->wide);
}

static uint32_t regex_input_unit(RegexInput *self, uint32_t at) {
    if (at >= self->len) {
        return UTF_END;
    }
    if (self->wide != 0) {
        return (uint32_t)((const uint16_t *)self->wide_buf)[at];
    }
    return (uint32_t)self->bytes[at];
}

// AdvanceStringIndex must also step past the final empty match.
XJS_LOCAL uint32_t regex_input_advance(RegexInput *self, uint32_t at, bool unicode) {
    if (unicode && at + 1 < self->len) {
        uint32_t a = regex_input_unit(self, at);
        uint32_t b = regex_input_unit(self, at + 1);
        if (a >= 0xD800u && a <= 0xDBFFu && b >= 0xDC00u && b <= 0xDFFFu) {
            return at + 2;
        }
    }
    return at + 1;
}

XJS_LOCAL uint32_t regex_input_find(RegexInput *self, RegexInput *key, uint32_t start) {
    uint32_t width = key->len;
    if (start > self->len || width > self->len - start) {
        return UTF_END;
    }
    if (width == 0) {
        return start;
    }
    uint32_t first = regex_input_unit(key, 0);
    for (uint32_t pos = start; pos <= self->len - width; pos++) {
        if (regex_input_unit(self, pos) != first) {
            continue;
        }
        uint32_t i = 1;
        while (i < width && regex_input_unit(self, pos + i) == regex_input_unit(key, i)) {
            i += 1;
        }
        if (i == width) {
            return pos;
        }
    }
    return UTF_END;
}

XJS_LOCAL void regex_input_append(RegexInput *self, JsonWriter *out, uint32_t start, uint32_t end) {
    if (end <= start || end > self->len) {
        return;
    }
    if (self->wide == 0) {
        json_push_bytes(out, &self->bytes[start], end - start);
        return;
    }
    const uint16_t *data = (const uint16_t *)self->wide_buf;
    if (!json_ensure(out, (uint64_t)(end - start) * 3)) {
        return;
    }
    for (uint32_t i = start; i < end; i++) {
        utf8_append(out->buf, &out->len, (uint32_t)data[i]);
    }
}

// Process the replacement template directly from match spans, without
// allocating a JS array for each string replacement.
XJS_LOCAL void regex_input_substitute(RegexInput *self, JsonWriter *out, void *code, uint32_t start,
                                      uint32_t end, const uint8_t *tpl, uint32_t n) {
    uint32_t count = code == NULL ? 1 : xjs_rx_count(code);
    uint32_t i = 0;
    while (i < n) {
        uint8_t c = tpl[i];
        i += 1;
        if (c != 36 || i >= n) {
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
            regex_input_append(self, out, start, end);
            i += 1;
            continue;
        }
        if (next == 96) {
            regex_input_append(self, out, 0, start);
            i += 1;
            continue;
        }
        if (next == 39) {
            regex_input_append(self, out, end, self->len);
            i += 1;
            continue;
        }
        uint32_t group = 0;
        if (next >= 48 && next <= 57) {
            uint32_t digits = 1;
            group = (uint32_t)(next - 48);
            if (i + 1 < n && tpl[i + 1] >= 48 && tpl[i + 1] <= 57) {
                uint32_t two = group * 10 + (uint32_t)tpl[i + 1] - 48;
                if (two != 0 && two < count) {
                    group = two;
                    digits = 2;
                }
            }
            if (group == 0 || group >= count) {
                json_push_byte(out, 36);
                continue;
            }
            i += digits;
        } else if (next == 60 && code != NULL) {
            const char *name = xjs_rx_name(code, NULL);
            uint32_t stop = i + 1;
            while (stop < n && tpl[stop] != 62) {
                stop += 1;
            }
            if (name == NULL || stop == n) {
                json_push_byte(out, 36);
                continue;
            }
            for (uint32_t j = 1; j < count; j++) {
                size_t len = strlen(name);
                if (len > 0 && len == (size_t)(stop - i - 1) && memcmp(name, &tpl[i + 1], len) == 0 &&
                    regex_input_offset(self, j * 2) != UTF_END) {
                    group = j;
                    break;
                }
                if (j + 1 < count) {
                    name = xjs_rx_name(code, name);
                }
            }
            i = stop + 1;
            if (group == 0) {
                continue;
            }
        } else {
            json_push_byte(out, 36);
            continue;
        }
        regex_input_append(self, out, regex_input_offset(self, group * 2),
                           regex_input_offset(self, group * 2 + 1));
    }
}

XJS_LOCAL JsVal regex_input_slice(RegexInput *self, IsolateHeap *heap, uint32_t start, uint32_t end) {
    if (self->wide == 0) {
        return val_local_str(heap_new_local_str(heap, &self->bytes[start], end - start));
    }
    const uint16_t *data = (const uint16_t *)self->wide_buf;
    uint32_t cap = (end - start) * 3 + 1;
    {
        void *raw = mem_alloc(&heap->mem, (size_t)cap);
        if (raw) {
            uint8_t *buf = raw;
            uint32_t len = 0;
            for (uint32_t i = start; i < end; i++) {
                utf8_append(buf, &len, (uint32_t)data[i]);
            }
            buf[len] = 0;
            return val_local_str(heap_adopt_local_str(heap, buf, len, cap));
        }
    }
    return JS_UNDEFINED;
}

XJS_LOCAL void regex_history_update(RegexHistory *self, JsVal text, RegexInput *match, void *code,
                                    bool derived) {
    if (derived) {
        self->input = JS_NULL;
        self->subject = JS_NULL;
        return;
    }
    self->input = text;
    self->subject = text;
    uint32_t count = xjs_rx_count(code);
    for (uint32_t i = 0; i < 11; i++) {
        uint32_t k = (i == 10 && count > 1) ? count - 1 : i;
        self->start[checked_index(i, 11)] = k < count ? regex_input_offset(match, 2 * k) : UTF_END;
        self->end[checked_index(i, 11)] = k < count ? regex_input_offset(match, 2 * k + 1) : UTF_END;
    }
}

// Escape a literal fragment, including the first alphanumeric when it
// could become part of a preceding decimal or hexadecimal escape.
XJS_LOCAL JsVal regex_escape(IsolateHeap *heap, const uint8_t *text, uint32_t length) {
    JsonWriter out = {.replacer = JS_UNDEFINED};
    json_init(&out, &heap->mem, 64);
    uint32_t i = 0;
    while (i < length && !heap->mem.oom) {
        uint32_t start = i;
        uint32_t cp = utf8_next(text, length, &i);
        bool initial =
            start == 0 && ((cp >= 48 && cp <= 57) || (cp >= 65 && cp <= 90) || (cp >= 97 && cp <= 122));
        if (cp < 128 && memchr((const void *)"^$\\.*+?()[]{}|/", (int32_t)cp, 15) != NULL) {
            json_push_byte(&out, 92);
            json_push_byte(&out, (uint8_t)cp);
        } else if (cp >= 9 && cp <= 13) {
            json_push_byte(&out, 92);
            json_push_byte(&out, STR("tnvfr").ptr[cp - 9]);
        } else if (initial || js_whitespace(cp) || (cp >= 0xD800 && cp <= 0xDFFF) ||
                   (cp < 128 && memchr((const void *)",-=<>#&!%:;@~'`\"", (int32_t)cp, 16) != NULL)) {
            json_push_hex_escape(&out, (uint16_t)cp, cp < 256);
        } else {
            json_push_bytes(&out, &text[start], i - start);
        }
    }
    uint64_t result = json_finish(&out, heap);
    json_release(&out);
    return result;
}

static bool regex_source_break(const uint8_t *p, uint32_t len, uint32_t i) {
    return p[i] == 10 || p[i] == 13 ||
           (i + 2 < len && p[i] == 0xE2u && p[i + 1] == 0x80u && (p[i + 2] == 0xA8u || p[i + 2] == 0xA9u));
}

// The original pattern stays intact for matching. Escape only its public
// source representation so new RegExp("a/b").toString() is a valid literal.
XJS_LOCAL JsVal regex_source(IsolateHeap *heap, JsVal raw, const uint8_t *p, uint32_t len) {
    if (len == 0) {
        return val_local_str(heap_new_local_str(heap, STR("(?:)").ptr, 4));
    }
    uint32_t extra = 0;
    bool in_set = false;
    for (uint32_t i = 0; i < len; i++) {
        if (p[i] == 92) {
            if (i + 1 < len && !regex_source_break(p, len, i + 1)) {
                i += 1;
            }
            continue;
        }
        if (p[i] == 91) {
            in_set = true;
        }
        if (p[i] == 93) {
            in_set = false;
        }
        if ((p[i] == 47 && !in_set) || p[i] == 10 || p[i] == 13) {
            extra += 1;
        }
        if (i + 2 < len && p[i] == 0xE2u && p[i + 1] == 0x80u && (p[i + 2] == 0xA8u || p[i + 2] == 0xA9u)) {
            extra += 3;
        }
    }
    if (extra == 0) {
        return raw;
    }
    if (extra >= 0xFFFFFFFFu - len) {
        heap->mem.oom = true;
        return JS_UNDEFINED;
    }
    uint32_t cap = len + extra + 1;
    {
        void *candidate = mem_alloc(&heap->mem, (size_t)cap);
        if (candidate != NULL) {
            void *mem = candidate;
            uint8_t *buf = (uint8_t *)mem;
            uint32_t off = 0;
            in_set = false;
            for (uint32_t i = 0; i < len; i++) {
                uint8_t c = p[i];
                if (c == 92 && i + 1 < len) {
                    // A backslash before an actual line terminator is already
                    // supplied by the normalized escape in the next iteration.
                    if (!regex_source_break(p, len, i + 1)) {
                        buf[off++] = c;
                        i += 1;
                        buf[off++] = p[i];
                    }
                    continue;
                }
                if (c == 91) {
                    in_set = true;
                }
                if (c == 93) {
                    in_set = false;
                }
                if (c == 47 && !in_set) {
                    buf[off++] = 92;
                }
                if (c == 10 || c == 13) {
                    buf[off++] = 92;
                    c = c == 10 ? 110 : 114;
                }
                if (i + 2 < len && c == 0xE2u && p[i + 1] == 0x80u &&
                    (p[i + 2] == 0xA8u || p[i + 2] == 0xA9u)) {
                    memcpy(&buf[off], STR("\\u202").ptr, 5);
                    off += 5;
                    c = p[i + 2] == 0xA8u ? 56 : 57;
                    i += 2;
                }
                buf[off++] = c;
            }
            buf[off] = 0;
            return val_local_str(heap_adopt_local_str(heap, buf, off, cap));
        }
    }
    return JS_UNDEFINED;
}
