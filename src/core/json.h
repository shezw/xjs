/*
 * XJS Engine
 * src/core/json.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_JSON_H
#define XJS_CORE_JSON_H

struct JsonWriter {
    XjsMem *mem;
    uint8_t *buf;
    uint32_t len;
    uint32_t cap;
    JsVal *path; // rooted register window for reentrant callbacks
    uint32_t hook;
    JsVal replacer;
    bool filtered;
    OwnKeys filter;
    uint8_t gap[32];
    uint32_t gap_size;
};

struct JsonParser {
    const uint8_t *src;
    uint32_t len;
    uint32_t pos;
    IsolateHeap *heap;
    const SharedModule *mod;
    SharedModule *mut_mod;
    bool has_error;
    // One parse is synchronous and cannot collect. Keep only slot IDs,
    // since the string pool can relocate. Zero denotes an empty entry.
    uint32_t short_strings[128];
    uint32_t trace;
};

XJS_LOCAL void json_init(JsonWriter *self, XjsMem *m, uint32_t init_cap);
XJS_LOCAL bool json_ensure(JsonWriter *self, uint64_t extra);
XJS_LOCAL void json_push_byte(JsonWriter *self, uint8_t c);
XJS_LOCAL void json_push_bytes(JsonWriter *self, const uint8_t *p, uint32_t n);
XJS_LOCAL void json_push_hex_escape(JsonWriter *out, uint16_t unit, bool short_form);
XJS_LOCAL void json_push_escaped_str(JsonWriter *self, const uint8_t *p, uint32_t n);
XJS_LOCAL void json_indent(JsonWriter *self, uint32_t depth);
XJS_LOCAL void json_write_scalar(JsonWriter *self, IsolateHeap *h, const SharedModule *m, JsVal v);
XJS_LOCAL JsVal json_finish(JsonWriter *self, IsolateHeap *h);
XJS_LOCAL void json_release(JsonWriter *self);
XJS_LOCAL JsVal xjs_json_parse(IsolateHeap *h, const SharedModule *m, SharedModule *mm, const uint8_t *src,
                               uint32_t len, uint32_t trace);

#endif
