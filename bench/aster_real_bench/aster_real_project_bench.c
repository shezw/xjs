/*
 * XJS Engine
 * bench/aster_real_bench/aster_real_project_bench.c    2026-12-31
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
 * Opt-in End-to-End Real `Aster` C11 Browser/UI Engine Benchmark:
 *   Links an external `Aster` C11 build (`AsterDocument` + HTML5 parser +
 *   CSS cascade + Flexbox layout + FreeType/HarfBuzz text + `Roman` 2D ARGB32
 *   software rasterizer) against:
 *     1) 100% Standalone Native XJS (`include/xjs.h`, no JIT)
 *     2) QuickJS `2026-06-04` (`quickjs.h`)
 *   Runs synthetic engine workloads (Thermal PID HMI & 64-Row Keyed LIS Grid)
 *   and optional external app bundles (`XJS_WITH_EXT_APPS=1`) at `240x280`,
 *   verifying `AsterDocument` node counts, HTML hashes, and `Roman` pixel hashes.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

#include "aster/aster.h"
#include "aster/document.h"
#include "aster/view.h"
#include "posix.h"

#if BENCH_ENGINE_XJS
#include "xjs.h"
#include "xjs_stdlib.h"
#else
#include "quickjs.h"
#endif

typedef struct RaHost RaHost;
typedef struct RaNode RaNode;

typedef struct {
    Aster         *aster;
    AsterDocument *doc;
    AsterView     *view;
    AsterNode     *body_node;
    AsterNode     *app_node;
} AsterBridgeCtx;

static void ab_hook_alloc(RaHost *h, RaNode *n);
static void ab_hook_free(RaHost *h, RaNode *n);
static void ab_hook_unlink(RaHost *h, RaNode *child);
static void ab_hook_insert(RaHost *h, RaNode *parent, RaNode *child, RaNode *ref);
static void ab_hook_set_attr(RaHost *h, RaNode *n, const char *k, const char *v, size_t vl);
static void ab_hook_rem_attr(RaHost *h, RaNode *n, const char *k);
static void ab_hook_set_text(RaHost *h, RaNode *n, const char *s, size_t len);
static void ab_hook_set_scroll(RaHost *h, RaNode *n, double y);

#define RA_HOOK_ALLOC(h, n)                   ab_hook_alloc((h), (n))
#define RA_HOOK_FREE(h, n)                    ab_hook_free((h), (n))
#define RA_HOOK_UNLINK(h, child)              ab_hook_unlink((h), (child))
#define RA_HOOK_INSERT(h, parent, child, ref) ab_hook_insert((h), (parent), (child), (ref))
#define RA_HOOK_SET_ATTR(h, n, k, v, vl)      ab_hook_set_attr((h), (n), (k), (v), (vl))
#define RA_HOOK_REM_ATTR(h, n, k)             ab_hook_rem_attr((h), (n), (k))
#define RA_HOOK_SET_TEXT(h, n, s, len)        ab_hook_set_text((h), (n), (s), (len))
#define RA_HOOK_SET_SCROLL(h, n, y)           ab_hook_set_scroll((h), (n), (y))

#include "real_app_host.h"

/* ─── Live `AsterDocument` + `AsterView` C11 Synchronization Hooks ───────── */

static void ab_hook_alloc(RaHost *h, RaNode *n) {
    AsterBridgeCtx *ab = (AsterBridgeCtx *)(h ? h->ext_ctx : NULL);
    if (!ab || !ab->doc || !n) return;
    AsterNode *an = NULL;
    AsterStatus st = ASTER_INVALID;
    if (n->kind == RA_NODE_ELEMENT) {
        st = aster_node_create(ab->doc, ASTER_NODE_ELEMENT, ASTER_NS_HTML,
                               n->tag ? n->tag : "div", NULL, 0, &an);
    } else if (n->kind == RA_NODE_TEXT) {
        const char *t = n->text ? n->text : "";
        st = aster_node_create(ab->doc, ASTER_NODE_TEXT, ASTER_NS_NONE,
                               NULL, t, strlen(t), &an);
    } else if (n->kind == RA_NODE_COMMENT) {
        const char *t = n->text ? n->text : "";
        st = aster_node_create(ab->doc, ASTER_NODE_COMMENT, ASTER_NS_NONE,
                               NULL, t, strlen(t), &an);
    }
    if (st == ASTER_OK && an) {
        n->ext_node = an;
        n->ext_owned = true;
    }
}

static void ab_hook_free(RaHost *h, RaNode *n) {
    (void)h;
    if (n && n->ext_node && n->ext_owned) {
        aster_node_release((AsterNode *)n->ext_node);
        n->ext_node = NULL;
        n->ext_owned = false;
    }
}

static void ab_hook_unlink(RaHost *h, RaNode *child) {
    (void)h;
    if (child && child->ext_node) {
        (void)aster_node_remove((AsterNode *)child->ext_node);
    }
}

static void ab_hook_insert(RaHost *h, RaNode *parent, RaNode *child, RaNode *ref) {
    (void)h;
    if (!parent || !child || !parent->ext_node || !child->ext_node) return;
    AsterNode *aref = (ref && ref->ext_node) ? (AsterNode *)ref->ext_node : NULL;
    (void)aster_node_insert((AsterNode *)parent->ext_node, (AsterNode *)child->ext_node, aref);
}

static void ab_hook_set_attr(RaHost *h, RaNode *n, const char *k, const char *v, size_t vl) {
    (void)h;
    if (!n || !n->ext_node || !k) return;
    (void)aster_node_set_attribute((AsterNode *)n->ext_node, k, v ? v : "", vl);
}

static void ab_hook_rem_attr(RaHost *h, RaNode *n, const char *k) {
    (void)h;
    if (!n || !n->ext_node || !k) return;
    (void)aster_node_remove_attribute((AsterNode *)n->ext_node, k);
}

static void ab_hook_set_text(RaHost *h, RaNode *n, const char *s, size_t len) {
    (void)h;
    if (!n || !n->ext_node) return;
    (void)aster_node_set_data((AsterNode *)n->ext_node, s ? s : "", len);
}

static void ab_hook_set_scroll(RaHost *h, RaNode *n, double y) {
    AsterBridgeCtx *ab = (AsterBridgeCtx *)(h ? h->ext_ctx : NULL);
    if (!ab || !ab->view || !n || !n->ext_node) return;
    (void)aster_view_scroll_to(ab->view, (AsterNode *)n->ext_node, 0.0, y);
}

/* ─── Timing & JS Heap Memory Tracking ───────────────────────────────────── */

static uint64_t g_det_clock_ns = UINT64_C(1000000);
static uint64_t det_aster_clock_ns(void *ctx) {
    (void)ctx;
    return g_det_clock_ns;
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static uint64_t median_u64(uint64_t *v, size_t n) {
    for (size_t i = 0; i < n; i++) {
        for (size_t j = i + 1; j < n; j++) {
            if (v[j] < v[i]) {
                uint64_t t = v[i];
                v[i] = v[j];
                v[j] = t;
            }
        }
    }
    return v[n / 2u];
}

typedef struct {
    size_t live;
    size_t peak;
} MemTrack;

static size_t ptr_usable(const void *p) {
    if (!p) return 0;
#if defined(__APPLE__)
    return malloc_size(p);
#else
    return malloc_usable_size((void *)p);
#endif
}

#if BENCH_ENGINE_XJS
static void *xjs_trk_alloc(void *ud, size_t sz) {
    MemTrack *m = (MemTrack *)ud;
    void *p = malloc(sz);
    if (!p) return NULL;
    m->live += ptr_usable(p);
    if (m->live > m->peak) m->peak = m->live;
    return p;
}
static void xjs_trk_free(void *ud, void *ptr, size_t old_sz) {
    (void)old_sz;
    if (!ptr) return;
    MemTrack *m = (MemTrack *)ud;
    size_t u = ptr_usable(ptr);
    m->live = (m->live >= u) ? (m->live - u) : 0;
    free(ptr);
}
static void *xjs_trk_realloc(void *ud, void *ptr, size_t old_sz, size_t new_sz) {
    if (!ptr) return xjs_trk_alloc(ud, new_sz);
    if (new_sz == 0) { xjs_trk_free(ud, ptr, old_sz); return NULL; }
    MemTrack *m = (MemTrack *)ud;
    size_t old_u = ptr_usable(ptr);
    void *np = realloc(ptr, new_sz);
    if (!np) return NULL;
    size_t new_u = ptr_usable(np);
    m->live = (m->live >= old_u) ? (m->live - old_u + new_u) : new_u;
    if (m->live > m->peak) m->peak = m->live;
    return np;
}
#else
static void *qjs_trk_malloc(JSMallocState *s, size_t sz) {
    MemTrack *m = (MemTrack *)s->opaque;
    void *p = malloc(sz);
    if (!p) return NULL;
    size_t u = ptr_usable(p);
    s->malloc_count++;
    s->malloc_size += u;
    m->live += u;
    if (m->live > m->peak) m->peak = m->live;
    return p;
}
static void qjs_trk_free(JSMallocState *s, void *p) {
    if (!p) return;
    MemTrack *m = (MemTrack *)s->opaque;
    size_t u = ptr_usable(p);
    s->malloc_count--;
    s->malloc_size -= u;
    m->live = (m->live >= u) ? (m->live - u) : 0;
    free(p);
}
static void *qjs_trk_realloc(JSMallocState *s, void *p, size_t sz) {
    if (!p) return qjs_trk_malloc(s, sz);
    if (sz == 0) { qjs_trk_free(s, p); return NULL; }
    MemTrack *m = (MemTrack *)s->opaque;
    size_t old_u = ptr_usable(p);
    void *np = realloc(p, sz);
    if (!np) return NULL;
    size_t new_u = ptr_usable(np);
    s->malloc_size = s->malloc_size - old_u + new_u;
    m->live = (m->live >= old_u) ? (m->live - old_u + new_u) : new_u;
    if (m->live > m->peak) m->peak = m->live;
    return np;
}
static size_t qjs_trk_usable(const void *p) { return ptr_usable(p); }
#endif

/* ─── `AsterDocument` Helpers & Synthetic Engine Workloads ───────────────── */

static AsterNode *aster_find_tag_or_id(AsterNode *root, const char *want_tag, const char *want_id) {
    if (!root) return NULL;
    if (aster_node_type(root) == ASTER_NODE_ELEMENT) {
        if (want_tag) {
            const char *nm = aster_node_name(root);
            if (nm && strcasecmp(nm, want_tag) == 0) return root;
        }
        if (want_id) {
            bool pres = false;
            AsterStringView idv = aster_node_attribute(root, "id", &pres);
            if (pres && idv.length == strlen(want_id) && memcmp(idv.data, want_id, idv.length) == 0) {
                return root;
            }
        }
    }
    for (AsterNode *c = aster_node_first_child(root); c; c = aster_node_next_sibling(c)) {
        AsterNode *hit = aster_find_tag_or_id(c, want_tag, want_id);
        if (hit) return hit;
    }
    return NULL;
}

static void render_roman_frame(AsterView *view, uint32_t *pixels, uint64_t *io_render_ns, uint64_t *io_pix_hash) {
    g_det_clock_ns += UINT64_C(16666667);
    uint64_t r0 = now_ns();
    AsterDrawTarget dt = { pixels, 240, 280, 240 };
    if (aster_view_render(view, dt) != ASTER_OK) {
        fprintf(stderr, "FAIL: aster_view_render returned error\n");
        exit(1);
    }
    uint64_t r1 = now_ns();
    *io_render_ns += (r1 - r0);
    *io_pix_hash = ra_fnv_mix(*io_pix_hash, pixels, 240u * 280u * sizeof(uint32_t));
}

static const char k_pid_hmi_html[] =
    "<!doctype html><html><head><style>"
    "*{box-sizing:border-box}body{margin:0;background:#121715;color:#eef3ee;font:12px Test,sans-serif}"
    "#app{width:240px;height:280px;padding:12px;display:flex;flex-direction:column;gap:8px}"
    ".hdr{display:flex;justify-content:space-between;align-items:center}"
    ".badge{padding:2px 8px;border-radius:8px;background:#26362d;color:#9bd4ad;font-size:11px}"
    ".badge.active{background:#ffae78;color:#18201b}"
    ".card{padding:8px 10px;border-radius:10px;background:#1b2420;display:flex;flex-direction:column;gap:4px}"
    ".row{display:flex;justify-content:space-between;align-items:baseline}"
    ".lbl{color:#94a69b;font-size:10px}.val{font-size:15px;font-weight:700}"
    ".rail{height:6px;border-radius:3px;background:#2b3932;overflow:hidden}"
    ".fill{height:6px;background:#ffae78}.fill.ok{background:#9bd4ad}"
    "</style></head><body><div id=\"app\"></div></body></html>";

static const char k_pid_hmi_js[] =
    "(function(){\n"
    "  const slot = globalThis.aster.slot;\n"
    "  function mkBp(nodes, slots){\n"
    "    const strs=[], map=Object.create(null);\n"
    "    const id=s=>{s=String(s ?? '');if(s in map)return map[s];const i=strs.length;strs.push(s);map[s]=i;return i;};\n"
    "    const ns=nodes.map(n=>({k:n.k ?? 0,p:n.p ?? 65535,nm:id(n.nm ?? ''),c:n.c!=null?id(n.c):65535,a:(n.a ?? []).map(([x,y])=>[id(x),id(y)])}));\n"
    "    const bytes=[], offs=new Uint32Array(strs.length+1); let pos=0;\n"
    "    for(let i=0;i<strs.length;i++){offs[i]=pos;for(let j=0;j<strs[i].length;j++)bytes.push(strs[i].charCodeAt(j)&127);pos=bytes.length;}\n"
    "    offs[strs.length]=pos;\n"
    "    let dlen=0; for(const n of ns) dlen+=12+n.a.length*4;\n"
    "    const ab=new ArrayBuffer(20+offs.byteLength+pos+dlen+slots.length*2), u8=new Uint8Array(ab), dv=new DataView(ab);\n"
    "    u8[0]=65;u8[1]=83;u8[2]=84;u8[3]=66;dv.setUint16(4,1,true);dv.setUint16(8,ns.length,true);\n"
    "    dv.setUint16(10,slots.length,true);dv.setUint16(12,strs.length,true);dv.setUint32(14,pos,true);\n"
    "    let k=20; for(let i=0;i<offs.length;i++){dv.setUint32(k,offs[i],true);k+=4;}\n"
    "    for(let i=0;i<bytes.length;i++)u8[k++]=bytes[i];\n"
    "    for(const n of ns){u8[k]=n.k;u8[k+1]=n.a.length;dv.setUint16(k+2,n.p,true);dv.setUint16(k+4,n.nm,true);\n"
    "      dv.setUint16(k+6,n.c,true);dv.setUint16(k+8,0,true);dv.setUint16(k+10,0,true);k+=12;\n"
    "      for(const [ak,av] of n.a){dv.setUint16(k,ak,true);dv.setUint16(k+2,av,true);k+=4;}}\n"
    "    for(const s of slots){dv.setUint16(k,s,true);k+=2;}\n"
    "    return slot.defineBlueprint(u8);\n"
    "  }\n"
    "  const bp = mkBp([\n"
    "    {nm:'section',c:'deck'},\n"
    "    {nm:'div',p:0,c:'hdr'},{nm:'span',p:1,c:'val'},{k:2,p:2,nm:'Thermal PID Loop'},{nm:'span',p:1,c:'badge'},\n"
    "    {nm:'div',p:0,c:'card'},{nm:'div',p:5,c:'row'},{nm:'span',p:6,c:'lbl'},{k:2,p:7,nm:'CHAMBER TEMP'},{nm:'span',p:6,c:'val'},{nm:'div',p:5,c:'rail'},{nm:'div',p:10,c:'fill'},\n"
    "    {nm:'div',p:0,c:'card'},{nm:'div',p:12,c:'row'},{nm:'span',p:13,c:'lbl'},{k:2,p:14,nm:'LINE BAR'},{nm:'span',p:13,c:'val'},{nm:'div',p:12,c:'rail'},{nm:'div',p:17,c:'fill ok'},\n"
    "    {nm:'div',p:0,c:'card'},{nm:'div',p:19,c:'row'},{nm:'span',p:20,c:'lbl'},{k:2,p:21,nm:'FLOW & MASS'},{nm:'span',p:20,c:'val'}\n"
    "  ], [0, 4, 9, 11, 16, 18, 23]);\n"
    "  const rootSlot = slot.mountRoot(document.getElementById('app'));\n"
    "  const base = slot.instantiate(bp, rootSlot, 0);\n"
    "  const cmds = new Uint32Array(64), f32 = new Float32Array(16), strs = [];\n"
    "  let temp = 86.0, integ = 0.0, prevErr = 7.0, pressure = 1.2, yieldG = 0.0;\n"
    "  globalThis.__stepPid = function(frame){\n"
    "    const target = 93.0, dt = 0.05;\n"
    "    const err = target - temp;\n"
    "    integ = Math.max(-15, Math.min(15, integ + err * dt));\n"
    "    const deriv = (err - prevErr) / dt; prevErr = err;\n"
    "    const duty = Math.max(0, Math.min(1, 0.14 * err + 0.03 * integ + 0.02 * deriv));\n"
    "    temp += (duty * 4.8 - (temp - 24.0) * 0.018) * dt;\n"
    "    const active = frame >= 20 && frame < 150;\n"
    "    pressure += ((active ? 9.1 : 1.0) - pressure) * 0.22;\n"
    "    const flow = active ? Math.max(0, (pressure - 2.5) * 0.34) : 0.0;\n"
    "    yieldG += flow * dt;\n"
    "    strs.length = 0;\n"
    "    strs.push(active ? 'ACTIVE' : (frame >= 150 ? 'STABLE' : 'WARMUP'));\n"
    "    strs.push(temp.toFixed(1) + ' C');\n"
    "    strs.push(pressure.toFixed(1) + ' bar');\n"
    "    strs.push(flow.toFixed(2) + ' mL/s  ' + yieldG.toFixed(1) + ' g');\n"
    "    strs.push('active');\n"
    "    f32[0] = Math.round(Math.min(200, Math.max(8, (temp - 70) * 7.5)));\n"
    "    f32[1] = Math.round(Math.min(200, Math.max(6, pressure * 18.5)));\n"
    "    let c = 0;\n"
    "    const push=(op,s,a,b)=>{cmds[c*4]=op;cmds[c*4+1]=s;cmds[c*4+2]=a;cmds[c*4+3]=b;c++;};\n"
    "    push(1, base+1, 0, 0);\n"
    "    push(5, base+1, 4, active ? 1 : 0);\n"
    "    push(1, base+2, 1, 0);\n"
    "    push(7, base+3, 1, 0);\n"
    "    push(1, base+4, 2, 0);\n"
    "    push(7, base+5, 1, 1);\n"
    "    push(1, base+6, 3, 0);\n"
    "    slot.commit(cmds, f32, strs, c);\n"
    "  };\n"
    "})();\n";

static const char k_lis_grid_html[] =
    "<!doctype html><html><head><style>"
    "*{box-sizing:border-box}body{margin:0;background:#141816;color:#edf2ed;font:11px Test,sans-serif}"
    "#app{width:240px;height:280px;padding:8px;display:flex;flex-direction:column;gap:3px;overflow:hidden}"
    ".srow{height:20px;padding:0 8px;border-radius:5px;background:#1e2622;display:flex;justify-content:space-between;align-items:center}"
    ".srow.hot{background:#3a2820;color:#ffae78}"
    "</style></head><body><div id=\"app\"></div></body></html>";

static const char k_lis_grid_js[] =
    "(function(){\n"
    "  const slot = globalThis.aster.slot;\n"
    "  const N = 64;\n"
    "  const strs=['div','srow','span','k','v'], offs=new Uint32Array([0,3,7,11,12,13]);\n"
    "  const blob=[100,105,118,115,114,111,119,115,112,97,110,107,118];\n"
    "  const ab=new ArrayBuffer(20+24+13+36+6), u8=new Uint8Array(ab), dv=new DataView(ab);\n"
    "  u8[0]=65;u8[1]=83;u8[2]=84;u8[3]=66;dv.setUint16(4,1,true);dv.setUint16(8,3,true);\n"
    "  dv.setUint16(10,3,true);dv.setUint16(12,5,true);dv.setUint32(14,13,true);\n"
    "  let k=20; for(let i=0;i<6;i++){dv.setUint32(k,offs[i],true);k+=4;}\n"
    "  for(let i=0;i<13;i++)u8[k++]=blob[i];\n"
    "  const nd=[[0,65535,0,1],[0,0,2,3],[0,0,2,4]];\n"
    "  for(const [kd,p,nm,cl] of nd){u8[k]=kd;u8[k+1]=0;dv.setUint16(k+2,p,true);dv.setUint16(k+4,nm,true);dv.setUint16(k+6,cl,true);k+=12;}\n"
    "  dv.setUint16(k,0,true);dv.setUint16(k+2,1,true);dv.setUint16(k+4,2,true);\n"
    "  const rowBp = slot.defineBlueprint(u8);\n"
    "  const rootSlot = slot.mountRoot(document.getElementById('app'));\n"
    "  const keys = new Int32Array(N), bases = new Uint32Array(N), flags = new Uint8Array(N);\n"
    "  for(let i=0;i<N;i++) keys[i]=i+1;\n"
    "  const cmds = new Uint32Array(N*3*4), f32 = new Float32Array(4), sbuf = [];\n"
    "  globalThis.__stepGrid = function(frame){\n"
    "    const shift = (frame * 7) % N;\n"
    "    for(let i=0;i<N;i++) keys[i] = ((i + shift) % N) + 1;\n"
    "    for(let i=0;i+3<N;i+=8){ const t=keys[i]; keys[i]=keys[i+3]; keys[i+3]=t; }\n"
    "    slot.listSync(rootSlot, rowBp, keys, N, bases, flags, 0);\n"
    "    sbuf.length = 0; sbuf.push('hot');\n"
    "    let c = 0;\n"
    "    for(let i=0;i<N;i++){\n"
    "      const id = keys[i], b = bases[i], val = ((id * 37 + frame * 13) % 1000);\n"
    "      if(flags[i]){ const ki=sbuf.length; sbuf.push('CH-'+(id<10?'0':'')+id); cmds[c*4]=1;cmds[c*4+1]=b+1;cmds[c*4+2]=ki;cmds[c*4+3]=0;c++; }\n"
    "      cmds[c*4]=2;cmds[c*4+1]=b+2;cmds[c*4+2]=val;cmds[c*4+3]=0;c++;\n"
    "      cmds[c*4]=5;cmds[c*4+1]=b;cmds[c*4+2]=0;cmds[c*4+3]=(val>820?1:0);c++;\n"
    "    }\n"
    "    slot.commit(cmds, f32, sbuf, c);\n"
    "  };\n"
    "})();\n";

typedef struct {
    const char    *name;
    const char    *inline_html;
    const char    *init_js;
    const uint8_t *js_src;
    size_t         js_len;
    const char    *step_fn_name;
    const char    *driver_js;
    int            frames_per_loop;
    int            render_mod;
} AsterBenchCase;

static bool run_aster_case_once(const char *assets_dir, const AsterBenchCase *bc, int loops,
                                uint64_t *out_js_ns, uint64_t *out_render_ns, uint64_t *out_total_ns,
                                size_t *out_js_peak, size_t *out_aster_peak,
                                uint32_t *out_doc_nodes, uint64_t *out_html_hash, uint64_t *out_pix_hash) {
    g_det_clock_ns = UINT64_C(1000000);
    AsterConfig acfg;
    aster_config_init(&acfg);
    acfg.memory_limit = 64u * 1024u * 1024u;
    acfg.platform = aster_posix_platform();
    acfg.platform.now_ns = det_aster_clock_ns;

    Aster *aster = NULL;
    if (aster_create(&acfg, &aster) != ASTER_OK) return false;
    if (aster_mount(aster, assets_dir) != ASTER_OK) { aster_destroy(aster); return false; }

    AsterDocument *doc = NULL;
    if (aster_document_create(aster, &doc) != ASTER_OK) { aster_destroy(aster); return false; }

    const char *html_src = bc->inline_html;
    size_t html_len = strlen(html_src);

    AsterHTMLParser *parser = NULL;
    AsterStatus pst1 = aster_html_parser_create(doc, NULL, NULL, &parser);
    AsterStatus pst2 = (pst1 == ASTER_OK) ? aster_html_parser_feed(parser, html_src, html_len, true) : pst1;
    if (pst1 != ASTER_OK || pst2 != ASTER_OK) {
        if (parser) aster_html_parser_destroy(parser);
        aster_document_destroy(doc);
        aster_destroy(aster);
        return false;
    }
    aster_html_parser_destroy(parser);

    AsterViewFont font = { .path = "bench-font.ttf", .family = "Test", .generic = true };
    AsterViewConfig vcfg;
    aster_view_config_init(&vcfg);
    vcfg.width = 240;
    vcfg.height = 280;
    vcfg.backend = ASTER_ROMAN;
    vcfg.fonts = &font;
    vcfg.font_count = 1;

    AsterView *view = NULL;
    if (aster_view_create(doc, &vcfg, &view) != ASTER_OK) {
        aster_document_destroy(doc);
        aster_destroy(aster);
        return false;
    }

    AsterNode *doc_root_node = aster_document_node(doc);
    AsterNode *body_node = aster_find_tag_or_id(doc_root_node, "body", NULL);
    AsterNode *app_node  = aster_find_tag_or_id(doc_root_node, NULL, "app");
    if (!body_node || !app_node) {
        aster_document_destroy(doc);
        aster_destroy(aster);
        return false;
    }

    AsterBridgeCtx ab = { .aster = aster, .doc = doc, .view = view, .body_node = body_node, .app_node = app_node };
    MemTrack mt = {0, 0};
    RaHost h;
    memset(&h, 0, sizeof(h));
    h.ext_ctx = &ab;

#if BENCH_ENGINE_XJS
    RaXjsPropTable pt;
    memset(&pt, 0, sizeof(pt));
    XjsConfig xcfg;
    memset(&xcfg, 0, sizeof(xcfg));
    xcfg.allocator.opaque = &mt;
    xcfg.allocator.alloc = xjs_trk_alloc;
    xcfg.allocator.realloc = xjs_trk_realloc;
    xcfg.allocator.free = xjs_trk_free;
    xcfg.memory_limit = 32u * 1024u * 1024u;
    xcfg.quiet_print = true;
    h.vm = xjs_vm_create(&xcfg);
    if (!h.vm) { aster_document_destroy(doc); aster_destroy(aster); return false; }
    xjs_set_jit_enabled(h.vm, false);
    xjs_install_stdlib(h.vm);
    ra_host_init_dom_roots(&h, body_node, app_node);
    ra_host_bind_engine(&h, &pt);
#else
    JSMallocFunctions mf = { qjs_trk_malloc, qjs_trk_free, qjs_trk_realloc, qjs_trk_usable };
    h.rt = JS_NewRuntime2(&mf, &mt);
    if (!h.rt) { aster_document_destroy(doc); aster_destroy(aster); return false; }
    JS_SetMemoryLimit(h.rt, 32u * 1024u * 1024u);
    JS_SetMaxStackSize(h.rt, 1024u * 1024u);
    h.ctx = JS_NewContext(h.rt);
    if (!h.ctx) { JS_FreeRuntime(h.rt); aster_document_destroy(doc); aster_destroy(aster); return false; }
    ra_host_init_dom_roots(&h, body_node, app_node);
    ra_host_bind_engine(&h, NULL);
#endif

    if (bc->init_js && !ra_host_eval(&h, bc->init_js, strlen(bc->init_js))) {
        ra_host_release_js_refs(&h);
#if BENCH_ENGINE_XJS
        xjs_vm_destroy(h.vm);
#else
        JS_FreeContext(h.ctx);
        JS_FreeRuntime(h.rt);
#endif
        ra_host_destroy_c_memory(&h);
        aster_document_destroy(doc);
        aster_destroy(aster);
        return false;
    }

    uint32_t *pixels = (uint32_t *)calloc(240u * 280u, sizeof(uint32_t));
    uint64_t js_ns = 0, render_ns = 0;
    uint64_t pix_hash = UINT64_C(14695981039346656037);

    uint64_t t_start = now_ns();
    uint64_t j0 = t_start;
    bool ok = ra_host_eval(&h, (const char *)bc->js_src, bc->js_len);
    js_ns += (now_ns() - j0);
    if (ok) {
        render_roman_frame(view, pixels, &render_ns, &pix_hash);
        if (bc->step_fn_name) {
            int total_f = bc->frames_per_loop * loops;
#if BENCH_ENGINE_XJS
            XjsVal step_fn = xjs_get_global(h.vm, bc->step_fn_name);
            xjs_pin(h.vm, step_fn);
            for (int f = 0; f < total_f; f++) {
                XjsVal arg = xjs_i32(f + 1);
                XjsVal out = xjs_undefined();
                j0 = now_ns();
                ok = (xjs_call(h.vm, step_fn, xjs_undefined(), 1, &arg, &out) == XJS_OK);
                xjs_drain_microtasks(h.vm);
                js_ns += (now_ns() - j0);
                if (!ok) break;
                if (((f + 1) % bc->render_mod) == 0) render_roman_frame(view, pixels, &render_ns, &pix_hash);
            }
            xjs_unpin(h.vm, step_fn);
#else
            JSValue gobj = JS_GetGlobalObject(h.ctx);
            JSValue step_fn = JS_GetPropertyStr(h.ctx, gobj, bc->step_fn_name);
            JS_FreeValue(h.ctx, gobj);
            for (int f = 0; f < total_f; f++) {
                JSValue arg = JS_NewInt32(h.ctx, f + 1);
                j0 = now_ns();
                JSValue out = JS_Call(h.ctx, step_fn, JS_UNDEFINED, 1, &arg);
                ok = !JS_IsException(out);
                JS_FreeValue(h.ctx, out);
                JS_FreeValue(h.ctx, arg);
                ra_qjs_drain_jobs(&h);
                js_ns += (now_ns() - j0);
                if (!ok) break;
                if (((f + 1) % bc->render_mod) == 0) render_roman_frame(view, pixels, &render_ns, &pix_hash);
            }
            JS_FreeValue(h.ctx, step_fn);
#endif
        } else if (bc->driver_js) {
            for (int s = 0; s < loops; s++) {
                j0 = now_ns();
                ok = ra_host_eval(&h, bc->driver_js, strlen(bc->driver_js));
                js_ns += (now_ns() - j0);
                if (!ok) break;
                render_roman_frame(view, pixels, &render_ns, &pix_hash);
            }
        }
    }
    uint64_t t_end = now_ns();

    uint32_t doc_nodes = (uint32_t)aster_document_node_count(doc);
    uint64_t html_hash = UINT64_C(14695981039346656037);
    char *ser = NULL;
    size_t ser_len = 0;
    if (aster_node_serialize(app_node, true, &ser, &ser_len) == ASTER_OK && ser) {
        html_hash = ra_fnv_mix(html_hash, ser, ser_len);
        aster_free(aster, ser);
    }
    size_t aster_peak = aster_memory_stats(aster).peak_bytes;

    free(pixels);
    ra_host_release_js_refs(&h);
#if BENCH_ENGINE_XJS
    xjs_vm_destroy(h.vm);
#else
    JS_FreeContext(h.ctx);
    JS_FreeRuntime(h.rt);
#endif
    ra_host_destroy_c_memory(&h);
    aster_document_destroy(doc);
    aster_destroy(aster);

    *out_js_ns = js_ns;
    *out_render_ns = render_ns;
    *out_total_ns = (t_end > t_start) ? (t_end - t_start) : 1u;
    *out_js_peak = mt.peak;
    *out_aster_peak = aster_peak;
    *out_doc_nodes = doc_nodes;
    *out_html_hash = html_hash;
    *out_pix_hash = pix_hash;
    return ok;
}

static void run_and_print_case(const char *assets_dir, const AsterBenchCase *bc, int samples, int loops) {
    uint64_t js_s[11], ren_s[11], tot_s[11];
    size_t js_pk = 0, ast_pk = 0;
    uint32_t dnodes = 0;
    uint64_t hhash = 0, phash = 0;

    {
        uint64_t wj, wr, wt, wh, wp;
        size_t wjp, wap;
        uint32_t wn;
        if (!run_aster_case_once(assets_dir, bc, loops, &wj, &wr, &wt, &wjp, &wap, &wn, &wh, &wp)) {
            fprintf(stderr, "FAIL: %s failed warmup\n", bc->name);
            exit(1);
        }
    }
    for (int r = 0; r < samples; r++) {
        size_t jp = 0, ap = 0;
        if (!run_aster_case_once(assets_dir, bc, loops, &js_s[r], &ren_s[r], &tot_s[r],
                                 &jp, &ap, &dnodes, &hhash, &phash)) {
            fprintf(stderr, "FAIL: %s failed run %d\n", bc->name, r);
            exit(1);
        }
        if (jp > js_pk) js_pk = jp;
        if (ap > ast_pk) ast_pk = ap;
    }
    printf("%s|%.3f|%.3f|%.3f|%.1f|%.1f|%u|%016" PRIx64 "|%016" PRIx64 "\n",
           bc->name,
           (double)median_u64(js_s, (size_t)samples) / 1e6,
           (double)median_u64(ren_s, (size_t)samples) / 1e6,
           (double)median_u64(tot_s, (size_t)samples) / 1e6,
           (double)js_pk / 1024.0,
           (double)ast_pk / 1024.0,
           dnodes,
           hhash,
           phash);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <assets_dir> [samples=5] [loops=4]\n", argv[0]);
        return 2;
    }
    const char *assets_dir = argv[1];
    int samples = (argc >= 3) ? atoi(argv[2]) : 5;
    int loops   = (argc >= 4) ? atoi(argv[3]) : 4;
    if (samples < 1) samples = 1;
    if (samples > 11) samples = 11;
    if (loops < 1) loops = 1;

    static const AsterBenchCase k_synthetic_cases[2] = {
        {
            "01_aster_thermal_pid_hmi",
            k_pid_hmi_html,
            NULL,
            (const uint8_t *)k_pid_hmi_js,
            sizeof(k_pid_hmi_js) - 1u,
            "__stepPid",
            NULL,
            300,
            40,
        },
        {
            "02_aster_keyed_lis_grid",
            k_lis_grid_html,
            NULL,
            (const uint8_t *)k_lis_grid_js,
            sizeof(k_lis_grid_js) - 1u,
            "__stepGrid",
            NULL,
            60,
            12,
        },
    };

    for (size_t i = 0; i < 2; i++) {
        run_and_print_case(assets_dir, &k_synthetic_cases[i], samples, loops);
    }

#if defined(XJS_WITH_EXT_APPS) && XJS_WITH_EXT_APPS
    static const char k_default_ext_html[] =
        "<!doctype html><html><head><style>"
        "*{box-sizing:border-box}body{margin:0;font:12px Test,sans-serif}"
        "#app{width:240px;height:280px;overflow:hidden}"
        "</style></head><body><div id=\"app\"></div></body></html>";
    for (size_t i = 0; i < k_ext_app_case_count; i++) {
        const RaExtAppCase *ec = &k_ext_app_cases[i];
        AsterBenchCase bc = {
            ec->name,
            k_default_ext_html,
            ec->init_js,
            ec->bundle,
            ec->bundle_len,
            NULL,
            ec->driver_js,
            0,
            1,
        };
        run_and_print_case(assets_dir, &bc, samples, loops);
    }
#endif
    return 0;
}
