/*
 * XJS Engine — ES2024 RegExp (libregexp) + Binary Buffers (ArrayBuffer, DataView, TypedArrays)
 * projects/xjs/src/xjs_stdlib_extra.c
 */
#include "xjs_stdlib.h"
#include "libregexp.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ASTER_USE_REGEXP_ENV
#include "regexp_env.h"
static void *xjs_re_resize(void *ctx, void *ptr, size_t size) {
    (void)ctx;
    if (size == 0) { free(ptr); return NULL; }
    return realloc(ptr, size);
}
static int xjs_re_stack(void *ctx, size_t extra) { (void)ctx; (void)extra; return 0; }
static int xjs_re_timeout(void *ctx) { (void)ctx; return 0; }
static AsterRegExpEnv xjs_re_env = { NULL, xjs_re_resize, xjs_re_stack, xjs_re_timeout };
#define XJS_LRE_OPAQUE ((void *)&xjs_re_env)
#else
int lre_check_stack_overflow(void *opaque, size_t alloca_size) { (void)opaque; (void)alloca_size; return 0; }
int lre_check_timeout(void *opaque) { (void)opaque; return 0; }
void *lre_realloc(void *opaque, void *ptr, size_t size) {
    (void)opaque;
    if (size == 0) { free(ptr); return NULL; }
    return realloc(ptr, size);
}
#define XJS_LRE_OPAQUE NULL
#endif

static XjsVal mk_str(XjsVm *vm, const char *s) { return xjs_string(vm, s, strlen(s)); }

static void def_fn(XjsVm *vm, XjsVal obj, const char *name, XjsNativeFn fn, void *ud) {
    XjsVal fv = xjs_new_native_function(vm, fn, ud);
    XjsVal k = mk_str(vm, name);
    xjs_obj_define_prop(vm, obj, k, XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE, fv, xjs_undefined(), xjs_undefined());
}

static void def_get(XjsVm *vm, XjsVal obj, const char *name, XjsNativeFn getter, void *ud) {
    XjsVal gv = xjs_new_native_function(vm, getter, ud);
    XjsVal k = mk_str(vm, name);
    xjs_obj_define_prop(vm, obj, k, XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE, xjs_undefined(), gv, xjs_undefined());
}

/* ─── RegExp (libregexp ES2024 engine) ──────────────────────────────────── */

static int parse_re_flags(const char *f, size_t flen) {
    int bits = 0;
    for (size_t i = 0; i < flen; i++) {
        switch (f[i]) {
            case 'g': bits |= LRE_FLAG_GLOBAL; break;
            case 'i': bits |= LRE_FLAG_IGNORECASE; break;
            case 'm': bits |= LRE_FLAG_MULTILINE; break;
            case 's': bits |= LRE_FLAG_DOTALL; break;
            case 'u': bits |= LRE_FLAG_UNICODE; break;
            case 'y': bits |= LRE_FLAG_STICKY; break;
            case 'd': bits |= LRE_FLAG_INDICES; break;
            case 'v': bits |= LRE_FLAG_UNICODE_SETS | LRE_FLAG_UNICODE; break;
            default: break;
        }
    }
    return bits;
}

static XjsVal get_regexp_proto(XjsVm *vm) {
    return xjs_class_get_proto(vm, xjs_get_global(vm, "RegExp"));
}

XjsVal xjs_regexp_create(XjsVm *vm, const char *pat, size_t pat_len, const char *flags, size_t flags_len) {
    XjsVal pv = xjs_string(vm, pat ? pat : "", pat_len);
    XjsVal fv = xjs_string(vm, flags ? flags : "", flags_len);
    XjsVal re = xjs_new_object_proto(vm, get_regexp_proto(vm));
    xjs_obj_set_special(vm, re, XJS_OBJ_REGEX, pv, fv, xjs_undefined(), 0.0);
    xjs_obj_set(vm, re, "source", pv);
    xjs_obj_set(vm, re, "flags", fv);
    xjs_obj_set(vm, re, "lastIndex", xjs_i32(0));
    return re;
}

static XjsVal fn_RegExpProto_flag_get(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    char ch = (char)(intptr_t)ud;
    XjsVal fv = xjs_obj_get(vm, this_v, "flags");
    size_t fl = 0; const char *fs = xjs_is_string(fv) ? xjs_as_cstr(vm, fv, &fl) : "";
    return xjs_bool(fs && memchr(fs, ch, fl) != NULL);
}

static XjsVal fn_RegExpProto_toString(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal pv = xjs_obj_get(vm, this_v, "source"), fv = xjs_obj_get(vm, this_v, "flags");
    size_t pl = 0, fl = 0;
    const char *ps = xjs_is_string(pv) ? xjs_as_cstr(vm, pv, &pl) : "(?:)";
    const char *fs = xjs_is_string(fv) ? xjs_as_cstr(vm, fv, &fl) : "";
    if (pl == 0) { ps = "(?:)"; pl = 4; }
    char *buf = (char *)malloc(pl + fl + 4);
    buf[0] = '/'; memcpy(buf + 1, ps, pl); buf[1 + pl] = '/'; memcpy(buf + 2 + pl, fs, fl);
    XjsVal out = xjs_string(vm, buf, pl + fl + 2);
    free(buf);
    return out;
}

#define XJS_RE_CACHE_SZ 64
typedef struct {
    char *pat;
    size_t pat_len;
    int flags;
    uint32_t hash;
    uint8_t *bc;
    int bc_len;
} XjsReCacheSlot;

static _Thread_local XjsReCacheSlot g_re_cache[XJS_RE_CACHE_SZ];

static uint8_t *xjs_re_compile_cached(const char *pat, size_t pl, int re_flags, int *out_bc_len, bool *out_cached) {
    uint32_t h = 2166136261u ^ (uint32_t)re_flags;
    for (size_t i = 0; i < pl; i++) { h ^= (uint8_t)pat[i]; h *= 16777619u; }
    uint32_t idx = h & (XJS_RE_CACHE_SZ - 1);
    XjsReCacheSlot *sl = &g_re_cache[idx];
    if (sl->bc && sl->hash == h && sl->flags == re_flags && sl->pat_len == pl &&
        (pl == 0 || memcmp(sl->pat, pat, pl) == 0)) {
        *out_bc_len = sl->bc_len;
        *out_cached = true;
        return sl->bc;
    }
    int bc_len = 0;
    char err_msg[128] = {0};
    uint8_t *bc = lre_compile(&bc_len, err_msg, sizeof(err_msg), pat, pl, re_flags, XJS_LRE_OPAQUE);
    if (!bc) { *out_cached = false; return NULL; }
    if (pl <= 4096) {
        free(sl->pat);
        free(sl->bc);
        sl->pat = (char *)malloc(pl + 1);
        if (sl->pat) {
            if (pl) memcpy(sl->pat, pat, pl);
            sl->pat[pl] = '\0';
            sl->pat_len = pl;
            sl->flags = re_flags;
            sl->hash = h;
            sl->bc = bc;
            sl->bc_len = bc_len;
            *out_bc_len = bc_len;
            *out_cached = true;
            return bc;
        }
        sl->bc = NULL; sl->pat_len = 0;
    }
    *out_bc_len = bc_len;
    *out_cached = false;
    return bc;
}

XjsVal xjs_regexp_replace_str_fast(XjsVm *vm, XjsVal re_obj, XjsVal pat_v, XjsVal flg_v,
                                   const char *s, size_t sl,
                                   const char *rs, size_t rl, bool is_g) {
    if (!xjs_is_string(pat_v)) pat_v = xjs_obj_get(vm, re_obj, "source");
    if (!xjs_is_string(flg_v)) flg_v = xjs_obj_get(vm, re_obj, "flags");
    size_t pl = 0, fl = 0;
    const char *pat = xjs_is_string(pat_v) ? xjs_as_cstr(vm, pat_v, &pl) : "";
    const char *flg = xjs_is_string(flg_v) ? xjs_as_cstr(vm, flg_v, &fl) : "";
    int re_flags = parse_re_flags(flg, fl);

    int bc_len = 0;
    bool cached = false;
    uint8_t *bc = xjs_re_compile_cached(pat, pl, re_flags, &bc_len, &cached);
    if (!bc) return xjs_string(vm, s, sl);

    int cap_cnt = lre_get_capture_count(bc);
    int max_caps = cap_cnt < 32 ? cap_cnt : 32;
    uint8_t *caps[64];

    size_t out_cap = sl + 64, out_len = 0;
    char *out = (char *)malloc(out_cap);
    size_t pos = 0, last_end = 0;
    bool has_dollar = (rs && rl > 0 && memchr(rs, '$', rl) != NULL);

    for (int iter = 0; iter < 100000; iter++) {
        int rc = lre_exec(caps, bc, (const uint8_t *)s, (int)pos, (int)sl, 0, XJS_LRE_OPAQUE);
        if (rc != 1) break;
        size_t m_start = (size_t)(caps[0] - (const uint8_t *)s);
        size_t m_end   = (size_t)(caps[1] - (const uint8_t *)s);
        size_t m0l     = m_end - m_start;
        size_t pre = m_start - last_end;
        size_t need = out_len + pre + rl + m0l * 2 + 32;
        if (need > out_cap) {
            while (need > out_cap) out_cap *= 2;
            out = (char *)realloc(out, out_cap);
        }
        if (pre > 0) {
            memcpy(out + out_len, s + last_end, pre);
            out_len += pre;
        }
        if (rs && rl > 0) {
            if (!has_dollar) {
                memcpy(out + out_len, rs, rl);
                out_len += rl;
            } else {
                for (size_t i = 0; i < rl; i++) {
                    if (rs[i] == '$' && i + 1 < rl) {
                        char nx = rs[i + 1];
                        const char *ins = NULL; size_t ins_l = 0;
                        if (nx == '$') { ins = "$"; ins_l = 1; i++; }
                        else if (nx == '&') { ins = s + m_start; ins_l = m0l; i++; }
                        else if (nx == '`') { ins = s; ins_l = m_start; i++; }
                        else if (nx == '\'') { ins = s + m_end; ins_l = sl - m_end; i++; }
                        else if (nx >= '0' && nx <= '9') {
                            int gn = nx - '0';
                            int adv = 1;
                            if (i + 2 < rl && rs[i + 2] >= '0' && rs[i + 2] <= '9') {
                                int gn2 = gn * 10 + (rs[i + 2] - '0');
                                if (gn2 >= 1 && gn2 < max_caps) { gn = gn2; adv = 2; }
                            }
                            if (gn >= 1 && gn < max_caps) {
                                i += (size_t)adv;
                                if (caps[gn * 2] && caps[gn * 2 + 1]) {
                                    ins = (const char *)caps[gn * 2];
                                    ins_l = (size_t)(caps[gn * 2 + 1] - caps[gn * 2]);
                                } else { ins = ""; ins_l = 0; }
                            } else { ins = "$"; ins_l = 1; }
                        } else { ins = "$"; ins_l = 1; }
                        if (ins_l > 0) {
                            if (out_len + ins_l + rl + 16 > out_cap) {
                                while (out_len + ins_l + rl + 16 > out_cap) out_cap *= 2;
                                out = (char *)realloc(out, out_cap);
                            }
                            memcpy(out + out_len, ins, ins_l);
                            out_len += ins_l;
                        }
                    } else {
                        out[out_len++] = rs[i];
                    }
                }
            }
        }
        last_end = m_end;
        if (!is_g) break;
        if (m0l == 0) {
            if (m_end >= sl) break;
            pos = m_end + 1;
        } else {
            pos = m_end;
        }
    }
    if (!cached) free(bc);
    if (last_end < sl) {
        size_t tail = sl - last_end;
        if (out_len + tail + 16 > out_cap) {
            while (out_len + tail + 16 > out_cap) out_cap *= 2;
            out = (char *)realloc(out, out_cap);
        }
        memcpy(out + out_len, s + last_end, tail);
        out_len += tail;
    }
    XjsVal res = xjs_string(vm, out, out_len);
    free(out);
    return res;
}

XjsVal xjs_regexp_exec(XjsVm *vm, XjsVal re_obj, XjsVal str_val) {
    XjsVal pat_v = xjs_undefined(), flg_v = xjs_undefined();
    xjs_obj_get_special(vm, re_obj, NULL, &pat_v, &flg_v, NULL, NULL);
    if (!xjs_is_string(pat_v)) pat_v = xjs_obj_get(vm, re_obj, "source");
    if (!xjs_is_string(flg_v)) flg_v = xjs_obj_get(vm, re_obj, "flags");
    size_t pl = 0, fl = 0;
    const char *pat = xjs_is_string(pat_v) ? xjs_as_cstr(vm, pat_v, &pl) : "";
    const char *flg = xjs_is_string(flg_v) ? xjs_as_cstr(vm, flg_v, &fl) : "";
    int re_flags = parse_re_flags(flg, fl);

    XjsVal sv = xjs_to_string(vm, str_val);
    size_t sl = 0; const char *s = xjs_as_cstr(vm, sv, &sl);
    int32_t last_idx = 0;
    if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY)) {
        last_idx = xjs_as_i32(xjs_obj_get(vm, re_obj, "lastIndex"));
        if (last_idx < 0) last_idx = 0;
        if ((size_t)last_idx > sl) {
            xjs_obj_set(vm, re_obj, "lastIndex", xjs_i32(0));
            return xjs_null();
        }
    }

    int bc_len = 0;
    bool cached = false;
    uint8_t *bc = xjs_re_compile_cached(pat, pl, re_flags, &bc_len, &cached);
    if (!bc) return xjs_null();

    int cap_cnt = lre_get_capture_count(bc);
    uint8_t *caps[64];
    int max_caps = cap_cnt < 32 ? cap_cnt : 32;
    memset(caps, 0, sizeof(caps));

    int rc = lre_exec(caps, bc, (const uint8_t *)s, last_idx, (int)sl, 0, XJS_LRE_OPAQUE);
    if (rc != 1) {
        if (!cached) free(bc);
        if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))
            xjs_obj_set(vm, re_obj, "lastIndex", xjs_i32(0));
        return xjs_null();
    }

    XjsVal res = xjs_new_array(vm);
    for (int i = 0; i < max_caps; i++) {
        uint8_t *st = caps[2 * i], *en = caps[2 * i + 1];
        if (st && en && en >= st) xjs_arr_push(vm, res, xjs_string(vm, (const char *)st, (size_t)(en - st)));
        else xjs_arr_push(vm, res, xjs_undefined());
    }
    int32_t m_start = (int32_t)(caps[0] - (const uint8_t *)s);
    int32_t m_end   = (int32_t)(caps[1] - (const uint8_t *)s);
    xjs_obj_set_val(vm, res, mk_str(vm, "index"), xjs_i32(m_start));
    xjs_obj_set_val(vm, res, mk_str(vm, "input"), sv);
    if (re_flags & (LRE_FLAG_GLOBAL | LRE_FLAG_STICKY))
        xjs_obj_set(vm, re_obj, "lastIndex", xjs_i32(m_end));
    if (!cached) free(bc);
    return res;
}

bool xjs_regexp_test(XjsVm *vm, XjsVal re_obj, XjsVal str_val) {
    return xjs_is_array(xjs_regexp_exec(vm, re_obj, str_val));
}

static XjsVal fn_RegExp_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    const char *pat = ""; size_t pl = 0;
    const char *flg = ""; size_t fl = 0;
    if (argc > 0 && !xjs_is_undefined(argv[0])) {
        uint8_t sk = 0;
        if (xjs_is_object(argv[0]) && xjs_obj_get_special(vm, argv[0], &sk, NULL, NULL, NULL, NULL) && sk == XJS_OBJ_REGEX) {
            XjsVal pv = xjs_obj_get(vm, argv[0], "source");
            XjsVal fv = xjs_obj_get(vm, argv[0], "flags");
            if (xjs_is_string(pv)) pat = xjs_as_cstr(vm, pv, &pl);
            if (xjs_is_string(fv)) flg = xjs_as_cstr(vm, fv, &fl);
        } else {
            XjsVal ps = xjs_to_string(vm, argv[0]);
            pat = xjs_as_cstr(vm, ps, &pl);
        }
    }
    if (argc > 1 && !xjs_is_undefined(argv[1])) {
        XjsVal fs = xjs_to_string(vm, argv[1]);
        flg = xjs_as_cstr(vm, fs, &fl);
    }
    return xjs_regexp_create(vm, pat, pl, flg, fl);
}

static XjsVal fn_RegExpProto_exec(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    return xjs_regexp_exec(vm, this_v, argc > 0 ? argv[0] : mk_str(vm, "undefined"));
}
static XjsVal fn_RegExpProto_test(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    return xjs_bool(xjs_regexp_test(vm, this_v, argc > 0 ? argv[0] : mk_str(vm, "undefined")));
}

/* ─── ArrayBuffer, DataView, All 11 TypedArrays ─────────────────────────── */

static uint32_t kind_elem_size(uint8_t k) {
    if (k == 7 || k == 8) return 2;
    if (k == 1 || k == 2 || k == 4) return 4;
    if (k == 3 || k == 9 || k == 10) return 8;
    return 1;
}

static XjsVal fn_ArrayBuffer_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    int32_t blen = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    if (blen < 0) blen = 0;
    return xjs_new_typed_array(vm, 12 /* TYPED_ARRAYBUF */, (uint32_t)blen);
}

static XjsVal fn_ArrayBuffer_isView(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)this_v;
    if (argc < 1 || !xjs_is_typed_array(argv[0])) return xjs_bool(false);
    return xjs_bool(xjs_typed_kind(vm, argv[0]) != 12);
}

static XjsVal fn_TypedArray_ctor(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)this_v;
    uint8_t kind = (uint8_t)(uintptr_t)ud;
    if (argc == 0) return xjs_new_typed_array(vm, kind, 0);
    if (xjs_is_number(argv[0])) {
        int32_t n = xjs_as_i32(argv[0]);
        return xjs_new_typed_array(vm, kind, n > 0 ? (uint32_t)n : 0u);
    }
    if (xjs_is_typed_array(argv[0])) {
        uint8_t bk = 0; uint32_t blen = 0, bbytes = 0, boff = 0; XjsVal backing = xjs_undefined();
        uint8_t *src_data = xjs_typed_info(vm, argv[0], &bk, &blen, &bbytes, &boff, &backing);
        if (bk == 12 /* ArrayBuffer */) {
            uint32_t off = argc > 1 && !xjs_is_undefined(argv[1]) ? (uint32_t)xjs_as_i32(argv[1]) : 0;
            uint32_t esz = kind_elem_size(kind);
            uint32_t elen = argc > 2 && !xjs_is_undefined(argv[2])
                ? (uint32_t)xjs_as_i32(argv[2])
                : (bbytes > off ? (bbytes - off) / esz : 0);
            return xjs_new_typed_view(vm, kind, argv[0], off, elen);
        }
        /* Copy from another TypedArray */
        XjsVal out = xjs_new_typed_array(vm, kind, blen);
        uint8_t *dst_data = xjs_typed_data(vm, out, NULL);
        if (bk == kind && src_data && dst_data) {
            memcpy(dst_data, src_data, bbytes);
        } else {
            for (uint32_t i = 0; i < blen; i++)
                xjs_obj_set_val(vm, out, xjs_i32((int32_t)i), xjs_obj_get_val(vm, argv[0], xjs_i32((int32_t)i)));
        }
        return out;
    }
    if (xjs_is_array(argv[0])) {
        uint32_t n = xjs_arr_len(vm, argv[0]);
        XjsVal out = xjs_new_typed_array(vm, kind, n);
        for (uint32_t i = 0; i < n; i++)
            xjs_obj_set_val(vm, out, xjs_i32((int32_t)i), xjs_arr_get(vm, argv[0], i));
        return out;
    }
    return xjs_new_typed_array(vm, kind, 0);
}

static XjsVal fn_TypedProto_subarray(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    uint8_t kind = 0; uint32_t len = 0, blen = 0, boff = 0; XjsVal backing = xjs_undefined();
    if (!xjs_typed_info(vm, this_v, &kind, &len, &blen, &boff, &backing)) return xjs_undefined();
    int32_t ilen = (int32_t)len;
    int32_t s = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    int32_t e = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : ilen;
    if (s < 0) { s += ilen; if (s < 0) s = 0; } if (s > ilen) s = ilen;
    if (e < 0) { e += ilen; if (e < 0) e = 0; } if (e > ilen) e = ilen;
    if (e < s) e = s;
    return xjs_new_typed_view(vm, kind, backing, boff + (uint32_t)s * kind_elem_size(kind), (uint32_t)(e - s));
}

static XjsVal fn_TypedProto_set(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    if (argc < 1 || !xjs_is_typed_array(this_v)) return xjs_undefined();
    uint32_t off = argc > 1 ? (uint32_t)xjs_as_i32(argv[1]) : 0;
    if (xjs_is_typed_array(argv[0])) {
        uint8_t dk = 0, sk = 0; uint32_t dlen = 0, slen = 0, dbytes = 0, sbytes = 0;
        uint8_t *dp = xjs_typed_info(vm, this_v, &dk, &dlen, &dbytes, NULL, NULL);
        uint8_t *sp = xjs_typed_info(vm, argv[0], &sk, &slen, &sbytes, NULL, NULL);
        if (dk == sk && dp && sp && off + slen <= dlen) {
            memmove(dp + off * kind_elem_size(dk), sp, sbytes);
        } else {
            for (uint32_t i = 0; i < slen && off + i < dlen; i++)
                xjs_obj_set_val(vm, this_v, xjs_i32((int32_t)(off + i)), xjs_obj_get_val(vm, argv[0], xjs_i32((int32_t)i)));
        }
    } else if (xjs_is_array(argv[0])) {
        uint32_t n = xjs_arr_len(vm, argv[0]);
        for (uint32_t i = 0; i < n; i++)
            xjs_obj_set_val(vm, this_v, xjs_i32((int32_t)(off + i)), xjs_arr_get(vm, argv[0], i));
    }
    return xjs_undefined();
}

static XjsVal fn_DataView_get(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int op = (int)(intptr_t)ud;
    size_t blen = 0; uint8_t *p = xjs_typed_data(vm, this_v, &blen);
    uint32_t off = argc > 0 ? (uint32_t)xjs_as_i32(argv[0]) : 0;
    bool le = argc > 1 && xjs_as_bool(argv[1]);
    uint32_t acc_sz = (op <= 1) ? 1u : (op <= 3) ? 2u : (op <= 6) ? 4u : 8u;
    if (!p || off + acc_sz > blen) return xjs_i32(0);
    switch (op) {
        case 0: return xjs_i32((int8_t)p[off]);
        case 1: return xjs_i32(p[off]);
        case 2: { uint16_t u = le ? (uint16_t)(p[off] | (p[off+1]<<8)) : (uint16_t)((p[off]<<8) | p[off+1]); return xjs_i32((int16_t)u); }
        case 3: { uint16_t u = le ? (uint16_t)(p[off] | (p[off+1]<<8)) : (uint16_t)((p[off]<<8) | p[off+1]); return xjs_i32((int32_t)u); }
        case 4: { uint32_t u = le ? (p[off]|(p[off+1]<<8)|(p[off+2]<<16)|(p[off+3]<<24)) : ((p[off]<<24)|(p[off+1]<<16)|(p[off+2]<<8)|p[off+3]); return xjs_i32((int32_t)u); }
        case 5: { uint32_t u = le ? (p[off]|(p[off+1]<<8)|(p[off+2]<<16)|(p[off+3]<<24)) : ((p[off]<<24)|(p[off+1]<<16)|(p[off+2]<<8)|p[off+3]); return xjs_f64((double)u); }
        case 6: { uint32_t u = le ? (p[off]|(p[off+1]<<8)|(p[off+2]<<16)|(p[off+3]<<24)) : ((p[off]<<24)|(p[off+1]<<16)|(p[off+2]<<8)|p[off+3]); float f; memcpy(&f, &u, 4); return xjs_f64((double)f); }
        case 7: { uint8_t b[8]; for (int i = 0; i < 8; i++) b[i] = le ? p[off+i] : p[off+7-i]; double d; memcpy(&d, b, 8); return xjs_f64(d); }
        default: return xjs_i32(0);
    }
}

static XjsVal fn_DataView_set(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int op = (int)(intptr_t)ud;
    size_t blen = 0; uint8_t *p = xjs_typed_data(vm, this_v, &blen);
    uint32_t off = argc > 0 ? (uint32_t)xjs_as_i32(argv[0]) : 0;
    XjsVal vv = argc > 1 ? argv[1] : xjs_i32(0);
    bool le = argc > 2 && xjs_as_bool(argv[2]);
    uint32_t acc_sz = (op <= 1) ? 1u : (op <= 3) ? 2u : (op <= 6) ? 4u : 8u;
    if (!p || off + acc_sz > blen) return xjs_undefined();
    switch (op) {
        case 0: case 1: p[off] = (uint8_t)xjs_as_i32(vv); break;
        case 2: case 3: { uint16_t u = (uint16_t)xjs_as_i32(vv); if (le) { p[off]=u&0xFF; p[off+1]=u>>8; } else { p[off]=u>>8; p[off+1]=u&0xFF; } break; }
        case 4: case 5: { uint32_t u = (uint32_t)xjs_as_f64(vv); if (le) { p[off]=u; p[off+1]=u>>8; p[off+2]=u>>16; p[off+3]=u>>24; } else { p[off]=u>>24; p[off+1]=u>>16; p[off+2]=u>>8; p[off+3]=u; } break; }
        case 6: { float f = (float)xjs_as_f64(vv); uint32_t u; memcpy(&u, &f, 4); if (le) { p[off]=u; p[off+1]=u>>8; p[off+2]=u>>16; p[off+3]=u>>24; } else { p[off]=u>>24; p[off+1]=u>>16; p[off+2]=u>>8; p[off+3]=u; } break; }
        case 7: { double d = xjs_as_f64(vv); uint8_t b[8]; memcpy(b, &d, 8); for (int i = 0; i < 8; i++) p[off+i] = le ? b[i] : b[7-i]; break; }
        default: break;
    }
    return xjs_undefined();
}

static XjsVal fn_TypedProto_slice(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    uint8_t kind = 0; uint32_t len = 0, blen = 0, boff = 0; XjsVal backing = xjs_undefined();
    uint8_t *sp = xjs_typed_info(vm, this_v, &kind, &len, &blen, &boff, &backing);
    if (!sp) return xjs_undefined();
    int32_t ilen = (int32_t)len;
    int32_t s = argc > 0 ? xjs_as_i32(argv[0]) : 0;
    int32_t e = argc > 1 && !xjs_is_undefined(argv[1]) ? xjs_as_i32(argv[1]) : ilen;
    if (s < 0) { s += ilen; if (s < 0) s = 0; } if (s > ilen) s = ilen;
    if (e < 0) { e += ilen; if (e < 0) e = 0; } if (e > ilen) e = ilen;
    if (e < s) e = s;
    uint32_t cnt = (uint32_t)(e - s);
    XjsVal out = xjs_new_typed_array(vm, kind, cnt);
    uint8_t *dp = xjs_typed_data(vm, out, NULL);
    uint32_t esz = kind_elem_size(kind);
    if (dp && cnt > 0) memcpy(dp, sp + (uint32_t)s * esz, cnt * esz);
    return out;
}

static XjsVal fn_TypedProto_iter_next(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal ta = xjs_obj_get(vm, this_v, "__a");
    uint32_t idx = (uint32_t)xjs_as_i32(xjs_obj_get(vm, this_v, "__i"));
    uint32_t len = 0;
    xjs_typed_info(vm, ta, NULL, &len, NULL, NULL, NULL);
    XjsVal r = xjs_new_object(vm);
    if (idx >= len) {
        xjs_obj_set(vm, r, "value", xjs_undefined());
        xjs_obj_set(vm, r, "done", xjs_bool(true));
        return r;
    }
    xjs_obj_set(vm, this_v, "__i", xjs_i32((int32_t)(idx + 1)));
    xjs_obj_set(vm, r, "value", xjs_obj_get_val(vm, ta, xjs_i32((int32_t)idx)));
    xjs_obj_set(vm, r, "done", xjs_bool(false));
    return r;
}

static XjsVal fn_TypedProto_iter_self(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)argc; (void)argv; return this_v;
}

static XjsVal fn_TypedProto_iter(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    XjsVal it = xjs_new_object(vm);
    xjs_obj_set(vm, it, "__a", this_v);
    xjs_obj_set(vm, it, "__i", xjs_i32(0));
    def_fn(vm, it, "next", fn_TypedProto_iter_next, NULL);
    xjs_obj_define_prop(vm, it, xjs_well_known_symbol(0), XJS_PROP_DEFAULT,
                        xjs_new_native_function(vm, fn_TypedProto_iter_self, NULL), xjs_undefined(), xjs_undefined());
    return it;
}

static XjsVal fn_TypedProto_forEach(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int mode = (int)(intptr_t)ud; /* 0=forEach, 1=map, 2=every, 3=some */
    uint8_t kind = 0; uint32_t len = 0;
    if (argc < 1 || !xjs_typed_info(vm, this_v, &kind, &len, NULL, NULL, NULL))
        return mode == 2 ? xjs_bool(true) : (mode == 3 ? xjs_bool(false) : xjs_undefined());
    XjsVal fn = argv[0], targ = argc > 1 ? argv[1] : xjs_undefined();
    XjsVal out = (mode == 1) ? xjs_new_typed_array(vm, kind, len) : xjs_undefined();
    for (uint32_t i = 0; i < len; i++) {
        XjsVal v = xjs_obj_get_val(vm, this_v, xjs_i32((int32_t)i));
        XjsVal a[3] = { v, xjs_i32((int32_t)i), this_v }, r = xjs_undefined();
        xjs_call(vm, fn, targ, 3, a, &r);
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (mode == 1) xjs_obj_set_val(vm, out, xjs_i32((int32_t)i), r);
        else if (mode == 2 && !xjs_as_bool(r)) return xjs_bool(false);
        else if (mode == 3 && xjs_as_bool(r)) return xjs_bool(true);
    }
    if (mode == 1) return out;
    if (mode == 2) return xjs_bool(true);
    if (mode == 3) return xjs_bool(false);
    return xjs_undefined();
}

static XjsVal fn_TypedProto_indexOf(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    int is_inc = (int)(intptr_t)ud;
    uint32_t len = 0;
    if (argc < 1 || !xjs_typed_info(vm, this_v, NULL, &len, NULL, NULL, NULL))
        return is_inc ? xjs_bool(false) : xjs_i32(-1);
    double target = xjs_as_f64(argv[0]);
    for (uint32_t i = 0; i < len; i++) {
        double v = xjs_as_f64(xjs_obj_get_val(vm, this_v, xjs_i32((int32_t)i)));
        if (v == target || (is_inc && isnan(v) && isnan(target)))
            return is_inc ? xjs_bool(true) : xjs_i32((int32_t)i);
    }
    return is_inc ? xjs_bool(false) : xjs_i32(-1);
}

static XjsVal fn_TypedProto_join(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv) {
    (void)ud;
    uint32_t len = 0;
    if (!xjs_typed_info(vm, this_v, NULL, &len, NULL, NULL, NULL)) return mk_str(vm, "");
    XjsVal arr = xjs_new_array(vm);
    for (uint32_t i = 0; i < len; i++) xjs_arr_push(vm, arr, xjs_obj_get_val(vm, this_v, xjs_i32((int32_t)i)));
    XjsVal jfn = xjs_obj_get(vm, arr, "join"), r = mk_str(vm, "");
    xjs_call(vm, jfn, arr, argc, argv, &r);
    return r;
}

void xjs_install_stdlib_extra(XjsVm *vm, XjsVal global_obj, XjsVal obj_proto) {
    (void)global_obj;

    /* RegExp */
    XjsVal re_ctor = xjs_new_native_ctor(vm, fn_RegExp_ctor, NULL, "RegExp");
    XjsVal re_proto = xjs_class_get_proto(vm, re_ctor);
    xjs_set_proto(vm, re_proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_REGEXP, re_proto);
    def_fn(vm, re_proto, "exec", fn_RegExpProto_exec, NULL);
    def_fn(vm, re_proto, "test", fn_RegExpProto_test, NULL);
    def_fn(vm, re_proto, "toString", fn_RegExpProto_toString, NULL);
    def_get(vm, re_proto, "global", fn_RegExpProto_flag_get, (void *)(intptr_t)'g');
    def_get(vm, re_proto, "ignoreCase", fn_RegExpProto_flag_get, (void *)(intptr_t)'i');
    def_get(vm, re_proto, "multiline", fn_RegExpProto_flag_get, (void *)(intptr_t)'m');
    def_get(vm, re_proto, "dotAll", fn_RegExpProto_flag_get, (void *)(intptr_t)'s');
    def_get(vm, re_proto, "unicode", fn_RegExpProto_flag_get, (void *)(intptr_t)'u');
    def_get(vm, re_proto, "sticky", fn_RegExpProto_flag_get, (void *)(intptr_t)'y');
    xjs_set_global(vm, "RegExp", re_ctor);

    /* ArrayBuffer & SharedArrayBuffer */
    XjsVal ab_ctor = xjs_new_native_ctor(vm, fn_ArrayBuffer_ctor, NULL, "ArrayBuffer");
    XjsVal ab_proto = xjs_class_get_proto(vm, ab_ctor);
    xjs_set_proto(vm, ab_proto, obj_proto);
    def_fn(vm, ab_proto, "slice", fn_TypedProto_slice, NULL);
    def_fn(vm, ab_ctor, "isView", fn_ArrayBuffer_isView, NULL);
    xjs_set_global(vm, "ArrayBuffer", ab_ctor);
    xjs_set_global(vm, "SharedArrayBuffer", ab_ctor);

    /* Shared TypedArray + DataView prototype */
    XjsVal ta_proto = xjs_new_object_proto(vm, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_TYPED, ta_proto);
    def_fn(vm, ta_proto, "subarray", fn_TypedProto_subarray, NULL);
    def_fn(vm, ta_proto, "slice", fn_TypedProto_slice, NULL);
    def_fn(vm, ta_proto, "set", fn_TypedProto_set, NULL);
    def_fn(vm, ta_proto, "forEach", fn_TypedProto_forEach, (void *)0);
    def_fn(vm, ta_proto, "map", fn_TypedProto_forEach, (void *)1);
    def_fn(vm, ta_proto, "every", fn_TypedProto_forEach, (void *)2);
    def_fn(vm, ta_proto, "some", fn_TypedProto_forEach, (void *)3);
    def_fn(vm, ta_proto, "indexOf", fn_TypedProto_indexOf, (void *)0);
    def_fn(vm, ta_proto, "includes", fn_TypedProto_indexOf, (void *)1);
    def_fn(vm, ta_proto, "join", fn_TypedProto_join, NULL);
    def_fn(vm, ta_proto, "values", fn_TypedProto_iter, NULL);
    xjs_obj_define_prop(vm, ta_proto, xjs_well_known_symbol(0), XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE,
                        xjs_new_native_function(vm, fn_TypedProto_iter, NULL), xjs_undefined(), xjs_undefined());
    def_fn(vm, ta_proto, "getInt8", fn_DataView_get, (void *)0);
    def_fn(vm, ta_proto, "getUint8", fn_DataView_get, (void *)1);
    def_fn(vm, ta_proto, "getInt16", fn_DataView_get, (void *)2);
    def_fn(vm, ta_proto, "getUint16", fn_DataView_get, (void *)3);
    def_fn(vm, ta_proto, "getInt32", fn_DataView_get, (void *)4);
    def_fn(vm, ta_proto, "getUint32", fn_DataView_get, (void *)5);
    def_fn(vm, ta_proto, "getFloat32", fn_DataView_get, (void *)6);
    def_fn(vm, ta_proto, "getFloat64", fn_DataView_get, (void *)7);
    def_fn(vm, ta_proto, "setInt8", fn_DataView_set, (void *)0);
    def_fn(vm, ta_proto, "setUint8", fn_DataView_set, (void *)1);
    def_fn(vm, ta_proto, "setInt16", fn_DataView_set, (void *)2);
    def_fn(vm, ta_proto, "setUint16", fn_DataView_set, (void *)3);
    def_fn(vm, ta_proto, "setInt32", fn_DataView_set, (void *)4);
    def_fn(vm, ta_proto, "setUint32", fn_DataView_set, (void *)5);
    def_fn(vm, ta_proto, "setFloat32", fn_DataView_set, (void *)6);
    def_fn(vm, ta_proto, "setFloat64", fn_DataView_set, (void *)7);

    static const struct { const char *name; uint8_t kind; } ta_list[12] = {
        {"Uint8Array", 0}, {"Int32Array", 1}, {"Float32Array", 2}, {"Float64Array", 3},
        {"Uint32Array", 4}, {"Int8Array", 5}, {"Uint8ClampedArray", 6}, {"Int16Array", 7},
        {"Uint16Array", 8}, {"BigInt64Array", 9}, {"BigUint64Array", 10}, {"DataView", 11}
    };
    for (int i = 0; i < 12; i++) {
        XjsVal c = xjs_new_native_ctor(vm, fn_TypedArray_ctor, (void *)(uintptr_t)ta_list[i].kind, ta_list[i].name);
        xjs_class_set_proto(vm, c, ta_proto);
        xjs_obj_set(vm, c, "BYTES_PER_ELEMENT", xjs_i32((int32_t)kind_elem_size(ta_list[i].kind)));
        xjs_set_global(vm, ta_list[i].name, c);
    }
}
