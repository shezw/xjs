/*
 * XJS Engine
 * include/xjs_regex.h    2026-12-28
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

#ifndef XJS_REGEX_H
#define XJS_REGEX_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The core can be linked without libregexp. A host installs this table when
 * it loads the optional library. A standalone engine can opt in at build
 * time. Each RegExp owns its program until the object is reclaimed. */
typedef struct XjsReCode XjsReCode;
typedef void *(*XjsReResize)(void *, void *, size_t, size_t);
typedef struct {
    int (*compile)(XjsReCode *, const uint8_t *, size_t, int);
    int (*run)(const XjsReCode *, uint8_t **, const uint8_t *, int, int, int);
    void (*release)(XjsReCode *);
    int (*identifier)(uint32_t, int);
} XjsReDriver;
struct XjsReCode {
    const XjsReDriver *driver;
    XjsReResize resize;
    void *mem;
    uint8_t *program;
    const char *names;
    int count;
    int slots;
    int name_skip;
    int repeat;
    uint32_t refs;
};

/* Bit positions follow libregexp except for the separate v flag. */
static inline int xjs_rx_flags(const uint8_t *s, uint32_t n) {
    static const char flags[] = "gimsuydv";
    int bits = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const char *p = (const char *)memchr(flags, s[i], sizeof(flags)-1);
        if (!p) return -1;
        int bit = 1 << (p-flags);
        if (bits & bit) return -1;
        bits |= bit;
    }
    return (bits & 0x90) == 0x90 ? -1 : bits;
}

static inline int xjs_rx_canonical(uint8_t *dst, int flags) {
    static const char order[] = "dgimsuvy";
    static const uint8_t bits[] = {64,1,2,4,8,16,128,32};
    int n = 0;
    for (int i = 0; i < 8; ++i) if (flags & bits[i]) dst[n++] = order[i];
    return n;
}

#ifdef XJS_WITH_REGEXP
#include "libregexp.h"
#include "cutils.h"
#include "libunicode.h"
#include <setjmp.h>
/* libregexp supplies just the new size. Prefix each block for the size-aware
 * host allocator. A parser allocation failure must stop emission immediately,
 * including when the parser is about to patch an existing branch. */
typedef union XjsReBlock XjsReBlock;
union XjsReBlock {
    struct {
        XjsReBlock *next;
        XjsReBlock **link;
        size_t size;
    } header;
    _Alignas(8) uint64_t alignment;
};

typedef struct {
    const XjsReCode *code;
    XjsReBlock *blocks;
    jmp_buf *abort_compile;
} XjsReScope;

static void *xjs_re_storage(const XjsReCode *code, XjsReBlock *block, size_t total) {
    if (code && code->resize)
        return code->resize(code->mem, block, block ? block->header.size : 0, total);
    if (!total) { free(block); return NULL; }
    return realloc(block, total);
}

static void *xjs_re_resize(void *opaque, void *ptr, size_t size) {
    XjsReScope *scope = (XjsReScope *)opaque;
    if (!scope) {
        if (!size) { free(ptr); return NULL; }
        return realloc(ptr, size);
    }
    if (!size && !ptr) return NULL;
    XjsReBlock *block = ptr ? (XjsReBlock *)ptr - 1 : NULL;
    XjsReBlock **link = block ? block->header.link : &scope->blocks;
    XjsReBlock *next = block ? block->header.next : scope->blocks;
    size_t total = size ? sizeof(XjsReBlock) + size : 0;
    XjsReBlock *result = total < size ? NULL : xjs_re_storage(scope->code, block, total);
    if (size && !result) {
        /* The previous allocation is still linked and can be reclaimed. */
        if (scope->abort_compile) longjmp(*scope->abort_compile, 1);
        return NULL;
    }
    if (!size) {
        *link = next;
        if (next) next->header.link = link;
        return NULL;
    }
    *link = result;
    result->header.link = link;
    result->header.next = next;
    result->header.size = total;
    if (next) next->header.link = &result->header.next;
    return result + 1;
}

/* A successful compile transfers one block to the RegExp object. Failed
 * compilations and completed executions leave no scratch allocations. */
static void xjs_re_finish(XjsReScope *scope, uint8_t *keep) {
    while (scope->blocks) {
        XjsReBlock *block = scope->blocks;
        scope->blocks = block->header.next;
        if ((void *)(block + 1) == (void *)keep) {
            block->header.next = NULL;
            block->header.link = NULL;
        } else {
            xjs_re_storage(scope->code, block, 0);
        }
    }
}

#ifdef ASTER_USE_REGEXP_ENV
#include "regexp_env.h"
static int xjs_re_stack(void *ctx, size_t extra) { (void)ctx; (void)extra; return 0; }
static int xjs_re_timeout(void *ctx) { (void)ctx; return 0; }
#define XJS_LRE_OPAQUE(code) (&(AsterRegExpEnv){(void *)(code), xjs_re_resize, xjs_re_stack, xjs_re_timeout})
#else
#if defined(__GNUC__) || defined(__clang__)
#define XJS_LRE_WEAK __attribute__((weak))
#else
#define XJS_LRE_WEAK
#endif
XJS_LRE_WEAK int lre_check_stack_overflow(void *opaque, size_t size) { (void)opaque; (void)size; return 0; }
XJS_LRE_WEAK int lre_check_timeout(void *opaque) { (void)opaque; return 0; }
XJS_LRE_WEAK void *lre_realloc(void *opaque, void *ptr, size_t size) {
    return xjs_re_resize(opaque, ptr, size);
}
#undef XJS_LRE_WEAK
#define XJS_LRE_OPAQUE(code) ((void *)(code))
#endif

/* The caller owns the list. Its head remains defined after longjmp, and no
 * jump crosses a host callback or any part of the VM. */
static uint8_t *xjs_re_parse(XjsReScope *scope, const uint8_t *p, size_t n, int flags) {
    char error[128] = {0};
    int size = 0;
    jmp_buf failure;
    if (setjmp(failure)) return NULL;
    scope->abort_compile = &failure;
    return lre_compile(&size, error, sizeof(error), (const char *)p, n, flags,
                       XJS_LRE_OPAQUE(scope));
}

/* A full match of one character class repeated with * or + is the
 * conjunction of the same full match over non-empty chunks. Only accept
 * a single atomic predicate, no multiline anchors or Unicode string sets.
 * This keeps libregexp's backtracking stack bounded on long inputs. */
static int xjs_re_repeat(const uint8_t *p, size_t len, int flags) {
    if ((flags & 4) || len < 4 || p[0] != '^' || p[len-1] != '$' ||
        (p[len-2] != '+' && p[len-2] != '*')) return 0;
    size_t n = len - 3;
    ++p;
    int mode = flags & (16 | 128) ? 2 : 1;
    if (n == 1 && *p == '.') return mode;
    if (n == 2 && *p == '\\' && p[1] && strchr("dDsSwW", p[1])) return mode;
    if (flags & 128) return 0; /* v classes and properties can include strings */
    if (n >= 5 && mode == 2 && *p == '\\' && (p[1] == 'p' || p[1] == 'P') &&
        p[2] == '{' && p[n-1] == '}' && !memchr(p+3, '}', n-4)) return mode;
    if (n < 2 || p[0] != '[' || p[n-1] != ']') return 0;
    for (size_t i = 1; i+1 < n; ++i) {
        if (p[i] == ']') return 0;
        if (p[i] == '\\' && ++i == n-1) return 0;
    }
    return mode;
}

/* In non-Unicode mode the pattern grammar consumes individual UTF-16
 * code units. Keep the original source for .source and only expand the
 * supplementary characters in libregexp's parser input. */
static int xjs_re_code_units(XjsReScope *scope, const uint8_t **data, size_t *len) {
    const uint8_t *p = *data, *end = p + *len;
    while (p < end && *p < 0xf0) ++p;
    if (p == end) return 1;
    if (*len > (SIZE_MAX-1)/2) return 0;
    uint8_t *s = xjs_re_resize(scope, NULL, *len*2 + 1);
    if (!s) return 0;
    size_t n = (size_t)(p-*data);
    memcpy(s, *data, n);
    while (p < end) {
        if (*p < 0xf0) { s[n++] = *p++; continue; }
        int cp = unicode_from_utf8(p, end-p > 4 ? 4 : (int)(end-p), &p);
        if (cp < 0x10000 || cp > 0x10ffff) return 0;
        cp -= 0x10000;
        n += (size_t)unicode_to_utf8(s+n, 0xd800 + (cp >> 10));
        n += (size_t)unicode_to_utf8(s+n, 0xdc00 + (cp & 1023));
    }
    s[n] = 0;
    *data = s;
    *len = n;
    return 1;
}

static int xjs_lre_compile(XjsReCode *out, const uint8_t *p, size_t n, int flags) {
    int by_unit = !(flags & 144);
    out->repeat = xjs_re_repeat(p, n, flags);
    if (flags & 128) {
#ifdef LRE_FLAG_UNICODE_SETS
        flags = (flags & ~128) | LRE_FLAG_UNICODE_SETS;
#else
        return 0;
#endif
    }
    XjsReScope scope = {out, NULL, NULL};
    out->program = (!by_unit || xjs_re_code_units(&scope, &p, &n)) ? xjs_re_parse(&scope, p, n, flags) : NULL;
    xjs_re_finish(&scope, out->program);
    if (!out->program) return 0;
    out->count = lre_get_capture_count(out->program);
    out->names = lre_get_groupnames(out->program);
#ifdef LRE_GROUP_NAME_TRAILER_LEN
    out->name_skip = LRE_GROUP_NAME_TRAILER_LEN;
    out->slots = lre_get_alloc_count(out->program);
#else
    out->name_skip = 1;
    out->slots = out->count * 2;
#endif
    return 1;
}

static int xjs_lre_run(const XjsReCode *code, uint8_t **caps, const uint8_t *data,
                       int pos, int len, int wide) {
    XjsReScope scope = {code, NULL, NULL};
    const int chunk = 4096;
    if (code->repeat && len > chunk) {
        if (pos) return 0;
        int start = 0;
        while (start < len) {
            int end = len - start <= chunk ? len : start + chunk;
            if (wide && code->repeat == 2 && end < len) {
                const uint16_t *units = (const uint16_t *)data;
                if ((units[end-1] & 0xfc00) == 0xd800 && (units[end] & 0xfc00) == 0xdc00) --end;
            }
            int rc = lre_exec(caps, code->program, data + ((size_t)start << wide),
                              0, end - start, wide, XJS_LRE_OPAQUE(&scope));
            xjs_re_finish(&scope, NULL);
            if (rc != 1) return rc;
            start = end;
        }
        caps[0] = (uint8_t *)data;
        caps[1] = (uint8_t *)data + ((size_t)len << wide);
        return 1;
    }
    int status = lre_exec(caps, code->program, data, pos, len, wide, XJS_LRE_OPAQUE(&scope));
    xjs_re_finish(&scope, NULL);
    return status;
}

static void xjs_lre_release(XjsReCode *code) {
    xjs_re_storage(code, (XjsReBlock *)code->program - 1, 0);
}
static int xjs_lre_identifier(uint32_t cp, int first) {
    return first ? lre_js_is_ident_first(cp) : lre_js_is_ident_next(cp);
}
static inline void *xjs_rx_default(void) {
    static XjsReDriver driver = {xjs_lre_compile, xjs_lre_run, xjs_lre_release, xjs_lre_identifier};
    return &driver;
}
#else
static inline void *xjs_rx_default(void) { return NULL; }
#endif

/* Reuse the optional backend's Unicode tables for non-ASCII identifiers.
 * The compact compiler keeps its broad non-ASCII fallback. */
static inline int xjs_rx_identifier(void *ctx, uint32_t cp, int first) {
    if (!ctx) ctx = xjs_rx_default();
    const XjsReDriver *driver = (const XjsReDriver *)ctx;
    if (driver && driver->identifier) return driver->identifier(cp, first);
    return cp != 0xfffd && (!first || (cp != 0x200c && cp != 0x200d));
}

/* Embedded builds can receive a driver at xjs_install_stdlib time. A
 * standalone runtime has no such entry point. Let the linker drop execution
 * and capture materialization when no backend can ever be installed. */
static inline int xjs_rx_available(void) {
#if defined(XJS_RUNTIME_ONLY) && !defined(XJS_WITH_REGEXP)
    return 0;
#else
    return 1;
#endif
}

static inline int xjs_rx_validate(void *ctx, const uint8_t *p, uint32_t len, int flags) {
    if (flags < 0) return 0;
    if (!ctx) return 1;
    const XjsReDriver *driver = (const XjsReDriver *)ctx;
    XjsReCode code = {0};
    if (!driver->compile(&code, p, len, flags)) return 0;
    driver->release(&code);
    return 1;
}

static inline size_t xjs_rx_code_size(void) { return sizeof(XjsReCode); }
static inline int xjs_rx_compile(void *ctx, void *raw, const uint8_t *p, uint32_t len,
                                 int flags, void *mem, XjsReResize resize) {
    XjsReCode *code = (XjsReCode *)raw;
    code->driver = (const XjsReDriver *)ctx;
    code->mem = mem;
    code->resize = resize;
    code->refs = 1;
    return code->driver->compile(code, p, len, flags);
}
/* A callback may recompile a RegExp during an earlier match. Hold the
 * active program until its input, captures and names are no longer used. */
static inline void xjs_rx_retain(void *raw) {
    if (raw) ++((XjsReCode *)raw)->refs;
}
static inline void xjs_rx_release(void *raw) {
    XjsReCode *code = (XjsReCode *)raw;
    if (!code || --code->refs) return;
    code->driver->release(code);
    code->resize(code->mem, code, sizeof(*code), 0);
}
static inline uint32_t xjs_rx_count(void *raw) { return ((XjsReCode *)raw)->count; }
static inline size_t xjs_rx_bytes(void *raw) {
    return sizeof(uint8_t *) * (size_t)((XjsReCode *)raw)->slots;
}
static inline const char *xjs_rx_name(void *raw, const char *prev) {
    XjsReCode *code = (XjsReCode *)raw;
    if (!prev) return code->names;
    return prev + strlen(prev) + code->name_skip;
}
static inline int xjs_rx_run(void *raw, void *caps, const uint8_t *s,
                             uint32_t pos, uint32_t len, int wide) {
    const XjsReCode *code = (const XjsReCode *)raw;
    return code->driver->run(code, (uint8_t **)caps, s, (int)pos, (int)len, wide);
}
static inline uint32_t xjs_rx_offset(void *caps, const uint8_t *s, uint32_t i, int wide) {
    const uint8_t *p = ((uint8_t **)caps)[i];
    return p ? (uint32_t)(p - s) >> wide : UINT32_MAX;
}
#endif
