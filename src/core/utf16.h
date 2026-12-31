/*
 * XJS Engine
 * src/core/utf16.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_UTF16_H
#define XJS_CORE_UTF16_H

#define UTF_END 0xFFFFFFFFu

struct Utf16Cursor {
    const uint8_t *data;
    uint32_t len;
    uint32_t pos;
    uint32_t low;
};

XJS_LOCAL uint32_t utf8_next(const uint8_t *p, uint32_t n, uint32_t *off);
XJS_LOCAL bool js_whitespace(uint32_t c);
XJS_LOCAL void trim_numeric_string(const uint8_t *p, uint32_t *start, uint32_t *end);
XJS_LOCAL void utf8_append(uint8_t *dst, uint32_t *off, uint32_t cp);
XJS_LOCAL uint32_t utf8_pair_surrogates(uint8_t *p, uint32_t n);
XJS_LOCAL uint32_t utf16_length(const uint8_t *p, uint32_t n);
XJS_LOCAL void utf16_init(Utf16Cursor *self, const uint8_t *p, uint32_t n);
XJS_LOCAL uint32_t utf16_next(Utf16Cursor *self);
XJS_LOCAL uint32_t utf16_skip(Utf16Cursor *self, uint32_t count);
XJS_LOCAL int32_t utf16_compare(const uint8_t *a, uint32_t alen, const uint8_t *b, uint32_t blen);
XJS_LOCAL uint32_t utf16_at(const uint8_t *p, uint32_t n, uint32_t index, bool point);
XJS_LOCAL bool needs_unit_match(const uint8_t *key, uint32_t len);
XJS_LOCAL int32_t utf16_find(const uint8_t *p, uint32_t n, const uint8_t *key, uint32_t klen, uint32_t start,
                             bool anchored, bool last);

#endif
