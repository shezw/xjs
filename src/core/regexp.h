/*
 * XJS Engine
 * src/core/regexp.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_REGEXP_H
#define XJS_CORE_REGEXP_H

struct RegexInput {
    const uint8_t *bytes;
    void *wide_buf;
    void *caps;
    size_t cap_bytes;
    uint32_t len;
    int32_t wide;
    uint8_t *inline_caps[16];
};

// The standard library exposes the Annex B statics. Keep UTF-16 offsets
// instead of copying the subject and both contexts after every match.
struct RegexHistory {
    JsVal input;
    JsVal subject;
    uint32_t start[11];
    uint32_t end[11];
};

XJS_LOCAL void *regex_resize(void *opaque, void *ptr, size_t old_size, size_t new_size);
XJS_LOCAL bool regex_input_init(RegexInput *self, XjsMem *mem, void *code, const uint8_t *p, uint32_t n,
                                bool stable_copy);
XJS_LOCAL void regex_input_release(RegexInput *self, XjsMem *mem);
XJS_LOCAL int32_t regex_input_run(RegexInput *self, void *code, uint32_t start);
XJS_LOCAL uint32_t regex_input_offset(RegexInput *self, uint32_t slot);
XJS_LOCAL uint32_t regex_input_advance(RegexInput *self, uint32_t at, bool unicode);
XJS_LOCAL uint32_t regex_input_find(RegexInput *self, RegexInput *key, uint32_t start);
XJS_LOCAL void regex_input_append(RegexInput *self, JsonWriter *out, uint32_t start, uint32_t end);
XJS_LOCAL void regex_input_substitute(RegexInput *self, JsonWriter *out, void *code, uint32_t start,
                                      uint32_t end, const uint8_t *tpl, uint32_t n);
XJS_LOCAL JsVal regex_input_slice(RegexInput *self, IsolateHeap *heap, uint32_t start, uint32_t end);
XJS_LOCAL void regex_history_update(RegexHistory *self, JsVal text, RegexInput *match, void *code,
                                    bool derived);
XJS_LOCAL JsVal regex_escape(IsolateHeap *heap, const uint8_t *text, uint32_t length);
XJS_LOCAL JsVal regex_source(IsolateHeap *heap, JsVal raw, const uint8_t *p, uint32_t len);

#endif
