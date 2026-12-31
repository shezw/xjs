/*
 * XJS Engine
 * src/core/utf16.c    2026-12-30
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

XJS_LOCAL uint32_t utf8_next(const uint8_t *p, uint32_t n, uint32_t *off) {
    uint32_t i = *off;
    if (i >= n) {
        return UTF_END;
    }
    uint32_t c = (uint32_t)p[i];
    i += 1;
    *off = i;
    if (c < 128) {
        return c;
    }
    if (c < 0xC2u || c > 0xF4u) {
        return 0xFFFDu;
    }
    uint32_t count = c < 0xE0u ? 1u : (c < 0xF0u ? 2u : 3u);
    if (n - i < count) {
        return 0xFFFDu;
    }
    c &= 0x3Fu >> count;
    for (uint32_t j = 0; j < count; j++) {
        uint32_t b = (uint32_t)p[i + j];
        if ((b & 0xC0u) != 0x80u) {
            return 0xFFFDu;
        }
        c = c << 6 | (b & 63u);
    }
    if ((count == 2 && c < 0x800u) || (count == 3 && c < 0x10000u) || c > 0x10FFFFu) {
        return 0xFFFDu;
    }
    *off = i + count;
    return c;
}

XJS_LOCAL bool js_whitespace(uint32_t c) {
    return (c >= 9 && c <= 13) || c == 32 || c == 160 || c == 0x1680u || (c >= 0x2000u && c <= 0x200Au) ||
           c == 0x2028u || c == 0x2029u || c == 0x202Fu || c == 0x205Fu || c == 0x3000u || c == 0xFEFFu;
}

XJS_LOCAL void trim_numeric_string(const uint8_t *p, uint32_t *start, uint32_t *end) {
    uint32_t i = *start;
    uint32_t n = *end;
    while (i < n) {
        uint32_t pos = i;
        if (!js_whitespace(utf8_next(p, n, &pos))) {
            break;
        }
        i = pos;
    }
    while (n > i) {
        uint32_t j = n - 1;
        while (j > i && (p[j] & 0xC0u) == 0x80u) {
            j -= 1;
        }
        uint32_t pos = j;
        if (!js_whitespace(utf8_next(p, n, &pos)) || pos != n) {
            break;
        }
        n = j;
    }
    *start = i;
    *end = n;
}

XJS_LOCAL void utf8_append(uint8_t *dst, uint32_t *off, uint32_t cp) {
    uint32_t i = *off;
    if (cp >= 0xDC00u && cp <= 0xDFFFu && i >= 3 && dst[i - 3] == 0xEDu && (dst[i - 2] & 0xF0u) == 0xA0u &&
        (dst[i - 1] & 0xC0u) == 0x80u) {
        uint32_t hi = (dst[i - 2] & 15u) << 6 | (dst[i - 1] & 63u);
        cp = 0x10000u + (hi << 10) + (cp - 0xDC00u);
        i -= 3;
    }
    if (cp < 0x80u) {
        dst[i] = (uint8_t)cp;
        i += 1;
    } else {
        if (cp < 0x800u) {
            dst[i] = (uint8_t)(0xC0u | cp >> 6);
            i += 1;
        } else {
            if (cp < 0x10000u) {
                dst[i] = (uint8_t)(0xE0u | cp >> 12);
                i += 1;
            } else {
                dst[i] = (uint8_t)(0xF0u | cp >> 18);
                i += 1;
                dst[i] = (uint8_t)(0x80u | (cp >> 12 & 63u));
                i += 1;
            }
            dst[i] = (uint8_t)(0x80u | (cp >> 6 & 63u));
            i += 1;
        }
        dst[i] = (uint8_t)(0x80u | (cp & 63u));
        i += 1;
    }
    *off = i;
}

// In-place normalization for C input and joins of individual code units.
XJS_LOCAL uint32_t utf8_pair_surrogates(uint8_t *p, uint32_t n) {
    if (n < 6 || memchr(p, 0xED, (size_t)n) == NULL) {
        return n;
    }
    uint32_t dst = 0;
    uint32_t src = 0;
    while (src < n) {
        if (p[src] == 0xEDu && n - src >= 3 && (p[src + 1] & 0xF0u) == 0xB0u && (p[src + 2] & 0xC0u) == 0x80u) {
            uint32_t off = src;
            utf8_append(p, &dst, utf8_next(p, n, &off));
            src = off;
        } else {
            p[dst] = p[src];
            src += 1;
            dst += 1;
        }
    }
    p[dst] = 0;
    return dst;
}

XJS_LOCAL uint32_t utf16_length(const uint8_t *p, uint32_t n) {
    uint32_t units = 0;
    uint32_t i = 0;
    while (i < n) {
        if (n - i >= 8) {
            uint64_t word = 0;
            memcpy(&word, &p[i], 8);
            if ((word & 0x8080808080808080ull) == 0) {
                units += 8;
                i += 8;
                continue;
            }
        }
        if (p[i] < 128) {
            units += 1;
            i += 1;
            continue;
        }
        uint32_t cp = utf8_next(p, n, &i);
        units += cp > 0xFFFFu ? 2 : 1;
    }
    return units;
}

XJS_LOCAL void utf16_init(Utf16Cursor *self, const uint8_t *p, uint32_t n) {
    self->data = p;
    self->len = n;
    self->pos = 0;
    self->low = 0;
}

XJS_LOCAL uint32_t utf16_next(Utf16Cursor *self) {
    if (self->low != 0) {
        uint32_t unit = self->low;
        self->low = 0;
        return unit;
    }
    uint32_t cp = utf8_next(self->data, self->len, &self->pos);
    if (cp == UTF_END || cp <= 0xFFFFu) {
        return cp;
    }
    cp -= 0x10000u;
    self->low = 0xDC00u + (cp & 1023u);
    return 0xD800u + (cp >> 10);
}

XJS_LOCAL uint32_t utf16_skip(Utf16Cursor *self, uint32_t count) {
    uint32_t i = 0;
    while (i < count && utf16_next(self) != UTF_END) {
        i += 1;
    }
    return i;
}

XJS_LOCAL int32_t utf16_compare(const uint8_t *a, uint32_t alen, const uint8_t *b, uint32_t blen) {
    Utf16Cursor ac = {0};
    Utf16Cursor bc = {0};
    utf16_init(&ac, a, alen);
    utf16_init(&bc, b, blen);
    while (true) {
        uint32_t x = utf16_next(&ac);
        uint32_t y = utf16_next(&bc);
        if (x == UTF_END) {
            return y == UTF_END ? 0 : -1;
        }
        if (y == UTF_END) {
            return 1;
        }
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    return 0;
}

XJS_LOCAL uint32_t utf16_at(const uint8_t *p, uint32_t n, uint32_t index, bool point) {
    if (index >= n) {
        return UTF_END;
    }
    if (index == 0 && p[0] < 128) {
        return (uint32_t)p[0];
    }
    Utf16Cursor cur = {0};
    utf16_init(&cur, p, n);
    utf16_skip(&cur, index);
    if (point && cur.low == 0) {
        return utf8_next(p, n, &cur.pos);
    }
    return utf16_next(&cur);
}

// A lone surrogate at either edge can match half of a scalar in the
// input. In all other cases canonical UTF-8 preserves substring matches.
XJS_LOCAL bool needs_unit_match(const uint8_t *key, uint32_t len) {
    return len >= 3 && (key[0] == 0xEDu || key[len - 3] == 0xEDu);
}

// Work in code units even if a match starts or ends inside a pair.
XJS_LOCAL int32_t utf16_find(const uint8_t *p, uint32_t n, const uint8_t *key, uint32_t klen, uint32_t start,
                             bool anchored, bool last) {
    Utf16Cursor cur = {0};
    utf16_init(&cur, p, n);
    uint32_t i = last ? 0u : utf16_skip(&cur, start);
    int32_t found = -1;
    if (klen == 0) {
        return last ? (int32_t)utf16_skip(&cur, start) : (int32_t)i;
    }
    Utf16Cursor needle = {0};
    utf16_init(&needle, key, klen);
    uint32_t first = utf16_next(&needle);
    while (true) {
        uint32_t unit = utf16_next(&cur);
        if (unit == UTF_END || (last && i > start)) {
            return found;
        }
        if (unit == first) {
            Utf16Cursor a = {0};
            Utf16Cursor b = {0};
            a = cur;
            b = needle;
            while (true) {
                uint32_t c = utf16_next(&b);
                if (c == UTF_END) {
                    if (!last) {
                        return (int32_t)i;
                    }
                    found = (int32_t)i;
                    break;
                }
                if (utf16_next(&a) != c) {
                    break;
                }
            }
        }
        if (anchored) {
            return -1;
        }
        i += 1;
    }
    return -1;
}
