/*
 * Real-Hardware Aster + XJS vs Aster + QuickJS Benchmark Harness (RK3506J ARMv7-A)
 * projects/xjs/bench/aster_rk3506_bench.c
 *
 * Links directly against RK3506's production `libaster.so` (+ `libqjs.so`) and `libxjs_arm32.o`.
 * Both engines drive the EXACT SAME real Aster HTML parser, AsterDocument DOM tree,
 * Aster CSS cascade/invalidation/Flexbox Layout (`aster_view_update`), and Aster Cairo
 * software renderer (`aster_view_render_changes`) using identical JS workload scripts.
 */

#define _GNU_SOURCE
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aster/aster.h"
#include "aster/document.h"
#include "aster/graphics.h"
#include "aster/script.h"
#include "aster/slot_abi.h"
#include "aster/view.h"
#include "posix.h"
#include "xjs.h"

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint64_t fnv1a_64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static AsterNode *find_element_by_id(AsterNode *root, const char *target_id) {
    if (!root) return NULL;
    size_t tlen = strlen(target_id);
    for (AsterNode *n = aster_node_first_child(root); n; n = aster_node_next_sibling(n)) {
        if (aster_node_type(n) == ASTER_NODE_ELEMENT) {
            bool present = false;
            AsterStringView v = aster_node_attribute(n, "id", &present);
            if (present && v.length == tlen && memcmp(v.data, target_id, tlen) == 0) {
                return n;
            }
        }
        AsterNode *sub = find_element_by_id(n, target_id);
        if (sub) return sub;
    }
    return NULL;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * C11 Aster SLOT ABI v1 Runtime Bridge for XJS (`aster.slot` on real AsterDocument)
 * Mirrors Aster's `src/script/slot.c` wire-for-wire using public `aster_node_*` API.
 * ═══════════════════════════════════════════════════════════════════════════ */

typedef struct {
    uint16_t name_str;
    uint16_t val_str;
} XSlotAttrDef;

typedef struct {
    uint8_t  kind;
    uint8_t  attr_count;
    uint16_t parent_idx;
    uint16_t name_or_text;
    uint16_t static_class;
    uint16_t action_mask;
    uint16_t action_id;
    uint32_t attr_offset;
} XSlotNodeDef;

typedef struct {
    uint16_t node_count;
    uint16_t slot_count;
    uint16_t str_count;
    char     *str_blob;
    uint32_t *str_offs;
    uint32_t *str_lens;
    XSlotNodeDef *nodes;
    XSlotAttrDef *attrs;
    uint16_t *slot_map;
    uint32_t *free_bases;
    uint32_t free_count;
    uint32_t free_cap;
} XSlotBlueprint;

typedef struct {
    AsterNode *node;
    uint32_t   bp_id;
    uint16_t   action_mask;
    uint16_t   action_id;
    int32_t    item_key;
} XSlotEntry;

typedef struct {
    int32_t    key;
    AsterNode *root;
    uint32_t   base_slot;
} XSlotListItem;

typedef struct {
    int32_t key;
    int32_t index;
} XSlotKeyBucket;

typedef struct {
    uint32_t       list_slot;
    uint32_t       anchor_slot;
    uint32_t       bp_id;
    XSlotListItem *items;
    uint32_t       count;
    uint32_t       cap;
    XSlotListItem *pool;
    uint32_t       pool_count;
    uint32_t       pool_cap;
} XSlotList;

typedef struct {
    Aster         *aster;
    AsterDocument *doc;
    XjsVm         *vm;
    uint16_t       node_class_id;

    XSlotBlueprint *bps;
    uint32_t        bp_count;
    uint32_t        bp_cap;

    XSlotEntry     *slots;
    uint32_t        slot_count;
    uint32_t        slot_cap;

    XSlotList      *lists;
    uint32_t        list_count;
    uint32_t        list_cap;

    int32_t        *sc_old_pos;
    int32_t        *sc_tails;
    int32_t        *sc_prev;
    uint8_t        *sc_in_lis;
    uint8_t        *sc_used_old;
    XSlotListItem  *sc_next_items;
    uint32_t        sc_cap;
    XSlotKeyBucket *sc_ht;
    uint32_t        sc_ht_cap;

    AsterNode     **inst_nodes;
    uint32_t        inst_cap;
    XjsVal          action_handler;
    uint64_t        slot_c_ns;
} AsterXjsSlot;

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t xslot_key_hash(int32_t k) {
    uint32_t x = (uint32_t)k;
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static bool xslot_ensure_slots(AsterXjsSlot *rt, uint32_t need) {
    if (need <= rt->slot_cap) return true;
    uint32_t cap = rt->slot_cap ? rt->slot_cap : 256u;
    while (cap < need) cap *= 2u;
    XSlotEntry *nx = (XSlotEntry *)realloc(rt->slots, (size_t)cap * sizeof(*nx));
    if (!nx) return false;
    memset(nx + rt->slot_cap, 0, (size_t)(cap - rt->slot_cap) * sizeof(*nx));
    rt->slots = nx;
    rt->slot_cap = cap;
    return true;
}

static XSlotEntry *xslot_get(AsterXjsSlot *rt, uint32_t id) {
    if (!id || id > rt->slot_count) return NULL;
    return rt->slots[id].node ? &rt->slots[id] : NULL;
}

static void xslot_set_text_inplace(AsterDocument *doc, AsterNode *n, const char *txt, size_t len) {
    if (aster_node_type(n) == ASTER_NODE_TEXT) {
        AsterStringView cur = aster_node_data(n);
        if (cur.length == len && (!len || memcmp(cur.data, txt, len) == 0)) return;
        aster_node_set_data(n, txt, len);
        return;
    }
    AsterNode *first = aster_node_first_child(n);
    if (first && !aster_node_next_sibling(first) && aster_node_type(first) == ASTER_NODE_TEXT) {
        AsterStringView cur = aster_node_data(first);
        if (cur.length == len && (!len || memcmp(cur.data, txt, len) == 0)) return;
        if (len) {
            aster_node_set_data(first, txt, len);
            return;
        }
    }
    while ((first = aster_node_first_child(n)) != NULL) {
        aster_node_remove(first);
    }
    if (len) {
        AsterNode *child = NULL;
        if (aster_node_create(doc, ASTER_NODE_TEXT, ASTER_NS_NONE, NULL, txt, len, &child) == ASTER_OK && child) {
            aster_node_insert(n, child, NULL);
            aster_node_release(child);
        }
    }
}

static void xslot_set_attr_checked(AsterNode *n, const char *name, const char *val, size_t len) {
    bool present = false;
    AsterStringView cur = aster_node_attribute(n, name, &present);
    if (present && cur.length == len && (!len || memcmp(cur.data, val, len) == 0)) return;
    aster_node_set_attribute(n, name, val, len);
}

static void xslot_toggle_class(AsterNode *n, const char *tok, size_t tok_len, bool enable) {
    if (!tok_len) return;
    bool present = false;
    AsterStringView cur = aster_node_attribute(n, "class", &present);
    const char *p = cur.data;
    size_t rem = cur.length, off = 0, m_start = 0, m_end = 0;
    bool found = false;
    while (off < rem) {
        while (off < rem && (p[off] == ' ' || p[off] == '\t')) ++off;
        size_t st = off;
        while (off < rem && p[off] != ' ' && p[off] != '\t') ++off;
        if (off - st == tok_len && memcmp(p + st, tok, tok_len) == 0) {
            found = true; m_start = st; m_end = off; break;
        }
    }
    if ((enable && found) || (!enable && !found)) return;
    char buf[512];
    size_t out_len = 0;
    if (enable) {
        if (cur.length && cur.length + tok_len + 2u < sizeof(buf)) {
            memcpy(buf, cur.data, cur.length);
            out_len = cur.length;
            buf[out_len++] = ' ';
        }
        if (out_len + tok_len < sizeof(buf)) {
            memcpy(buf + out_len, tok, tok_len);
            out_len += tok_len;
        }
    } else {
        size_t s0 = m_start, e0 = m_end;
        if (s0 > 0 && p[s0 - 1] == ' ') --s0;
        else if (e0 < cur.length && p[e0] == ' ') ++e0;
        if (s0 > 0 && s0 < sizeof(buf)) { memcpy(buf, p, s0); out_len = s0; }
        if (e0 < cur.length && out_len + (cur.length - e0) < sizeof(buf)) {
            memcpy(buf + out_len, p + e0, cur.length - e0);
            out_len += cur.length - e0;
        }
    }
    aster_node_set_attribute(n, "class", buf, out_len);
}

static size_t fmt_f32_clean(char *buf, size_t cap, float v) {
    float r = roundf(v);
    if (fabsf(v - r) < 1e-4f && fabsf(r) < 1e7f) {
        int n = snprintf(buf, cap, "%d", (int)r);
        return n > 0 ? (size_t)n : 0;
    }
    int n = snprintf(buf, cap, "%.2f", (double)v);
    return n > 0 ? (size_t)n : 0;
}

static void xslot_destroy_instance(AsterXjsSlot *rt, uint32_t bp_id, uint32_t base_slot, AsterNode *root_opt) {
    if (!bp_id || bp_id > rt->bp_count) return;
    XSlotBlueprint *bp = &rt->bps[bp_id - 1u];
    bool owns = bp->slot_count && base_slot && base_slot + bp->slot_count - 1u <= rt->slot_count &&
                rt->slots[base_slot].bp_id == bp_id;
    AsterNode *root = root_opt ? root_opt : (owns ? rt->slots[base_slot].node : NULL);
    if (root && aster_node_parent(root)) aster_node_remove(root);
    if (owns) {
        for (uint32_t k = 0; k < bp->slot_count; ++k) {
            XSlotEntry *e = &rt->slots[base_slot + k];
            if (e->node) { aster_node_release(e->node); e->node = NULL; }
            e->bp_id = 0; e->action_mask = 0; e->action_id = 0; e->item_key = 0;
        }
        if (bp->free_count == bp->free_cap) {
            uint32_t ncap = bp->free_cap ? bp->free_cap * 2u : 32u;
            uint32_t *nb = (uint32_t *)realloc(bp->free_bases, (size_t)ncap * sizeof(*nb));
            if (nb) { bp->free_bases = nb; bp->free_cap = ncap; }
        }
        if (bp->free_count < bp->free_cap) bp->free_bases[bp->free_count++] = base_slot;
    }
}

static bool xslot_instantiate_bp(AsterXjsSlot *rt, uint32_t bp_id, AsterNode *parent, AsterNode *anchor,
                                 int32_t item_key, AsterNode **out_root, uint32_t *out_base) {
    if (!bp_id || bp_id > rt->bp_count) return false;
    XSlotBlueprint *bp = &rt->bps[bp_id - 1u];
    if (bp->node_count > rt->inst_cap) {
        uint32_t cap = rt->inst_cap ? rt->inst_cap : 64u;
        while (cap < bp->node_count) cap *= 2u;
        AsterNode **arr = (AsterNode **)realloc(rt->inst_nodes, (size_t)cap * sizeof(*arr));
        if (!arr) return false;
        rt->inst_nodes = arr;
        rt->inst_cap = cap;
    }
    uint32_t base = 0;
    if (bp->slot_count) {
        if (bp->free_count) {
            base = bp->free_bases[--bp->free_count];
        } else {
            if (!xslot_ensure_slots(rt, rt->slot_count + bp->slot_count + 1u)) return false;
            base = rt->slot_count + 1u;
            rt->slot_count += bp->slot_count;
        }
    }
    AsterNode *root = NULL;
    for (uint32_t i = 0; i < bp->node_count; ++i) {
        const XSlotNodeDef *nd = &bp->nodes[i];
        const char *str = bp->str_blob + bp->str_offs[nd->name_or_text];
        size_t slen = bp->str_lens[nd->name_or_text];
        AsterNode *n = NULL;
        AsterStatus st = ASTER_INVALID;
        if (nd->kind == ASTER_SLOT_NODE_HTML) {
            st = aster_node_create(rt->doc, ASTER_NODE_ELEMENT, ASTER_NS_HTML, str, NULL, 0, &n);
        } else if (nd->kind == ASTER_SLOT_NODE_SVG) {
            st = aster_node_create(rt->doc, ASTER_NODE_ELEMENT, ASTER_NS_SVG, str, NULL, 0, &n);
        } else if (nd->kind == ASTER_SLOT_NODE_TEXT) {
            st = aster_node_create(rt->doc, ASTER_NODE_TEXT, ASTER_NS_NONE, NULL, str, slen, &n);
        } else {
            st = aster_node_create(rt->doc, ASTER_NODE_COMMENT, ASTER_NS_NONE, NULL, str, slen, &n);
        }
        if (st != ASTER_OK || !n) return false;
        rt->inst_nodes[i] = n;
        if (nd->kind == ASTER_SLOT_NODE_HTML || nd->kind == ASTER_SLOT_NODE_SVG) {
            if (nd->static_class != 0xFFFFu) {
                aster_node_set_attribute(n, "class",
                    bp->str_blob + bp->str_offs[nd->static_class], bp->str_lens[nd->static_class]);
            }
            for (uint32_t k = 0; k < nd->attr_count; ++k) {
                const XSlotAttrDef *ad = &bp->attrs[nd->attr_offset + k];
                aster_node_set_attribute(n,
                    bp->str_blob + bp->str_offs[ad->name_str],
                    bp->str_blob + bp->str_offs[ad->val_str],
                    bp->str_lens[ad->val_str]);
            }
        }
        if (nd->parent_idx == 0xFFFFu) {
            root = n;
        } else {
            aster_node_insert(rt->inst_nodes[nd->parent_idx], n, NULL);
            aster_node_release(n); /* parent now retains child */
        }
    }
    for (uint32_t k = 0; k < bp->slot_count; ++k) {
        uint16_t nidx = bp->slot_map[k];
        AsterNode *n = rt->inst_nodes[nidx];
        const XSlotNodeDef *nd = &bp->nodes[nidx];
        aster_node_retain(n);
        rt->slots[base + k] = (XSlotEntry){
            .node = n, .bp_id = bp_id,
            .action_mask = nd->action_mask, .action_id = nd->action_id, .item_key = item_key
        };
    }
    if (parent && root) aster_node_insert(parent, root, anchor);
    if (out_root) {
        *out_root = root; /* transfer initial creation retain to caller */
    } else if (root) {
        aster_node_release(root);
    }
    if (out_base) *out_base = base;
    return true;
}

/* ── XJS Native Function Bindings for `aster.slot.*` & `document.getElementById` ── */

static XjsVal xjs_fn_get_element_by_id(XjsVm *vm, void *ud, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)this_val;
    AsterXjsSlot *rt = (AsterXjsSlot *)ud;
    if (argc < 1) return xjs_null();
    size_t len = 0;
    const char *id = xjs_as_cstr(vm, argv[0], &len);
    if (!id) return xjs_null();
    char tmp[128];
    if (len >= sizeof(tmp)) len = sizeof(tmp) - 1;
    memcpy(tmp, id, len);
    tmp[len] = '\0';
    AsterNode *n = find_element_by_id(aster_document_node(rt->doc), tmp);
    if (!n) return xjs_null();
    return xjs_new_host_object(vm, rt->node_class_id, n);
}

static XjsVal xjs_slot_define_blueprint(XjsVm *vm, void *ud, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)this_val;
    AsterXjsSlot *rt = (AsterXjsSlot *)ud;
    if (argc < 1) return xjs_i32(0);
    size_t len = 0;
    const uint8_t *buf = xjs_typed_data(vm, argv[0], &len);
    if (!buf || len < 20u) return xjs_i32(0);
    if (buf[0] != 'A' || buf[1] != 'S' || buf[2] != 'T' || buf[3] != 'B') return xjs_i32(0);
    uint16_t node_count = rd_u16(buf + 8);
    uint16_t slot_count = rd_u16(buf + 10);
    uint16_t str_count  = rd_u16(buf + 12);
    uint32_t str_bytes  = rd_u32(buf + 14);
    size_t pos = 20u;
    size_t offs_bytes = (size_t)(str_count + 1u) * 4u;
    if (pos + offs_bytes + str_bytes > len) return xjs_i32(0);

    XSlotBlueprint bp;
    memset(&bp, 0, sizeof(bp));
    bp.node_count = node_count; bp.slot_count = slot_count; bp.str_count = str_count;
    bp.str_offs = (uint32_t *)malloc((size_t)(str_count ? str_count : 1u) * 4u);
    bp.str_lens = (uint32_t *)malloc((size_t)(str_count ? str_count : 1u) * 4u);
    bp.str_blob = (char *)malloc((size_t)str_bytes + (size_t)str_count + 1u);

    const uint8_t *raw_offs = buf + pos;
    const uint8_t *raw_blob = buf + pos + offs_bytes;
    uint32_t dst_off = 0;
    for (uint32_t i = 0; i < str_count; ++i) {
        uint32_t o0 = rd_u32(raw_offs + (size_t)i * 4u);
        uint32_t o1 = rd_u32(raw_offs + (size_t)(i + 1u) * 4u);
        uint32_t sl = o1 - o0;
        bp.str_offs[i] = dst_off;
        bp.str_lens[i] = sl;
        if (sl) memcpy(bp.str_blob + dst_off, raw_blob + o0, sl);
        bp.str_blob[dst_off + sl] = '\0';
        dst_off += sl + 1u;
    }
    pos += offs_bytes + str_bytes;

    size_t scan = pos;
    uint32_t total_attrs = 0;
    for (uint32_t i = 0; i < node_count; ++i) {
        uint8_t ac = buf[scan + 1];
        scan += 12u + (size_t)ac * 4u;
        total_attrs += ac;
    }
    bp.nodes = node_count ? (XSlotNodeDef *)malloc((size_t)node_count * sizeof(*bp.nodes)) : NULL;
    bp.attrs = total_attrs ? (XSlotAttrDef *)malloc((size_t)total_attrs * sizeof(*bp.attrs)) : NULL;
    uint32_t attr_cur = 0;
    for (uint32_t i = 0; i < node_count; ++i) {
        uint8_t kind = buf[pos], ac = buf[pos + 1];
        bp.nodes[i] = (XSlotNodeDef){
            .kind = kind, .attr_count = ac,
            .parent_idx = rd_u16(buf + pos + 2), .name_or_text = rd_u16(buf + pos + 4),
            .static_class = rd_u16(buf + pos + 6), .action_mask = rd_u16(buf + pos + 8),
            .action_id = rd_u16(buf + pos + 10), .attr_offset = attr_cur
        };
        pos += 12u;
        for (uint32_t k = 0; k < ac; ++k) {
            bp.attrs[attr_cur++] = (XSlotAttrDef){ rd_u16(buf + pos), rd_u16(buf + pos + 2) };
            pos += 4u;
        }
    }
    bp.slot_map = slot_count ? (uint16_t *)malloc((size_t)slot_count * 2u) : NULL;
    for (uint32_t k = 0; k < slot_count; ++k) {
        bp.slot_map[k] = rd_u16(buf + pos);
        pos += 2u;
    }
    if (rt->bp_count == rt->bp_cap) {
        uint32_t ncap = rt->bp_cap ? rt->bp_cap * 2u : 16u;
        rt->bps = (XSlotBlueprint *)realloc(rt->bps, (size_t)ncap * sizeof(*rt->bps));
        rt->bp_cap = ncap;
    }
    rt->bps[rt->bp_count++] = bp;
    return xjs_i32((int32_t)rt->bp_count);
}

static XjsVal xjs_slot_mount_root(XjsVm *vm, void *ud, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)this_val;
    AsterXjsSlot *rt = (AsterXjsSlot *)ud;
    if (argc < 1) return xjs_i32(0);
    AsterNode *n = (AsterNode *)xjs_get_native_ptr(vm, argv[0], rt->node_class_id);
    if (!n) return xjs_i32(0);
    for (uint32_t i = 1; i <= rt->slot_count; ++i) {
        if (rt->slots[i].node == n) return xjs_i32((int32_t)i);
    }
    if (!xslot_ensure_slots(rt, rt->slot_count + 2u)) return xjs_i32(0);
    uint32_t id = ++rt->slot_count;
    aster_node_retain(n);
    rt->slots[id] = (XSlotEntry){ .node = n, .bp_id = 0, .action_mask = 0, .action_id = 0, .item_key = 0 };
    return xjs_i32((int32_t)id);
}

static XjsVal xjs_slot_instantiate(XjsVm *vm, void *ud, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)vm; (void)this_val;
    AsterXjsSlot *rt = (AsterXjsSlot *)ud;
    if (argc < 2) return xjs_i32(0);
    uint32_t bp_id = (uint32_t)xjs_as_i32(argv[0]);
    uint32_t parent_slot = (uint32_t)xjs_as_i32(argv[1]);
    uint32_t anchor_slot = (argc >= 3 && xjs_is_number(argv[2])) ? (uint32_t)xjs_as_i32(argv[2]) : 0u;
    XSlotEntry *pe = xslot_get(rt, parent_slot);
    if (!pe) return xjs_i32(0);
    AsterNode *anchor = anchor_slot ? (xslot_get(rt, anchor_slot) ? xslot_get(rt, anchor_slot)->node : NULL) : NULL;
    uint32_t base = 0;
    if (!xslot_instantiate_bp(rt, bp_id, pe->node, anchor, 0, NULL, &base)) return xjs_i32(0);
    return xjs_i32((int32_t)base);
}

static XjsVal xjs_slot_destroy_inst(XjsVm *vm, void *ud, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)vm; (void)this_val;
    AsterXjsSlot *rt = (AsterXjsSlot *)ud;
    if (argc < 2) return xjs_undefined();
    xslot_destroy_instance(rt, (uint32_t)xjs_as_i32(argv[0]), (uint32_t)xjs_as_i32(argv[1]), NULL);
    return xjs_undefined();
}

static XjsVal xjs_slot_commit(XjsVm *vm, void *ud, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)this_val;
    AsterXjsSlot *rt = (AsterXjsSlot *)ud;
    if (argc < 1) return xjs_undefined();
    size_t ops_bytes = 0, f32_bytes = 0;
    const uint32_t *ops = (const uint32_t *)xjs_typed_data(vm, argv[0], &ops_bytes);
    if (!ops || !ops_bytes) return xjs_undefined();
    const float *f32s = (argc >= 2 && xjs_is_typed_array(argv[1]))
        ? (const float *)xjs_typed_data(vm, argv[1], &f32_bytes) : NULL;
    uint32_t f32_count = (uint32_t)(f32_bytes / 4u);
    XjsVal strs = (argc >= 3) ? argv[2] : xjs_undefined();
    uint32_t op_count = (uint32_t)(ops_bytes / 16u);
    if (argc >= 4 && xjs_is_number(argv[3])) {
        uint32_t req = (uint32_t)xjs_as_i32(argv[3]);
        if (req < op_count) op_count = req;
    }

    uint64_t hp0 = monotonic_ns();
    for (uint32_t i = 0; i < op_count; ++i) {
        uint32_t hdr = ops[i * 4u + 0u];
        uint32_t sid = ops[i * 4u + 1u];
        uint32_t a   = ops[i * 4u + 2u];
        uint32_t b   = ops[i * 4u + 3u];
        uint32_t op  = hdr & 0xFFu;
        uint32_t sub = (hdr >> 8) & 0xFFu;
        if (op == ASTER_SLOT_OP_NOP) continue;
        XSlotEntry *e = xslot_get(rt, sid);
        if (!e) continue;
        AsterNode *n = e->node;

        switch (op) {
        case ASTER_SLOT_OP_SET_TEXT: {
            size_t sl = 0;
            const char *sp = xjs_as_cstr(vm, xjs_arr_get(vm, strs, a), &sl);
            if (sp) xslot_set_text_inplace(rt->doc, n, sp, sl);
            break;
        }
        case ASTER_SLOT_OP_SET_TEXT_I32: {
            char buf[24];
            int len = snprintf(buf, sizeof(buf), "%" PRId32, (int32_t)a);
            if (len > 0) xslot_set_text_inplace(rt->doc, n, buf, (size_t)len);
            break;
        }
        case ASTER_SLOT_OP_SET_TEXT_FMT: {
            size_t tlen = 0;
            const char *tpl = xjs_as_cstr(vm, xjs_arr_get(vm, strs, a), &tlen);
            if (!tpl) break;
            char out[256];
            size_t opos = 0;
            uint32_t argi = 0;
            for (size_t ti = 0; ti < tlen && opos + 1u < sizeof(out); ) {
                if (tpl[ti] == '%' && ti + 1u < tlen) {
                    char c1 = tpl[ti + 1u];
                    if (c1 == '%') { out[opos++] = '%'; ti += 2u; continue; }
                    if (c1 == 'd' || c1 == 'f') {
                        float fv = (f32s && b + argi < f32_count && argi < sub) ? f32s[b + argi] : 0.0f;
                        ++argi;
                        int w = (c1 == 'd')
                            ? snprintf(out + opos, sizeof(out) - opos, "%d", (int)roundf(fv))
                            : snprintf(out + opos, sizeof(out) - opos, "%.1f", (double)fv);
                        if (w > 0) opos += ((size_t)w < sizeof(out) - opos) ? (size_t)w : (sizeof(out) - opos - 1u);
                        ti += 2u;
                        continue;
                    }
                }
                out[opos++] = tpl[ti++];
            }
            xslot_set_text_inplace(rt->doc, n, out, opos);
            break;
        }
        case ASTER_SLOT_OP_SET_CLASS: {
            size_t sl = 0;
            const char *sp = xjs_as_cstr(vm, xjs_arr_get(vm, strs, a), &sl);
            if (sp) xslot_set_attr_checked(n, "class", sp, sl);
            break;
        }
        case ASTER_SLOT_OP_TOGGLE_CLASS: {
            size_t sl = 0;
            const char *sp = xjs_as_cstr(vm, xjs_arr_get(vm, strs, a), &sl);
            if (sp) xslot_toggle_class(n, sp, sl, b != 0);
            break;
        }
        case ASTER_SLOT_OP_SET_ATTR: {
            size_t nl = 0;
            const char *np = xjs_as_cstr(vm, xjs_arr_get(vm, strs, a), &nl);
            if (!np) break;
            if (b == 0xFFFFFFFFu) {
                aster_node_remove_attribute(n, np);
            } else {
                size_t vl = 0;
                const char *vp = xjs_as_cstr(vm, xjs_arr_get(vm, strs, b), &vl);
                if (vp) xslot_set_attr_checked(n, np, vp, vl);
            }
            break;
        }
        case ASTER_SLOT_OP_SET_STYLE_F32: {
            if (!f32s || b >= f32_count) break;
            float v0 = f32s[b];
            char buf[96];
            int bl = 0;
            switch (a) {
            case ASTER_SLOT_STYLE_OPACITY:     bl = snprintf(buf, sizeof(buf), "opacity:%.2f", (double)v0); break;
            case ASTER_SLOT_STYLE_WIDTH_PX:    bl = snprintf(buf, sizeof(buf), "width:%.2fpx", (double)v0); break;
            case ASTER_SLOT_STYLE_HEIGHT_PX:   bl = snprintf(buf, sizeof(buf), "height:%.2fpx", (double)v0); break;
            case ASTER_SLOT_STYLE_LEFT_PX:     bl = snprintf(buf, sizeof(buf), "left:%.2fpx", (double)v0); break;
            case ASTER_SLOT_STYLE_TOP_PX:      bl = snprintf(buf, sizeof(buf), "top:%.2fpx", (double)v0); break;
            case ASTER_SLOT_STYLE_TRANSLATE_X: bl = snprintf(buf, sizeof(buf), "transform:translateX(%.2fpx)", (double)v0); break;
            case ASTER_SLOT_STYLE_TRANSLATE_Y: bl = snprintf(buf, sizeof(buf), "transform:translateY(%.2fpx)", (double)v0); break;
            case ASTER_SLOT_STYLE_SCALE:       bl = snprintf(buf, sizeof(buf), "transform:scale(%.3f)", (double)v0); break;
            default: break;
            }
            if (bl > 0 && (size_t)bl < sizeof(buf)) xslot_set_attr_checked(n, "style", buf, (size_t)bl);
            break;
        }
        case ASTER_SLOT_OP_SET_SVG_F32: {
            if (!f32s || b >= f32_count) break;
            char buf[64];
            size_t bl = fmt_f32_clean(buf, sizeof(buf), f32s[b]);
            if (a == ASTER_SLOT_SVG_STROKE_DASHOFFSET) xslot_set_attr_checked(n, "stroke-dashoffset", buf, bl);
            break;
        }
        case ASTER_SLOT_OP_SET_VISIBLE:
            xslot_toggle_class(n, "is-hidden", 9u, a == 0);
            break;
        default:
            break;
        }
    }
    rt->slot_c_ns += monotonic_ns() - hp0;
    return xjs_undefined();
}

static bool xslot_ensure_list_scratch(AsterXjsSlot *rt, uint32_t n, uint32_t old_n) {
    uint32_t need = n > old_n ? n : old_n;
    if (need < 16u) need = 16u;
    if (need > rt->sc_cap) {
        uint32_t cap = rt->sc_cap ? rt->sc_cap : 64u;
        while (cap < need) cap *= 2u;
        rt->sc_old_pos    = (int32_t *)realloc(rt->sc_old_pos, (size_t)cap * sizeof(int32_t));
        rt->sc_tails      = (int32_t *)realloc(rt->sc_tails, (size_t)cap * sizeof(int32_t));
        rt->sc_prev       = (int32_t *)realloc(rt->sc_prev, (size_t)cap * sizeof(int32_t));
        rt->sc_in_lis     = (uint8_t *)realloc(rt->sc_in_lis, (size_t)cap);
        rt->sc_used_old   = (uint8_t *)realloc(rt->sc_used_old, (size_t)cap);
        rt->sc_next_items = (XSlotListItem *)realloc(rt->sc_next_items, (size_t)cap * sizeof(XSlotListItem));
        rt->sc_cap = cap;
    }
    uint32_t ht_need = old_n * 2u + 8u, ht_cap = 32u;
    while (ht_cap < ht_need) ht_cap *= 2u;
    if (ht_cap > rt->sc_ht_cap) {
        rt->sc_ht = (XSlotKeyBucket *)realloc(rt->sc_ht, (size_t)ht_cap * sizeof(XSlotKeyBucket));
        rt->sc_ht_cap = ht_cap;
    }
    return true;
}

static XSlotList *xslot_find_or_create_list(AsterXjsSlot *rt, uint32_t list_slot, uint32_t anchor_slot, uint32_t bp_id) {
    for (uint32_t i = 0; i < rt->list_count; ++i) {
        if (rt->lists[i].list_slot == list_slot && rt->lists[i].anchor_slot == anchor_slot) return &rt->lists[i];
    }
    if (rt->list_count == rt->list_cap) {
        uint32_t ncap = rt->list_cap ? rt->list_cap * 2u : 8u;
        rt->lists = (XSlotList *)realloc(rt->lists, (size_t)ncap * sizeof(*rt->lists));
        rt->list_cap = ncap;
    }
    XSlotList *lst = &rt->lists[rt->list_count++];
    memset(lst, 0, sizeof(*lst));
    lst->list_slot = list_slot; lst->anchor_slot = anchor_slot; lst->bp_id = bp_id;
    return lst;
}

static XjsVal xjs_slot_list_sync(XjsVm *vm, void *ud, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)this_val;
    AsterXjsSlot *rt = (AsterXjsSlot *)ud;
    if (argc < 5) return xjs_i32(0);
    uint32_t list_slot = (uint32_t)xjs_as_i32(argv[0]);
    uint32_t bp_id     = (uint32_t)xjs_as_i32(argv[1]);
    uint32_t count     = (uint32_t)xjs_as_i32(argv[3]);
    uint32_t anchor_slot = (argc >= 7 && xjs_is_number(argv[6])) ? (uint32_t)xjs_as_i32(argv[6]) : 0u;
    XSlotEntry *le = xslot_get(rt, list_slot);
    if (!le || !bp_id || bp_id > rt->bp_count) return xjs_i32(0);
    AsterNode *parent = le->node;
    AsterNode *tail_anchor = anchor_slot ? (xslot_get(rt, anchor_slot) ? xslot_get(rt, anchor_slot)->node : NULL) : NULL;

    size_t kbytes = 0, obytes = 0, fbytes = 0;
    const int32_t *keys = count ? (const int32_t *)xjs_typed_data(vm, argv[2], &kbytes) : NULL;
    uint32_t *out_bases = count ? (uint32_t *)xjs_typed_data(vm, argv[4], &obytes) : NULL;
    uint8_t *out_flags  = (argc >= 6 && count && xjs_is_typed_array(argv[5]))
        ? xjs_typed_data(vm, argv[5], &fbytes) : NULL;
    if (count && (!keys || kbytes < (size_t)count * 4u || !out_bases || obytes < (size_t)count * 4u))
        return xjs_i32(0);

    XSlotList *lst = xslot_find_or_create_list(rt, list_slot, anchor_slot, bp_id);
    uint64_t hp0 = monotonic_ns();
    uint32_t old_n = lst->count;
    xslot_ensure_list_scratch(rt, count, old_n);
    if (count > lst->cap) {
        uint32_t ncap = lst->cap ? lst->cap : 64u;
        while (ncap < count) ncap *= 2u;
        lst->items = (XSlotListItem *)realloc(lst->items, (size_t)ncap * sizeof(*lst->items));
        lst->cap = ncap;
    }

    uint32_t ht_mask = 31u;
    while (ht_mask + 1u < old_n * 2u + 8u) ht_mask = ht_mask * 2u + 1u;
    uint32_t ht_size = ht_mask + 1u;
    for (uint32_t i = 0; i < ht_size; ++i) rt->sc_ht[i].index = -1;
    for (uint32_t i = 0; i < old_n; ++i) {
        rt->sc_used_old[i] = 0;
        uint32_t h = xslot_key_hash(lst->items[i].key) & ht_mask;
        while (rt->sc_ht[h].index != -1) h = (h + 1u) & ht_mask;
        rt->sc_ht[h].key = lst->items[i].key;
        rt->sc_ht[h].index = (int32_t)i;
    }

    uint32_t tails_len = 0;
    for (uint32_t i = 0; i < count; ++i) {
        int32_t k = keys[i], found = -1;
        if (old_n) {
            uint32_t h = xslot_key_hash(k) & ht_mask;
            while (rt->sc_ht[h].index != -1) {
                int32_t cand = rt->sc_ht[h].index;
                if (rt->sc_ht[h].key == k && !rt->sc_used_old[cand]) { found = cand; break; }
                h = (h + 1u) & ht_mask;
            }
        }
        rt->sc_old_pos[i] = found;
        rt->sc_in_lis[i] = 0;
        if (found >= 0) {
            rt->sc_used_old[found] = 1;
            uint32_t lo = 0, hi = tails_len;
            while (lo < hi) {
                uint32_t mid = lo + (hi - lo) / 2u;
                if (rt->sc_old_pos[rt->sc_tails[mid]] < found) lo = mid + 1u;
                else hi = mid;
            }
            rt->sc_prev[i] = lo > 0 ? rt->sc_tails[lo - 1u] : -1;
            rt->sc_tails[lo] = (int32_t)i;
            if (lo == tails_len) ++tails_len;
        }
    }
    if (tails_len > 0) {
        int32_t cur = rt->sc_tails[tails_len - 1u];
        while (cur >= 0) { rt->sc_in_lis[cur] = 1; cur = rt->sc_prev[cur]; }
    }

    for (uint32_t i = 0; i < old_n; ++i) {
        if (!rt->sc_used_old[i]) {
            XSlotListItem it = lst->items[i];
            if (it.root && aster_node_parent(it.root)) aster_node_remove(it.root);
            if (lst->pool_count < 512u) {
                if (lst->pool_count == lst->pool_cap) {
                    uint32_t pcap = lst->pool_cap ? lst->pool_cap * 2u : 64u;
                    if (pcap > 512u) pcap = 512u;
                    lst->pool = (XSlotListItem *)realloc(lst->pool, (size_t)pcap * sizeof(*lst->pool));
                    lst->pool_cap = pcap;
                }
                lst->pool[lst->pool_count++] = it;
            } else {
                xslot_destroy_instance(rt, bp_id, it.base_slot, it.root);
                if (it.root) aster_node_release(it.root);
            }
        }
    }

    AsterNode *anchor = tail_anchor;
    uint32_t created_cnt = 0, moved_cnt = 0;
    for (int64_t idx = (int64_t)count - 1; idx >= 0; --idx) {
        uint32_t i = (uint32_t)idx;
        int32_t old_i = rt->sc_old_pos[i];
        XSlotListItem item;
        if (old_i >= 0) {
            item = lst->items[old_i];
            if (!rt->sc_in_lis[i]) {
                aster_node_insert(parent, item.root, anchor);
                ++moved_cnt;
            }
            if (out_flags) out_flags[i] = 0;
        } else {
            if (lst->pool_count > 0) {
                item = lst->pool[--lst->pool_count];
                item.key = keys[i];
                aster_node_insert(parent, item.root, anchor);
            } else {
                AsterNode *root = NULL; uint32_t base = 0;
                if (!xslot_instantiate_bp(rt, bp_id, parent, anchor, keys[i], &root, &base)) break;
                item = (XSlotListItem){ .key = keys[i], .root = root, .base_slot = base };
            }
            ++created_cnt;
            if (out_flags) out_flags[i] = 1;
        }
        rt->sc_next_items[i] = item;
        out_bases[i] = item.base_slot;
        anchor = item.root;
    }
    if (count) memcpy(lst->items, rt->sc_next_items, (size_t)count * sizeof(*lst->items));
    lst->count = count;
    rt->slot_c_ns += monotonic_ns() - hp0;
    return xjs_i32((int32_t)((created_cnt & 0xFFFFu) | ((moved_cnt & 0xFFFFu) << 16)));
}

static void aster_xjs_slot_init(AsterXjsSlot *rt, Aster *a, AsterDocument *doc, XjsVm *vm) {
    memset(rt, 0, sizeof(*rt));
    rt->aster = a; rt->doc = doc; rt->vm = vm;
    rt->action_handler = xjs_undefined();
    rt->node_class_id = xjs_register_host_class(vm, rt, NULL, NULL);

    XjsVal slot_api = xjs_new_object(vm);
    xjs_obj_set(vm, slot_api, "ABI_VERSION",     xjs_i32(ASTER_SLOT_ABI_VERSION));
    xjs_obj_set(vm, slot_api, "defineBlueprint", xjs_new_native_function(vm, xjs_slot_define_blueprint, rt));
    xjs_obj_set(vm, slot_api, "mountRoot",       xjs_new_native_function(vm, xjs_slot_mount_root, rt));
    xjs_obj_set(vm, slot_api, "instantiate",     xjs_new_native_function(vm, xjs_slot_instantiate, rt));
    xjs_obj_set(vm, slot_api, "destroyInstance", xjs_new_native_function(vm, xjs_slot_destroy_inst, rt));
    xjs_obj_set(vm, slot_api, "commit",          xjs_new_native_function(vm, xjs_slot_commit, rt));
    xjs_obj_set(vm, slot_api, "listSync",        xjs_new_native_function(vm, xjs_slot_list_sync, rt));

    XjsVal aster_obj = xjs_new_object(vm);
    xjs_obj_set(vm, aster_obj, "slot", slot_api);
    xjs_set_global(vm, "aster", aster_obj);

    XjsVal doc_obj = xjs_new_object(vm);
    xjs_obj_set(vm, doc_obj, "getElementById", xjs_new_native_function(vm, xjs_fn_get_element_by_id, rt));
    xjs_set_global(vm, "document", doc_obj);
}

static void aster_xjs_slot_destroy(AsterXjsSlot *rt) {
    for (uint32_t i = 0; i < rt->list_count; ++i) {
        for (uint32_t j = 0; j < rt->lists[i].count; ++j)
            if (rt->lists[i].items[j].root) aster_node_release(rt->lists[i].items[j].root);
        for (uint32_t j = 0; j < rt->lists[i].pool_count; ++j)
            if (rt->lists[i].pool[j].root) aster_node_release(rt->lists[i].pool[j].root);
        free(rt->lists[i].items); free(rt->lists[i].pool);
    }
    free(rt->lists);
    for (uint32_t i = 1; i <= rt->slot_count; ++i) {
        if (rt->slots[i].node) aster_node_release(rt->slots[i].node);
    }
    free(rt->slots);
    for (uint32_t i = 0; i < rt->bp_count; ++i) {
        free(rt->bps[i].str_offs); free(rt->bps[i].str_lens); free(rt->bps[i].str_blob);
        free(rt->bps[i].nodes); free(rt->bps[i].attrs); free(rt->bps[i].slot_map);
        free(rt->bps[i].free_bases);
    }
    free(rt->bps);
    free(rt->sc_old_pos); free(rt->sc_tails); free(rt->sc_prev);
    free(rt->sc_in_lis); free(rt->sc_used_old); free(rt->sc_next_items);
    free(rt->sc_ht); free(rt->inst_nodes);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Shared Real Aster HTML + CSS Shell & Identical JS Workload Scripts
 * ═══════════════════════════════════════════════════════════════════════════ */

static const char *BASE_HTML =
"<!doctype html><html><head><meta charset=\"utf-8\"><style>"
"*{box-sizing:border-box;margin:0;padding:0;}"
"body{width:800px;height:480px;background:#121417;color:#f4f6f8;font-family:sans-serif;}"
"#app{display:flex;flex-wrap:wrap;width:800px;padding:8px;gap:6px;}"
".card{display:flex;flex-direction:column;width:190px;padding:8px;background:#1e232a;border-radius:8px;}"
".card.active{background:#2d3b4e;}"
".card.hot{border:1px solid #ff7b3b;}"
".card.is-hidden{display:none;}"
".row{display:flex;justify-content:space-between;align-items:center;height:20px;}"
".title{font-size:13px;color:#fff;}"
".badge{font-size:11px;padding:2px 6px;border-radius:4px;background:#3a4759;}"
".badge.ready{background:#28a745;}"
".meta{font-size:11px;color:#9aa7b8;margin-top:4px;}"
".bar{height:4px;background:#3a86ff;border-radius:2px;margin-top:4px;}"
"</style></head><body><div id=\"app\"></div></body></html>";

/* Common ASTB v1 blueprint builder (in pure JS, identical on QJS and XJS!) */
static const char *JS_COMMON_SLOT_HELPERS =
"function __u16(arr, off, v) { arr[off] = v & 255; arr[off+1] = (v >> 8) & 255; }\n"
"function __u32(arr, off, v) { arr[off]=v&255; arr[off+1]=(v>>8)&255; arr[off+2]=(v>>16)&255; arr[off+3]=(v>>24)&255; }\n"
"function __buildCardBlueprint() {\n"
"  const strs = ['div', 'card', 'row', 'span', 'title', 'badge', 'meta', 'bar', 'Item', '0', '92.0C'];\n"
"  let totalBytes = 0;\n"
"  const offs = [0];\n"
"  for (let i = 0; i < strs.length; i++) { totalBytes += strs[i].length; offs.push(totalBytes); }\n"
"  const nodeCount = 9, slotCount = 5;\n"
"  const hdrSize = 20, offsSize = (strs.length + 1) * 4;\n"
"  const totalSize = hdrSize + offsSize + totalBytes + nodeCount * 12 + slotCount * 2;\n"
"  const buf = new Uint8Array(totalSize);\n"
"  buf[0]=65; buf[1]=83; buf[2]=84; buf[3]=66;\n" /* 'A','S','T','B' */
"  __u16(buf, 4, 1); __u16(buf, 6, 0); __u16(buf, 8, nodeCount); __u16(buf, 10, slotCount);\n"
"  __u16(buf, 12, strs.length); __u32(buf, 14, totalBytes); __u16(buf, 18, 0);\n"
"  let p = 20;\n"
"  for (let i = 0; i < offs.length; i++) { __u32(buf, p, offs[i]); p += 4; }\n"
"  for (let i = 0; i < strs.length; i++) {\n"
"    const s = strs[i];\n"
"    for (let j = 0; j < s.length; j++) { buf[p++] = s.charCodeAt(j); }\n"
"  }\n"
"  function putNode(kind, par, nm, cls) {\n"
"    buf[p]=kind; buf[p+1]=0; __u16(buf,p+2,par); __u16(buf,p+4,nm); __u16(buf,p+6,cls); __u16(buf,p+8,0); __u16(buf,p+10,0); p+=12;\n"
"  }\n"
"  putNode(0, 65535, 0, 1);\n" /* 0: div.card (slot +0) */
"  putNode(0, 0, 0, 2);\n"     /* 1: div.row */
"  putNode(0, 1, 3, 4);\n"     /* 2: span.title (slot +1) */
"  putNode(2, 2, 8, 65535);\n" /* 3: text 'Item' */
"  putNode(0, 1, 3, 5);\n"     /* 4: span.badge (slot +2) */
"  putNode(2, 4, 9, 65535);\n" /* 5: text '0' */
"  putNode(0, 0, 0, 6);\n"     /* 6: div.meta (slot +3) */
"  putNode(2, 6, 10, 65535);\n"/* 7: text '92.0C' */
"  putNode(0, 0, 0, 7);\n"     /* 8: div.bar (slot +4) */
"  __u16(buf, p, 0); __u16(buf, p+2, 2); __u16(buf, p+4, 4); __u16(buf, p+6, 6); __u16(buf, p+8, 8);\n"
"  return buf;\n"
"}\n"
"__slot = aster.slot;\n"
"__rootSlot = __slot.mountRoot(document.getElementById('app'));\n"
"__cardBp = __slot.defineBlueprint(__buildCardBlueprint());\n"
"__ops = new Uint32Array(4096 * 4);\n"
"__f32 = new Float32Array(2048);\n"
"__keys = new Int32Array(512);\n"
"__bases = new Uint32Array(512);\n"
"__flags = new Uint8Array(512);\n"
"__bench_checksum = 0;\n";

/* W1: Initial Mount of 256 cards (2,304 real AsterNodes!) */
static const char *JS_W1_MOUNT =
"__N = 256;\n"
"__items = [];\n"
"for (let i = 0; i < __N; i++) {\n"
"  __keys[i] = i + 1;\n"
"  __items.push({ id: i + 1, temp: 90.0 + (i & 7) * 0.5, count: i * 3, active: (i & 3) === 0, width: 40 + (i & 63) * 2 });\n"
"}\n"
"__slot.listSync(__rootSlot, __cardBp, __keys, __N, __bases, __flags);\n"
"__mountStrs = ['active', 'ready', 'Drink-%d', '%f C'];\n"
"let __op = 0, __fp = 0;\n"
"const _ops = __ops, _f32 = __f32, _bases = __bases, _items = __items, _N = __N;\n"
"for (let i = 0; i < _N; i++) {\n"
"  const b = _bases[i], it = _items[i];\n"
"  _f32[__fp] = it.id;\n"
"  _ops[__op*4]=3|(1<<8); _ops[__op*4+1]=b+1; _ops[__op*4+2]=2; _ops[__op*4+3]=__fp; __op++; __fp++;\n"
"  _ops[__op*4]=2; _ops[__op*4+1]=b+2; _ops[__op*4+2]=it.count; _ops[__op*4+3]=0; __op++;\n"
"  _f32[__fp] = it.temp;\n"
"  _ops[__op*4]=3|(1<<8); _ops[__op*4+1]=b+3; _ops[__op*4+2]=3; _ops[__op*4+3]=__fp; __op++; __fp++;\n"
"  if (it.active) { _ops[__op*4]=5; _ops[__op*4+1]=b; _ops[__op*4+2]=0; _ops[__op*4+3]=1; __op++; }\n"
"}\n"
"__slot.commit(_ops, _f32, __mountStrs, __op);\n"
"__bench_checksum = __op + _bases[_N - 1];\n";

/* W2: Reactive State Diff + 10% Dirty Update (called 60 times, 1 frame per call) */
static const char *JS_W2_INIT =
"__w2_frame = 0;\n"
"__w2_strs = ['active', 'hot', '%f C'];\n"
"__w2_tick = () => {\n"
"  __w2_frame++;\n"
"  const f = __w2_frame, N = __N, items = __items, bases = __bases, ops = __ops, f32 = __f32;\n"
"  let op = 0, fp = 0, acc = 0;\n"
"  const stride = 10;\n"
"  const phase = f % stride;\n"
"  for (let i = 0; i < N; i++) {\n"
"    const it = items[i];\n"
"    const nextCount = it.count + ((i % stride === phase) ? 1 : 0);\n"
"    const nextTemp = 90.0 + (((i + f) & 15) * 0.25);\n"
"    const nextActive = (((i + f) & 7) === 0);\n"
"    const b = bases[i];\n"
"    if (nextCount !== it.count) {\n"
"      it.count = nextCount;\n"
"      ops[op*4]=2; ops[op*4+1]=b+2; ops[op*4+2]=nextCount; ops[op*4+3]=0; op++;\n"
"      f32[fp] = nextTemp;\n"
"      ops[op*4]=3|(1<<8); ops[op*4+1]=b+3; ops[op*4+2]=2; ops[op*4+3]=fp; op++; fp++;\n"
"      it.temp = nextTemp;\n"
"      acc += nextCount;\n"
"    }\n"
"    if (nextActive !== it.active) {\n"
"      it.active = nextActive;\n"
"      ops[op*4]=5; ops[op*4+1]=b; ops[op*4+2]=0; ops[op*4+3]=nextActive ? 1 : 0; op++;\n"
"    }\n"
"  }\n"
"  __slot.commit(ops, f32, __w2_strs, op);\n"
"  __bench_checksum += acc + op;\n"
"}\n";

/* W3: Keyed List Reorder / Swap-2 + Rotate (N=128 rows x 40 frames) */
static const char *JS_W3_INIT =
"__L = 128;\n"
"for (let i = 0; i < __L; i++) __keys[i] = i + 1;\n"
"__slot.listSync(__rootSlot, __cardBp, __keys, __L, __bases, __flags);\n"
"__w3_frame = 0;\n"
"__w3_strs = ['hot', '%f C'];\n"
"__w3_tick = () => {\n"
"  __w3_frame++;\n"
"  const f = __w3_frame, keys = __keys, bases = __bases, ops = __ops, f32 = __f32;\n"
"  const a = (f * 7) & 127;\n"
"  const b = (f * 13 + 31) & 127;\n"
"  const tmp = keys[a]; keys[a] = keys[b]; keys[b] = tmp;\n"
"  const a2 = (f * 3 + 5) & 127;\n"
"  const b2 = 127 - a2;\n"
"  const tmp2 = keys[a2]; keys[a2] = keys[b2]; keys[b2] = tmp2;\n"
"  const stats = __slot.listSync(__rootSlot, __cardBp, keys, __L, bases, __flags);\n"
"  let op = 0, fp = 0;\n"
"  for (let i = 0; i < 8; i++) {\n"
"    const idx = (f + i * 15) & 127;\n"
"    const base = bases[idx];\n"
"    ops[op*4]=2; ops[op*4+1]=base+2; ops[op*4+2]=f + idx; ops[op*4+3]=0; op++;\n"
"    f32[fp] = 88.5 + (idx & 7) * 0.5;\n"
"    ops[op*4]=3|(1<<8); ops[op*4+1]=base+3; ops[op*4+2]=1; ops[op*4+3]=fp; op++; fp++;\n"
"  }\n"
"  __slot.commit(ops, f32, __w3_strs, op);\n"
"  __bench_checksum += (stats & 65535) + (stats >> 16) + op;\n"
"}\n";

/* W4: Coffee Machine Live Brew Telemetry + PID + Animation (N=64 widgets x 60 frames) */
static const char *JS_W4_INIT =
"__C = 64;\n"
"for (let i = 0; i < __C; i++) __keys[i] = i + 1;\n"
"__slot.listSync(__rootSlot, __cardBp, __keys, __C, __bases, __flags);\n"
"__pid = { temp: 88.0, target: 93.5, integ: 0.0, prevErr: 0.0, pressure: 0.0, progress: 0.0 };\n"
"__w4_strs = ['ready', '%f C', '%d bar'];\n"
"__w4_frame = 0;\n"
"__w4_tick = () => {\n"
"  __w4_frame++;\n"
"  const f = __w4_frame, C = __C, pid = __pid, bases = __bases, ops = __ops, f32 = __f32;\n"
"  let op = 0, fp = 0;\n"
"  for (let sub = 0; sub < 200; sub++) {\n"
"    const err = pid.target - pid.temp;\n"
"    pid.integ = pid.integ * 0.99 + err * 0.01;\n"
"    const deriv = err - pid.prevErr;\n"
"    pid.prevErr = err;\n"
"    const drive = err * 0.18 + pid.integ * 0.05 + deriv * 0.04;\n"
"    pid.temp += drive * 0.02;\n"
"    pid.pressure = 9.0 * (1.0 - 1.0 / (1.0 + (f * 0.12)));\n"
"    pid.progress = (f % 60) / 60.0;\n"
"  }\n"
"  for (let i = 0; i < C; i++) {\n"
"    const b = bases[i];\n"
"    const localT = pid.temp + (i & 7) * 0.1;\n"
"    const barW = 20.0 + pid.progress * 150.0 + (i & 3) * 4.0;\n"
"    ops[op*4]=2; ops[op*4+1]=b+2; ops[op*4+2]=Math.floor(localT * 10); ops[op*4+3]=0; op++;\n"
"    f32[fp] = localT;\n"
"    ops[op*4]=3|(1<<8); ops[op*4+1]=b+3; ops[op*4+2]=1; ops[op*4+3]=fp; op++; fp++;\n"
"    if ((i & 7) === (f & 7)) {\n"
"      f32[fp] = barW;\n"
"      ops[op*4]=7; ops[op*4+1]=b+4; ops[op*4+2]=1; ops[op*4+3]=fp; op++; fp++;\n"
"      ops[op*4]=5; ops[op*4+1]=b+2; ops[op*4+2]=0; ops[op*4+3]=(f & 1); op++;\n"
"    }\n"
"  }\n"
"  __slot.commit(ops, f32, __w4_strs, op);\n"
"  __bench_checksum += Math.floor(pid.temp * 100) + op;\n"
"}\n";

/* W5: Framework Pure-JS VNode Diff + Reactive State + JSON IPC (M3 B1-B4: 256 nodes x 20 frames) */
static const char *JS_W5_SCRIPT =
"function mkTree(frame) {\n"
"  const list = [];\n"
"  for (let i = 0; i < 256; i++) {\n"
"    const active = ((i + frame) & 7) === 0;\n"
"    list.push({ id: i, title: 'Coffee-' + i, price: 18 + (i & 15), temp: 90 + ((i + frame) & 7), active: active, cls: active ? 'card active' : 'card' });\n"
"  }\n"
"  return list;\n"
"}\n"
"let prev = mkTree(0), patches = 0, jsonAcc = 0;\n"
"for (let f = 1; f <= 20; f++) {\n"
"  const next = mkTree(f);\n"
"  for (let i = 0; i < 256; i++) {\n"
"    const a = prev[i], b = next[i];\n"
"    if (a.temp !== b.temp) patches++;\n"
"    if (a.active !== b.active) patches++;\n"
"    if (a.cls !== b.cls) patches++;\n"
"  }\n"
"  if ((f & 3) === 0) {\n"
"    const payload = JSON.stringify({ frame: f, top: next.slice(0, 16) });\n"
"    const back = JSON.parse(payload);\n"
"    jsonAcc += back.top[15].price + back.frame;\n"
"  }\n"
"  prev = next;\n"
"}\n"
"__bench_checksum = patches + jsonAcc;\n";

/* ═══════════════════════════════════════════════════════════════════════════
 * Unified Runner for All 3 Modes:
 *   MODE_QJS       : Real Aster `libaster.so` + `libqjs.so` (`aster_script_*`)
 *   MODE_XJS_JIT   : Real Aster `libaster.so` + `libxjs_arm32` (ARMv7 VFPv4 JIT)
 *   MODE_XJS_INTERP: Real Aster `libaster.so` + `libxjs_arm32` (Interpreter only)
 * ═══════════════════════════════════════════════════════════════════════════ */

typedef enum { MODE_QJS = 0, MODE_XJS_JIT = 1, MODE_XJS_INTERP = 2 } BenchMode;

typedef struct {
    double w1_js_ms, w1_c_ms, w1_layout_ms, w1_paint_ms;
    double w2_js_ms, w2_c_ms, w2_layout_ms;
    double w3_js_ms, w3_c_ms, w3_layout_ms;
    double w4_js_ms, w4_c_ms, w4_layout_ms;
    double w5_js_ms;
    size_t node_count_w1;
    uint64_t html_hash_w1;
    double app_rect_h_w1;
    int32_t checksum_w1, checksum_w2, checksum_w3, checksum_w4, checksum_w5;
    size_t js_mem_live;
    size_t js_mem_peak;
} BenchReport;

static void quiet_log(void *ctx, bool err, const char *msg, size_t len) {
    (void)ctx;
    if (err) fprintf(stderr, "[ASTER-QJS ERR] %.*s\n", (int)len, msg);
}

typedef struct {
    BenchMode mode;
    Aster *aster;
    AsterDocument *doc;
    AsterView *view;
    AsterScript *script;
    XjsVm *xjs;
    AsterXjsSlot xslot;
    uint32_t *fb;
} EngineCtx;

static void engine_open(EngineCtx *e, BenchMode mode) {
    memset(e, 0, sizeof(*e));
    e->mode = mode;

    AsterConfig cfg;
    aster_config_init(&cfg);
    cfg.platform = aster_posix_platform();
    cfg.memory_limit = 64 * 1024 * 1024;
    if (aster_create(&cfg, &e->aster) != ASTER_OK) {
        fprintf(stderr, "FATAL: aster_create failed\n"); exit(1);
    }
    if (aster_document_create(e->aster, &e->doc) != ASTER_OK) {
        fprintf(stderr, "FATAL: aster_document_create failed\n"); exit(1);
    }
    AsterHTMLParser *parser = NULL;
    AsterHTMLOptions hopts = { .scripting = false };
    aster_html_parser_create(e->doc, NULL, &hopts, &parser);
    aster_html_parser_feed(parser, BASE_HTML, strlen(BASE_HTML), true);
    aster_html_parser_destroy(parser);

    AsterViewConfig vcfg;
    aster_view_config_init(&vcfg);
    vcfg.backend = ASTER_CAIRO;
    vcfg.width = 800;
    vcfg.height = 480;
    if (aster_view_create(e->doc, &vcfg, &e->view) != ASTER_OK) {
        fprintf(stderr, "FATAL: aster_view_create failed\n"); exit(1);
    }
    e->fb = (uint32_t *)calloc(800u * 480u, sizeof(uint32_t));

    if (mode == MODE_QJS) {
        AsterScriptConfig scfg;
        memset(&scfg, 0, sizeof(scfg));
        scfg.log = quiet_log;
        scfg.execution_limit_ns = 30ull * 1000000000ull;
        if (aster_script_create(e->doc, &scfg, &e->script) != ASTER_OK) {
            fprintf(stderr, "FATAL: aster_script_create failed\n"); exit(1);
        }
        aster_script_hotpath_enable(e->script, true);
    } else {
        XjsConfig xcfg;
        memset(&xcfg, 0, sizeof(xcfg));
        xcfg.memory_limit = 16 * 1024 * 1024;
        xcfg.quiet_print = true;
        e->xjs = xjs_vm_create(&xcfg);
        if (!e->xjs) { fprintf(stderr, "FATAL: xjs_vm_create failed\n"); exit(1); }
        xjs_set_jit_enabled(e->xjs, mode == MODE_XJS_JIT);
        if (mode == MODE_XJS_JIT && !xjs_jit_enabled(e->xjs)) {
            fprintf(stderr, "FATAL: this build has no native JIT backend\n");
            exit(1);
        }
        aster_xjs_slot_init(&e->xslot, e->aster, e->doc, e->xjs);
    }
}

static void engine_eval(EngineCtx *e, const char *code, const char *name) {
    if (e->mode == MODE_QJS) {
        AsterStatus st = aster_script_evaluate(e->script, code, strlen(code), name, false);
        if (st != ASTER_OK) fprintf(stderr, "[QJS eval fail %s: %d]\n", name, (int)st);
        aster_script_checkpoint(e->script);
    } else {
        XjsVal out = 0;
        XjsStatus st = xjs_eval(e->xjs, code, strlen(code), &out);
        if (st != XJS_OK) fprintf(stderr, "[XJS eval fail %s: %d]\n", name, (int)st);
        xjs_drain_microtasks(e->xjs);
    }
}

static int32_t engine_get_checksum(EngineCtx *e) {
    if (e->mode == MODE_QJS) {
        /* Read via a small global helper? Wait: AsterScript doesn't expose raw JSValue; store via attribute on #app! */
        engine_eval(e, "document.getElementById('app').setAttribute('data-chk', String(__bench_checksum));", "chk");
        AsterNode *app = find_element_by_id(aster_document_node(e->doc), "app");
        bool present = false;
        AsterStringView v = aster_node_attribute(app, "data-chk", &present);
        if (!present || !v.length) return -1;
        char buf[32];
        size_t n = v.length < 31 ? v.length : 31;
        memcpy(buf, v.data, n); buf[n] = '\0';
        aster_node_remove_attribute(app, "data-chk");
        return (int32_t)strtol(buf, NULL, 10);
    } else {
        return xjs_as_i32(xjs_get_global(e->xjs, "__bench_checksum"));
    }
}

static void engine_reset_slot_c_ns(EngineCtx *e) {
    if (e->mode == MODE_QJS) aster_script_hotpath_reset(e->script);
    else e->xslot.slot_c_ns = 0;
}

static uint64_t engine_get_slot_c_ns(EngineCtx *e) {
    if (e->mode == MODE_QJS) {
        AsterHotpathStats st;
        memset(&st, 0, sizeof(st));
        aster_script_hotpath_snapshot(e->script, &st);
        return st.set_attr_ns + st.tree_mut_ns;
    }
    return e->xslot.slot_c_ns;
}

static void engine_close(EngineCtx *e, size_t *out_live, size_t *out_peak) {
    if (e->mode == MODE_QJS) {
        AsterHotpathStats st;
        memset(&st, 0, sizeof(st));
        aster_script_hotpath_snapshot(e->script, &st);
        if (out_live) *out_live = (size_t)st.qjs_malloc_size;
        if (out_peak) *out_peak = (size_t)st.qjs_malloc_size;
        aster_script_destroy(e->script);
    } else {
        XjsStats st;
        memset(&st, 0, sizeof(st));
        xjs_stats(e->xjs, &st);
        if (out_live) *out_live = st.live_bytes;
        if (out_peak) *out_peak = st.peak_bytes;
        aster_xjs_slot_destroy(&e->xslot);
        xjs_vm_destroy(e->xjs);
    }
    aster_view_destroy(e->view);
    aster_document_destroy(e->doc);
    aster_destroy(e->aster);
    free(e->fb);
}

static BenchReport run_suite(BenchMode mode) {
    BenchReport rep;
    memset(&rep, 0, sizeof(rep));

    /* ── W1 + W2 (256-card SLOT Mount + 60 frames of 10% Reactive Diff Update) ── */
    {
        EngineCtx e;
        engine_open(&e, mode);
        engine_eval(&e, JS_COMMON_SLOT_HELPERS, "common.js");

        engine_reset_slot_c_ns(&e);
        uint64_t t0 = monotonic_ns();
        engine_eval(&e, JS_W1_MOUNT, "w1_mount.js");
        uint64_t t1 = monotonic_ns();
        uint64_t w1_c_ns = engine_get_slot_c_ns(&e);
        aster_view_update(e.view);
        uint64_t t2 = monotonic_ns();
        AsterDrawTarget dt = { .pixels = e.fb, .width = 800, .height = 480, .stride_pixels = 800 };
        AsterPixelRect dirty = {0};
        aster_view_render_changes(e.view, dt, true, &dirty);
        uint64_t t3 = monotonic_ns();

        rep.w1_js_ms     = (double)(t1 - t0) / 1e6;
        rep.w1_c_ms      = (double)w1_c_ns / 1e6;
        rep.w1_layout_ms = (double)(t2 - t1) / 1e6;
        rep.w1_paint_ms  = (double)(t3 - t2) / 1e6;
        rep.node_count_w1 = aster_document_node_count(e.doc);

        AsterNode *app = find_element_by_id(aster_document_node(e.doc), "app");
        AsterRect app_r = {0};
        aster_view_node_rect(e.view, app, &app_r);
        rep.app_rect_h_w1 = app_r.height;
        char *ser = NULL; size_t ser_len = 0;
        if (aster_node_serialize(app, false, &ser, &ser_len) == ASTER_OK && ser) {
            rep.html_hash_w1 = fnv1a_64(ser, ser_len);
            aster_free(e.aster, ser);
        }
        rep.checksum_w1 = engine_get_checksum(&e);

        /* W2: 60 frames of reactive state diff + 10% dirty commit + real Aster CSS/Layout */
        engine_eval(&e, JS_W2_INIT, "w2_init.js");
        engine_reset_slot_c_ns(&e);
        uint64_t js_ns = 0, lay_ns = 0;
        const int W2_FRAMES = 60;
        for (int f = 0; f < W2_FRAMES; ++f) {
            uint64_t a0 = monotonic_ns();
            engine_eval(&e, "__w2_tick();", "w2_tick.js");
            uint64_t a1 = monotonic_ns();
            aster_view_update(e.view);
            uint64_t a2 = monotonic_ns();
            js_ns  += (a1 - a0);
            lay_ns += (a2 - a1);
        }
        rep.w2_js_ms     = ((double)js_ns / 1e6) / (double)W2_FRAMES;
        rep.w2_c_ms      = ((double)engine_get_slot_c_ns(&e) / 1e6) / (double)W2_FRAMES;
        rep.w2_layout_ms = ((double)lay_ns / 1e6) / (double)W2_FRAMES;
        rep.checksum_w2  = engine_get_checksum(&e);
        engine_close(&e, &rep.js_mem_live, &rep.js_mem_peak);
    }

    /* ── W3: Keyed List Reorder / Swap-2 (128 rows x 40 frames) ── */
    {
        EngineCtx e;
        engine_open(&e, mode);
        engine_eval(&e, JS_COMMON_SLOT_HELPERS, "common.js");
        engine_eval(&e, JS_W3_INIT, "w3_init.js");
        aster_view_update(e.view);
        engine_reset_slot_c_ns(&e);
        uint64_t js_ns = 0, lay_ns = 0;
        const int W3_FRAMES = 40;
        for (int f = 0; f < W3_FRAMES; ++f) {
            uint64_t a0 = monotonic_ns();
            engine_eval(&e, "__w3_tick();", "w3_tick.js");
            uint64_t a1 = monotonic_ns();
            aster_view_update(e.view);
            uint64_t a2 = monotonic_ns();
            js_ns  += (a1 - a0);
            lay_ns += (a2 - a1);
        }
        rep.w3_js_ms     = ((double)js_ns / 1e6) / (double)W3_FRAMES;
        rep.w3_c_ms      = ((double)engine_get_slot_c_ns(&e) / 1e6) / (double)W3_FRAMES;
        rep.w3_layout_ms = ((double)lay_ns / 1e6) / (double)W3_FRAMES;
        rep.checksum_w3  = engine_get_checksum(&e);
        engine_close(&e, NULL, NULL);
    }

    /* ── W4: Coffee Machine Brew Telemetry & Animation (64 widgets x 60 frames) ── */
    {
        EngineCtx e;
        engine_open(&e, mode);
        engine_eval(&e, JS_COMMON_SLOT_HELPERS, "common.js");
        engine_eval(&e, JS_W4_INIT, "w4_init.js");
        aster_view_update(e.view);
        engine_reset_slot_c_ns(&e);
        uint64_t js_ns = 0, lay_ns = 0;
        const int W4_FRAMES = 60;
        for (int f = 0; f < W4_FRAMES; ++f) {
            uint64_t a0 = monotonic_ns();
            engine_eval(&e, "__w4_tick();", "w4_tick.js");
            uint64_t a1 = monotonic_ns();
            aster_view_update(e.view);
            uint64_t a2 = monotonic_ns();
            js_ns  += (a1 - a0);
            lay_ns += (a2 - a1);
        }
        rep.w4_js_ms     = ((double)js_ns / 1e6) / (double)W4_FRAMES;
        rep.w4_c_ms      = ((double)engine_get_slot_c_ns(&e) / 1e6) / (double)W4_FRAMES;
        rep.w4_layout_ms = ((double)lay_ns / 1e6) / (double)W4_FRAMES;
        rep.checksum_w4  = engine_get_checksum(&e);
        engine_close(&e, NULL, NULL);
    }

    /* ── W5: Framework Pure-JS VNode Diff + JSON IPC (256 nodes x 20 frames) ── */
    {
        EngineCtx e;
        engine_open(&e, mode);
        engine_eval(&e, "let __bench_checksum = 0;", "init5.js");
        uint64_t a0 = monotonic_ns();
        engine_eval(&e, JS_W5_SCRIPT, "w5_vdom.js");
        uint64_t a1 = monotonic_ns();
        rep.w5_js_ms    = (double)(a1 - a0) / 1e6;
        rep.checksum_w5 = engine_get_checksum(&e);
        engine_close(&e, NULL, NULL);
    }

    return rep;
}

int main(void) {
    printf("==========================================================================================================\n");
    printf(" REAL ASTER ENGINE ON RK3506J (Cortex-A7): Aster+XJS (ARM32 JIT / Interp) vs Aster+QuickJS\n");
    printf(" Linked live libaster.so + libqjs.so + libxjs_arm32.o\n");
    printf("==========================================================================================================\n\n");

    BenchReport qjs  = run_suite(MODE_QJS);
    BenchReport xjit = run_suite(MODE_XJS_JIT);
    BenchReport xint = run_suite(MODE_XJS_INTERP);

    /* Verification Gate */
    bool dom_ok = (qjs.node_count_w1 == xjit.node_count_w1) &&
                  (qjs.node_count_w1 == xint.node_count_w1) &&
                  (qjs.html_hash_w1  == xjit.html_hash_w1) &&
                  (qjs.html_hash_w1  == xint.html_hash_w1) &&
                  (fabs(qjs.app_rect_h_w1 - xjit.app_rect_h_w1) < 0.01);
    bool chk_ok = (qjs.checksum_w1 == xjit.checksum_w1 && qjs.checksum_w1 == xint.checksum_w1) &&
                  (qjs.checksum_w2 == xjit.checksum_w2 && qjs.checksum_w2 == xint.checksum_w2) &&
                  (qjs.checksum_w3 == xjit.checksum_w3 && qjs.checksum_w3 == xint.checksum_w3) &&
                  (qjs.checksum_w4 == xjit.checksum_w4 && qjs.checksum_w4 == xint.checksum_w4) &&
                  (qjs.checksum_w5 == xjit.checksum_w5 && qjs.checksum_w5 == xint.checksum_w5);

    printf("[Equivalence Gate]\n");
    printf("  DOM nodes(W1) : QJS=%zu | XJS-JIT=%zu | XJS-Int=%zu\n", qjs.node_count_w1, xjit.node_count_w1, xint.node_count_w1);
    printf("  HTML FNV64(W1): QJS=%016" PRIx64 " | XJS-JIT=%016" PRIx64 " | XJS-Int=%016" PRIx64 "\n",
           qjs.html_hash_w1, xjit.html_hash_w1, xint.html_hash_w1);
    printf("  Layout #app H : QJS=%.1fpx | XJS-JIT=%.1fpx | XJS-Int=%.1fpx\n",
           qjs.app_rect_h_w1, xjit.app_rect_h_w1, xint.app_rect_h_w1);
    printf("  Checksums     : W1(%d/%d/%d) W2(%d/%d/%d) W3(%d/%d/%d) W4(%d/%d/%d) W5(%d/%d/%d)\n",
           qjs.checksum_w1, xjit.checksum_w1, xint.checksum_w1,
           qjs.checksum_w2, xjit.checksum_w2, xint.checksum_w2,
           qjs.checksum_w3, xjit.checksum_w3, xint.checksum_w3,
           qjs.checksum_w4, xjit.checksum_w4, xint.checksum_w4,
           qjs.checksum_w5, xjit.checksum_w5, xint.checksum_w5);
    printf("  VERDICT       : DOM+Layout=%s | Checksums=%s\n\n",
           dom_ok ? "EXACT MATCH" : "MISMATCH",
           chk_ok ? "EXACT MATCH" : "MISMATCH");

    printf("%-36s | %10s | %10s | %10s | %8s | %8s\n",
           "Aster RK3506 Workload", "Aster+XJIT", "Aster+XInt", "Aster+QJS", "JIT/QJS", "Int/QJS");
    printf("-----------------------------------------------------------------------------------------------------\n");

    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W1 Mount 256 cards (Pure JS)", xjit.w1_js_ms - xjit.w1_c_ms, xint.w1_js_ms - xint.w1_c_ms, qjs.w1_js_ms - qjs.w1_c_ms,
           (qjs.w1_js_ms - qjs.w1_c_ms) / (xjit.w1_js_ms - xjit.w1_c_ms),
           (qjs.w1_js_ms - qjs.w1_c_ms) / (xint.w1_js_ms - xint.w1_c_ms));
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W1 Mount 256 cards (C SLOT+DOM)", xjit.w1_c_ms, xint.w1_c_ms, qjs.w1_c_ms,
           qjs.w1_c_ms / xjit.w1_c_ms, qjs.w1_c_ms / xint.w1_c_ms);
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W1 Mount 256 cards (CSS+Layout)", xjit.w1_layout_ms, xint.w1_layout_ms, qjs.w1_layout_ms,
           qjs.w1_layout_ms / xjit.w1_layout_ms, qjs.w1_layout_ms / xint.w1_layout_ms);
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W1 Mount 256 cards (1st Paint)", xjit.w1_paint_ms, xint.w1_paint_ms, qjs.w1_paint_ms,
           qjs.w1_paint_ms / xjit.w1_paint_ms, qjs.w1_paint_ms / xint.w1_paint_ms);

    double w2_p_q = qjs.w2_js_ms - qjs.w2_c_ms, w2_p_j = xjit.w2_js_ms - xjit.w2_c_ms, w2_p_i = xint.w2_js_ms - xint.w2_c_ms;
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W2 Upd10% 256 (Pure JS /fr)", w2_p_j, w2_p_i, w2_p_q, w2_p_q / w2_p_j, w2_p_q / w2_p_i);
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W2 Upd10% 256 (C SLOT commit /fr)", xjit.w2_c_ms, xint.w2_c_ms, qjs.w2_c_ms,
           qjs.w2_c_ms / xjit.w2_c_ms, qjs.w2_c_ms / xint.w2_c_ms);
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W2 Upd10% 256 (CSS+Layout /fr)", xjit.w2_layout_ms, xint.w2_layout_ms, qjs.w2_layout_ms,
           qjs.w2_layout_ms / xjit.w2_layout_ms, qjs.w2_layout_ms / xint.w2_layout_ms);

    double w3_p_q = qjs.w3_js_ms - qjs.w3_c_ms, w3_p_j = xjit.w3_js_ms - xjit.w3_c_ms, w3_p_i = xint.w3_js_ms - xint.w3_c_ms;
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W3 ListSync 128 (Pure JS /fr)", w3_p_j, w3_p_i, w3_p_q, w3_p_q / w3_p_j, w3_p_q / w3_p_i);
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W3 ListSync 128 (C SLOT+LIS /fr)", xjit.w3_c_ms, xint.w3_c_ms, qjs.w3_c_ms,
           qjs.w3_c_ms / xjit.w3_c_ms, qjs.w3_c_ms / xint.w3_c_ms);

    double w4_p_q = qjs.w4_js_ms - qjs.w4_c_ms, w4_p_j = xjit.w4_js_ms - xjit.w4_c_ms, w4_p_i = xint.w4_js_ms - xint.w4_c_ms;
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W4 Brew PID+64 (Pure JS /fr)", w4_p_j, w4_p_i, w4_p_q, w4_p_q / w4_p_j, w4_p_q / w4_p_i);
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W4 Brew PID+64 (C SLOT commit /fr)", xjit.w4_c_ms, xint.w4_c_ms, qjs.w4_c_ms,
           qjs.w4_c_ms / xjit.w4_c_ms, qjs.w4_c_ms / xint.w4_c_ms);
    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W4 Brew PID+64 (CSS+Layout /fr)", xjit.w4_layout_ms, xint.w4_layout_ms, qjs.w4_layout_ms,
           qjs.w4_layout_ms / xjit.w4_layout_ms, qjs.w4_layout_ms / xint.w4_layout_ms);

    printf("%-36s | %7.2f ms | %7.2f ms | %7.2f ms | %7.2fx | %7.2fx\n",
           "W5 VNode Diff + JSON (256x20 tot)", xjit.w5_js_ms, xint.w5_js_ms, qjs.w5_js_ms,
           qjs.w5_js_ms / xjit.w5_js_ms, qjs.w5_js_ms / xint.w5_js_ms);

    printf("\n[JS Engine Heap Footprint (after W1+W2 256-card app)]\n");
    printf("  Aster+QuickJS : live = %7.1f KB\n", (double)qjs.js_mem_live / 1024.0);
    printf("  Aster+XJS-JIT : live = %7.1f KB | peak = %7.1f KB  (%.2fx smaller live)\n",
           (double)xjit.js_mem_live / 1024.0, (double)xjit.js_mem_peak / 1024.0,
           xjit.js_mem_live ? (double)qjs.js_mem_live / (double)xjit.js_mem_live : 0.0);
    printf("  Aster+XJS-Int : live = %7.1f KB | peak = %7.1f KB\n",
           (double)xint.js_mem_live / 1024.0, (double)xint.js_mem_peak / 1024.0);

    return (dom_ok && chk_ok) ? 0 : 1;
}
