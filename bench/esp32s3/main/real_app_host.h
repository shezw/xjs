/*
 * XJS Engine
 * bench/esp32s3/main/real_app_host.h    2026-12-31
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

/*
 * Self-contained C11 Web DOM + Style + Event + Timer + Canvas2D + SLOT ABI v1
 * host harness for evaluating external JS application bundles identically on:
 *   - 100% Standalone Native XJS (`include/xjs.h`, no JIT)
 *   - 100% Standalone Native QuickJS (`quickjs.h`, `2026-06-04`)
 * across desktop and embedded targets without embedding business assets in XJS.
 */

#ifndef XJS_REAL_APP_HOST_H
#define XJS_REAL_APP_HOST_H

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if BENCH_ENGINE_XJS
typedef XjsVal RaJsVal;
#define RA_JS_UNDEF xjs_undefined()
#else
typedef JSValue RaJsVal;
#define RA_JS_UNDEF JS_UNDEFINED
#endif

#ifndef RA_HOOK_ALLOC
#define RA_HOOK_ALLOC(h, n)                   ((void)0)
#define RA_HOOK_FREE(h, n)                    ((void)0)
#define RA_HOOK_UNLINK(h, child)              ((void)0)
#define RA_HOOK_INSERT(h, parent, child, ref) ((void)0)
#define RA_HOOK_SET_ATTR(h, n, k, v, vl)      ((void)0)
#define RA_HOOK_REM_ATTR(h, n, k)             ((void)0)
#define RA_HOOK_SET_TEXT(h, n, s, len)        ((void)0)
#define RA_HOOK_SET_SCROLL(h, n, y)           ((void)0)
#endif

/* ─── FNV-1a 64-bit Deterministic Tree & Canvas2D Stream Checksum ────────── */

static inline uint64_t ra_fnv_mix(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static inline uint64_t ra_fnv_str(uint64_t h, const char *s) {
    return s ? ra_fnv_mix(h, s, strlen(s)) : h;
}

static inline uint64_t ra_fnv_i32(uint64_t h, int32_t v) {
    uint32_t u = (uint32_t)v;
    return ra_fnv_mix(h, &u, sizeof(u));
}

/* Quantize float coords to 1/1024 px so minor libm ULP differences don't drift */
static inline uint64_t ra_fnv_f64q(uint64_t h, double d) {
    int64_t q = (!isfinite(d)) ? INT64_MIN : (int64_t)llround(d * 1024.0);
    return ra_fnv_mix(h, &q, sizeof(q));
}

/* ─── LiteDom C11 Retained Tree + Style Map + Event Listeners ────────────── */

enum {
    RA_NODE_ELEMENT = 1,
    RA_NODE_TEXT    = 3,
    RA_NODE_COMMENT = 8,
};

typedef struct {
    char *name;
    char *value;
} RaAttr;

typedef struct {
    char    *type;
    bool     capture;
    bool     active;
    RaJsVal  fn;
} RaListener;

typedef struct RaHost RaHost;
typedef struct RaNode RaNode;
struct RaNode {
    uint8_t     kind;
    char       *tag;        /* lowercase tag for element */
    char       *tag_upper;  /* uppercase tagName for element */
    char       *text;       /* nodeValue for text / comment */
    RaNode     *parent;
    RaNode     *first_child;
    RaNode     *last_child;
    RaNode     *prev_sibling;
    RaNode     *next_sibling;
    RaAttr     *attrs;
    uint16_t    attr_count;
    uint16_t    attr_cap;
    RaAttr     *styles;
    uint16_t    style_count;
    uint16_t    style_cap;
    RaListener *listeners;
    uint16_t    listener_count;
    uint16_t    listener_cap;
    uint32_t    slot_id;
    uint32_t    trace_epoch;
    double      scroll_top;
    RaHost     *host;
    void       *ext_node;
    bool        ext_owned;
    bool        has_js_wrap;
    bool        has_style_wrap;
    bool        has_ctx2d_wrap;
    RaJsVal     js_wrap;
    RaJsVal     style_wrap;
    RaJsVal     ctx2d_wrap;
};

typedef struct {
    uint32_t id;
    bool     active;
    bool     repeat;
    double   interval_ms;
    double   due_ms;
    RaJsVal  fn;
} RaTimer;

/* ─── Aster SLOT ABI v1 Structures ───────────────────────────────────────── */

typedef struct {
    uint16_t name_str;
    uint16_t val_str;
} RaSlotAttrDef;

typedef struct {
    uint8_t  kind;
    uint8_t  attr_count;
    uint16_t parent_idx;
    uint16_t name_or_text;
    uint16_t static_class;
    uint16_t action_mask;
    uint16_t action_id;
    uint32_t attr_offset;
} RaSlotNodeDef;

typedef struct {
    uint16_t       node_count;
    uint16_t       slot_count;
    uint16_t       str_count;
    char          *str_blob;
    uint32_t      *str_offs;
    uint32_t      *str_lens;
    RaSlotNodeDef *nodes;
    RaSlotAttrDef *attrs;
    uint16_t      *slot_map;
    uint32_t      *free_bases;
    uint32_t       free_count;
    uint32_t       free_cap;
} RaSlotBlueprint;

typedef struct {
    RaNode  *node;
    uint32_t bp_id;
    uint16_t action_mask;
    uint16_t action_id;
    int32_t  item_key;
} RaSlotEntry;

typedef struct {
    int32_t  key;
    RaNode  *root;
    uint32_t base_slot;
} RaSlotListItem;

typedef struct {
    int32_t key;
    int32_t index;
} RaSlotKeyBucket;

typedef struct {
    uint32_t        list_slot;
    uint32_t        anchor_slot;
    uint32_t        bp_id;
    RaSlotListItem *items;
    uint32_t        count;
    uint32_t        cap;
    RaSlotListItem *pool;
    uint32_t        pool_count;
    uint32_t        pool_cap;
} RaSlotList;

typedef struct {
    uint32_t bp_id;
    RaNode  *root;
    uint32_t base_slot;
} RaSlotBranchEntry;

typedef struct {
    uint32_t           branch_id;
    uint32_t           active_bp;
    RaNode            *active_root;
    uint32_t           active_base;
    RaSlotBranchEntry *cached;
    uint32_t           cached_count;
    uint32_t           cached_cap;
} RaSlotBranch;

typedef struct {
    char *d;
} RaPath2D;

typedef struct RaHost RaHost;
struct RaHost {
#if BENCH_ENGINE_XJS
    XjsVm      *vm;
    uint16_t    node_cls;
    uint16_t    style_cls;
    uint16_t    ctx2d_cls;
    uint16_t    path2d_cls;
    XjsVal      node_proto;
    XjsVal      style_proto;
    XjsVal      ctx2d_proto;
    XjsVal      path2d_proto;
    XjsVal      event_proto;
    uint32_t    trace_epoch;
    void       *last_mark_fn;
    bool        shutting_down;
#else
    JSRuntime  *rt;
    JSContext  *ctx;
    JSClassID   node_cls;
    JSClassID   style_cls;
    JSClassID   ctx2d_cls;
    JSClassID   path2d_cls;
#endif
    void       *ext_ctx;
    RaNode    **all_nodes;
    uint32_t    all_nodes_len;
    uint32_t    all_nodes_cap;
    RaNode     *doc_root;
    RaNode     *app_root;

    RaPath2D  **all_paths;
    uint32_t    all_paths_len;
    uint32_t    all_paths_cap;

    RaTimer    *timers;
    uint32_t    timer_len;
    uint32_t    timer_cap;
    uint32_t    next_timer_id;
    double      now_ms;

    uint64_t    canvas_hash;
    uint32_t    canvas_ops;

    /* SLOT ABI v1 state */
    RaSlotBlueprint *bps;
    uint32_t         bp_count;
    uint32_t         bp_cap;
    RaSlotEntry     *slots;
    uint32_t         slot_count;
    uint32_t         slot_cap;
    RaSlotList      *lists;
    uint32_t         list_count;
    uint32_t         list_cap;
    RaSlotBranch    *branches;
    uint32_t         branch_count;
    uint32_t         branch_cap;
    bool             has_action_handler;
    RaJsVal          action_handler;

    int32_t         *sc_old_pos;
    int32_t         *sc_tails;
    int32_t         *sc_prev;
    uint8_t         *sc_in_lis;
    uint8_t         *sc_used_old;
    RaSlotListItem  *sc_next_items;
    uint32_t         sc_cap;
    RaSlotKeyBucket *sc_ht;
    uint32_t         sc_ht_cap;
    RaNode         **inst_nodes;
    uint32_t         inst_nodes_cap;
};

static char *ra_strdup_n(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1u);
    if (!p) return NULL;
    if (n) memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static RaNode *ra_node_alloc_ex(RaHost *h, uint8_t kind, const char *tag_or_text, size_t len, bool fire_hook) {
    RaNode *n = (RaNode *)calloc(1, sizeof(RaNode));
    if (!n) return NULL;
    n->host = h;
    n->kind = kind;
    n->js_wrap = RA_JS_UNDEF;
    n->style_wrap = RA_JS_UNDEF;
    n->ctx2d_wrap = RA_JS_UNDEF;
    if (kind == RA_NODE_ELEMENT) {
        n->tag = ra_strdup_n(tag_or_text, len);
        n->tag_upper = ra_strdup_n(tag_or_text, len);
        if (n->tag && n->tag_upper) {
            for (size_t i = 0; i < len; i++) {
                n->tag[i] = (char)tolower((unsigned char)n->tag[i]);
                n->tag_upper[i] = (char)toupper((unsigned char)n->tag_upper[i]);
            }
        }
    } else {
        n->text = ra_strdup_n(tag_or_text ? tag_or_text : "", len);
    }
    if (h->all_nodes_len == h->all_nodes_cap) {
        uint32_t ncap = h->all_nodes_cap ? h->all_nodes_cap * 2u : 256u;
        RaNode **arr = (RaNode **)realloc(h->all_nodes, (size_t)ncap * sizeof(RaNode *));
        if (!arr) { free(n->tag); free(n->tag_upper); free(n->text); free(n); return NULL; }
        h->all_nodes = arr;
        h->all_nodes_cap = ncap;
    }
    h->all_nodes[h->all_nodes_len++] = n;
    if (fire_hook) RA_HOOK_ALLOC(h, n);
    return n;
}

static RaNode *ra_node_alloc(RaHost *h, uint8_t kind, const char *tag_or_text, size_t len) {
    return ra_node_alloc_ex(h, kind, tag_or_text, len, true);
}

static void ra_node_unlink(RaNode *child) {
    RaNode *p = child ? child->parent : NULL;
    if (!p) return;
    if (child->prev_sibling) child->prev_sibling->next_sibling = child->next_sibling;
    else p->first_child = child->next_sibling;
    if (child->next_sibling) child->next_sibling->prev_sibling = child->prev_sibling;
    else p->last_child = child->prev_sibling;
    child->parent = NULL;
    child->prev_sibling = NULL;
    child->next_sibling = NULL;
    RA_HOOK_UNLINK(child->host, child);
}

static void ra_node_insert_before(RaNode *parent, RaNode *child, RaNode *ref) {
    if (!parent || !child || child == ref) return;
    if (ref && ref->parent != parent) ref = NULL;
    ra_node_unlink(child);
    child->parent = parent;
    if (!ref) {
        child->prev_sibling = parent->last_child;
        child->next_sibling = NULL;
        if (parent->last_child) parent->last_child->next_sibling = child;
        else parent->first_child = child;
        parent->last_child = child;
    } else {
        child->prev_sibling = ref->prev_sibling;
        child->next_sibling = ref;
        if (ref->prev_sibling) ref->prev_sibling->next_sibling = child;
        else parent->first_child = child;
        ref->prev_sibling = child;
    }
    RA_HOOK_INSERT(parent->host, parent, child, ref);
}

static void ra_kv_set(RaAttr **list, uint16_t *cnt, uint16_t *cap,
                      const char *k, size_t kl, const char *v, size_t vl) {
    for (uint16_t i = 0; i < *cnt; i++) {
        if (strlen((*list)[i].name) == kl && memcmp((*list)[i].name, k, kl) == 0) {
            if (strlen((*list)[i].value) == vl && memcmp((*list)[i].value, v, vl) == 0) return;
            free((*list)[i].value);
            (*list)[i].value = ra_strdup_n(v, vl);
            return;
        }
    }
    if (*cnt == *cap) {
        uint16_t ncap = *cap ? (uint16_t)(*cap * 2u) : 4u;
        RaAttr *na = (RaAttr *)realloc(*list, (size_t)ncap * sizeof(RaAttr));
        if (!na) return;
        *list = na;
        *cap = ncap;
    }
    (*list)[*cnt].name = ra_strdup_n(k, kl);
    (*list)[*cnt].value = ra_strdup_n(v, vl);
    (*cnt)++;
}

static void ra_kv_remove(RaAttr *list, uint16_t *cnt, const char *k, size_t kl) {
    for (uint16_t i = 0; i < *cnt; i++) {
        if (strlen(list[i].name) == kl && memcmp(list[i].name, k, kl) == 0) {
            free(list[i].name);
            free(list[i].value);
            for (uint16_t j = i; j + 1u < *cnt; j++) list[j] = list[j + 1u];
            (*cnt)--;
            return;
        }
    }
}

static const char *ra_kv_get(const RaAttr *list, uint16_t cnt, const char *k, size_t kl) {
    for (uint16_t i = 0; i < cnt; i++) {
        if (strlen(list[i].name) == kl && memcmp(list[i].name, k, kl) == 0) {
            return list[i].value;
        }
    }
    return NULL;
}

static void ra_style_sync_attr(RaNode *n);

static void ra_style_parse_csstext(RaNode *n, const char *css, size_t len) {
    for (uint16_t i = 0; i < n->style_count; i++) {
        free(n->styles[i].name);
        free(n->styles[i].value);
    }
    n->style_count = 0;
    size_t pos = 0;
    while (pos < len) {
        size_t semi = pos;
        while (semi < len && css[semi] != ';') semi++;
        size_t colon = pos;
        while (colon < semi && css[colon] != ':') colon++;
        if (colon < semi) {
            size_t ks = pos, ke = colon;
            while (ks < ke && isspace((unsigned char)css[ks])) ks++;
            while (ke > ks && isspace((unsigned char)css[ke - 1u])) ke--;
            size_t vs = colon + 1u, ve = semi;
            while (vs < ve && isspace((unsigned char)css[vs])) vs++;
            while (ve > vs && isspace((unsigned char)css[ve - 1u])) ve--;
            if (ke > ks && ve > vs) {
                ra_kv_set(&n->styles, &n->style_count, &n->style_cap, css + ks, ke - ks, css + vs, ve - vs);
            }
        }
        pos = semi + 1u;
    }
    ra_style_sync_attr(n);
}

static void ra_style_sync_attr(RaNode *n) {
    if (n->style_count == 0) {
        ra_kv_remove(n->attrs, &n->attr_count, "style", 5u);
        RA_HOOK_REM_ATTR(n->host, n, "style");
        return;
    }
    char buf[512];
    size_t pos = 0;
    for (uint16_t i = 0; i < n->style_count; i++) {
        size_t kl = strlen(n->styles[i].name);
        size_t vl = strlen(n->styles[i].value);
        if (vl == 0) continue;
        if (pos > 0 && pos + 1u < sizeof(buf)) buf[pos++] = ';';
        if (pos + kl + 1u + vl < sizeof(buf)) {
            memcpy(buf + pos, n->styles[i].name, kl);
            pos += kl;
            buf[pos++] = ':';
            memcpy(buf + pos, n->styles[i].value, vl);
            pos += vl;
        }
    }
    if (pos == 0) {
        ra_kv_remove(n->attrs, &n->attr_count, "style", 5u);
        RA_HOOK_REM_ATTR(n->host, n, "style");
    } else {
        buf[pos] = '\0';
        ra_kv_set(&n->attrs, &n->attr_count, &n->attr_cap, "style", 5u, buf, pos);
        RA_HOOK_SET_ATTR(n->host, n, "style", buf, pos);
    }
}

static void ra_style_set_prop(RaNode *n, const char *k, size_t kl, const char *v, size_t vl) {
    /* Normalize camelCase like overflowY -> overflow-y */
    char norm[64];
    size_t nl = 0;
    for (size_t i = 0; i < kl && nl + 2u < sizeof(norm); i++) {
        unsigned char c = (unsigned char)k[i];
        if (c >= 'A' && c <= 'Z' && !(i == 0 && kl >= 2 && k[0] == '-' && k[1] == '-')) {
            norm[nl++] = '-';
            norm[nl++] = (char)(c - 'A' + 'a');
        } else {
            norm[nl++] = (char)c;
        }
    }
    if (vl == 0) ra_kv_remove(n->styles, &n->style_count, norm, nl);
    else ra_kv_set(&n->styles, &n->style_count, &n->style_cap, norm, nl, v, vl);
    ra_style_sync_attr(n);
}

static void ra_node_set_attr(RaNode *n, const char *k, size_t kl, const char *v, size_t vl) {
    if (!n || n->kind != RA_NODE_ELEMENT) return;
    if (kl == 5u && memcmp(k, "style", 5u) == 0) {
        ra_style_parse_csstext(n, v, vl);
        return;
    }
    ra_kv_set(&n->attrs, &n->attr_count, &n->attr_cap, k, kl, v, vl);
    char kbuf[128];
    if (kl < sizeof(kbuf)) {
        memcpy(kbuf, k, kl);
        kbuf[kl] = '\0';
        RA_HOOK_SET_ATTR(n->host, n, kbuf, v, vl);
    }
}

static void ra_node_remove_attr(RaNode *n, const char *k, size_t kl) {
    if (!n || n->kind != RA_NODE_ELEMENT) return;
    if (kl == 5u && memcmp(k, "style", 5u) == 0) {
        for (uint16_t i = 0; i < n->style_count; i++) {
            free(n->styles[i].name);
            free(n->styles[i].value);
        }
        n->style_count = 0;
    }
    ra_kv_remove(n->attrs, &n->attr_count, k, kl);
    char kbuf[128];
    if (kl < sizeof(kbuf)) {
        memcpy(kbuf, k, kl);
        kbuf[kl] = '\0';
        RA_HOOK_REM_ATTR(n->host, n, kbuf);
    }
}

static void ra_node_set_raw_text(RaNode *n, const char *s, size_t len) {
    free(n->text);
    n->text = ra_strdup_n(s ? s : "", len);
    RA_HOOK_SET_TEXT(n->host, n, n->text, len);
}

static void ra_node_set_text_content(RaHost *h, RaNode *n, const char *s, size_t len) {
    if (!n) return;
    if (n->kind != RA_NODE_ELEMENT) {
        ra_node_set_raw_text(n, s, len);
        return;
    }
    if (n->first_child && n->first_child == n->last_child && n->first_child->kind == RA_NODE_TEXT) {
        if (len == 0) {
            ra_node_unlink(n->first_child);
        } else {
            ra_node_set_raw_text(n->first_child, s, len);
        }
        return;
    }
    while (n->first_child) ra_node_unlink(n->first_child);
    if (len > 0) {
        RaNode *tn = ra_node_alloc(h, RA_NODE_TEXT, s, len);
        if (tn) ra_node_insert_before(n, tn, NULL);
    }
}

static void ra_node_toggle_class(RaNode *n, const char *tok, size_t tl, bool add) {
    if (!n || n->kind != RA_NODE_ELEMENT || !tl) return;
    const char *cur = ra_kv_get(n->attrs, n->attr_count, "class", 5u);
    size_t cl = cur ? strlen(cur) : 0u;
    char buf[256];
    size_t out_len = 0;
    bool found = false;
    size_t i = 0;
    while (i < cl) {
        while (i < cl && cur[i] == ' ') i++;
        size_t s = i;
        while (i < cl && cur[i] != ' ') i++;
        size_t l = i - s;
        if (!l) break;
        if (l == tl && memcmp(cur + s, tok, tl) == 0) {
            found = true;
            if (!add) continue;
        }
        if (out_len > 0 && out_len + 1u < sizeof(buf)) buf[out_len++] = ' ';
        if (out_len + l < sizeof(buf)) { memcpy(buf + out_len, cur + s, l); out_len += l; }
    }
    if (add && !found) {
        if (out_len > 0 && out_len + 1u < sizeof(buf)) buf[out_len++] = ' ';
        if (out_len + tl < sizeof(buf)) { memcpy(buf + out_len, tok, tl); out_len += tl; }
    }
    ra_node_set_attr(n, "class", 5u, buf, out_len);
}

static bool ra_has_class_tok(const RaNode *n, const char *tok, size_t tl) {
    const char *cur = ra_kv_get(n->attrs, n->attr_count, "class", 5u);
    if (!cur) return false;
    size_t cl = strlen(cur), i = 0;
    while (i < cl) {
        while (i < cl && cur[i] == ' ') i++;
        size_t s = i;
        while (i < cl && cur[i] != ' ') i++;
        if (i - s == tl && memcmp(cur + s, tok, tl) == 0) return true;
    }
    return false;
}

static bool ra_match_simple_sel(const RaNode *n, const char *sel, size_t len) {
    if (!n || n->kind != RA_NODE_ELEMENT || !len) return false;
    if (sel[0] == '#') {
        const char *id = ra_kv_get(n->attrs, n->attr_count, "id", 2u);
        return id && strlen(id) == len - 1u && memcmp(id, sel + 1u, len - 1u) == 0;
    }
    if (sel[0] == '.') {
        return ra_has_class_tok(n, sel + 1u, len - 1u);
    }
    const char *dot = (const char *)memchr(sel, '.', len);
    if (dot) {
        size_t tl = (size_t)(dot - sel);
        size_t cl = len - tl - 1u;
        return strlen(n->tag) == tl && memcmp(n->tag, sel, tl) == 0 && ra_has_class_tok(n, dot + 1u, cl);
    }
    return strlen(n->tag) == len && memcmp(n->tag, sel, len) == 0;
}

static void ra_query_collect(RaNode *root, const char *sel, size_t len,
                             RaNode **out, uint32_t *cnt, uint32_t max_out) {
    for (RaNode *c = root ? root->first_child : NULL; c; c = c->next_sibling) {
        if (c->kind == RA_NODE_ELEMENT) {
            if (ra_match_simple_sel(c, sel, len)) {
                if (*cnt < max_out) out[(*cnt)++] = c;
                if (max_out == 1u) return;
            }
            ra_query_collect(c, sel, len, out, cnt, max_out);
            if (*cnt >= max_out && max_out == 1u) return;
        }
    }
}

static RaNode *ra_query_one(RaNode *root, const char *sel) {
    RaNode *hit = NULL;
    uint32_t cnt = 0;
    ra_query_collect(root, sel, strlen(sel), &hit, &cnt, 1u);
    return cnt ? hit : NULL;
}

static void ra_count_and_hash_dom(const RaNode *n, uint32_t *out_nodes, uint64_t *h) {
    if (!n) return;
    (*out_nodes)++;
    if (n->kind == RA_NODE_ELEMENT) {
        *h = ra_fnv_mix(*h, "<", 1u);
        *h = ra_fnv_str(*h, n->tag);
        for (uint16_t i = 0; i < n->attr_count; i++) {
            /* Normalize order-independent check for non-empty attrs */
            *h = ra_fnv_mix(*h, " ", 1u);
            *h = ra_fnv_str(*h, n->attrs[i].name);
            *h = ra_fnv_mix(*h, "=", 1u);
            *h = ra_fnv_str(*h, n->attrs[i].value);
        }
        *h = ra_fnv_mix(*h, ">", 1u);
        for (const RaNode *c = n->first_child; c; c = c->next_sibling) {
            ra_count_and_hash_dom(c, out_nodes, h);
        }
        *h = ra_fnv_mix(*h, "</", 2u);
        *h = ra_fnv_str(*h, n->tag);
        *h = ra_fnv_mix(*h, ">", 1u);
    } else if (n->kind == RA_NODE_TEXT) {
        if (n->text && n->text[0]) *h = ra_fnv_str(*h, n->text);
    }
}

static void ra_collect_text(const RaNode *n, char *buf, size_t cap, size_t *pos) {
    if (!n) return;
    if (n->kind == RA_NODE_TEXT && n->text) {
        size_t l = strlen(n->text);
        if (*pos + l < cap) { memcpy(buf + *pos, n->text, l); *pos += l; buf[*pos] = '\0'; }
        return;
    }
    for (const RaNode *c = n->first_child; c; c = c->next_sibling) {
        ra_collect_text(c, buf, cap, pos);
    }
}

static RaNode *ra_node_clone_rec(RaHost *h, const RaNode *src, bool deep) {
    if (!src) return NULL;
    RaNode *cp = (src->kind == RA_NODE_ELEMENT)
                     ? ra_node_alloc(h, RA_NODE_ELEMENT, src->tag, strlen(src->tag))
                     : ra_node_alloc(h, src->kind, src->text ? src->text : "", src->text ? strlen(src->text) : 0u);
    for (uint16_t i = 0; i < src->attr_count; i++) {
        ra_node_set_attr(cp, src->attrs[i].name, strlen(src->attrs[i].name),
                         src->attrs[i].value, strlen(src->attrs[i].value));
    }
    if (deep) {
        for (const RaNode *c = src->first_child; c; c = c->next_sibling) {
            RaNode *cc = ra_node_clone_rec(h, c, true);
            if (cc) ra_node_insert_before(cp, cc, NULL);
        }
    }
    return cp;
}

/* ─── Engine-Neutral SLOT ABI v1 Core Operations ─────────────────────────── */

static inline uint16_t ra_rd_u16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static inline uint32_t ra_rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool ra_slot_reserve(RaHost *h, uint32_t needed) {
    if (needed <= h->slot_cap) return true;
    uint32_t ncap = h->slot_cap ? h->slot_cap : 256u;
    while (ncap < needed) ncap *= 2u;
    RaSlotEntry *ns = (RaSlotEntry *)realloc(h->slots, (size_t)ncap * sizeof(RaSlotEntry));
    if (!ns) return false;
    memset(ns + h->slot_cap, 0, (size_t)(ncap - h->slot_cap) * sizeof(RaSlotEntry));
    h->slots = ns;
    h->slot_cap = ncap;
    return true;
}

static inline RaSlotEntry *ra_slot_get(RaHost *h, uint32_t sid) {
    if (sid == 0 || sid > h->slot_count) return NULL;
    return h->slots[sid].node ? &h->slots[sid] : NULL;
}

static int32_t ra_slot_define_bp_bytes(RaHost *h, const uint8_t *buf, size_t len) {
    if (!buf || len < 20u || buf[0] != 'A' || buf[1] != 'S' || buf[2] != 'T' || buf[3] != 'B') return -1;
    uint16_t ver        = ra_rd_u16(buf + 4);
    uint16_t node_count = ra_rd_u16(buf + 8);
    uint16_t slot_count = ra_rd_u16(buf + 10);
    uint16_t str_count  = ra_rd_u16(buf + 12);
    uint32_t str_bytes  = ra_rd_u32(buf + 14);
    if (ver != 1u || node_count == 0) return -1;
    size_t pos = 20u + ((size_t)str_count + 1u) * 4u;
    if (pos + str_bytes > len) return -1;

    if (h->bp_count == h->bp_cap) {
        uint32_t ncap = h->bp_cap ? h->bp_cap * 2u : 16u;
        RaSlotBlueprint *nb = (RaSlotBlueprint *)realloc(h->bps, (size_t)ncap * sizeof(RaSlotBlueprint));
        if (!nb) return -1;
        h->bps = nb;
        h->bp_cap = ncap;
    }
    uint32_t bp_id = ++h->bp_count;
    RaSlotBlueprint *bp = &h->bps[bp_id - 1u];
    memset(bp, 0, sizeof(*bp));
    bp->node_count = node_count;
    bp->slot_count = slot_count;
    bp->str_count  = str_count;
    bp->str_offs   = (uint32_t *)malloc(((size_t)str_count + 1u) * sizeof(uint32_t));
    bp->str_lens   = (uint32_t *)malloc(((size_t)str_count + 1u) * sizeof(uint32_t));
    bp->str_blob   = (char *)malloc((size_t)str_bytes + 1u);
    bp->nodes      = (RaSlotNodeDef *)calloc(node_count, sizeof(RaSlotNodeDef));
    bp->slot_map   = slot_count ? (uint16_t *)malloc((size_t)slot_count * sizeof(uint16_t)) : NULL;

    for (uint16_t i = 0; i <= str_count; i++) bp->str_offs[i] = ra_rd_u32(buf + 20u + (size_t)i * 4u);
    for (uint16_t i = 0; i < str_count; i++)  bp->str_lens[i] = bp->str_offs[i + 1u] - bp->str_offs[i];
    if (str_bytes) memcpy(bp->str_blob, buf + pos, str_bytes);
    bp->str_blob[str_bytes] = '\0';
    pos += str_bytes;

    size_t scan = pos;
    uint32_t total_attrs = 0;
    for (uint16_t i = 0; i < node_count; i++) {
        if (scan + 12u > len) return -1;
        uint8_t ac = buf[scan + 1u];
        total_attrs += ac;
        scan += 12u + (size_t)ac * 4u;
    }
    if (total_attrs) bp->attrs = (RaSlotAttrDef *)malloc((size_t)total_attrs * sizeof(RaSlotAttrDef));
    uint32_t aoff = 0;
    for (uint16_t i = 0; i < node_count; i++) {
        RaSlotNodeDef *nd = &bp->nodes[i];
        nd->kind         = buf[pos];
        nd->attr_count   = buf[pos + 1u];
        nd->parent_idx   = ra_rd_u16(buf + pos + 2u);
        nd->name_or_text = ra_rd_u16(buf + pos + 4u);
        nd->static_class = ra_rd_u16(buf + pos + 6u);
        nd->action_mask  = ra_rd_u16(buf + pos + 8u);
        nd->action_id    = ra_rd_u16(buf + pos + 10u);
        nd->attr_offset  = aoff;
        pos += 12u;
        for (uint8_t a = 0; a < nd->attr_count; a++) {
            bp->attrs[aoff].name_str = ra_rd_u16(buf + pos);
            bp->attrs[aoff].val_str  = ra_rd_u16(buf + pos + 2u);
            aoff++;
            pos += 4u;
        }
    }
    for (uint16_t s = 0; s < slot_count; s++) {
        bp->slot_map[s] = ra_rd_u16(buf + pos);
        pos += 2u;
    }
    return (int32_t)bp_id;
}

static bool ra_slot_instantiate_bp(RaHost *h, uint32_t bp_id, RaNode *parent_node, RaNode *anchor,
                                   int32_t item_key, RaNode **out_root, uint32_t *out_base) {
    if (bp_id == 0 || bp_id > h->bp_count) return false;
    RaSlotBlueprint *bp = &h->bps[bp_id - 1u];
    if (bp->node_count > h->inst_nodes_cap) {
        uint32_t ncap = h->inst_nodes_cap ? h->inst_nodes_cap * 2u : 64u;
        while (ncap < bp->node_count) ncap *= 2u;
        RaNode **nn = (RaNode **)realloc(h->inst_nodes, (size_t)ncap * sizeof(RaNode *));
        if (!nn) return false;
        h->inst_nodes = nn;
        h->inst_nodes_cap = ncap;
    }
    uint32_t base = 0;
    if (bp->slot_count > 0) {
        if (bp->free_count > 0) {
            base = bp->free_bases[--bp->free_count];
        } else {
            if (!ra_slot_reserve(h, h->slot_count + (uint32_t)bp->slot_count + 1u)) return false;
            base = h->slot_count + 1u;
            h->slot_count += bp->slot_count;
        }
    }
    RaNode **nodes = h->inst_nodes;
    for (uint16_t i = 0; i < bp->node_count; i++) {
        const RaSlotNodeDef *nd = &bp->nodes[i];
        const char *sp = nd->name_or_text < bp->str_count ? (bp->str_blob + bp->str_offs[nd->name_or_text]) : "";
        size_t sl = nd->name_or_text < bp->str_count ? bp->str_lens[nd->name_or_text] : 0u;
        RaNode *n = NULL;
        if (nd->kind == 0 || nd->kind == 1) {
            n = ra_node_alloc(h, RA_NODE_ELEMENT, sp, sl);
            if (nd->static_class != 0xFFFFu && nd->static_class < bp->str_count && bp->str_lens[nd->static_class]) {
                ra_node_set_attr(n, "class", 5u, bp->str_blob + bp->str_offs[nd->static_class],
                                 bp->str_lens[nd->static_class]);
            }
            for (uint8_t a = 0; a < nd->attr_count; a++) {
                const RaSlotAttrDef *ad = &bp->attrs[nd->attr_offset + a];
                ra_node_set_attr(n, bp->str_blob + bp->str_offs[ad->name_str], bp->str_lens[ad->name_str],
                                 bp->str_blob + bp->str_offs[ad->val_str], bp->str_lens[ad->val_str]);
            }
        } else if (nd->kind == 2) {
            n = ra_node_alloc(h, RA_NODE_TEXT, sp, sl);
        } else {
            n = ra_node_alloc(h, RA_NODE_COMMENT, sp, sl);
        }
        nodes[i] = n;
        if (nd->parent_idx != 0xFFFFu && nd->parent_idx < i) {
            ra_node_insert_before(nodes[nd->parent_idx], n, NULL);
        }
    }
    for (uint16_t s = 0; s < bp->slot_count; s++) {
        uint16_t nidx = bp->slot_map[s];
        const RaSlotNodeDef *nd = &bp->nodes[nidx];
        uint32_t sid = base + s;
        nodes[nidx]->slot_id = sid;
        h->slots[sid] = (RaSlotEntry){
            .node = nodes[nidx],
            .bp_id = bp_id,
            .action_mask = nd->action_mask,
            .action_id = nd->action_id,
            .item_key = item_key,
        };
    }
    if (parent_node) ra_node_insert_before(parent_node, nodes[0], anchor);
    *out_root = nodes[0];
    *out_base = base;
    return true;
}

static void ra_slot_destroy_inst_core(RaHost *h, uint32_t bp_id, uint32_t base_slot, RaNode *known_root) {
    if (bp_id == 0 || bp_id > h->bp_count) return;
    RaSlotBlueprint *bp = &h->bps[bp_id - 1u];
    RaNode *root = known_root;
    if (!root && bp->slot_count > 0 && base_slot > 0 && base_slot <= h->slot_count && bp->slot_map[0] == 0) {
        root = h->slots[base_slot].node;
    }
    if (root) ra_node_unlink(root);
    if (bp->slot_count > 0 && base_slot > 0 && base_slot + bp->slot_count - 1u <= h->slot_count) {
        for (uint16_t s = 0; s < bp->slot_count; s++) {
            uint32_t sid = base_slot + s;
            if (h->slots[sid].node) h->slots[sid].node->slot_id = 0;
            memset(&h->slots[sid], 0, sizeof(RaSlotEntry));
        }
        if (bp->free_count == bp->free_cap) {
            uint32_t ncap = bp->free_cap ? bp->free_cap * 2u : 64u;
            uint32_t *nf = (uint32_t *)realloc(bp->free_bases, (size_t)ncap * sizeof(uint32_t));
            if (nf) { bp->free_bases = nf; bp->free_cap = ncap; }
        }
        if (bp->free_count < bp->free_cap) bp->free_bases[bp->free_count++] = base_slot;
    }
}

static inline uint32_t ra_key_hash(int32_t k) {
    uint32_t x = (uint32_t)k;
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static uint32_t ra_slot_list_sync_core(RaHost *h, uint32_t list_slot, uint32_t bp_id,
                                       const int32_t *keys, uint32_t count,
                                       uint32_t *out_bases, uint8_t *out_flags,
                                       uint32_t anchor_slot) {
    RaSlotEntry *le = ra_slot_get(h, list_slot);
    if (!le || !bp_id || bp_id > h->bp_count) return 0;
    RaNode *parent = le->node;
    RaNode *tail_anchor = anchor_slot ? (ra_slot_get(h, anchor_slot) ? ra_slot_get(h, anchor_slot)->node : NULL) : NULL;

    RaSlotList *lst = NULL;
    for (uint32_t i = 0; i < h->list_count; i++) {
        if (h->lists[i].list_slot == list_slot && h->lists[i].anchor_slot == anchor_slot) {
            lst = &h->lists[i];
            break;
        }
    }
    if (!lst) {
        if (h->list_count == h->list_cap) {
            uint32_t ncap = h->list_cap ? h->list_cap * 2u : 8u;
            h->lists = (RaSlotList *)realloc(h->lists, (size_t)ncap * sizeof(RaSlotList));
            h->list_cap = ncap;
        }
        lst = &h->lists[h->list_count++];
        memset(lst, 0, sizeof(*lst));
        lst->list_slot = list_slot;
        lst->anchor_slot = anchor_slot;
        lst->bp_id = bp_id;
    }

    uint32_t old_n = lst->count;
    uint32_t need = count > old_n ? count : old_n;
    if (need < 16u) need = 16u;
    if (need > h->sc_cap) {
        uint32_t cap = h->sc_cap ? h->sc_cap : 64u;
        while (cap < need) cap *= 2u;
        h->sc_old_pos    = (int32_t *)realloc(h->sc_old_pos, (size_t)cap * sizeof(int32_t));
        h->sc_tails      = (int32_t *)realloc(h->sc_tails, (size_t)cap * sizeof(int32_t));
        h->sc_prev       = (int32_t *)realloc(h->sc_prev, (size_t)cap * sizeof(int32_t));
        h->sc_in_lis     = (uint8_t *)realloc(h->sc_in_lis, (size_t)cap);
        h->sc_used_old   = (uint8_t *)realloc(h->sc_used_old, (size_t)cap);
        h->sc_next_items = (RaSlotListItem *)realloc(h->sc_next_items, (size_t)cap * sizeof(RaSlotListItem));
        h->sc_cap = cap;
    }
    uint32_t ht_need = old_n * 2u + 8u, ht_cap = 32u;
    while (ht_cap < ht_need) ht_cap *= 2u;
    if (ht_cap > h->sc_ht_cap) {
        h->sc_ht = (RaSlotKeyBucket *)realloc(h->sc_ht, (size_t)ht_cap * sizeof(RaSlotKeyBucket));
        h->sc_ht_cap = ht_cap;
    }
    if (count > lst->cap) {
        uint32_t ncap = lst->cap ? lst->cap : 64u;
        while (ncap < count) ncap *= 2u;
        lst->items = (RaSlotListItem *)realloc(lst->items, (size_t)ncap * sizeof(RaSlotListItem));
        lst->cap = ncap;
    }

    uint32_t ht_mask = ht_cap - 1u;
    for (uint32_t i = 0; i < ht_cap; i++) h->sc_ht[i].index = -1;
    for (uint32_t i = 0; i < old_n; i++) {
        h->sc_used_old[i] = 0;
        uint32_t b = ra_key_hash(lst->items[i].key) & ht_mask;
        while (h->sc_ht[b].index != -1) b = (b + 1u) & ht_mask;
        h->sc_ht[b].key = lst->items[i].key;
        h->sc_ht[b].index = (int32_t)i;
    }

    uint32_t tails_len = 0;
    for (uint32_t i = 0; i < count; i++) {
        int32_t k = keys[i], found = -1;
        if (old_n) {
            uint32_t b = ra_key_hash(k) & ht_mask;
            while (h->sc_ht[b].index != -1) {
                int32_t cand = h->sc_ht[b].index;
                if (h->sc_ht[b].key == k && !h->sc_used_old[cand]) { found = cand; break; }
                b = (b + 1u) & ht_mask;
            }
        }
        h->sc_old_pos[i] = found;
        h->sc_in_lis[i] = 0;
        if (found >= 0) {
            h->sc_used_old[found] = 1;
            uint32_t lo = 0, hi = tails_len;
            while (lo < hi) {
                uint32_t mid = lo + (hi - lo) / 2u;
                if (h->sc_old_pos[h->sc_tails[mid]] < found) lo = mid + 1u;
                else hi = mid;
            }
            h->sc_prev[i] = lo > 0 ? h->sc_tails[lo - 1u] : -1;
            h->sc_tails[lo] = (int32_t)i;
            if (lo == tails_len) ++tails_len;
        }
    }
    if (tails_len > 0) {
        int32_t cur = h->sc_tails[tails_len - 1u];
        while (cur >= 0) { h->sc_in_lis[cur] = 1; cur = h->sc_prev[cur]; }
    }

    for (uint32_t i = 0; i < old_n; i++) {
        if (!h->sc_used_old[i]) {
            RaSlotListItem it = lst->items[i];
            if (it.root) ra_node_unlink(it.root);
            if (lst->pool_count < 256u) {
                if (lst->pool_count == lst->pool_cap) {
                    uint32_t pcap = lst->pool_cap ? lst->pool_cap * 2u : 32u;
                    lst->pool = (RaSlotListItem *)realloc(lst->pool, (size_t)pcap * sizeof(RaSlotListItem));
                    lst->pool_cap = pcap;
                }
                lst->pool[lst->pool_count++] = it;
            } else {
                ra_slot_destroy_inst_core(h, bp_id, it.base_slot, it.root);
            }
        }
    }

    RaNode *anchor = tail_anchor;
    uint32_t created_cnt = 0, moved_cnt = 0;
    for (int64_t idx = (int64_t)count - 1; idx >= 0; --idx) {
        uint32_t i = (uint32_t)idx;
        int32_t old_i = h->sc_old_pos[i];
        RaSlotListItem item;
        if (old_i >= 0) {
            item = lst->items[old_i];
            if (!h->sc_in_lis[i]) {
                ra_node_insert_before(parent, item.root, anchor);
                ++moved_cnt;
            }
            if (out_flags) out_flags[i] = 0;
        } else {
            if (lst->pool_count > 0) {
                item = lst->pool[--lst->pool_count];
                item.key = keys[i];
                ra_node_insert_before(parent, item.root, anchor);
            } else {
                RaNode *root = NULL;
                uint32_t base = 0;
                if (!ra_slot_instantiate_bp(h, bp_id, parent, anchor, keys[i], &root, &base)) break;
                item = (RaSlotListItem){ .key = keys[i], .root = root, .base_slot = base };
            }
            ++created_cnt;
            if (out_flags) out_flags[i] = 1;
        }
        h->sc_next_items[i] = item;
        out_bases[i] = item.base_slot;
        anchor = item.root;
    }
    if (count) memcpy(lst->items, h->sc_next_items, (size_t)count * sizeof(RaSlotListItem));
    lst->count = count;
    return (created_cnt & 0xFFFFu) | ((moved_cnt & 0xFFFFu) << 16);
}

static uint32_t ra_slot_branch_switch_core(RaHost *h, uint32_t branch_id, uint32_t parent_slot,
                                           uint32_t anchor_slot, uint32_t active_bp, uint32_t mode) {
    RaSlotEntry *pe = ra_slot_get(h, parent_slot);
    if (!pe) return 0;
    RaNode *parent_node = pe->node;
    RaNode *anchor = anchor_slot ? (ra_slot_get(h, anchor_slot) ? ra_slot_get(h, anchor_slot)->node : NULL) : NULL;

    RaSlotBranch *br = NULL;
    for (uint32_t i = 0; i < h->branch_count; i++) {
        if (h->branches[i].branch_id == branch_id) { br = &h->branches[i]; break; }
    }
    if (!br) {
        if (h->branch_count == h->branch_cap) {
            uint32_t ncap = h->branch_cap ? h->branch_cap * 2u : 8u;
            h->branches = (RaSlotBranch *)realloc(h->branches, (size_t)ncap * sizeof(RaSlotBranch));
            h->branch_cap = ncap;
        }
        br = &h->branches[h->branch_count++];
        memset(br, 0, sizeof(*br));
        br->branch_id = branch_id;
    }
    if (br->active_bp == active_bp && !(mode == 0u && active_bp == 0u && br->cached_count > 0)) {
        return br->active_base;
    }
    if (br->active_bp && br->active_root) {
        if (mode == 1u) { /* KEEP */
            ra_node_unlink(br->active_root);
            bool already = false;
            for (uint32_t i = 0; i < br->cached_count; i++) {
                if (br->cached[i].bp_id == br->active_bp) { already = true; break; }
            }
            if (!already) {
                if (br->cached_count == br->cached_cap) {
                    uint32_t ncap = br->cached_cap ? br->cached_cap * 2u : 4u;
                    br->cached = (RaSlotBranchEntry *)realloc(br->cached, (size_t)ncap * sizeof(RaSlotBranchEntry));
                    br->cached_cap = ncap;
                }
                br->cached[br->cached_count++] = (RaSlotBranchEntry){
                    .bp_id = br->active_bp, .root = br->active_root, .base_slot = br->active_base
                };
            }
        } else { /* DISPOSE */
            for (uint32_t i = 0; i < br->cached_count; i++) {
                if (br->cached[i].root == br->active_root) {
                    br->cached[i] = br->cached[--br->cached_count];
                    break;
                }
            }
            ra_slot_destroy_inst_core(h, br->active_bp, br->active_base, br->active_root);
        }
    }
    br->active_bp = 0;
    br->active_root = NULL;
    br->active_base = 0;

    if (!active_bp) {
        if (mode == 0u && br->cached_count > 0) {
            for (uint32_t i = 0; i < br->cached_count; i++) {
                ra_slot_destroy_inst_core(h, br->cached[i].bp_id, br->cached[i].base_slot, br->cached[i].root);
            }
            br->cached_count = 0;
        }
        return 0;
    }
    for (uint32_t i = 0; i < br->cached_count; i++) {
        if (br->cached[i].bp_id == active_bp) {
            br->active_bp = active_bp;
            br->active_root = br->cached[i].root;
            br->active_base = br->cached[i].base_slot;
            ra_node_insert_before(parent_node, br->active_root, anchor);
            return br->active_base;
        }
    }
    RaNode *root = NULL;
    uint32_t base = 0;
    if (!ra_slot_instantiate_bp(h, active_bp, parent_node, anchor, 0, &root, &base)) return 0;
    br->active_bp = active_bp;
    br->active_root = root;
    br->active_base = base;
    return base;
}

static RaPath2D *ra_path2d_alloc(RaHost *h, const char *d, size_t len) {
    RaPath2D *p = (RaPath2D *)calloc(1, sizeof(RaPath2D));
    if (!p) return NULL;
    p->d = ra_strdup_n(d ? d : "", len);
    if (h->all_paths_len == h->all_paths_cap) {
        uint32_t ncap = h->all_paths_cap ? h->all_paths_cap * 2u : 64u;
        h->all_paths = (RaPath2D **)realloc(h->all_paths, (size_t)ncap * sizeof(RaPath2D *));
        h->all_paths_cap = ncap;
    }
    h->all_paths[h->all_paths_len++] = p;
    return p;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Engine-Specific Native Bindings:
 *   1) BENCH_ENGINE_XJS -> 100% Standalone Native `include/xjs.h`
 *   2) BENCH_ENGINE_QJS -> 100% Standalone Native `quickjs.h`
 * ═══════════════════════════════════════════════════════════════════════════ */

#if BENCH_ENGINE_XJS

static void ra_xjs_trace_subtree(RaNode *n, uint32_t ep, XjsMarkFn mark, void *mctx) {
    if (!n) return;
    for (RaNode *cur = n; cur != NULL; ) {
        cur->trace_epoch = ep;
        if (cur->has_js_wrap)    mark(mctx, cur->js_wrap);
        if (cur->has_style_wrap) mark(mctx, cur->style_wrap);
        if (cur->has_ctx2d_wrap) mark(mctx, cur->ctx2d_wrap);
        for (uint16_t i = 0; i < cur->listener_count; i++) {
            if (cur->listeners[i].active) mark(mctx, cur->listeners[i].fn);
        }
        if (cur->first_child) {
            cur = cur->first_child;
        } else {
            while (cur != n && !cur->next_sibling) cur = cur->parent;
            if (cur == n) break;
            cur = cur->next_sibling;
        }
    }
}

static void ra_xjs_trace_roots(void *opaque, XjsMarkFn mark, void *mctx) {
    RaHost *h = (RaHost *)opaque;
    if (!h || h->shutting_down) return;
    uint32_t ep = ++h->trace_epoch;
    if (ep == 0) ep = ++h->trace_epoch;
    h->last_mark_fn = (void *)(uintptr_t)mark;
    mark(mctx, h->node_proto);
    mark(mctx, h->style_proto);
    mark(mctx, h->ctx2d_proto);
    mark(mctx, h->path2d_proto);
    mark(mctx, h->event_proto);
    if (h->has_action_handler) mark(mctx, h->action_handler);
    for (uint32_t i = 0; i < h->timer_len; i++) {
        if (h->timers[i].active) mark(mctx, h->timers[i].fn);
    }
    if (h->doc_root) {
        ra_xjs_trace_subtree(h->doc_root, ep, mark, mctx);
    }
    for (uint32_t i = 0; i < h->list_count; i++) {
        for (uint32_t j = 0; j < h->lists[i].pool_count; j++) {
            RaNode *r = h->lists[i].pool[j].root;
            if (r && r->trace_epoch != ep) {
                ra_xjs_trace_subtree(r, ep, mark, mctx);
            }
        }
    }
    for (uint32_t i = 0; i < h->branch_count; i++) {
        for (uint32_t j = 0; j < h->branches[i].cached_count; j++) {
            RaNode *r = h->branches[i].cached[j].root;
            if (r && r->trace_epoch != ep) {
                ra_xjs_trace_subtree(r, ep, mark, mctx);
            }
        }
    }
}

static void ra_xjs_any_node_trace(void *opaque, void *native_ptr, XjsMarkFn mark, void *mctx) {
    RaHost *h = (RaHost *)opaque;
    RaNode *n = (RaNode *)native_ptr;
    if (!h || !n || h->shutting_down) return;
    if (h->last_mark_fn != (void *)(uintptr_t)mark) {
        uint32_t ep = ++h->trace_epoch;
        if (ep == 0) ep = ++h->trace_epoch;
        h->last_mark_fn = (void *)(uintptr_t)mark;
    } else if (n->trace_epoch == h->trace_epoch) {
        return;
    }
    RaNode *root = n;
    while (root->parent) root = root->parent;
    if (root->trace_epoch == h->trace_epoch) return;
    ra_xjs_trace_subtree(root, h->trace_epoch, mark, mctx);
}

static void ra_xjs_node_fin(void *opaque, void *native_ptr) {
    RaHost *h = (RaHost *)opaque;
    RaNode *n = (RaNode *)native_ptr;
    if (!h || !n || h->shutting_down) return;
    n->has_js_wrap = false;
    n->js_wrap = xjs_undefined();
}

static void ra_xjs_style_fin(void *opaque, void *native_ptr) {
    RaHost *h = (RaHost *)opaque;
    RaNode *n = (RaNode *)native_ptr;
    if (!h || !n || h->shutting_down) return;
    n->has_style_wrap = false;
    n->style_wrap = xjs_undefined();
}

static void ra_xjs_ctx2d_fin(void *opaque, void *native_ptr) {
    RaHost *h = (RaHost *)opaque;
    RaNode *n = (RaNode *)native_ptr;
    if (!h || !n || h->shutting_down) return;
    n->has_ctx2d_wrap = false;
    n->ctx2d_wrap = xjs_undefined();
}

static XjsVal ra_xjs_wrap_node(RaHost *h, RaNode *n) {
    if (!n) return xjs_null();
    if (n->has_js_wrap) return n->js_wrap;
    XjsVal obj = xjs_new_object_proto(h->vm, h->node_proto);
    xjs_obj_set_native(h->vm, obj, h->node_cls, n);
    n->js_wrap = obj;
    n->has_js_wrap = true;
    return obj;
}

static RaNode *ra_xjs_unwrap_node(RaHost *h, XjsVal v) {
    return (RaNode *)xjs_get_native_ptr(h->vm, v, h->node_cls);
}

static XjsVal ra_xjs_noop(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)ud; (void)self; (void)argc; (void)argv;
    return xjs_undefined();
}

static XjsVal ra_xjs_doc_get_by_id(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 1) return xjs_null();
    XjsVal sv = xjs_to_string(vm, argv[0]);
    size_t l = 0;
    const char *s = xjs_as_cstr(vm, sv, &l);
    char sel[128];
    if (!s || l + 2u >= sizeof(sel)) return xjs_null();
    sel[0] = '#';
    memcpy(sel + 1u, s, l);
    sel[l + 1u] = '\0';
    return ra_xjs_wrap_node(h, ra_query_one(h->doc_root, sel));
}

static XjsVal ra_xjs_query_sel(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaHost *h = (RaHost *)ud;
    RaNode *root = ra_xjs_unwrap_node(h, self);
    if (!root) root = h->doc_root;
    if (argc < 1) return xjs_null();
    XjsVal sv = xjs_to_string(vm, argv[0]);
    size_t l = 0;
    const char *s = xjs_as_cstr(vm, sv, &l);
    if (!s) return xjs_null();
    RaNode *hit = NULL;
    uint32_t cnt = 0;
    ra_query_collect(root, s, l, &hit, &cnt, 1u);
    return cnt ? ra_xjs_wrap_node(h, hit) : xjs_null();
}

static XjsVal ra_xjs_query_sel_all(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaHost *h = (RaHost *)ud;
    RaNode *root = ra_xjs_unwrap_node(h, self);
    if (!root) root = h->doc_root;
    XjsVal arr = xjs_new_array(vm);
    if (argc < 1) return arr;
    XjsVal sv = xjs_to_string(vm, argv[0]);
    size_t l = 0;
    const char *s = xjs_as_cstr(vm, sv, &l);
    if (!s) return arr;
    RaNode *hits[512];
    uint32_t cnt = 0;
    ra_query_collect(root, s, l, hits, &cnt, 512u);
    xjs_pin(vm, arr);
    for (uint32_t i = 0; i < cnt; i++) xjs_arr_push(vm, arr, ra_xjs_wrap_node(h, hits[i]));
    xjs_unpin(vm, arr);
    return arr;
}

static XjsVal ra_xjs_doc_create_el(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    int idx = (argc >= 2 && xjs_is_string(argv[1]) && strchr(xjs_as_cstr(vm, argv[0], NULL), ':')) ? 1 : 0;
    if (argc <= idx) return xjs_null();
    XjsVal sv = xjs_to_string(vm, argv[idx]);
    size_t l = 0;
    const char *s = xjs_as_cstr(vm, sv, &l);
    return ra_xjs_wrap_node(h, ra_node_alloc(h, RA_NODE_ELEMENT, s ? s : "div", l));
}

static XjsVal ra_xjs_doc_create_el_ns(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 2) return xjs_null();
    XjsVal sv = xjs_to_string(vm, argv[1]);
    size_t l = 0;
    const char *s = xjs_as_cstr(vm, sv, &l);
    return ra_xjs_wrap_node(h, ra_node_alloc(h, RA_NODE_ELEMENT, s ? s : "svg", l));
}

static XjsVal ra_xjs_doc_create_txt(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    size_t l = 0;
    const char *s = "";
    if (argc >= 1) {
        XjsVal sv = xjs_to_string(vm, argv[0]);
        s = xjs_as_cstr(vm, sv, &l);
    }
    return ra_xjs_wrap_node(h, ra_node_alloc(h, RA_NODE_TEXT, s ? s : "", l));
}

static XjsVal ra_xjs_doc_create_cmt(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    size_t l = 0;
    const char *s = "";
    if (argc >= 1) {
        XjsVal sv = xjs_to_string(vm, argv[0]);
        s = xjs_as_cstr(vm, sv, &l);
    }
    return ra_xjs_wrap_node(h, ra_node_alloc(h, RA_NODE_COMMENT, s ? s : "", l));
}

static XjsVal ra_xjs_node_append(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm;
    RaHost *h = (RaHost *)ud;
    RaNode *p = ra_xjs_unwrap_node(h, self);
    RaNode *c = argc >= 1 ? ra_xjs_unwrap_node(h, argv[0]) : NULL;
    if (p && c) ra_node_insert_before(p, c, NULL);
    return argc >= 1 ? argv[0] : xjs_null();
}

static XjsVal ra_xjs_node_insert(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm;
    RaHost *h = (RaHost *)ud;
    RaNode *p = ra_xjs_unwrap_node(h, self);
    RaNode *c = argc >= 1 ? ra_xjs_unwrap_node(h, argv[0]) : NULL;
    RaNode *r = (argc >= 2 && !xjs_is_null(argv[1]) && !xjs_is_undefined(argv[1]))
                    ? ra_xjs_unwrap_node(h, argv[1])
                    : NULL;
    if (p && c) ra_node_insert_before(p, c, r);
    return argc >= 1 ? argv[0] : xjs_null();
}

static XjsVal ra_xjs_node_remove(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm;
    RaHost *h = (RaHost *)ud;
    RaNode *p = ra_xjs_unwrap_node(h, self);
    RaNode *c = argc >= 1 ? ra_xjs_unwrap_node(h, argv[0]) : NULL;
    if (p && c && c->parent == p) ra_node_unlink(c);
    return argc >= 1 ? argv[0] : xjs_null();
}

static XjsVal ra_xjs_node_clone(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm;
    RaHost *h = (RaHost *)ud;
    RaNode *n = ra_xjs_unwrap_node(h, self);
    bool deep = argc >= 1 && xjs_is_bool(argv[0]) && xjs_as_bool(argv[0]);
    return ra_xjs_wrap_node(h, ra_node_clone_rec(h, n, deep));
}

static XjsVal ra_xjs_node_set_attr(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaHost *h = (RaHost *)ud;
    RaNode *n = ra_xjs_unwrap_node(h, self);
    if (!n || argc < 2) return xjs_undefined();
    XjsVal kv = xjs_to_string(vm, argv[0]);
    xjs_pin(vm, kv);
    XjsVal vv = xjs_to_string(vm, argv[1]);
    size_t kl = 0, vl = 0;
    const char *ks = xjs_as_cstr(vm, kv, &kl);
    const char *vs = xjs_as_cstr(vm, vv, &vl);
    if (ks && vs) ra_node_set_attr(n, ks, kl, vs, vl);
    xjs_unpin(vm, kv);
    return xjs_undefined();
}

static XjsVal ra_xjs_node_get_attr(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaHost *h = (RaHost *)ud;
    RaNode *n = ra_xjs_unwrap_node(h, self);
    if (!n || argc < 1) return xjs_null();
    XjsVal kv = xjs_to_string(vm, argv[0]);
    size_t kl = 0;
    const char *ks = xjs_as_cstr(vm, kv, &kl);
    const char *v = ks ? ra_kv_get(n->attrs, n->attr_count, ks, kl) : NULL;
    return v ? xjs_string(vm, v, strlen(v)) : xjs_null();
}

static XjsVal ra_xjs_node_rem_attr(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaHost *h = (RaHost *)ud;
    RaNode *n = ra_xjs_unwrap_node(h, self);
    if (!n || argc < 1) return xjs_undefined();
    XjsVal kv = xjs_to_string(vm, argv[0]);
    size_t kl = 0;
    const char *ks = xjs_as_cstr(vm, kv, &kl);
    if (ks) ra_node_remove_attr(n, ks, kl);
    return xjs_undefined();
}

static XjsVal ra_xjs_node_add_ev(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaHost *h = (RaHost *)ud;
    RaNode *n = ra_xjs_unwrap_node(h, self);
    if (!n || argc < 2 || (!xjs_is_function(argv[1]) && !xjs_is_object(argv[1]))) return xjs_undefined();
    XjsVal tv = xjs_to_string(vm, argv[0]);
    size_t tl = 0;
    const char *ts = xjs_as_cstr(vm, tv, &tl);
    if (!ts) return xjs_undefined();
    bool cap = (argc >= 3 && xjs_is_bool(argv[2]) && xjs_as_bool(argv[2]));
    if (n->listener_count == n->listener_cap) {
        uint16_t ncap = n->listener_cap ? (uint16_t)(n->listener_cap * 2u) : 4u;
        n->listeners = (RaListener *)realloc(n->listeners, (size_t)ncap * sizeof(RaListener));
        n->listener_cap = ncap;
    }
    n->listeners[n->listener_count++] = (RaListener){
        .type = ra_strdup_n(ts, tl), .capture = cap, .active = true, .fn = argv[1]
    };
    return xjs_undefined();
}

static XjsVal ra_xjs_node_rem_ev(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaHost *h = (RaHost *)ud;
    RaNode *n = ra_xjs_unwrap_node(h, self);
    if (!n || argc < 2) return xjs_undefined();
    XjsVal tv = xjs_to_string(vm, argv[0]);
    size_t tl = 0;
    const char *ts = xjs_as_cstr(vm, tv, &tl);
    if (!ts) return xjs_undefined();
    for (uint16_t i = 0; i < n->listener_count; i++) {
        if (n->listeners[i].active && strlen(n->listeners[i].type) == tl &&
            memcmp(n->listeners[i].type, ts, tl) == 0 && xjs_strict_eq(vm, n->listeners[i].fn, argv[1])) {
            n->listeners[i].active = false;
            n->listeners[i].fn = xjs_undefined();
            break;
        }
    }
    return xjs_undefined();
}

enum {
    RA_PROP_FIRST_CHILD = 0,
    RA_PROP_LAST_CHILD,
    RA_PROP_NEXT_SIB,
    RA_PROP_PREV_SIB,
    RA_PROP_PARENT,
    RA_PROP_NODE_TYPE,
    RA_PROP_TAG_NAME,
    RA_PROP_CLASS_NAME,
    RA_PROP_NODE_VAL,
    RA_PROP_TEXT_CONTENT,
    RA_PROP_SCROLL_TOP,
    RA_PROP_STYLE,
};

typedef struct {
    RaHost *host;
    int     which;
} RaPropCtx;

static XjsVal ra_xjs_node_getter(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    RaPropCtx *pc = (RaPropCtx *)ud;
    RaHost *h = pc->host;
    RaNode *n = ra_xjs_unwrap_node(h, self);
    if (!n) return xjs_null();
    switch (pc->which) {
    case RA_PROP_FIRST_CHILD: return ra_xjs_wrap_node(h, n->first_child);
    case RA_PROP_LAST_CHILD:  return ra_xjs_wrap_node(h, n->last_child);
    case RA_PROP_NEXT_SIB:    return ra_xjs_wrap_node(h, n->next_sibling);
    case RA_PROP_PREV_SIB:    return ra_xjs_wrap_node(h, n->prev_sibling);
    case RA_PROP_PARENT:      return ra_xjs_wrap_node(h, n->parent);
    case RA_PROP_NODE_TYPE:   return xjs_i32((int32_t)n->kind);
    case RA_PROP_TAG_NAME:
        return n->tag_upper ? xjs_string(vm, n->tag_upper, strlen(n->tag_upper)) : xjs_string(vm, "", 0);
    case RA_PROP_CLASS_NAME: {
        const char *c = ra_kv_get(n->attrs, n->attr_count, "class", 5u);
        return c ? xjs_string(vm, c, strlen(c)) : xjs_string(vm, "", 0);
    }
    case RA_PROP_NODE_VAL:
        return (n->kind != RA_NODE_ELEMENT && n->text) ? xjs_string(vm, n->text, strlen(n->text)) : xjs_null();
    case RA_PROP_TEXT_CONTENT: {
        if (n->kind != RA_NODE_ELEMENT) return xjs_string(vm, n->text ? n->text : "", n->text ? strlen(n->text) : 0u);
        char buf[512]; buf[0] = '\0'; size_t pos = 0;
        ra_collect_text(n, buf, sizeof(buf), &pos);
        return xjs_string(vm, buf, pos);
    }
    case RA_PROP_SCROLL_TOP:
        return xjs_f64(n->scroll_top);
    case RA_PROP_STYLE: {
        if (!n->has_style_wrap) {
            XjsVal so = xjs_new_object_proto(vm, h->style_proto);
            xjs_obj_set_native(vm, so, h->style_cls, n);
            n->style_wrap = so;
            n->has_style_wrap = true;
        }
        return n->style_wrap;
    }
    default:
        return xjs_undefined();
    }
}

static XjsVal ra_xjs_node_setter(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaPropCtx *pc = (RaPropCtx *)ud;
    RaHost *h = pc->host;
    RaNode *n = ra_xjs_unwrap_node(h, self);
    if (!n || argc < 1) return xjs_undefined();
    switch (pc->which) {
    case RA_PROP_CLASS_NAME: {
        XjsVal sv = xjs_to_string(vm, argv[0]);
        size_t l = 0;
        const char *s = xjs_as_cstr(vm, sv, &l);
        if (l == 0) ra_node_remove_attr(n, "class", 5u);
        else ra_node_set_attr(n, "class", 5u, s ? s : "", l);
        break;
    }
    case RA_PROP_NODE_VAL: {
        if (xjs_is_null(argv[0]) || xjs_is_undefined(argv[0])) {
            ra_node_set_raw_text(n, "", 0);
        } else {
            XjsVal sv = xjs_to_string(vm, argv[0]);
            size_t l = 0;
            const char *s = xjs_as_cstr(vm, sv, &l);
            ra_node_set_raw_text(n, s ? s : "", l);
        }
        break;
    }
    case RA_PROP_TEXT_CONTENT: {
        if (xjs_is_null(argv[0]) || xjs_is_undefined(argv[0])) {
            ra_node_set_text_content(h, n, "", 0);
        } else {
            XjsVal sv = xjs_to_string(vm, argv[0]);
            size_t l = 0;
            const char *s = xjs_as_cstr(vm, sv, &l);
            ra_node_set_text_content(h, n, s ? s : "", l);
        }
        break;
    }
    case RA_PROP_SCROLL_TOP:
        n->scroll_top = xjs_is_number(argv[0]) ? xjs_as_f64(argv[0]) : 0.0;
        RA_HOOK_SET_SCROLL(h, n, n->scroll_top);
        break;
    default:
        break;
    }
    return xjs_undefined();
}

static const char *const k_ra_style_props[] = {
    "cssText", "width", "height", "display", "opacity", "transform", "overflow-y"
};

static XjsVal ra_xjs_style_get(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    RaPropCtx *pc = (RaPropCtx *)ud;
    RaNode *n = (RaNode *)xjs_get_native_ptr(vm, self, pc->host->style_cls);
    if (!n) return xjs_string(vm, "", 0);
    if (pc->which == 0) {
        const char *st = ra_kv_get(n->attrs, n->attr_count, "style", 5u);
        return st ? xjs_string(vm, st, strlen(st)) : xjs_string(vm, "", 0);
    }
    const char *k = k_ra_style_props[pc->which];
    const char *v = ra_kv_get(n->styles, n->style_count, k, strlen(k));
    return v ? xjs_string(vm, v, strlen(v)) : xjs_string(vm, "", 0);
}

static XjsVal ra_xjs_style_set(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaPropCtx *pc = (RaPropCtx *)ud;
    RaNode *n = (RaNode *)xjs_get_native_ptr(vm, self, pc->host->style_cls);
    if (!n || argc < 1) return xjs_undefined();
    size_t l = 0;
    const char *s = "";
    if (!xjs_is_null(argv[0]) && !xjs_is_undefined(argv[0])) {
        XjsVal sv = xjs_to_string(vm, argv[0]);
        s = xjs_as_cstr(vm, sv, &l);
    }
    if (pc->which == 0) ra_style_parse_csstext(n, s ? s : "", l);
    else {
        const char *k = k_ra_style_props[pc->which];
        ra_style_set_prop(n, k, strlen(k), s ? s : "", l);
    }
    return xjs_undefined();
}

static XjsVal ra_xjs_style_set_prop(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    RaHost *h = (RaHost *)ud;
    RaNode *n = (RaNode *)xjs_get_native_ptr(vm, self, h->style_cls);
    if (!n || argc < 2) return xjs_undefined();
    XjsVal kv = xjs_to_string(vm, argv[0]);
    xjs_pin(vm, kv);
    size_t vl = 0;
    const char *vs = "";
    if (!xjs_is_null(argv[1]) && !xjs_is_undefined(argv[1])) {
        XjsVal vv = xjs_to_string(vm, argv[1]);
        vs = xjs_as_cstr(vm, vv, &vl);
    }
    size_t kl = 0;
    const char *ks = xjs_as_cstr(vm, kv, &kl);
    if (ks) ra_style_set_prop(n, ks, kl, vs ? vs : "", vl);
    xjs_unpin(vm, kv);
    return xjs_undefined();
}

/* ─── XJS Canvas2D + Path2D Deterministic Command-Stream Recorder ────────── */

static XjsVal ra_xjs_path2d_ctor(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    size_t l = 0;
    const char *s = "";
    if (argc >= 1 && xjs_is_string(argv[0])) s = xjs_as_cstr(vm, argv[0], &l);
    RaPath2D *p = ra_path2d_alloc(h, s, l);
    XjsVal obj = xjs_new_object_proto(vm, h->path2d_proto);
    xjs_obj_set_native(vm, obj, h->path2d_cls, p);
    return obj;
}

static XjsVal ra_xjs_node_get_ctx(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    RaHost *h = (RaHost *)ud;
    RaNode *n = ra_xjs_unwrap_node(h, self);
    if (!n) return xjs_null();
    if (!n->has_ctx2d_wrap) {
        XjsVal c = xjs_new_object_proto(vm, h->ctx2d_proto);
        xjs_obj_set_native(vm, c, h->ctx2d_cls, n);
        n->ctx2d_wrap = c;
        n->has_ctx2d_wrap = true;
    }
    return n->ctx2d_wrap;
}

enum {
    RA_C2D_SAVE = 1, RA_C2D_RESTORE, RA_C2D_BEGIN, RA_C2D_CLEAR_RECT, RA_C2D_FILL_RECT,
    RA_C2D_TRANSLATE, RA_C2D_SCALE, RA_C2D_ELLIPSE, RA_C2D_FILL, RA_C2D_STROKE
};

static XjsVal ra_xjs_c2d_op(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaPropCtx *pc = (RaPropCtx *)ud;
    RaHost *h = pc->host;
    h->canvas_ops++;
    h->canvas_hash = ra_fnv_i32(h->canvas_hash, pc->which);
    if ((pc->which == RA_C2D_FILL || pc->which == RA_C2D_STROKE) && argc >= 1) {
        RaPath2D *p = (RaPath2D *)xjs_get_native_ptr(vm, argv[0], h->path2d_cls);
        if (p && p->d) h->canvas_hash = ra_fnv_str(h->canvas_hash, p->d);
    } else {
        for (int i = 0; i < argc; i++) {
            if (xjs_is_number(argv[i])) h->canvas_hash = ra_fnv_f64q(h->canvas_hash, xjs_as_f64(argv[i]));
        }
    }
    return xjs_undefined();
}

/* ─── XJS SLOT ABI v1 Callbacks ──────────────────────────────────────────── */

static XjsVal ra_xjs_slot_def_bp(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    size_t len = 0;
    const uint8_t *buf = argc >= 1 ? xjs_typed_data(vm, argv[0], &len) : NULL;
    int32_t id = ra_slot_define_bp_bytes(h, buf, len);
    return xjs_i32(id > 0 ? id : 0);
}

static XjsVal ra_xjs_slot_mount_root(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)self;
    RaHost *h = (RaHost *)ud;
    RaNode *n = argc >= 1 ? ra_xjs_unwrap_node(h, argv[0]) : NULL;
    if (!n || !ra_slot_reserve(h, h->slot_count + 2u)) return xjs_i32(0);
    uint32_t sid = ++h->slot_count;
    n->slot_id = sid;
    h->slots[sid] = (RaSlotEntry){ .node = n };
    return xjs_i32((int32_t)sid);
}

static XjsVal ra_xjs_slot_inst(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 2) return xjs_i32(0);
    uint32_t bp_id = (uint32_t)xjs_as_i32(argv[0]);
    uint32_t pslot = (uint32_t)xjs_as_i32(argv[1]);
    uint32_t aslot = (argc >= 3 && xjs_is_number(argv[2])) ? (uint32_t)xjs_as_i32(argv[2]) : 0u;
    RaNode *parent = pslot ? (ra_slot_get(h, pslot) ? ra_slot_get(h, pslot)->node : NULL) : NULL;
    RaNode *anchor = aslot ? (ra_slot_get(h, aslot) ? ra_slot_get(h, aslot)->node : NULL) : NULL;
    RaNode *root = NULL; uint32_t base = 0;
    if (!ra_slot_instantiate_bp(h, bp_id, parent, anchor, 0, &root, &base)) return xjs_i32(0);
    return xjs_i32((int32_t)base);
}

static XjsVal ra_xjs_slot_destroy(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc >= 2) ra_slot_destroy_inst_core(h, (uint32_t)xjs_as_i32(argv[0]), (uint32_t)xjs_as_i32(argv[1]), NULL);
    return xjs_undefined();
}

static XjsVal ra_xjs_slot_commit(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 4) return xjs_undefined();
    uint32_t cmd_count = (uint32_t)xjs_as_i32(argv[3]);
    if (!cmd_count) return xjs_undefined();
    size_t cbytes = 0, fbytes = 0;
    const uint32_t *cmds = (const uint32_t *)xjs_typed_data(vm, argv[0], &cbytes);
    const float *f32s = xjs_is_typed_array(argv[1]) ? (const float *)xjs_typed_data(vm, argv[1], &fbytes) : NULL;
    size_t f32_cnt = fbytes / 4u;
    if (!cmds || cbytes < (size_t)cmd_count * 16u) return xjs_undefined();
    XjsVal strs = argv[2];
    for (uint32_t i = 0; i < cmd_count; i++) {
        uint32_t hdr = cmds[i * 4u], sid = cmds[i * 4u + 1u], a = cmds[i * 4u + 2u], b = cmds[i * 4u + 3u];
        RaSlotEntry *e = ra_slot_get(h, sid);
        if (!e) continue;
        RaNode *n = e->node;
        switch (hdr & 0xFFu) {
        case 1: { /* SET_TEXT */
            size_t sl = 0;
            const char *sp = xjs_as_cstr(vm, xjs_arr_get(vm, strs, a), &sl);
            if (sp) ra_node_set_text_content(h, n, sp, sl);
            break;
        }
        case 2: { /* SET_TEXT_I32 */
            char buf[24];
            int l = snprintf(buf, sizeof(buf), "%" PRId32, (int32_t)a);
            if (l > 0) ra_node_set_text_content(h, n, buf, (size_t)l);
            break;
        }
        case 4: { /* SET_CLASS */
            size_t sl = 0;
            const char *sp = xjs_as_cstr(vm, xjs_arr_get(vm, strs, a), &sl);
            if (sp) {
                if (sl == 0) ra_node_remove_attr(n, "class", 5u);
                else ra_node_set_attr(n, "class", 5u, sp, sl);
            }
            break;
        }
        case 5: { /* TOGGLE_CLASS */
            size_t sl = 0;
            const char *sp = xjs_as_cstr(vm, xjs_arr_get(vm, strs, a), &sl);
            if (sp) ra_node_toggle_class(n, sp, sl, b != 0);
            break;
        }
        case 6: { /* SET_ATTR */
            size_t nl = 0;
            const char *np = xjs_as_cstr(vm, xjs_arr_get(vm, strs, a), &nl);
            if (!np) break;
            if (b == 0xFFFFFFFFu) ra_node_remove_attr(n, np, nl);
            else {
                XjsVal khold = xjs_arr_get(vm, strs, a);
                xjs_pin(vm, khold);
                size_t vl = 0;
                const char *vp = xjs_as_cstr(vm, xjs_arr_get(vm, strs, b), &vl);
                np = xjs_as_cstr(vm, khold, &nl);
                if (np && vp) ra_node_set_attr(n, np, nl, vp, vl);
                xjs_unpin(vm, khold);
            }
            break;
        }
        case 7: { /* SET_STYLE_F32 */
            if (!f32s || b >= f32_cnt) break;
            char vbuf[32];
            int vl = snprintf(vbuf, sizeof(vbuf), a == 0 ? "%.2f" : "%.2fpx", (double)f32s[b]);
            const char *kn = a == 0 ? "opacity" : (a == 1 ? "width" : (a == 2 ? "height" : (a == 3 ? "left" : "top")));
            if (vl > 0) ra_style_set_prop(n, kn, strlen(kn), vbuf, (size_t)vl);
            break;
        }
        case 11: /* SET_VISIBLE */
            ra_node_toggle_class(n, "is-hidden", 9u, a == 0);
            break;
        case 12: { /* SET_STYLE_STR */
            XjsVal khold = xjs_arr_get(vm, strs, a);
            xjs_pin(vm, khold);
            size_t vl = 0, kl = 0;
            const char *vp = xjs_as_cstr(vm, xjs_arr_get(vm, strs, b), &vl);
            const char *kp = xjs_as_cstr(vm, khold, &kl);
            if (kp && vp) ra_style_set_prop(n, kp, kl, vp, vl);
            xjs_unpin(vm, khold);
            break;
        }
        default: break;
        }
    }
    return xjs_undefined();
}

static XjsVal ra_xjs_slot_list_sync(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 5) return xjs_i32(0);
    uint32_t list_slot = (uint32_t)xjs_as_i32(argv[0]);
    uint32_t bp_id     = (uint32_t)xjs_as_i32(argv[1]);
    uint32_t count     = (uint32_t)xjs_as_i32(argv[3]);
    uint32_t aslot     = (argc >= 7 && xjs_is_number(argv[6])) ? (uint32_t)xjs_as_i32(argv[6]) : 0u;
    size_t kb = 0, ob = 0, fb = 0;
    const int32_t *keys = count ? (const int32_t *)xjs_typed_data(vm, argv[2], &kb) : NULL;
    uint32_t *out_b     = count ? (uint32_t *)xjs_typed_data(vm, argv[4], &ob) : NULL;
    uint8_t *out_f      = (argc >= 6 && count && xjs_is_typed_array(argv[5]))
                              ? xjs_typed_data(vm, argv[5], &fb)
                              : NULL;
    if (count && (!keys || !out_b)) return xjs_i32(0);
    return xjs_i32((int32_t)ra_slot_list_sync_core(h, list_slot, bp_id, keys, count, out_b, out_f, aslot));
}

static XjsVal ra_xjs_slot_branch_sw(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 5) return xjs_i32(0);
    return xjs_i32((int32_t)ra_slot_branch_switch_core(
        h, (uint32_t)xjs_as_i32(argv[0]), (uint32_t)xjs_as_i32(argv[1]),
        (uint32_t)xjs_as_i32(argv[2]), (uint32_t)xjs_as_i32(argv[3]), (uint32_t)xjs_as_i32(argv[4])));
}

static XjsVal ra_xjs_slot_set_act_h(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)self;
    RaHost *h = (RaHost *)ud;
    h->has_action_handler = false;
    h->action_handler = xjs_undefined();
    if (argc >= 1 && xjs_is_function(argv[0])) {
        h->action_handler = argv[0];
        h->has_action_handler = true;
    }
    return xjs_undefined();
}

static XjsVal ra_xjs_slot_get_node(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 1) return xjs_null();
    RaSlotEntry *e = ra_slot_get(h, (uint32_t)xjs_as_i32(argv[0]));
    return e ? ra_xjs_wrap_node(h, e->node) : xjs_null();
}

static XjsVal ra_xjs_slot_read_rect(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)self;
    if (argc < 2) return xjs_bool(false);
    size_t bl = 0;
    float *out = (float *)xjs_typed_data(vm, argv[1], &bl);
    if (!out || bl < 16u) return xjs_bool(false);
    out[0] = 0.0f; out[1] = 0.0f; out[2] = 216.0f; out[3] = 188.0f;
    return xjs_bool(true);
}

/* ─── XJS Timers & Clock ─────────────────────────────────────────────────── */

static uint32_t ra_xjs_add_timer(RaHost *h, XjsVal fn, double delay_ms, bool repeat) {
    if (!xjs_is_function(fn)) return 0;
    if (delay_ms < 0.0 || !isfinite(delay_ms)) delay_ms = 0.0;
    if (h->timer_len == h->timer_cap) {
        uint32_t ncap = h->timer_cap ? h->timer_cap * 2u : 16u;
        h->timers = (RaTimer *)realloc(h->timers, (size_t)ncap * sizeof(RaTimer));
        h->timer_cap = ncap;
    }
    uint32_t id = ++h->next_timer_id;
    h->timers[h->timer_len++] = (RaTimer){
        .id = id, .active = true, .repeat = repeat,
        .interval_ms = delay_ms, .due_ms = h->now_ms + delay_ms, .fn = fn
    };
    return id;
}

static XjsVal ra_xjs_set_timeout(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 1) return xjs_i32(0);
    double d = (argc >= 2 && xjs_is_number(argv[1])) ? xjs_as_f64(argv[1]) : 0.0;
    return xjs_i32((int32_t)ra_xjs_add_timer(h, argv[0], d, false));
}

static XjsVal ra_xjs_set_interval(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 1) return xjs_i32(0);
    double d = (argc >= 2 && xjs_is_number(argv[1])) ? xjs_as_f64(argv[1]) : 1.0;
    if (d < 1.0) d = 1.0;
    return xjs_i32((int32_t)ra_xjs_add_timer(h, argv[0], d, true));
}

static XjsVal ra_xjs_clear_timer(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    RaHost *h = (RaHost *)ud;
    if (argc < 1 || !xjs_is_number(argv[0])) return xjs_undefined();
    uint32_t id = (uint32_t)xjs_as_i32(argv[0]);
    for (uint32_t i = 0; i < h->timer_len; i++) {
        if (h->timers[i].active && h->timers[i].id == id) {
            h->timers[i].active = false;
            h->timers[i].fn = xjs_undefined();
            break;
        }
    }
    return xjs_undefined();
}

static XjsVal ra_xjs_perf_now(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)vm; (void)self; (void)argc; (void)argv;
    return xjs_f64(((RaHost *)ud)->now_ms);
}

static XjsVal ra_xjs_match_media(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)self; (void)argc; (void)argv;
    XjsVal o = xjs_new_object(vm);
    xjs_obj_set(vm, o, "matches", xjs_bool(false));
    return o;
}

typedef struct {
    RaPropCtx node_props[12];
    RaPropCtx style_props[7];
    RaPropCtx c2d_ops[10];
} RaXjsPropTable;

static void ra_xjs_def_acc(XjsVm *vm, XjsVal proto, const char *name,
                           XjsNativeFn getter, XjsNativeFn setter, void *ud) {
    XjsVal k = xjs_string(vm, name, strlen(name));
    XjsVal g = getter ? xjs_new_native_function(vm, getter, ud) : xjs_undefined();
    XjsVal s = setter ? xjs_new_native_function(vm, setter, ud) : xjs_undefined();
    xjs_obj_define_prop(vm, proto, k, XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE, xjs_undefined(), g, s);
}

static void ra_host_bind_engine(RaHost *h, void *table_mem) {
    XjsVm *vm = h->vm;
    RaXjsPropTable *pt = (RaXjsPropTable *)table_mem;

    h->node_cls   = xjs_register_host_class(vm, h, ra_xjs_any_node_trace, ra_xjs_node_fin);
    h->style_cls  = xjs_register_host_class(vm, h, ra_xjs_any_node_trace, ra_xjs_style_fin);
    h->ctx2d_cls  = xjs_register_host_class(vm, h, ra_xjs_any_node_trace, ra_xjs_ctx2d_fin);
    h->path2d_cls = xjs_register_host_class(vm, h, NULL, NULL);

    h->node_proto   = xjs_new_object(vm);
    h->style_proto  = xjs_new_object(vm);
    h->ctx2d_proto  = xjs_new_object(vm);
    h->path2d_proto = xjs_new_object(vm);
    h->event_proto  = xjs_new_object(vm);
    xjs_set_roots_tracer(vm, ra_xjs_trace_roots, h);

    xjs_obj_set(vm, h->event_proto, "preventDefault",           xjs_new_native_function(vm, ra_xjs_noop, NULL));
    xjs_obj_set(vm, h->event_proto, "stopPropagation",          xjs_new_native_function(vm, ra_xjs_noop, NULL));
    xjs_obj_set(vm, h->event_proto, "stopImmediatePropagation", xjs_new_native_function(vm, ra_xjs_noop, NULL));

    xjs_obj_set(vm, h->node_proto, "appendChild",         xjs_new_native_function(vm, ra_xjs_node_append, h));
    xjs_obj_set(vm, h->node_proto, "insertBefore",        xjs_new_native_function(vm, ra_xjs_node_insert, h));
    xjs_obj_set(vm, h->node_proto, "removeChild",         xjs_new_native_function(vm, ra_xjs_node_remove, h));
    xjs_obj_set(vm, h->node_proto, "cloneNode",           xjs_new_native_function(vm, ra_xjs_node_clone, h));
    xjs_obj_set(vm, h->node_proto, "setAttribute",        xjs_new_native_function(vm, ra_xjs_node_set_attr, h));
    xjs_obj_set(vm, h->node_proto, "setAttributeNS",      xjs_new_native_function(vm, ra_xjs_node_set_attr, h));
    xjs_obj_set(vm, h->node_proto, "getAttribute",        xjs_new_native_function(vm, ra_xjs_node_get_attr, h));
    xjs_obj_set(vm, h->node_proto, "removeAttribute",     xjs_new_native_function(vm, ra_xjs_node_rem_attr, h));
    xjs_obj_set(vm, h->node_proto, "removeAttributeNS",   xjs_new_native_function(vm, ra_xjs_node_rem_attr, h));
    xjs_obj_set(vm, h->node_proto, "addEventListener",    xjs_new_native_function(vm, ra_xjs_node_add_ev, h));
    xjs_obj_set(vm, h->node_proto, "removeEventListener", xjs_new_native_function(vm, ra_xjs_node_rem_ev, h));
    xjs_obj_set(vm, h->node_proto, "querySelector",       xjs_new_native_function(vm, ra_xjs_query_sel, h));
    xjs_obj_set(vm, h->node_proto, "querySelectorAll",    xjs_new_native_function(vm, ra_xjs_query_sel_all, h));
    xjs_obj_set(vm, h->node_proto, "getContext",          xjs_new_native_function(vm, ra_xjs_node_get_ctx, h));

    static const struct { const char *name; int id; bool writable; } nprops[12] = {
        {"firstChild",      RA_PROP_FIRST_CHILD,  false},
        {"lastChild",       RA_PROP_LAST_CHILD,   false},
        {"nextSibling",     RA_PROP_NEXT_SIB,     false},
        {"previousSibling", RA_PROP_PREV_SIB,     false},
        {"parentNode",      RA_PROP_PARENT,       false},
        {"nodeType",        RA_PROP_NODE_TYPE,    false},
        {"tagName",         RA_PROP_TAG_NAME,     false},
        {"className",       RA_PROP_CLASS_NAME,   true},
        {"nodeValue",       RA_PROP_NODE_VAL,     true},
        {"textContent",     RA_PROP_TEXT_CONTENT, true},
        {"scrollTop",       RA_PROP_SCROLL_TOP,   true},
        {"style",           RA_PROP_STYLE,        false},
    };
    for (int i = 0; i < 12; i++) {
        pt->node_props[i] = (RaPropCtx){ .host = h, .which = nprops[i].id };
        ra_xjs_def_acc(vm, h->node_proto, nprops[i].name, ra_xjs_node_getter,
                       nprops[i].writable ? ra_xjs_node_setter : NULL, &pt->node_props[i]);
    }

    static const char *const js_style_names[7] = {
        "cssText", "width", "height", "display", "opacity", "transform", "overflowY"
    };
    for (int i = 0; i < 7; i++) {
        pt->style_props[i] = (RaPropCtx){ .host = h, .which = i };
        ra_xjs_def_acc(vm, h->style_proto, js_style_names[i], ra_xjs_style_get, ra_xjs_style_set, &pt->style_props[i]);
    }
    xjs_obj_set(vm, h->style_proto, "setProperty", xjs_new_native_function(vm, ra_xjs_style_set_prop, h));

    static const struct { const char *name; int op; } c2d_list[10] = {
        {"save",      RA_C2D_SAVE},      {"restore",   RA_C2D_RESTORE},
        {"beginPath", RA_C2D_BEGIN},     {"clearRect", RA_C2D_CLEAR_RECT},
        {"fillRect",  RA_C2D_FILL_RECT}, {"translate", RA_C2D_TRANSLATE},
        {"scale",     RA_C2D_SCALE},     {"ellipse",   RA_C2D_ELLIPSE},
        {"fill",      RA_C2D_FILL},      {"stroke",    RA_C2D_STROKE},
    };
    for (int i = 0; i < 10; i++) {
        pt->c2d_ops[i] = (RaPropCtx){ .host = h, .which = c2d_list[i].op };
        xjs_obj_set(vm, h->ctx2d_proto, c2d_list[i].name, xjs_new_native_function(vm, ra_xjs_c2d_op, &pt->c2d_ops[i]));
    }

    XjsVal doc = xjs_new_object(vm);
    xjs_obj_set(vm, doc, "getElementById",   xjs_new_native_function(vm, ra_xjs_doc_get_by_id, h));
    xjs_obj_set(vm, doc, "querySelector",    xjs_new_native_function(vm, ra_xjs_query_sel, h));
    xjs_obj_set(vm, doc, "querySelectorAll", xjs_new_native_function(vm, ra_xjs_query_sel_all, h));
    xjs_obj_set(vm, doc, "createElement",    xjs_new_native_function(vm, ra_xjs_doc_create_el, h));
    xjs_obj_set(vm, doc, "createElementNS",  xjs_new_native_function(vm, ra_xjs_doc_create_el_ns, h));
    xjs_obj_set(vm, doc, "createTextNode",   xjs_new_native_function(vm, ra_xjs_doc_create_txt, h));
    xjs_obj_set(vm, doc, "createComment",    xjs_new_native_function(vm, ra_xjs_doc_create_cmt, h));
    xjs_set_global(vm, "document", doc);

    XjsVal slot = xjs_new_object(vm);
    xjs_obj_set(vm, slot, "ABI_VERSION",      xjs_i32(1));
    xjs_obj_set(vm, slot, "defineBlueprint",  xjs_new_native_function(vm, ra_xjs_slot_def_bp, h));
    xjs_obj_set(vm, slot, "mountRoot",        xjs_new_native_function(vm, ra_xjs_slot_mount_root, h));
    xjs_obj_set(vm, slot, "instantiate",      xjs_new_native_function(vm, ra_xjs_slot_inst, h));
    xjs_obj_set(vm, slot, "destroyInstance",  xjs_new_native_function(vm, ra_xjs_slot_destroy, h));
    xjs_obj_set(vm, slot, "commit",           xjs_new_native_function(vm, ra_xjs_slot_commit, h));
    xjs_obj_set(vm, slot, "listSync",         xjs_new_native_function(vm, ra_xjs_slot_list_sync, h));
    xjs_obj_set(vm, slot, "branchSwitch",     xjs_new_native_function(vm, ra_xjs_slot_branch_sw, h));
    xjs_obj_set(vm, slot, "setActionHandler", xjs_new_native_function(vm, ra_xjs_slot_set_act_h, h));
    xjs_obj_set(vm, slot, "getNode",          xjs_new_native_function(vm, ra_xjs_slot_get_node, h));
    xjs_obj_set(vm, slot, "readRectCached",   xjs_new_native_function(vm, ra_xjs_slot_read_rect, h));
    XjsVal aster = xjs_new_object(vm);
    xjs_obj_set(vm, aster, "slot", slot);
    xjs_set_global(vm, "aster", aster);

    xjs_set_global(vm, "setTimeout",    xjs_new_native_function(vm, ra_xjs_set_timeout, h));
    xjs_set_global(vm, "clearTimeout",  xjs_new_native_function(vm, ra_xjs_clear_timer, h));
    xjs_set_global(vm, "setInterval",   xjs_new_native_function(vm, ra_xjs_set_interval, h));
    xjs_set_global(vm, "clearInterval", xjs_new_native_function(vm, ra_xjs_clear_timer, h));
    xjs_set_global(vm, "matchMedia",    xjs_new_native_function(vm, ra_xjs_match_media, h));
    xjs_set_global(vm, "Path2D",        xjs_new_native_ctor(vm, ra_xjs_path2d_ctor, h, "Path2D"));

    XjsVal perf = xjs_new_object(vm);
    xjs_obj_set(vm, perf, "now", xjs_new_native_function(vm, ra_xjs_perf_now, h));
    xjs_set_global(vm, "performance", perf);
}

static void ra_host_drain_microtasks(RaHost *h) {
    xjs_drain_microtasks(h->vm);
}

static void ra_xjs_dump_exc(RaHost *h, const char *where) {
    XjsVal ex = xjs_get_exception(h->vm);
    xjs_pin(h->vm, ex);
    xjs_clear_exception(h->vm);
    XjsVal st = xjs_is_object(ex) ? xjs_obj_get(h->vm, ex, "stack") : xjs_undefined();
    xjs_pin(h->vm, st);
    XjsVal ms = xjs_to_string(h->vm, ex);
    const char *mstr = xjs_as_cstr(h->vm, ms, NULL);
    const char *sstr = xjs_is_string(st) ? xjs_as_cstr(h->vm, st, NULL) : "";
    fprintf(stderr, "[XJS EXC @ %s] %s\n%s\n", where, mstr ? mstr : "?", sstr ? sstr : "");
    xjs_unpin(h->vm, st);
    xjs_unpin(h->vm, ex);
}

static void ra_host_fire_due_timers(RaHost *h, double target_ms, int max_steps) {
    h->now_ms = target_ms;
    for (int step = 0; step < max_steps; step++) {
        int best = -1;
        double best_due = target_ms + 1.0;
        for (uint32_t i = 0; i < h->timer_len; i++) {
            if (h->timers[i].active && h->timers[i].due_ms <= target_ms && h->timers[i].due_ms < best_due) {
                best_due = h->timers[i].due_ms;
                best = (int)i;
            }
        }
        if (best < 0) break;
        XjsVal fn = h->timers[best].fn;
        xjs_pin(h->vm, fn);
        if (h->timers[best].repeat) {
            h->timers[best].due_ms += h->timers[best].interval_ms;
        } else {
            h->timers[best].active = false;
            h->timers[best].fn = xjs_undefined();
        }
        XjsVal out = xjs_undefined();
        if (xjs_call(h->vm, fn, xjs_undefined(), 0, NULL, &out) != XJS_OK) {
            ra_xjs_dump_exc(h, "timer_call");
            xjs_unpin(h->vm, fn);
            return;
        }
        xjs_unpin(h->vm, fn);
        xjs_drain_microtasks(h->vm);
        if (xjs_has_exception(h->vm)) {
            ra_xjs_dump_exc(h, "timer_microtask");
            return;
        }
    }
}

static bool ra_host_step_next_timer(RaHost *h) {
    int best = -1;
    double best_due = 0.0;
    for (uint32_t i = 0; i < h->timer_len; i++) {
        if (h->timers[i].active && (best < 0 || h->timers[i].due_ms < best_due)) {
            best_due = h->timers[i].due_ms;
            best = (int)i;
        }
    }
    if (best < 0) return false;
    if (best_due > h->now_ms) h->now_ms = best_due;
    XjsVal fn = h->timers[best].fn;
    xjs_pin(h->vm, fn);
    if (h->timers[best].repeat) {
        h->timers[best].due_ms = h->now_ms + h->timers[best].interval_ms;
    } else {
        h->timers[best].active = false;
        h->timers[best].fn = xjs_undefined();
    }
    XjsVal out = xjs_undefined();
    if (xjs_call(h->vm, fn, xjs_undefined(), 0, NULL, &out) != XJS_OK) {
        ra_xjs_dump_exc(h, "step_timer");
        xjs_unpin(h->vm, fn);
        return false;
    }
    xjs_unpin(h->vm, fn);
    xjs_drain_microtasks(h->vm);
    if (xjs_has_exception(h->vm)) {
        ra_xjs_dump_exc(h, "step_timer_mt");
        return false;
    }
    return true;
}

static void ra_host_dispatch_dom_event(RaHost *h, RaNode *n, const char *type) {
    if (!n) return;
    if (strcmp(type, "click") == 0 && n->slot_id != 0 && h->has_action_handler) {
        XjsVal args[5] = {
            xjs_i32((int32_t)h->slots[n->slot_id].action_id),
            xjs_i32(1), /* CLICK */
            xjs_i32(10), xjs_i32(10),
            xjs_i32((int32_t)n->slot_id),
        };
        XjsVal out = xjs_undefined();
        if (xjs_call(h->vm, h->action_handler, xjs_undefined(), 5, args, &out) != XJS_OK) {
            ra_xjs_dump_exc(h, "act_call");
        }
        xjs_drain_microtasks(h->vm);
        if (xjs_has_exception(h->vm)) {
            ra_xjs_dump_exc(h, "act_mt");
        }
        ra_host_fire_due_timers(h, h->now_ms, 16);
    }
    if (n->listener_count == 0) return;
    XjsVal ev = xjs_new_object_proto(h->vm, h->event_proto);
    xjs_pin(h->vm, ev);
    XjsVal nw = ra_xjs_wrap_node(h, n);
    xjs_obj_set(h->vm, ev, "type", xjs_string(h->vm, type, strlen(type)));
    xjs_obj_set(h->vm, ev, "target", nw);
    xjs_obj_set(h->vm, ev, "currentTarget", nw);
    xjs_obj_set(h->vm, ev, "detail", xjs_i32(1));
    uint16_t snap_cnt = n->listener_count;
    for (uint16_t i = 0; i < snap_cnt; i++) {
        if (n->listeners[i].active && strcmp(n->listeners[i].type, type) == 0) {
            XjsVal fn = n->listeners[i].fn;
            xjs_pin(h->vm, fn);
            XjsVal out = xjs_undefined();
            if (xjs_call(h->vm, fn, nw, 1, &ev, &out) != XJS_OK) {
                ra_xjs_dump_exc(h, "ev_call");
            }
            xjs_unpin(h->vm, fn);
        }
    }
    xjs_unpin(h->vm, ev);
    xjs_drain_microtasks(h->vm);
    if (xjs_has_exception(h->vm)) {
        ra_xjs_dump_exc(h, "ev_mt");
    }
    ra_host_fire_due_timers(h, h->now_ms, 16);
}

static bool ra_host_eval(RaHost *h, const char *src, size_t len) {
    XjsVal out = xjs_undefined();
    if (xjs_eval(h->vm, src, len, &out) != XJS_OK) {
        fprintf(stderr, "[XJS EVAL ERR] %s\n", xjs_last_error_msg(h->vm));
        if (xjs_has_exception(h->vm)) ra_xjs_dump_exc(h, "eval");
        return false;
    }
    xjs_drain_microtasks(h->vm);
    if (xjs_has_exception(h->vm)) {
        ra_xjs_dump_exc(h, "eval_mt");
        return false;
    }
    ra_host_fire_due_timers(h, h->now_ms, 32);
    return true;
}

static void ra_host_release_js_refs(RaHost *h) {
    h->shutting_down = true;
    xjs_set_roots_tracer(h->vm, NULL, NULL);
}

#else /* BENCH_ENGINE_QJS */

static JSValue ra_qjs_wrap_node(RaHost *h, RaNode *n) {
    if (!n) return JS_NULL;
    if (n->has_js_wrap) return JS_DupValue(h->ctx, n->js_wrap);
    JSValue obj = JS_NewObjectClass(h->ctx, (int)h->node_cls);
    JS_SetOpaque(obj, n);
    n->js_wrap = JS_DupValue(h->ctx, obj);
    n->has_js_wrap = true;
    return obj;
}

static RaNode *ra_qjs_unwrap_node(RaHost *h, JSValueConst v) {
    return (RaNode *)JS_GetOpaque(v, h->node_cls);
}

static JSValue ra_qjs_noop(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    (void)ctx; (void)self; (void)argc; (void)argv;
    return JS_UNDEFINED;
}

static JSValue ra_qjs_queue_microtask(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv);
static JSValue ra_qjs_microtask_job(JSContext *ctx, int argc, JSValueConst *argv) {
    if (argc < 1) return JS_UNDEFINED;
    JSValue r = JS_Call(ctx, argv[0], JS_UNDEFINED, 0, NULL);
    JS_FreeValue(ctx, r);
    return JS_UNDEFINED;
}
static JSValue ra_qjs_queue_microtask(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    (void)self;
    if (argc >= 1 && JS_IsFunction(ctx, argv[0])) {
        JS_EnqueueJob(ctx, ra_qjs_microtask_job, 1, argv);
    }
    return JS_UNDEFINED;
}

static JSValue ra_qjs_doc_get_by_id(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                    int magic, JSValue *data) {
    (void)self; (void)magic;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    if (argc < 1) return JS_NULL;
    size_t l = 0;
    const char *s = JS_ToCStringLen(ctx, &l, argv[0]);
    char sel[128];
    if (!s || l + 2u >= sizeof(sel)) { if (s) JS_FreeCString(ctx, s); return JS_NULL; }
    sel[0] = '#';
    memcpy(sel + 1u, s, l);
    sel[l + 1u] = '\0';
    JS_FreeCString(ctx, s);
    return ra_qjs_wrap_node(h, ra_query_one(h->doc_root, sel));
}

static JSValue ra_qjs_query_sel(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                int magic, JSValue *data) {
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *root = ra_qjs_unwrap_node(h, self);
    if (!root) root = h->doc_root;
    if (argc < 1) return magic ? JS_NewArray(ctx) : JS_NULL;
    size_t l = 0;
    const char *s = JS_ToCStringLen(ctx, &l, argv[0]);
    if (!s) return magic ? JS_NewArray(ctx) : JS_NULL;
    if (!magic) {
        RaNode *hit = NULL; uint32_t cnt = 0;
        ra_query_collect(root, s, l, &hit, &cnt, 1u);
        JS_FreeCString(ctx, s);
        return cnt ? ra_qjs_wrap_node(h, hit) : JS_NULL;
    }
    RaNode *hits[512]; uint32_t cnt = 0;
    ra_query_collect(root, s, l, hits, &cnt, 512u);
    JS_FreeCString(ctx, s);
    JSValue arr = JS_NewArray(ctx);
    for (uint32_t i = 0; i < cnt; i++) JS_SetPropertyUint32(ctx, arr, i, ra_qjs_wrap_node(h, hits[i]));
    return arr;
}

static JSValue ra_qjs_doc_create(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                 int magic, JSValue *data) {
    (void)self;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    int idx = (magic == 1) ? 1 : 0;
    size_t l = 0;
    const char *s = (argc > idx) ? JS_ToCStringLen(ctx, &l, argv[idx]) : NULL;
    uint8_t kind = (magic <= 1) ? RA_NODE_ELEMENT : (magic == 2 ? RA_NODE_TEXT : RA_NODE_COMMENT);
    RaNode *n = ra_node_alloc(h, kind, s ? s : (kind == RA_NODE_ELEMENT ? "div" : ""), s ? l : 0u);
    if (s) JS_FreeCString(ctx, s);
    return ra_qjs_wrap_node(h, n);
}

static JSValue ra_qjs_node_tree_op(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                   int magic, JSValue *data) {
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *p = ra_qjs_unwrap_node(h, self);
    if (magic == 3) { /* cloneNode */
        bool deep = argc >= 1 && JS_ToBool(ctx, argv[0]) > 0;
        return ra_qjs_wrap_node(h, ra_node_clone_rec(h, p, deep));
    }
    RaNode *c = argc >= 1 ? ra_qjs_unwrap_node(h, argv[0]) : NULL;
    if (p && c) {
        if (magic == 0) ra_node_insert_before(p, c, NULL);
        else if (magic == 1) {
            RaNode *r = (argc >= 2 && !JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1]))
                            ? ra_qjs_unwrap_node(h, argv[1])
                            : NULL;
            ra_node_insert_before(p, c, r);
        } else if (magic == 2 && c->parent == p) {
            ra_node_unlink(c);
        }
    }
    return argc >= 1 ? JS_DupValue(ctx, argv[0]) : JS_NULL;
}

static JSValue ra_qjs_node_attr_op(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                   int magic, JSValue *data) {
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *n = ra_qjs_unwrap_node(h, self);
    if (!n || argc < 1) return magic == 1 ? JS_NULL : JS_UNDEFINED;
    size_t kl = 0;
    const char *ks = JS_ToCStringLen(ctx, &kl, argv[0]);
    if (!ks) return magic == 1 ? JS_NULL : JS_UNDEFINED;
    if (magic == 0 && argc >= 2) {
        size_t vl = 0;
        const char *vs = JS_ToCStringLen(ctx, &vl, argv[1]);
        if (vs) { ra_node_set_attr(n, ks, kl, vs, vl); JS_FreeCString(ctx, vs); }
    } else if (magic == 1) {
        const char *v = ra_kv_get(n->attrs, n->attr_count, ks, kl);
        JS_FreeCString(ctx, ks);
        return v ? JS_NewString(ctx, v) : JS_NULL;
    } else if (magic == 2) {
        ra_node_remove_attr(n, ks, kl);
    }
    JS_FreeCString(ctx, ks);
    return JS_UNDEFINED;
}

static JSValue ra_qjs_node_ev_op(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                 int magic, JSValue *data) {
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *n = ra_qjs_unwrap_node(h, self);
    if (!n || argc < 2) return JS_UNDEFINED;
    size_t tl = 0;
    const char *ts = JS_ToCStringLen(ctx, &tl, argv[0]);
    if (!ts) return JS_UNDEFINED;
    if (magic == 0) {
        if (JS_IsFunction(ctx, argv[1])) {
            bool cap = (argc >= 3 && JS_IsBool(argv[2]) && JS_ToBool(ctx, argv[2]) > 0);
            if (n->listener_count == n->listener_cap) {
                uint16_t ncap = n->listener_cap ? (uint16_t)(n->listener_cap * 2u) : 4u;
                n->listeners = (RaListener *)realloc(n->listeners, (size_t)ncap * sizeof(RaListener));
                n->listener_cap = ncap;
            }
            n->listeners[n->listener_count++] = (RaListener){
                .type = ra_strdup_n(ts, tl), .capture = cap, .active = true, .fn = JS_DupValue(ctx, argv[1])
            };
        }
    } else {
        for (uint16_t i = 0; i < n->listener_count; i++) {
            if (n->listeners[i].active && strlen(n->listeners[i].type) == tl &&
                memcmp(n->listeners[i].type, ts, tl) == 0 &&
                JS_VALUE_GET_PTR(n->listeners[i].fn) == JS_VALUE_GET_PTR(argv[1])) {
                n->listeners[i].active = false;
                JS_FreeValue(ctx, n->listeners[i].fn);
                n->listeners[i].fn = JS_UNDEFINED;
                break;
            }
        }
    }
    JS_FreeCString(ctx, ts);
    return JS_UNDEFINED;
}

static JSValue ra_qjs_node_prop_get(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                    int magic, JSValue *data) {
    (void)argc; (void)argv;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *n = ra_qjs_unwrap_node(h, self);
    if (!n) return JS_NULL;
    switch (magic) {
    case 0: return ra_qjs_wrap_node(h, n->first_child);
    case 1: return ra_qjs_wrap_node(h, n->last_child);
    case 2: return ra_qjs_wrap_node(h, n->next_sibling);
    case 3: return ra_qjs_wrap_node(h, n->prev_sibling);
    case 4: return ra_qjs_wrap_node(h, n->parent);
    case 5: return JS_NewInt32(ctx, (int32_t)n->kind);
    case 6: return JS_NewString(ctx, n->tag_upper ? n->tag_upper : "");
    case 7: {
        const char *c = ra_kv_get(n->attrs, n->attr_count, "class", 5u);
        return JS_NewString(ctx, c ? c : "");
    }
    case 8: return (n->kind != RA_NODE_ELEMENT && n->text) ? JS_NewString(ctx, n->text) : JS_NULL;
    case 9: {
        if (n->kind != RA_NODE_ELEMENT) return JS_NewString(ctx, n->text ? n->text : "");
        char buf[512]; buf[0] = '\0'; size_t pos = 0;
        ra_collect_text(n, buf, sizeof(buf), &pos);
        return JS_NewStringLen(ctx, buf, pos);
    }
    case 10: return JS_NewFloat64(ctx, n->scroll_top);
    case 11: {
        if (!n->has_style_wrap) {
            JSValue so = JS_NewObjectClass(ctx, (int)h->style_cls);
            JS_SetOpaque(so, n);
            n->style_wrap = JS_DupValue(ctx, so);
            n->has_style_wrap = true;
            return so;
        }
        return JS_DupValue(ctx, n->style_wrap);
    }
    default: return JS_UNDEFINED;
    }
}

static JSValue ra_qjs_node_prop_set(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                    int magic, JSValue *data) {
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *n = ra_qjs_unwrap_node(h, self);
    if (!n || argc < 1) return JS_UNDEFINED;
    if (magic == 10) {
        double d = 0.0;
        JS_ToFloat64(ctx, &d, argv[0]);
        n->scroll_top = d;
        RA_HOOK_SET_SCROLL(h, n, n->scroll_top);
        return JS_UNDEFINED;
    }
    if (JS_IsNull(argv[0]) || JS_IsUndefined(argv[0])) {
        if (magic == 7) ra_node_remove_attr(n, "class", 5u);
        else if (magic == 8) ra_node_set_raw_text(n, "", 0);
        else if (magic == 9) ra_node_set_text_content(h, n, "", 0);
        return JS_UNDEFINED;
    }
    size_t l = 0;
    const char *s = JS_ToCStringLen(ctx, &l, argv[0]);
    if (s) {
        if (magic == 7) {
            if (l == 0) ra_node_remove_attr(n, "class", 5u);
            else ra_node_set_attr(n, "class", 5u, s, l);
        } else if (magic == 8) {
            ra_node_set_raw_text(n, s, l);
        } else if (magic == 9) {
            ra_node_set_text_content(h, n, s, l);
        }
        JS_FreeCString(ctx, s);
    }
    return JS_UNDEFINED;
}

static const char *const k_ra_qjs_style_props[7] = {
    "cssText", "width", "height", "display", "opacity", "transform", "overflow-y"
};

static JSValue ra_qjs_style_get(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                int magic, JSValue *data) {
    (void)argc; (void)argv;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *n = (RaNode *)JS_GetOpaque(self, h->style_cls);
    if (!n) return JS_NewString(ctx, "");
    if (magic == 0) {
        const char *st = ra_kv_get(n->attrs, n->attr_count, "style", 5u);
        return JS_NewString(ctx, st ? st : "");
    }
    const char *k = k_ra_qjs_style_props[magic];
    const char *v = ra_kv_get(n->styles, n->style_count, k, strlen(k));
    return JS_NewString(ctx, v ? v : "");
}

static JSValue ra_qjs_style_set(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                int magic, JSValue *data) {
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *n = (RaNode *)JS_GetOpaque(self, h->style_cls);
    if (!n || argc < 1) return JS_UNDEFINED;
    size_t l = 0;
    const char *s = (!JS_IsNull(argv[0]) && !JS_IsUndefined(argv[0])) ? JS_ToCStringLen(ctx, &l, argv[0]) : NULL;
    if (magic == 0) ra_style_parse_csstext(n, s ? s : "", s ? l : 0u);
    else {
        const char *k = k_ra_qjs_style_props[magic];
        ra_style_set_prop(n, k, strlen(k), s ? s : "", s ? l : 0u);
    }
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue ra_qjs_style_set_prop(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                     int magic, JSValue *data) {
    (void)magic;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *n = (RaNode *)JS_GetOpaque(self, h->style_cls);
    if (!n || argc < 2) return JS_UNDEFINED;
    size_t kl = 0, vl = 0;
    const char *ks = JS_ToCStringLen(ctx, &kl, argv[0]);
    const char *vs = (!JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1])) ? JS_ToCStringLen(ctx, &vl, argv[1]) : NULL;
    if (ks) ra_style_set_prop(n, ks, kl, vs ? vs : "", vs ? vl : 0u);
    if (ks) JS_FreeCString(ctx, ks);
    if (vs) JS_FreeCString(ctx, vs);
    return JS_UNDEFINED;
}

static JSValue ra_qjs_path2d_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    size_t l = 0;
    const char *s = (argc >= 1 && JS_IsString(argv[0])) ? JS_ToCStringLen(ctx, &l, argv[0]) : NULL;
    RaPath2D *p = ra_path2d_alloc(h, s ? s : "", s ? l : 0u);
    if (s) JS_FreeCString(ctx, s);
    JSValue obj = JS_NewObjectClass(ctx, (int)h->path2d_cls);
    JS_SetOpaque(obj, p);
    return obj;
}

static JSValue ra_qjs_node_get_ctx(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                                   int magic, JSValue *data) {
    (void)argc; (void)argv; (void)magic;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    RaNode *n = ra_qjs_unwrap_node(h, self);
    if (!n) return JS_NULL;
    if (!n->has_ctx2d_wrap) {
        JSValue c = JS_NewObjectClass(ctx, (int)h->ctx2d_cls);
        JS_SetOpaque(c, n);
        n->ctx2d_wrap = JS_DupValue(ctx, c);
        n->has_ctx2d_wrap = true;
        return c;
    }
    return JS_DupValue(ctx, n->ctx2d_wrap);
}

static JSValue ra_qjs_c2d_op(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                             int magic, JSValue *data) {
    (void)self;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    h->canvas_ops++;
    h->canvas_hash = ra_fnv_i32(h->canvas_hash, magic);
    if ((magic == 9 || magic == 10) && argc >= 1) {
        RaPath2D *p = (RaPath2D *)JS_GetOpaque(argv[0], h->path2d_cls);
        if (p && p->d) h->canvas_hash = ra_fnv_str(h->canvas_hash, p->d);
    } else {
        for (int i = 0; i < argc; i++) {
            double d = 0.0;
            if (JS_IsNumber(argv[i]) && JS_ToFloat64(ctx, &d, argv[i]) == 0) {
                h->canvas_hash = ra_fnv_f64q(h->canvas_hash, d);
            }
        }
    }
    return JS_UNDEFINED;
}

static const uint8_t *ra_qjs_ta_bytes(JSContext *ctx, JSValueConst v, size_t *out_len) {
    size_t boff = 0, blen = 0, bpe = 0;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, v, &boff, &blen, &bpe);
    if (JS_IsException(ab)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return NULL;
    }
    size_t total = 0;
    uint8_t *raw = JS_GetArrayBuffer(ctx, &total, ab);
    JS_FreeValue(ctx, ab);
    if (!raw || boff + blen > total) return NULL;
    *out_len = blen;
    return raw + boff;
}

static JSValue ra_qjs_slot_op(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                              int magic, JSValue *data) {
    (void)self;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    switch (magic) {
    case 0: { /* defineBlueprint */
        size_t len = 0;
        const uint8_t *buf = argc >= 1 ? ra_qjs_ta_bytes(ctx, argv[0], &len) : NULL;
        int32_t id = ra_slot_define_bp_bytes(h, buf, len);
        return JS_NewInt32(ctx, id > 0 ? id : 0);
    }
    case 1: { /* mountRoot */
        RaNode *n = argc >= 1 ? ra_qjs_unwrap_node(h, argv[0]) : NULL;
        if (!n || !ra_slot_reserve(h, h->slot_count + 2u)) return JS_NewInt32(ctx, 0);
        uint32_t sid = ++h->slot_count;
        n->slot_id = sid;
        h->slots[sid] = (RaSlotEntry){ .node = n };
        return JS_NewInt32(ctx, (int32_t)sid);
    }
    case 2: { /* instantiate */
        if (argc < 2) return JS_NewInt32(ctx, 0);
        uint32_t bp_id = 0, pslot = 0, aslot = 0;
        JS_ToUint32(ctx, &bp_id, argv[0]);
        JS_ToUint32(ctx, &pslot, argv[1]);
        if (argc >= 3 && JS_IsNumber(argv[2])) JS_ToUint32(ctx, &aslot, argv[2]);
        RaNode *parent = pslot ? (ra_slot_get(h, pslot) ? ra_slot_get(h, pslot)->node : NULL) : NULL;
        RaNode *anchor = aslot ? (ra_slot_get(h, aslot) ? ra_slot_get(h, aslot)->node : NULL) : NULL;
        RaNode *root = NULL; uint32_t base = 0;
        if (!ra_slot_instantiate_bp(h, bp_id, parent, anchor, 0, &root, &base)) return JS_NewInt32(ctx, 0);
        return JS_NewInt32(ctx, (int32_t)base);
    }
    case 3: { /* destroyInstance */
        if (argc >= 2) {
            uint32_t bp_id = 0, bslot = 0;
            JS_ToUint32(ctx, &bp_id, argv[0]);
            JS_ToUint32(ctx, &bslot, argv[1]);
            ra_slot_destroy_inst_core(h, bp_id, bslot, NULL);
        }
        return JS_UNDEFINED;
    }
    case 4: { /* commit */
        if (argc < 4) return JS_UNDEFINED;
        uint32_t cmd_count = 0;
        JS_ToUint32(ctx, &cmd_count, argv[3]);
        if (!cmd_count) return JS_UNDEFINED;
        size_t cb = 0, fb = 0;
        const uint32_t *cmds = (const uint32_t *)ra_qjs_ta_bytes(ctx, argv[0], &cb);
        const float *f32s = (const float *)ra_qjs_ta_bytes(ctx, argv[1], &fb);
        size_t f32_cnt = fb / 4u;
        if (!cmds || cb < (size_t)cmd_count * 16u) return JS_UNDEFINED;
        JSValueConst strs = argv[2];
        for (uint32_t i = 0; i < cmd_count; i++) {
            uint32_t hdr = cmds[i * 4u], sid = cmds[i * 4u + 1u], a = cmds[i * 4u + 2u], b = cmds[i * 4u + 3u];
            RaSlotEntry *e = ra_slot_get(h, sid);
            if (!e) continue;
            RaNode *n = e->node;
            switch (hdr & 0xFFu) {
            case 1: {
                JSValue sv = JS_GetPropertyUint32(ctx, strs, a);
                size_t sl = 0; const char *sp = JS_ToCStringLen(ctx, &sl, sv);
                if (sp) { ra_node_set_text_content(h, n, sp, sl); JS_FreeCString(ctx, sp); }
                JS_FreeValue(ctx, sv);
                break;
            }
            case 2: {
                char buf[24]; int l = snprintf(buf, sizeof(buf), "%" PRId32, (int32_t)a);
                if (l > 0) ra_node_set_text_content(h, n, buf, (size_t)l);
                break;
            }
            case 4: {
                JSValue sv = JS_GetPropertyUint32(ctx, strs, a);
                size_t sl = 0; const char *sp = JS_ToCStringLen(ctx, &sl, sv);
                if (sp) {
                    if (sl == 0) ra_node_remove_attr(n, "class", 5u);
                    else ra_node_set_attr(n, "class", 5u, sp, sl);
                    JS_FreeCString(ctx, sp);
                }
                JS_FreeValue(ctx, sv);
                break;
            }
            case 5: {
                JSValue sv = JS_GetPropertyUint32(ctx, strs, a);
                size_t sl = 0; const char *sp = JS_ToCStringLen(ctx, &sl, sv);
                if (sp) { ra_node_toggle_class(n, sp, sl, b != 0); JS_FreeCString(ctx, sp); }
                JS_FreeValue(ctx, sv);
                break;
            }
            case 6: {
                JSValue kv = JS_GetPropertyUint32(ctx, strs, a);
                size_t kl = 0; const char *kp = JS_ToCStringLen(ctx, &kl, kv);
                if (kp) {
                    if (b == 0xFFFFFFFFu) ra_node_remove_attr(n, kp, kl);
                    else {
                        JSValue vv = JS_GetPropertyUint32(ctx, strs, b);
                        size_t vl = 0; const char *vp = JS_ToCStringLen(ctx, &vl, vv);
                        if (vp) { ra_node_set_attr(n, kp, kl, vp, vl); JS_FreeCString(ctx, vp); }
                        JS_FreeValue(ctx, vv);
                    }
                    JS_FreeCString(ctx, kp);
                }
                JS_FreeValue(ctx, kv);
                break;
            }
            case 7: {
                if (!f32s || b >= f32_cnt) break;
                char vbuf[32]; int vl = snprintf(vbuf, sizeof(vbuf), a == 0 ? "%.2f" : "%.2fpx", (double)f32s[b]);
                const char *kn = a == 0 ? "opacity" : (a == 1 ? "width" : (a == 2 ? "height" : (a == 3 ? "left" : "top")));
                if (vl > 0) ra_style_set_prop(n, kn, strlen(kn), vbuf, (size_t)vl);
                break;
            }
            case 11:
                ra_node_toggle_class(n, "is-hidden", 9u, a == 0);
                break;
            case 12: {
                JSValue kv = JS_GetPropertyUint32(ctx, strs, a);
                JSValue vv = JS_GetPropertyUint32(ctx, strs, b);
                size_t kl = 0, vl = 0;
                const char *kp = JS_ToCStringLen(ctx, &kl, kv);
                const char *vp = JS_ToCStringLen(ctx, &vl, vv);
                if (kp && vp) ra_style_set_prop(n, kp, kl, vp, vl);
                if (kp) JS_FreeCString(ctx, kp);
                if (vp) JS_FreeCString(ctx, vp);
                JS_FreeValue(ctx, kv);
                JS_FreeValue(ctx, vv);
                break;
            }
            default: break;
            }
        }
        return JS_UNDEFINED;
    }
    case 5: { /* listSync */
        if (argc < 5) return JS_NewInt32(ctx, 0);
        uint32_t lslot = 0, bp_id = 0, count = 0, aslot = 0;
        JS_ToUint32(ctx, &lslot, argv[0]);
        JS_ToUint32(ctx, &bp_id, argv[1]);
        JS_ToUint32(ctx, &count, argv[3]);
        if (argc >= 7 && JS_IsNumber(argv[6])) JS_ToUint32(ctx, &aslot, argv[6]);
        size_t kb = 0, ob = 0, fb = 0;
        const int32_t *keys = count ? (const int32_t *)ra_qjs_ta_bytes(ctx, argv[2], &kb) : NULL;
        uint32_t *out_b     = count ? (uint32_t *)ra_qjs_ta_bytes(ctx, argv[4], &ob) : NULL;
        uint8_t *out_f      = (argc >= 6 && count) ? (uint8_t *)ra_qjs_ta_bytes(ctx, argv[5], &fb) : NULL;
        if (count && (!keys || !out_b)) return JS_NewInt32(ctx, 0);
        return JS_NewInt32(ctx, (int32_t)ra_slot_list_sync_core(h, lslot, bp_id, keys, count, out_b, out_f, aslot));
    }
    case 6: { /* branchSwitch */
        if (argc < 5) return JS_NewInt32(ctx, 0);
        uint32_t bid = 0, pslot = 0, aslot = 0, abp = 0, mode = 0;
        JS_ToUint32(ctx, &bid, argv[0]);
        JS_ToUint32(ctx, &pslot, argv[1]);
        JS_ToUint32(ctx, &aslot, argv[2]);
        JS_ToUint32(ctx, &abp, argv[3]);
        JS_ToUint32(ctx, &mode, argv[4]);
        return JS_NewInt32(ctx, (int32_t)ra_slot_branch_switch_core(h, bid, pslot, aslot, abp, mode));
    }
    case 7: { /* setActionHandler */
        if (h->has_action_handler) {
            JS_FreeValue(ctx, h->action_handler);
            h->has_action_handler = false;
            h->action_handler = JS_UNDEFINED;
        }
        if (argc >= 1 && JS_IsFunction(ctx, argv[0])) {
            h->action_handler = JS_DupValue(ctx, argv[0]);
            h->has_action_handler = true;
        }
        return JS_UNDEFINED;
    }
    case 8: { /* getNode */
        if (argc < 1) return JS_NULL;
        uint32_t sid = 0;
        JS_ToUint32(ctx, &sid, argv[0]);
        RaSlotEntry *e = ra_slot_get(h, sid);
        return e ? ra_qjs_wrap_node(h, e->node) : JS_NULL;
    }
    case 9: { /* readRectCached */
        if (argc < 2) return JS_FALSE;
        size_t bl = 0;
        float *out = (float *)ra_qjs_ta_bytes(ctx, argv[1], &bl);
        if (!out || bl < 16u) return JS_FALSE;
        out[0] = 0.0f; out[1] = 0.0f; out[2] = 216.0f; out[3] = 188.0f;
        return JS_TRUE;
    }
    default: return JS_UNDEFINED;
    }
}

static JSValue ra_qjs_timer_op(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                               int magic, JSValue *data) {
    (void)self;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    if (magic == 2) { /* clearTimeout / clearInterval */
        if (argc >= 1 && JS_IsNumber(argv[0])) {
            uint32_t id = 0;
            JS_ToUint32(ctx, &id, argv[0]);
            for (uint32_t i = 0; i < h->timer_len; i++) {
                if (h->timers[i].active && h->timers[i].id == id) {
                    h->timers[i].active = false;
                    JS_FreeValue(ctx, h->timers[i].fn);
                    h->timers[i].fn = JS_UNDEFINED;
                    break;
                }
            }
        }
        return JS_UNDEFINED;
    }
    if (argc < 1 || !JS_IsFunction(ctx, argv[0])) return JS_NewInt32(ctx, 0);
    double d = 0.0;
    if (argc >= 2 && JS_IsNumber(argv[1])) JS_ToFloat64(ctx, &d, argv[1]);
    if (magic == 1 && d < 1.0) d = 1.0;
    if (d < 0.0 || !isfinite(d)) d = 0.0;
    if (h->timer_len == h->timer_cap) {
        uint32_t ncap = h->timer_cap ? h->timer_cap * 2u : 16u;
        h->timers = (RaTimer *)realloc(h->timers, (size_t)ncap * sizeof(RaTimer));
        h->timer_cap = ncap;
    }
    uint32_t id = ++h->next_timer_id;
    h->timers[h->timer_len++] = (RaTimer){
        .id = id, .active = true, .repeat = (magic == 1),
        .interval_ms = d, .due_ms = h->now_ms + d, .fn = JS_DupValue(ctx, argv[0])
    };
    return JS_NewInt32(ctx, (int32_t)id);
}

static JSValue ra_qjs_misc_op(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv,
                              int magic, JSValue *data) {
    (void)self; (void)argc; (void)argv;
    (void)data;
    RaHost *h = (RaHost *)JS_GetContextOpaque(ctx);
    if (magic == 0) return JS_NewFloat64(ctx, h->now_ms);
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "matches", JS_FALSE);
    return o;
}

static void ra_qjs_drain_jobs(RaHost *h) {
    JSContext *pctx = NULL;
    while (JS_ExecutePendingJob(h->rt, &pctx) > 0) {}
}

static void ra_qjs_def_acc(JSContext *ctx, JSValue proto, const char *name,
                           JSCFunctionData *get_fn, JSCFunctionData *set_fn, int magic) {
    JSAtom atom = JS_NewAtom(ctx, name);
    JSValue g = get_fn ? JS_NewCFunctionData(ctx, get_fn, 0, magic, 0, NULL) : JS_UNDEFINED;
    JSValue s = set_fn ? JS_NewCFunctionData(ctx, set_fn, 1, magic, 0, NULL) : JS_UNDEFINED;
    JS_DefinePropertyGetSet(ctx, proto, atom, g, s, JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, atom);
}

static void ra_host_bind_engine(RaHost *h, void *table_mem) {
    (void)table_mem;
    JSContext *ctx = h->ctx;
    JS_SetContextOpaque(ctx, h);

    static JSClassID s_node_cls = 0, s_style_cls = 0, s_c2d_cls = 0, s_p2d_cls = 0;
    if (!s_node_cls)  JS_NewClassID(&s_node_cls);
    if (!s_style_cls) JS_NewClassID(&s_style_cls);
    if (!s_c2d_cls)   JS_NewClassID(&s_c2d_cls);
    if (!s_p2d_cls)   JS_NewClassID(&s_p2d_cls);
    h->node_cls = s_node_cls; h->style_cls = s_style_cls;
    h->ctx2d_cls = s_c2d_cls; h->path2d_cls = s_p2d_cls;

    JSClassDef ndef = { .class_name = "Node" };
    JSClassDef sdef = { .class_name = "CSSStyleDeclaration" };
    JSClassDef cdef = { .class_name = "CanvasRenderingContext2D" };
    JSClassDef pdef = { .class_name = "Path2D" };
    JS_NewClass(h->rt, h->node_cls, &ndef);
    JS_NewClass(h->rt, h->style_cls, &sdef);
    JS_NewClass(h->rt, h->ctx2d_cls, &cdef);
    JS_NewClass(h->rt, h->path2d_cls, &pdef);

    JSValue nproto = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, nproto, "appendChild",         JS_NewCFunctionData(ctx, ra_qjs_node_tree_op, 1, 0, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "insertBefore",        JS_NewCFunctionData(ctx, ra_qjs_node_tree_op, 2, 1, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "removeChild",         JS_NewCFunctionData(ctx, ra_qjs_node_tree_op, 1, 2, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "cloneNode",           JS_NewCFunctionData(ctx, ra_qjs_node_tree_op, 1, 3, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "setAttribute",        JS_NewCFunctionData(ctx, ra_qjs_node_attr_op, 2, 0, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "setAttributeNS",      JS_NewCFunctionData(ctx, ra_qjs_node_attr_op, 2, 0, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "getAttribute",        JS_NewCFunctionData(ctx, ra_qjs_node_attr_op, 1, 1, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "removeAttribute",     JS_NewCFunctionData(ctx, ra_qjs_node_attr_op, 1, 2, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "removeAttributeNS",   JS_NewCFunctionData(ctx, ra_qjs_node_attr_op, 1, 2, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "addEventListener",    JS_NewCFunctionData(ctx, ra_qjs_node_ev_op,   3, 0, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "removeEventListener", JS_NewCFunctionData(ctx, ra_qjs_node_ev_op,   3, 1, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "querySelector",       JS_NewCFunctionData(ctx, ra_qjs_query_sel,    1, 0, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "querySelectorAll",    JS_NewCFunctionData(ctx, ra_qjs_query_sel,    1, 1, 0, NULL));
    JS_SetPropertyStr(ctx, nproto, "getContext",          JS_NewCFunctionData(ctx, ra_qjs_node_get_ctx, 1, 0, 0, NULL));

    static const struct { const char *name; int id; bool writable; } nprops[12] = {
        {"firstChild", 0, false}, {"lastChild", 1, false}, {"nextSibling", 2, false}, {"previousSibling", 3, false},
        {"parentNode", 4, false}, {"nodeType", 5, false},  {"tagName", 6, false},     {"className", 7, true},
        {"nodeValue", 8, true},   {"textContent", 9, true},{"scrollTop", 10, true},   {"style", 11, false},
    };
    for (int i = 0; i < 12; i++) {
        ra_qjs_def_acc(ctx, nproto, nprops[i].name, ra_qjs_node_prop_get,
                       nprops[i].writable ? ra_qjs_node_prop_set : NULL, nprops[i].id);
    }
    JS_SetClassProto(ctx, h->node_cls, nproto);

    JSValue sproto = JS_NewObject(ctx);
    static const char *const js_style_names[7] = {
        "cssText", "width", "height", "display", "opacity", "transform", "overflowY"
    };
    for (int i = 0; i < 7; i++) {
        ra_qjs_def_acc(ctx, sproto, js_style_names[i], ra_qjs_style_get, ra_qjs_style_set, i);
    }
    JS_SetPropertyStr(ctx, sproto, "setProperty", JS_NewCFunctionData(ctx, ra_qjs_style_set_prop, 2, 0, 0, NULL));
    JS_SetClassProto(ctx, h->style_cls, sproto);

    JSValue cproto = JS_NewObject(ctx);
    static const struct { const char *name; int op; } c2d_list[10] = {
        {"save", 1}, {"restore", 2}, {"beginPath", 3}, {"clearRect", 4}, {"fillRect", 5},
        {"translate", 6}, {"scale", 7}, {"ellipse", 8}, {"fill", 9}, {"stroke", 10},
    };
    for (int i = 0; i < 10; i++) {
        JS_SetPropertyStr(ctx, cproto, c2d_list[i].name,
                          JS_NewCFunctionData(ctx, ra_qjs_c2d_op, 2, c2d_list[i].op, 0, NULL));
    }
    JS_SetClassProto(ctx, h->ctx2d_cls, cproto);
    JS_SetClassProto(ctx, h->path2d_cls, JS_NewObject(ctx));

    JSValue g = JS_GetGlobalObject(ctx);
    JSValue doc = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, doc, "getElementById",   JS_NewCFunctionData(ctx, ra_qjs_doc_get_by_id, 1, 0, 0, NULL));
    JS_SetPropertyStr(ctx, doc, "querySelector",    JS_NewCFunctionData(ctx, ra_qjs_query_sel,     1, 0, 0, NULL));
    JS_SetPropertyStr(ctx, doc, "querySelectorAll", JS_NewCFunctionData(ctx, ra_qjs_query_sel,     1, 1, 0, NULL));
    JS_SetPropertyStr(ctx, doc, "createElement",    JS_NewCFunctionData(ctx, ra_qjs_doc_create,    1, 0, 0, NULL));
    JS_SetPropertyStr(ctx, doc, "createElementNS",  JS_NewCFunctionData(ctx, ra_qjs_doc_create,    2, 1, 0, NULL));
    JS_SetPropertyStr(ctx, doc, "createTextNode",   JS_NewCFunctionData(ctx, ra_qjs_doc_create,    1, 2, 0, NULL));
    JS_SetPropertyStr(ctx, doc, "createComment",    JS_NewCFunctionData(ctx, ra_qjs_doc_create,    1, 3, 0, NULL));
    JS_SetPropertyStr(ctx, g, "document", doc);

    JSValue slot = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, slot, "ABI_VERSION",      JS_NewInt32(ctx, 1));
    JS_SetPropertyStr(ctx, slot, "defineBlueprint",  JS_NewCFunctionData(ctx, ra_qjs_slot_op, 1, 0, 0, NULL));
    JS_SetPropertyStr(ctx, slot, "mountRoot",        JS_NewCFunctionData(ctx, ra_qjs_slot_op, 1, 1, 0, NULL));
    JS_SetPropertyStr(ctx, slot, "instantiate",      JS_NewCFunctionData(ctx, ra_qjs_slot_op, 3, 2, 0, NULL));
    JS_SetPropertyStr(ctx, slot, "destroyInstance",  JS_NewCFunctionData(ctx, ra_qjs_slot_op, 2, 3, 0, NULL));
    JS_SetPropertyStr(ctx, slot, "commit",           JS_NewCFunctionData(ctx, ra_qjs_slot_op, 4, 4, 0, NULL));
    JS_SetPropertyStr(ctx, slot, "listSync",         JS_NewCFunctionData(ctx, ra_qjs_slot_op, 7, 5, 0, NULL));
    JS_SetPropertyStr(ctx, slot, "branchSwitch",     JS_NewCFunctionData(ctx, ra_qjs_slot_op, 5, 6, 0, NULL));
    JS_SetPropertyStr(ctx, slot, "setActionHandler", JS_NewCFunctionData(ctx, ra_qjs_slot_op, 1, 7, 0, NULL));
    JS_SetPropertyStr(ctx, slot, "getNode",          JS_NewCFunctionData(ctx, ra_qjs_slot_op, 1, 8, 0, NULL));
    JS_SetPropertyStr(ctx, slot, "readRectCached",   JS_NewCFunctionData(ctx, ra_qjs_slot_op, 2, 9, 0, NULL));
    JSValue aster = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, aster, "slot", slot);
    JS_SetPropertyStr(ctx, g, "aster", aster);

    JS_SetPropertyStr(ctx, g, "queueMicrotask", JS_NewCFunction(ctx, ra_qjs_queue_microtask, "queueMicrotask", 1));
    JS_SetPropertyStr(ctx, g, "setTimeout",     JS_NewCFunctionData(ctx, ra_qjs_timer_op, 2, 0, 0, NULL));
    JS_SetPropertyStr(ctx, g, "setInterval",    JS_NewCFunctionData(ctx, ra_qjs_timer_op, 2, 1, 0, NULL));
    JS_SetPropertyStr(ctx, g, "clearTimeout",   JS_NewCFunctionData(ctx, ra_qjs_timer_op, 1, 2, 0, NULL));
    JS_SetPropertyStr(ctx, g, "clearInterval",  JS_NewCFunctionData(ctx, ra_qjs_timer_op, 1, 2, 0, NULL));
    JS_SetPropertyStr(ctx, g, "matchMedia",     JS_NewCFunctionData(ctx, ra_qjs_misc_op,  1, 1, 0, NULL));

    JSValue p2d_ctor = JS_NewCFunction2(ctx, ra_qjs_path2d_ctor, "Path2D", 1, JS_CFUNC_constructor, 0);
    JS_SetPropertyStr(ctx, g, "Path2D", p2d_ctor);

    JSValue perf = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, perf, "now", JS_NewCFunctionData(ctx, ra_qjs_misc_op, 0, 0, 0, NULL));
    JS_SetPropertyStr(ctx, g, "performance", perf);

    JS_FreeValue(ctx, g);
}

static void ra_host_drain_microtasks(RaHost *h) {
    ra_qjs_drain_jobs(h);
}

static void ra_host_fire_due_timers(RaHost *h, double target_ms, int max_steps) {
    h->now_ms = target_ms;
    for (int step = 0; step < max_steps; step++) {
        int best = -1;
        double best_due = target_ms + 1.0;
        for (uint32_t i = 0; i < h->timer_len; i++) {
            if (h->timers[i].active && h->timers[i].due_ms <= target_ms && h->timers[i].due_ms < best_due) {
                best_due = h->timers[i].due_ms;
                best = (int)i;
            }
        }
        if (best < 0) break;
        JSValue fn = JS_DupValue(h->ctx, h->timers[best].fn);
        if (h->timers[best].repeat) {
            h->timers[best].due_ms += h->timers[best].interval_ms;
        } else {
            h->timers[best].active = false;
            JS_FreeValue(h->ctx, h->timers[best].fn);
            h->timers[best].fn = JS_UNDEFINED;
        }
        JSValue out = JS_Call(h->ctx, fn, JS_UNDEFINED, 0, NULL);
        JS_FreeValue(h->ctx, out);
        JS_FreeValue(h->ctx, fn);
        ra_qjs_drain_jobs(h);
    }
}

static bool ra_host_step_next_timer(RaHost *h) {
    int best = -1;
    double best_due = 0.0;
    for (uint32_t i = 0; i < h->timer_len; i++) {
        if (h->timers[i].active && (best < 0 || h->timers[i].due_ms < best_due)) {
            best_due = h->timers[i].due_ms;
            best = (int)i;
        }
    }
    if (best < 0) return false;
    if (best_due > h->now_ms) h->now_ms = best_due;
    JSValue fn = JS_DupValue(h->ctx, h->timers[best].fn);
    if (h->timers[best].repeat) {
        h->timers[best].due_ms = h->now_ms + h->timers[best].interval_ms;
    } else {
        h->timers[best].active = false;
        JS_FreeValue(h->ctx, h->timers[best].fn);
        h->timers[best].fn = JS_UNDEFINED;
    }
    JSValue out = JS_Call(h->ctx, fn, JS_UNDEFINED, 0, NULL);
    JS_FreeValue(h->ctx, out);
    JS_FreeValue(h->ctx, fn);
    ra_qjs_drain_jobs(h);
    return true;
}

static void ra_host_dispatch_dom_event(RaHost *h, RaNode *n, const char *type) {
    if (!n) return;
    if (strcmp(type, "click") == 0 && n->slot_id != 0 && h->has_action_handler) {
        JSValue args[5] = {
            JS_NewInt32(h->ctx, (int32_t)h->slots[n->slot_id].action_id),
            JS_NewInt32(h->ctx, 1),
            JS_NewInt32(h->ctx, 10), JS_NewInt32(h->ctx, 10),
            JS_NewInt32(h->ctx, (int32_t)n->slot_id),
        };
        JSValue out = JS_Call(h->ctx, h->action_handler, JS_UNDEFINED, 5, args);
        JS_FreeValue(h->ctx, out);
        for (int k = 0; k < 5; k++) JS_FreeValue(h->ctx, args[k]);
        ra_qjs_drain_jobs(h);
        ra_host_fire_due_timers(h, h->now_ms, 16);
    }
    if (n->listener_count == 0) return;
    JSValue ev = JS_NewObject(h->ctx);
    JSValue nw = ra_qjs_wrap_node(h, n);
    JS_SetPropertyStr(h->ctx, ev, "type", JS_NewString(h->ctx, type));
    JS_SetPropertyStr(h->ctx, ev, "target", JS_DupValue(h->ctx, nw));
    JS_SetPropertyStr(h->ctx, ev, "currentTarget", JS_DupValue(h->ctx, nw));
    JS_SetPropertyStr(h->ctx, ev, "detail", JS_NewInt32(h->ctx, 1));
    JS_SetPropertyStr(h->ctx, ev, "preventDefault", JS_NewCFunction(h->ctx, ra_qjs_noop, "preventDefault", 0));
    JS_SetPropertyStr(h->ctx, ev, "stopPropagation", JS_NewCFunction(h->ctx, ra_qjs_noop, "stopPropagation", 0));
    JS_SetPropertyStr(h->ctx, ev, "stopImmediatePropagation", JS_NewCFunction(h->ctx, ra_qjs_noop, "stopImmediatePropagation", 0));
    uint16_t snap_cnt = n->listener_count;
    for (uint16_t i = 0; i < snap_cnt; i++) {
        if (n->listeners[i].active && strcmp(n->listeners[i].type, type) == 0) {
            JSValue fn = JS_DupValue(h->ctx, n->listeners[i].fn);
            JSValue out = JS_Call(h->ctx, fn, nw, 1, &ev);
            JS_FreeValue(h->ctx, out);
            JS_FreeValue(h->ctx, fn);
        }
    }
    JS_FreeValue(h->ctx, nw);
    JS_FreeValue(h->ctx, ev);
    ra_qjs_drain_jobs(h);
    ra_host_fire_due_timers(h, h->now_ms, 16);
}

static bool ra_host_eval(RaHost *h, const char *src, size_t len) {
    JSValue out = JS_Eval(h->ctx, src, len, "<real_app.js>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(out)) {
        JS_FreeValue(h->ctx, JS_GetException(h->ctx));
        return false;
    }
    JS_FreeValue(h->ctx, out);
    ra_qjs_drain_jobs(h);
    ra_host_fire_due_timers(h, h->now_ms, 32);
    return true;
}

static void ra_host_release_js_refs(RaHost *h) {
    for (uint32_t i = 0; i < h->all_nodes_len; i++) {
        RaNode *n = h->all_nodes[i];
        if (n->has_js_wrap)    { JS_FreeValue(h->ctx, n->js_wrap);    n->has_js_wrap = false; }
        if (n->has_style_wrap) { JS_FreeValue(h->ctx, n->style_wrap); n->has_style_wrap = false; }
        if (n->has_ctx2d_wrap) { JS_FreeValue(h->ctx, n->ctx2d_wrap); n->has_ctx2d_wrap = false; }
        for (uint16_t j = 0; j < n->listener_count; j++) {
            if (n->listeners[j].active) {
                JS_FreeValue(h->ctx, n->listeners[j].fn);
                n->listeners[j].active = false;
            }
        }
    }
    for (uint32_t i = 0; i < h->timer_len; i++) {
        if (h->timers[i].active) {
            JS_FreeValue(h->ctx, h->timers[i].fn);
            h->timers[i].active = false;
        }
    }
    if (h->has_action_handler) {
        JS_FreeValue(h->ctx, h->action_handler);
        h->has_action_handler = false;
    }
}

#endif /* BENCH_ENGINE_XJS / QJS */

/* ─── Common Lifecycle + Generic DOM Root Initialization ─────────────────── */

static void ra_host_init_dom_roots(RaHost *h, void *ext_body, void *ext_app) {
    h->canvas_hash = UINT64_C(14695981039346656037);
    if (ext_body && ext_app) {
        h->doc_root = ra_node_alloc_ex(h, RA_NODE_ELEMENT, "body", 4u, false);
        h->doc_root->ext_node = ext_body;
        h->app_root = ra_node_alloc_ex(h, RA_NODE_ELEMENT, "div", 3u, false);
        h->app_root->ext_node = ext_app;
        ra_kv_set(&h->app_root->attrs, &h->app_root->attr_count, &h->app_root->attr_cap, "id", 2u, "app", 3u);
        h->app_root->parent = h->doc_root;
        h->doc_root->first_child = h->app_root;
        h->doc_root->last_child = h->app_root;
    } else {
        h->doc_root = ra_node_alloc(h, RA_NODE_ELEMENT, "body", 4u);
        h->app_root = ra_node_alloc(h, RA_NODE_ELEMENT, "div", 3u);
        ra_node_set_attr(h->app_root, "id", 2u, "app", 3u);
        ra_node_insert_before(h->doc_root, h->app_root, NULL);
    }
}

static void ra_host_init_dom(RaHost *h) {
    ra_host_init_dom_roots(h, NULL, NULL);
}

static void ra_host_destroy_c_memory(RaHost *h) {
    for (uint32_t i = 0; i < h->all_nodes_len; i++) {
        RaNode *n = h->all_nodes[i];
        RA_HOOK_FREE(h, n);
        free(n->tag); free(n->tag_upper); free(n->text);
        for (uint16_t a = 0; a < n->attr_count; a++) { free(n->attrs[a].name); free(n->attrs[a].value); }
        free(n->attrs);
        for (uint16_t s = 0; s < n->style_count; s++) { free(n->styles[s].name); free(n->styles[s].value); }
        free(n->styles);
        for (uint16_t l = 0; l < n->listener_count; l++) free(n->listeners[l].type);
        free(n->listeners);
        free(n);
    }
    free(h->all_nodes);
    for (uint32_t i = 0; i < h->all_paths_len; i++) {
        free(h->all_paths[i]->d);
        free(h->all_paths[i]);
    }
    free(h->all_paths);
    free(h->timers);
    for (uint32_t i = 0; i < h->list_count; i++) {
        free(h->lists[i].items);
        free(h->lists[i].pool);
    }
    free(h->lists);
    for (uint32_t i = 0; i < h->branch_count; i++) free(h->branches[i].cached);
    free(h->branches);
    free(h->slots);
    for (uint32_t i = 0; i < h->bp_count; i++) {
        free(h->bps[i].str_offs); free(h->bps[i].str_lens); free(h->bps[i].str_blob);
        free(h->bps[i].nodes); free(h->bps[i].attrs); free(h->bps[i].slot_map);
        free(h->bps[i].free_bases);
    }
    free(h->bps);
    free(h->sc_old_pos); free(h->sc_tails); free(h->sc_prev);
    free(h->sc_in_lis); free(h->sc_used_old); free(h->sc_next_items);
    free(h->sc_ht); free(h->inst_nodes);
}

/* Optional deterministic seeded PRNG helper for reproducible timer/animation runs */
static const char k_ra_deterministic_rng_js[] =
    "(function(){let s=0x243F6A88>>>0;"
    "Math.random=function(){s=(Math.imul(s,1664525)+1013904223)>>>0;return s/4294967296;};})();";

typedef struct {
    const char    *name;
    const char    *init_js;
    const uint8_t *bundle;
    size_t         bundle_len;
    const char    *driver_js;
    int            timer_steps;
} RaExtAppCase;

#if defined(XJS_WITH_EXT_APPS) && XJS_WITH_EXT_APPS
#ifndef XJS_EXT_APP_BUNDLES_HEADER
#error "XJS_WITH_EXT_APPS=1 requires XJS_EXT_APP_BUNDLES_HEADER pointing to a generated header"
#endif
#include XJS_EXT_APP_BUNDLES_HEADER
#endif

#endif /* XJS_REAL_APP_HOST_H */
