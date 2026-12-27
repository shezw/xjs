/*
 * XJS Engine — QuickJS C API Compatibility Shim (`xjs_qjs_shim.c`)
 * projects/xjs/bridge/qjs_compat/xjs_qjs_shim.c
 *
 * Implements the QuickJS C API surface used by Aster's Web Platform bindings
 * directly on top of pure-CX `libxjs` + `xjs_stdlib`.
 */
#include "xjs_qjs_internal.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

_Thread_local JSContext *xjs_qjs_tls_ctx = NULL;
static JSClassID g_next_class_id = 1;

/* ─── Allocator Bridging ────────────────────────────────────────────────── */

static void *xjs_host_alloc_cb(void *opaque, size_t size)
{
    JSRuntime *rt = (JSRuntime *)opaque;
    if (!size) size = 1;
    if (rt && rt->has_custom_mf && rt->mf.js_malloc)
        return rt->mf.js_malloc(&rt->malloc_state, size);
    return malloc(size);
}

static void *xjs_host_realloc_cb(void *opaque, void *ptr, size_t old_size, size_t new_size)
{
    (void)old_size;
    JSRuntime *rt = (JSRuntime *)opaque;
    if (rt && rt->has_custom_mf && rt->mf.js_realloc)
        return rt->mf.js_realloc(&rt->malloc_state, ptr, new_size);
    if (new_size == 0) { free(ptr); return NULL; }
    return realloc(ptr, new_size);
}

static void xjs_host_free_cb(void *opaque, void *ptr, size_t old_size)
{
    (void)old_size;
    if (!ptr) return;
    JSRuntime *rt = (JSRuntime *)opaque;
    if (rt && rt->has_custom_mf && rt->mf.js_free)
        rt->mf.js_free(&rt->malloc_state, ptr);
    else
        free(ptr);
}

void *js_malloc_rt(JSRuntime *rt, size_t size)
{
    if (!size) size = 1;
    if (rt && rt->has_custom_mf && rt->mf.js_malloc)
        return rt->mf.js_malloc(&rt->malloc_state, size);
    return malloc(size);
}

void js_free_rt(JSRuntime *rt, void *ptr)
{
    if (!ptr) return;
    if (rt && rt->has_custom_mf && rt->mf.js_free)
        rt->mf.js_free(&rt->malloc_state, ptr);
    else
        free(ptr);
}

void *js_realloc_rt(JSRuntime *rt, void *ptr, size_t size)
{
    if (rt && rt->has_custom_mf && rt->mf.js_realloc)
        return rt->mf.js_realloc(&rt->malloc_state, ptr, size);
    if (size == 0) { free(ptr); return NULL; }
    return realloc(ptr, size);
}

size_t js_malloc_usable_size_rt(JSRuntime *rt, const void *ptr)
{
    if (!ptr) return 0;
    if (rt && rt->has_custom_mf && rt->mf.js_malloc_usable_size)
        return rt->mf.js_malloc_usable_size(ptr);
    return 0;
}

void *js_mallocz_rt(JSRuntime *rt, size_t size)
{
    void *p = js_malloc_rt(rt, size);
    if (p && size) memset(p, 0, size);
    return p;
}

void *js_malloc(JSContext *ctx, size_t size)   { return js_malloc_rt(ctx ? ctx->rt : NULL, size); }
void  js_free(JSContext *ctx, void *ptr)       { js_free_rt(ctx ? ctx->rt : NULL, ptr); }
void *js_realloc(JSContext *ctx, void *ptr, size_t size) { return js_realloc_rt(ctx ? ctx->rt : NULL, ptr, size); }
size_t js_malloc_usable_size(JSContext *ctx, const void *ptr) { return js_malloc_usable_size_rt(ctx ? ctx->rt : NULL, ptr); }
void *js_mallocz(JSContext *ctx, size_t size)  { return js_mallocz_rt(ctx ? ctx->rt : NULL, size); }

char *js_strdup(JSContext *ctx, const char *str)
{
    if (!str) return NULL;
    size_t n = strlen(str);
    char *p = (char *)js_malloc(ctx, n + 1);
    if (p) memcpy(p, str, n + 1);
    return p;
}

char *js_strndup(JSContext *ctx, const char *s, size_t n)
{
    if (!s) return NULL;
    size_t l = 0;
    while (l < n && s[l]) l++;
    char *p = (char *)js_malloc(ctx, l + 1);
    if (p) { memcpy(p, s, l); p[l] = '\0'; }
    return p;
}

/* ─── Runtime & Context Lifecycle ───────────────────────────────────────── */

static void unit_finalizer(void *opaque, void *native_ptr)
{
    (void)opaque;
    XjsQjsCompiledUnit *u = (XjsQjsCompiledUnit *)native_ptr;
    if (!u) return;
    if (u->owns_src) free(u->src);
    free(u->filename);
    if (u->req_specs) {
        for (size_t i = 0; i < u->req_count; i++) free(u->req_specs[i]);
        free(u->req_specs);
    }
    free(u->req_deps);
    free(u);
}

JSRuntime *JS_NewRuntime2(const JSMallocFunctions *mf, void *opaque)
{
    JSRuntime *rt = (JSRuntime *)calloc(1, sizeof(JSRuntime));
    if (!rt) return NULL;
    rt->malloc_state.malloc_limit = (size_t)-1;
    rt->malloc_state.opaque = opaque;
    if (mf) {
        rt->mf = *mf;
        rt->has_custom_mf = true;
    }
    rt->atoms_cap = 128;
    rt->atoms = (XjsQjsAtomEntry *)calloc(rt->atoms_cap, sizeof(XjsQjsAtomEntry));
    rt->atoms_len = 1; /* 0 == JS_ATOM_NULL */
    return rt;
}

JSRuntime *JS_NewRuntime(void)
{
    return JS_NewRuntime2(NULL, NULL);
}

void JS_FreeRuntime(JSRuntime *rt)
{
    if (!rt) return;
    while (rt->jobs_head) {
        XjsQjsJob *j = rt->jobs_head;
        rt->jobs_head = j->next;
        free(j->argv);
        free(j);
    }
    while (rt->reported_list) {
        XjsQjsReportedNode *n = rt->reported_list;
        rt->reported_list = n->next;
        free(n);
    }
    if (rt->atoms) {
        for (uint32_t i = 1; i < rt->atoms_len; i++) free(rt->atoms[i].str);
        free(rt->atoms);
    }
    free(rt->atom_ht);
    if (rt->classes) {
        for (uint32_t i = 0; i < rt->classes_cap; i++) free(rt->classes[i].tag);
        free(rt->classes);
    }
    free(rt);
}

void *JS_GetRuntimeOpaque(JSRuntime *rt) { return rt ? rt->opaque : NULL; }
void  JS_SetRuntimeOpaque(JSRuntime *rt, void *opaque) { if (rt) rt->opaque = opaque; }

void JS_SetMemoryLimit(JSRuntime *rt, size_t limit)
{
    if (!rt) return;
    rt->memory_limit = limit;
    rt->malloc_state.malloc_limit = limit ? limit : (size_t)-1;
}

void JS_SetGCThreshold(JSRuntime *rt, size_t gc_threshold) { if (rt) rt->gc_threshold = gc_threshold; }
void JS_SetMaxStackSize(JSRuntime *rt, size_t stack_size)  { if (rt) rt->max_stack_size = stack_size; }
void JS_UpdateStackTop(JSRuntime *rt) { (void)rt; }
void JS_SetStripInfo(JSRuntime *rt, int flags) { if (rt) rt->strip_flags = flags; }
int  JS_GetStripInfo(JSRuntime *rt) { return rt ? rt->strip_flags : 0; }
void JS_SetLazyCompile(JSRuntime *rt, JS_BOOL enabled) { if (rt) rt->lazy_compile = enabled != 0; }

void JS_ComputeMemoryUsage(JSRuntime *rt, JSMemoryUsage *s)
{
    if (!s) return;
    memset(s, 0, sizeof(*s));
    if (!rt) return;
    s->malloc_size = (int64_t)rt->malloc_state.malloc_size;
    s->malloc_count = (int64_t)rt->malloc_state.malloc_count;
    s->malloc_limit = (int64_t)rt->malloc_state.malloc_limit;
    if (rt->primary_ctx && rt->primary_ctx->vm) {
        XjsStats st;
        xjs_stats(rt->primary_ctx->vm, &st);
        s->memory_used_size = (int64_t)st.live_bytes;
        s->obj_count = (int64_t)st.live_objects;
        if (s->malloc_size == 0) s->malloc_size = (int64_t)st.live_bytes;
    }
}

static _Thread_local XjsMarkFn g_gc_mark_fn = NULL;
static _Thread_local void     *g_gc_mark_ctx = NULL;

void JS_MarkValue(JSRuntime *rt, JSValueConst val, JS_MarkFunc *mark_func)
{
    (void)rt; (void)mark_func;
    if (g_gc_mark_fn && !JS_IsUndefined(val) && !JS_IsNull(val)) {
        g_gc_mark_fn(g_gc_mark_ctx, val);
    }
}

void JS_RunGC(JSRuntime *rt)
{
    if (rt && rt->primary_ctx && rt->primary_ctx->vm)
        xjs_gc_collect(rt->primary_ctx->vm);
}

JS_BOOL JS_IsLiveObject(JSRuntime *rt, JSValueConst obj)
{
    (void)rt;
    return JS_IsObject(obj);
}

static int xjs_qjs_interrupt_tramp(void *opaque);

JSContext *JS_NewContext(JSRuntime *rt)
{
    if (!rt) return NULL;
    JSContext *ctx = (JSContext *)calloc(1, sizeof(JSContext));
    if (!ctx) return NULL;
    ctx->rt = rt;
    ctx->refcount = 1;

    XjsConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    if (rt->has_custom_mf) {
        cfg.allocator.opaque  = rt;
        cfg.allocator.alloc   = xjs_host_alloc_cb;
        cfg.allocator.realloc = xjs_host_realloc_cb;
        cfg.allocator.free    = xjs_host_free_cb;
    }
    cfg.memory_limit = rt->memory_limit;
    cfg.quiet_print  = false;

    ctx->vm = xjs_vm_create(&cfg);
    if (!ctx->vm) { free(ctx); return NULL; }
    xjs_install_stdlib(ctx->vm);
    ctx->unit_host_class = xjs_register_host_class(ctx->vm, ctx, NULL, unit_finalizer);
    if (!rt->primary_ctx) rt->primary_ctx = ctx;
    if (rt->interrupt_fn) {
        xjs_set_interrupt_handler(ctx->vm, (XjsInterruptFn)xjs_qjs_interrupt_tramp, rt);
    }
    xjs_qjs_set_active(ctx);
    return ctx;
}

JSContext *JS_DupContext(JSContext *ctx)
{
    if (ctx) ctx->refcount++;
    return ctx;
}

void JS_FreeContext(JSContext *ctx)
{
    if (!ctx) return;
    if (ctx->refcount > 1) { ctx->refcount--; return; }
    xjs_qjs_set_active(ctx);
    if (ctx->vm) {
        xjs_vm_destroy(ctx->vm);
        ctx->vm = NULL;
    }
    if (xjs_qjs_tls_ctx == ctx) xjs_qjs_tls_ctx = NULL;
    if (ctx->rt && ctx->rt->primary_ctx == ctx) ctx->rt->primary_ctx = NULL;
    while (ctx->cfuncs_head) {
        XjsQjsCFuncData *c = ctx->cfuncs_head;
        ctx->cfuncs_head = c->next;
        free(c->data);
        free(c);
    }
    free(ctx->class_protos);
    free(ctx->host_class_ids);
    free(ctx->cur_filename);
    free(ctx->err_filename);
    free(ctx);
}

void *JS_GetContextOpaque(JSContext *ctx) { return ctx ? ctx->opaque : NULL; }
void  JS_SetContextOpaque(JSContext *ctx, void *opaque) { if (ctx) ctx->opaque = opaque; }
JSRuntime *JS_GetRuntime(JSContext *ctx) { return ctx ? ctx->rt : NULL; }

/* ─── Atoms ─────────────────────────────────────────────────────────────── */

static uint32_t qjs_atom_hash(const char *s, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
    return h;
}

static void qjs_atom_ht_rehash(JSRuntime *rt, uint32_t ncap)
{
    uint32_t *nht = (uint32_t *)malloc(ncap * sizeof(uint32_t));
    if (!nht) return;
    memset(nht, 0, ncap * sizeof(uint32_t));
    uint32_t mask = ncap - 1;
    for (uint32_t i = 1; i < rt->atoms_len; i++) {
        if (rt->atoms[i].is_symbol || !rt->atoms[i].str) continue;
        uint32_t slot = qjs_atom_hash(rt->atoms[i].str, rt->atoms[i].len) & mask;
        while (nht[slot] != 0) slot = (slot + 1) & mask;
        nht[slot] = i;
    }
    free(rt->atom_ht);
    rt->atom_ht = nht;
    rt->atom_ht_cap = ncap;
}

static JSAtom alloc_atom_str(JSRuntime *rt, const char *str, size_t len)
{
    if (!rt || !str) return JS_ATOM_NULL;
    uint32_t h = qjs_atom_hash(str, len);
    if (rt->atom_ht && rt->atom_ht_cap > 0) {
        uint32_t mask = rt->atom_ht_cap - 1;
        uint32_t slot = h & mask;
        while (rt->atom_ht[slot] != 0) {
            uint32_t id = rt->atom_ht[slot];
            if (rt->atoms[id].len == len && (len == 0 || memcmp(rt->atoms[id].str, str, len) == 0)) {
                rt->atoms[id].refcount++;
                return id;
            }
            slot = (slot + 1) & mask;
        }
    }
    if (rt->atoms_len + 1 > rt->atoms_cap) {
        uint32_t ncap = rt->atoms_cap ? rt->atoms_cap * 2 : 128;
        XjsQjsAtomEntry *na = (XjsQjsAtomEntry *)realloc(rt->atoms, ncap * sizeof(XjsQjsAtomEntry));
        if (!na) return JS_ATOM_NULL;
        rt->atoms = na;
        rt->atoms_cap = ncap;
    }
    uint32_t id = rt->atoms_len++;
    char *copy = (char *)malloc(len + 1);
    if (!copy) return JS_ATOM_NULL;
    if (len) memcpy(copy, str, len);
    copy[len] = '\0';
    rt->atoms[id].str = copy;
    rt->atoms[id].len = len;
    rt->atoms[id].is_symbol = false;
    rt->atoms[id].sym_id = 0;
    rt->atoms[id].refcount = 1;
    if ((rt->atoms_len + 1) * 2 > rt->atom_ht_cap) {
        uint32_t ncap = rt->atom_ht_cap ? rt->atom_ht_cap * 2 : 256;
        while ((rt->atoms_len + 1) * 2 > ncap) ncap *= 2;
        qjs_atom_ht_rehash(rt, ncap);
    } else if (rt->atom_ht) {
        uint32_t mask = rt->atom_ht_cap - 1;
        uint32_t slot = h & mask;
        while (rt->atom_ht[slot] != 0) slot = (slot + 1) & mask;
        rt->atom_ht[slot] = id;
    }
    return id;
}

static JSAtom alloc_atom_sym(JSRuntime *rt, uint32_t sym_id)
{
    if (!rt) return JS_ATOM_NULL;
    for (uint32_t i = 1; i < rt->atoms_len; i++) {
        if (rt->atoms[i].is_symbol && rt->atoms[i].sym_id == sym_id) {
            rt->atoms[i].refcount++;
            return i;
        }
    }
    if (rt->atoms_len + 1 > rt->atoms_cap) {
        uint32_t ncap = rt->atoms_cap ? rt->atoms_cap * 2 : 128;
        XjsQjsAtomEntry *na = (XjsQjsAtomEntry *)realloc(rt->atoms, ncap * sizeof(XjsQjsAtomEntry));
        if (!na) return JS_ATOM_NULL;
        rt->atoms = na;
        rt->atoms_cap = ncap;
    }
    uint32_t id = rt->atoms_len++;
    rt->atoms[id].str = NULL;
    rt->atoms[id].len = 0;
    rt->atoms[id].is_symbol = true;
    rt->atoms[id].sym_id = sym_id;
    rt->atoms[id].refcount = 1;
    return id;
}

JSAtom JS_NewAtomLen(JSContext *ctx, const char *str, size_t len)
{
    xjs_qjs_set_active(ctx);
    return ctx ? alloc_atom_str(ctx->rt, str ? str : "", len) : JS_ATOM_NULL;
}

JSAtom JS_NewAtom(JSContext *ctx, const char *str)
{
    return JS_NewAtomLen(ctx, str ? str : "", str ? strlen(str) : 0);
}

JSAtom JS_NewAtomUInt32(JSContext *ctx, uint32_t n)
{
    char buf[32];
    int l = snprintf(buf, sizeof(buf), "%u", n);
    return JS_NewAtomLen(ctx, buf, (size_t)l);
}

JSAtom JS_DupAtom(JSContext *ctx, JSAtom v)
{
    if (ctx && ctx->rt && v > 0 && v < ctx->rt->atoms_len)
        ctx->rt->atoms[v].refcount++;
    return v;
}

void JS_FreeAtomRT(JSRuntime *rt, JSAtom v)
{
    if (rt && v > 0 && v < rt->atoms_len && rt->atoms[v].refcount > 0)
        rt->atoms[v].refcount--;
}

void JS_FreeAtom(JSContext *ctx, JSAtom v) { JS_FreeAtomRT(ctx ? ctx->rt : NULL, v); }

XjsVal xjs_qjs_atom_to_xjs_key(JSContext *ctx, JSAtom atom)
{
    if (!ctx || !ctx->rt || atom == 0 || atom >= ctx->rt->atoms_len)
        return xjs_string(ctx->vm, "", 0);
    XjsQjsAtomEntry *e = &ctx->rt->atoms[atom];
    if (e->is_symbol) return xjs_well_known_symbol(e->sym_id);
    return xjs_string(ctx->vm, e->str, e->len);
}

JSAtom xjs_qjs_xjs_key_to_atom(JSContext *ctx, XjsVal key)
{
    if (!ctx || !ctx->rt) return JS_ATOM_NULL;
    if (xjs_is_symbol(key)) return alloc_atom_sym(ctx->rt, xjs_symbol_id(key));
    XjsVal sv = xjs_to_string(ctx->vm, key);
    size_t l = 0; const char *s = xjs_as_cstr(ctx->vm, sv, &l);
    return alloc_atom_str(ctx->rt, s ? s : "", l);
}

XjsVal xjs_qjs_name_to_xjs_key(JSContext *ctx, const char *name)
{
    if (!name) return xjs_string(ctx->vm, "", 0);
    if (strncmp(name, "[Symbol.", 8) == 0) {
        static const char *wk[12] = {
            "iterator]", "asyncIterator]", "toStringTag]", "hasInstance]", "toPrimitive]",
            "species]", "match]", "replace]", "search]", "split]", "isConcatSpreadable]", "unscopables]"
        };
        for (uint32_t i = 0; i < 12; i++) {
            if (strcmp(name + 8, wk[i]) == 0) return xjs_well_known_symbol(i);
        }
    }
    return xjs_string(ctx->vm, name, strlen(name));
}

JSValue JS_AtomToValue(JSContext *ctx, JSAtom atom)
{
    xjs_qjs_set_active(ctx);
    return xjs_qjs_atom_to_xjs_key(ctx, atom);
}

JSValue JS_AtomToString(JSContext *ctx, JSAtom atom)
{
    xjs_qjs_set_active(ctx);
    if (!ctx || !ctx->rt || atom == 0 || atom >= ctx->rt->atoms_len)
        return xjs_string(ctx->vm, "", 0);
    XjsQjsAtomEntry *e = &ctx->rt->atoms[atom];
    if (e->is_symbol) {
        XjsVal sym = xjs_well_known_symbol(e->sym_id);
        XjsVal desc = xjs_symbol_desc(ctx->vm, sym);
        size_t dl = 0; const char *ds = xjs_is_string(desc) ? xjs_as_cstr(ctx->vm, desc, &dl) : "";
        char buf[128];
        int n = snprintf(buf, sizeof(buf), "Symbol(%.*s)", (int)(dl < 100 ? dl : 100), ds ? ds : "");
        return xjs_string(ctx->vm, buf, (size_t)n);
    }
    return xjs_string(ctx->vm, e->str, e->len);
}

const char *JS_AtomToCStringLen(JSContext *ctx, size_t *plen, JSAtom atom)
{
    xjs_qjs_set_active(ctx);
    if (!ctx || !ctx->rt || atom == 0 || atom >= ctx->rt->atoms_len) {
        if (plen) *plen = 0;
        return js_strdup(ctx, "");
    }
    XjsQjsAtomEntry *e = &ctx->rt->atoms[atom];
    if (e->is_symbol) {
        JSValue sv = JS_AtomToString(ctx, atom);
        const char *s = JS_ToCStringLen(ctx, plen, sv);
        JS_FreeValue(ctx, sv);
        return s;
    }
    if (plen) *plen = e->len;
    char *copy = (char *)js_malloc(ctx, e->len + 1);
    if (copy) { memcpy(copy, e->str, e->len); copy[e->len] = '\0'; }
    return copy;
}

JSAtom JS_ValueToAtom(JSContext *ctx, JSValueConst val)
{
    xjs_qjs_set_active(ctx);
    return xjs_qjs_xjs_key_to_atom(ctx, val);
}

/* ─── Value Refcounting, Constructors, Coercions & Exceptions ───────────── */

JSValue JS_DupValue(JSContext *ctx, JSValueConst v)
{
    if (ctx && ctx->vm) xjs_pin(ctx->vm, v);
    return v;
}

JSValue JS_DupValueRT(JSRuntime *rt, JSValueConst v)
{
    if (rt && rt->primary_ctx && rt->primary_ctx->vm) xjs_pin(rt->primary_ctx->vm, v);
    return v;
}

void JS_FreeValue(JSContext *ctx, JSValue v)
{
    if (ctx && ctx->vm) xjs_unpin(ctx->vm, v);
}

void JS_FreeValueRT(JSRuntime *rt, JSValue v)
{
    if (rt && rt->primary_ctx && rt->primary_ctx->vm) xjs_unpin(rt->primary_ctx->vm, v);
}

JSValue JS_NewBigInt64(JSContext *ctx, int64_t v)  { return JS_NewFloat64(ctx, (double)v); }
JSValue JS_NewBigUint64(JSContext *ctx, uint64_t v) { return JS_NewFloat64(ctx, (double)v); }

JSValue JS_NewStringLen(JSContext *ctx, const char *str1, size_t len1)
{
    xjs_qjs_set_active(ctx);
    if (!ctx || !ctx->vm) return JS_EXCEPTION;
    return xjs_string(ctx->vm, str1 ? str1 : "", len1);
}

JSValue JS_NewString(JSContext *ctx, const char *str)
{
    return JS_NewStringLen(ctx, str ? str : "", str ? strlen(str) : 0);
}

JSValue JS_NewAtomString(JSContext *ctx, const char *str) { return JS_NewString(ctx, str); }

JSValue JS_NewDate(JSContext *ctx, double epoch_ms)
{
    xjs_qjs_set_active(ctx);
    XjsVal dc = xjs_get_global(ctx->vm, "Date");
    XjsVal arg = xjs_f64(epoch_ms), out = JS_UNDEFINED;
    if (xjs_construct(ctx->vm, dc, 1, &arg, &out) != XJS_OK) return JS_EXCEPTION;
    return out;
}

int JS_ToBool(JSContext *ctx, JSValueConst val)
{
    (void)ctx;
    if (JS_IsException(val)) return -1;
    if (xjs_is_string(val) && ctx && ctx->vm) {
        size_t l = 0; xjs_as_cstr(ctx->vm, val, &l);
        return l > 0 ? 1 : 0;
    }
    return xjs_as_bool(val) ? 1 : 0;
}

int JS_ToFloat64(JSContext *ctx, double *pres, JSValueConst val)
{
    xjs_qjs_set_active(ctx);
    if (JS_IsSymbol(val)) {
        JS_ThrowTypeError(ctx, "Cannot convert a Symbol value to a number");
        if (pres) *pres = NAN;
        return -1;
    }
    XjsVal nv = xjs_to_number(ctx->vm, val);
    if (pres) *pres = xjs_as_f64(nv);
    return 0;
}

int JS_ToInt32(JSContext *ctx, int32_t *pres, JSValueConst val)
{
    double d = 0.0;
    if (JS_ToFloat64(ctx, &d, val) < 0) { if (pres) *pres = 0; return -1; }
    if (!isfinite(d) || d == 0.0) { if (pres) *pres = 0; return 0; }
    double t = trunc(d);
    double r = fmod(t, 4294967296.0);
    if (r < 0.0) r += 4294967296.0;
    uint32_t u = (uint32_t)r;
    if (pres) *pres = (int32_t)u;
    return 0;
}

int JS_ToUint32(JSContext *ctx, uint32_t *pres, JSValueConst val)
{
    int32_t i = 0;
    if (JS_ToInt32(ctx, &i, val) < 0) { if (pres) *pres = 0; return -1; }
    if (pres) *pres = (uint32_t)i;
    return 0;
}

int JS_ToInt64(JSContext *ctx, int64_t *pres, JSValueConst val)
{
    double d = 0.0;
    if (JS_ToFloat64(ctx, &d, val) < 0) { if (pres) *pres = 0; return -1; }
    if (!isfinite(d) || d == 0.0) { if (pres) *pres = 0; return 0; }
    if (pres) *pres = (int64_t)trunc(d);
    return 0;
}

int JS_ToBigInt64(JSContext *ctx, int64_t *pres, JSValueConst val)
{
    return JS_ToInt64(ctx, pres, val);
}

int JS_ToIndex(JSContext *ctx, uint64_t *plen, JSValueConst val)
{
    if (JS_IsUndefined(val)) { if (plen) *plen = 0; return 0; }
    double d = 0.0;
    if (JS_ToFloat64(ctx, &d, val) < 0) return -1;
    if (isnan(d) || d == 0.0) { if (plen) *plen = 0; return 0; }
    double t = trunc(d);
    if (t < 0.0 || t > 9007199254740991.0) {
        JS_ThrowRangeError(ctx, "invalid index");
        return -1;
    }
    if (plen) *plen = (uint64_t)t;
    return 0;
}

JSValue JS_ToString(JSContext *ctx, JSValueConst val)
{
    xjs_qjs_set_active(ctx);
    if (JS_IsString(val)) return val;
    if (JS_IsSymbol(val)) return JS_ThrowTypeError(ctx, "Cannot convert a Symbol value to a string");
    if (JS_IsObject(val)) {
        XjsVal ts = xjs_obj_get(ctx->vm, val, "toString");
        if (xjs_is_function(ts)) {
            XjsVal res = JS_UNDEFINED;
            if (xjs_call(ctx->vm, ts, val, 0, NULL, &res) != XJS_OK) return JS_EXCEPTION;
            if (xjs_is_string(res)) return res;
            return xjs_to_string(ctx->vm, res);
        }
    }
    return xjs_to_string(ctx->vm, val);
}

const char *JS_ToCStringLen2(JSContext *ctx, size_t *plen, JSValueConst val1, JS_BOOL cesu8)
{
    (void)cesu8;
    xjs_qjs_set_active(ctx);
    JSValue sv = JS_ToString(ctx, val1);
    if (JS_IsException(sv)) { if (plen) *plen = 0; return NULL; }
    size_t l = 0;
    const char *s = xjs_as_cstr(ctx->vm, sv, &l);
    if (plen) *plen = l;
    char *copy = (char *)js_malloc(ctx, l + 1);
    if (!copy) return NULL;
    if (s && l) memcpy(copy, s, l);
    copy[l] = '\0';
    return copy;
}

void JS_FreeCString(JSContext *ctx, const char *ptr)
{
    js_free(ctx, (void *)ptr);
}

JS_BOOL JS_IsFunction(JSContext *ctx, JSValueConst val)
{
    if (xjs_is_function(val)) return 1;
    if (ctx && ctx->vm && xjs_is_object(val)) {
        uint8_t k = 0;
        if (xjs_obj_get_special(ctx->vm, val, &k, NULL, NULL, NULL, NULL) &&
            (k == XJS_OBJ_BOUND_FN || k == XJS_OBJ_PROXY))
            return 1;
    }
    return 0;
}

JS_BOOL JS_IsConstructor(JSContext *ctx, JSValueConst val)
{
    return JS_IsFunction(ctx, val);
}

JS_BOOL JS_IsArray(JSContext *ctx, JSValueConst val)
{
    (void)ctx;
    return xjs_is_array(val) ? 1 : 0;
}

JS_BOOL JS_IsError(JSContext *ctx, JSValueConst val)
{
    if (!ctx || !ctx->vm || !xjs_is_object(val)) return 0;
    return xjs_instanceof(ctx->vm, val, xjs_get_global(ctx->vm, "Error")) ? 1 : 0;
}

int JS_IsInstanceOf(JSContext *ctx, JSValueConst val, JSValueConst obj)
{
    xjs_qjs_set_active(ctx);
    if (!ctx || !ctx->vm) return 0;
    return xjs_instanceof(ctx->vm, val, obj) ? 1 : 0;
}

JS_BOOL JS_StrictEq(JSContext *ctx, JSValueConst op1, JSValueConst op2)
{
    if (!ctx || !ctx->vm) return op1 == op2;
    return xjs_strict_eq(ctx->vm, op1, op2) ? 1 : 0;
}

static inline void xjs_qjs_own_host(JSContext *ctx, JSValue v)
{
    if (ctx && ctx->vm && xjs_is_object(v) && xjs_obj_get_class_id(ctx->vm, v) != 0)
        xjs_pin(ctx->vm, v);
}

static inline void xjs_qjs_consume_host(JSContext *ctx, JSValue v)
{
    if (ctx && ctx->vm && xjs_is_object(v) && xjs_obj_get_class_id(ctx->vm, v) != 0)
        xjs_unpin(ctx->vm, v);
}

JSValue JS_Throw(JSContext *ctx, JSValue obj)
{
    xjs_qjs_set_active(ctx);
    if (ctx && ctx->vm) xjs_throw(ctx->vm, obj);
    xjs_qjs_consume_host(ctx, obj);
    return JS_EXCEPTION;
}

JSValue JS_GetException(JSContext *ctx)
{
    xjs_qjs_set_active(ctx);
    if (!ctx || !ctx->vm) return JS_UNDEFINED;
    JSValue ex = xjs_get_exception(ctx->vm);
    xjs_clear_exception(ctx->vm);
    xjs_qjs_own_host(ctx, ex);
    return ex;
}

JS_BOOL JS_HasException(JSContext *ctx)
{
    return (ctx && ctx->vm && xjs_has_exception(ctx->vm)) ? 1 : 0;
}

static JSValue throw_fmt_err(JSContext *ctx, const char *ename, const char *fmt, va_list ap)
{
    char buf[512];
    vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    XjsVal ctor = xjs_get_global(ctx->vm, ename);
    XjsVal msg = xjs_string(ctx->vm, buf, strlen(buf));
    XjsVal err = JS_UNDEFINED;
    if (xjs_is_function(ctor) && xjs_construct(ctx->vm, ctor, 1, &msg, &err) == XJS_OK) {
        return JS_Throw(ctx, err);
    }
    return JS_Throw(ctx, xjs_new_error(ctx->vm, 0, buf));
}

JSValue JS_NewError(JSContext *ctx)
{
    XjsVal ctor = xjs_get_global(ctx->vm, "Error");
    XjsVal out = JS_UNDEFINED;
    if (xjs_is_function(ctor) && xjs_construct(ctx->vm, ctor, 0, NULL, &out) == XJS_OK) return out;
    return xjs_new_error(ctx->vm, 0, "");
}

JSValue JS_ThrowSyntaxError(JSContext *ctx, const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); JSValue r = throw_fmt_err(ctx, "SyntaxError", fmt, ap); va_end(ap); return r; }
JSValue JS_ThrowTypeError(JSContext *ctx, const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); JSValue r = throw_fmt_err(ctx, "TypeError", fmt, ap); va_end(ap); return r; }
JSValue JS_ThrowReferenceError(JSContext *ctx, const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); JSValue r = throw_fmt_err(ctx, "ReferenceError", fmt, ap); va_end(ap); return r; }
JSValue JS_ThrowRangeError(JSContext *ctx, const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); JSValue r = throw_fmt_err(ctx, "RangeError", fmt, ap); va_end(ap); return r; }
JSValue JS_ThrowInternalError(JSContext *ctx, const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); JSValue r = throw_fmt_err(ctx, "Error", fmt, ap); va_end(ap); return r; }
JSValue JS_ThrowOutOfMemory(JSContext *ctx)
{ return JS_ThrowInternalError(ctx, "out of memory"); }

/* ─── Host Classes & Exotic Dispatch ────────────────────────────────────── */

JSClassID JS_NewClassID(JSClassID *pclass_id)
{
    if (pclass_id && *pclass_id != 0) return *pclass_id;
    JSClassID id = g_next_class_id++;
    if (pclass_id) *pclass_id = id;
    return id;
}

XjsQjsClassSlot *xjs_qjs_get_class_slot(JSRuntime *rt, JSClassID cid)
{
    if (!rt || cid == 0) return NULL;
    if (cid >= rt->classes_cap) {
        uint32_t ncap = rt->classes_cap ? rt->classes_cap * 2 : 64;
        while (ncap <= cid) ncap *= 2;
        XjsQjsClassSlot *nc = (XjsQjsClassSlot *)realloc(rt->classes, ncap * sizeof(XjsQjsClassSlot));
        if (!nc) return NULL;
        memset(nc + rt->classes_cap, 0, (ncap - rt->classes_cap) * sizeof(XjsQjsClassSlot));
        rt->classes = nc;
        rt->classes_cap = ncap;
    }
    return &rt->classes[cid];
}

static XjsQjsClassSlot *xjs_tag_to_slot(void *opaque, JSContext **out_ctx)
{
    XjsQjsClassTag *tag = (XjsQjsClassTag *)opaque;
    if (!tag || !tag->rt || tag->cid == 0 || tag->cid >= tag->rt->classes_cap) return NULL;
    if (out_ctx) *out_ctx = tag->rt->primary_ctx ? tag->rt->primary_ctx : xjs_qjs_tls_ctx;
    return &tag->rt->classes[tag->cid];
}

static bool xjs_exotic_get_tramp(XjsVm *vm, void *opaque, XjsVal obj, XjsVal key, XjsVal *out_val)
{
    (void)vm;
    JSContext *ctx = NULL;
    XjsQjsClassSlot *slot = xjs_tag_to_slot(opaque, &ctx);
    if (!ctx || !slot || !slot->has_exotic || slot->in_exotic_get) return false;
    slot->in_exotic_get = true;
    JSAtom atom = xjs_qjs_xjs_key_to_atom(ctx, key);
    bool handled = false;
    if (slot->exotic_copy.get_property) {
        JSValue r = slot->exotic_copy.get_property(ctx, obj, atom, obj);
        if (JS_IsException(r)) { *out_val = JS_UNDEFINED; }
        else { *out_val = r; }
        handled = true;
    } else if (slot->exotic_copy.get_own_property) {
        JSPropertyDescriptor desc;
        memset(&desc, 0, sizeof(desc));
        int rc = slot->exotic_copy.get_own_property(ctx, &desc, obj, atom);
        if (rc < 0) { *out_val = JS_UNDEFINED; handled = true; }
        else if (rc > 0) {
            if (desc.flags & JS_PROP_GETSET) {
                if (JS_IsFunction(ctx, desc.getter)) {
                    *out_val = JS_Call(ctx, desc.getter, obj, 0, NULL);
                } else {
                    *out_val = JS_UNDEFINED;
                }
            } else {
                *out_val = desc.value;
            }
            handled = true;
        }
    }
    slot = xjs_tag_to_slot(opaque, NULL);
    if (slot) slot->in_exotic_get = false;
    return handled;
}

static bool xjs_exotic_set_tramp(XjsVm *vm, void *opaque, XjsVal obj, XjsVal key, XjsVal val)
{
    (void)vm;
    JSContext *ctx = NULL;
    XjsQjsClassSlot *slot = xjs_tag_to_slot(opaque, &ctx);
    if (!ctx || !slot || !slot->has_exotic || slot->in_exotic_set) return false;
    slot->in_exotic_set = true;
    JSAtom atom = xjs_qjs_xjs_key_to_atom(ctx, key);
    bool handled = false;
    if (slot->exotic_copy.set_property) {
        int rc = slot->exotic_copy.set_property(ctx, obj, atom, val, obj, JS_PROP_THROW);
        (void)rc;
        handled = true;
    } else if (slot->exotic_copy.define_own_property) {
        int rc = slot->exotic_copy.define_own_property(ctx, obj, atom, val, JS_UNDEFINED, JS_UNDEFINED,
                                                       JS_PROP_HAS_VALUE | JS_PROP_C_W_E | JS_PROP_THROW);
        if (rc != 0) handled = true;
    }
    slot = xjs_tag_to_slot(opaque, NULL);
    if (slot) slot->in_exotic_set = false;
    return handled;
}

static int xjs_exotic_has_tramp(XjsVm *vm, void *opaque, XjsVal obj, XjsVal key)
{
    (void)vm;
    JSContext *ctx = NULL;
    XjsQjsClassSlot *slot = xjs_tag_to_slot(opaque, &ctx);
    if (!ctx || !slot || !slot->has_exotic || slot->in_exotic_has) return -1;
    slot->in_exotic_has = true;
    JSAtom atom = xjs_qjs_xjs_key_to_atom(ctx, key);
    int res = -1;
    if (slot->exotic_copy.has_property)
        res = slot->exotic_copy.has_property(ctx, obj, atom);
    else if (slot->exotic_copy.get_own_property) {
        int rc = slot->exotic_copy.get_own_property(ctx, NULL, obj, atom);
        if (rc > 0) res = 1;
    }
    slot = xjs_tag_to_slot(opaque, NULL);
    if (slot) slot->in_exotic_has = false;
    return res;
}

static int xjs_exotic_del_tramp(XjsVm *vm, void *opaque, XjsVal obj, XjsVal key)
{
    (void)vm;
    JSContext *ctx = NULL;
    XjsQjsClassSlot *slot = xjs_tag_to_slot(opaque, &ctx);
    if (!ctx || !slot || !slot->has_exotic || !slot->exotic_copy.delete_property || slot->in_exotic_del) return -1;
    slot->in_exotic_del = true;
    JSAtom atom = xjs_qjs_xjs_key_to_atom(ctx, key);
    int res = slot->exotic_copy.delete_property(ctx, obj, atom);
    slot = xjs_tag_to_slot(opaque, NULL);
    if (slot) slot->in_exotic_del = false;
    return res;
}

static XjsVal xjs_exotic_keys_tramp(XjsVm *vm, void *opaque, XjsVal obj)
{
    JSContext *ctx = NULL;
    XjsQjsClassSlot *slot = xjs_tag_to_slot(opaque, &ctx);
    XjsVal arr = xjs_new_array(vm);
    if (!ctx || !slot || !slot->has_exotic || !slot->exotic_copy.get_own_property_names || slot->in_exotic_keys) return arr;
    slot->in_exotic_keys = true;
    JSPropertyEnum *tab = NULL;
    uint32_t len = 0;
    if (slot->exotic_copy.get_own_property_names(ctx, &tab, &len, obj) == 0 && tab) {
        for (uint32_t i = 0; i < len; i++)
            xjs_arr_push(vm, arr, xjs_qjs_atom_to_xjs_key(ctx, tab[i].atom));
        JS_FreePropertyEnum(ctx, tab, len);
    }
    slot = xjs_tag_to_slot(opaque, NULL);
    if (slot) slot->in_exotic_keys = false;
    return arr;
}

static _Thread_local JSValue   g_fin_val = 0;
static _Thread_local void     *g_fin_ptr = NULL;
static _Thread_local JSClassID g_fin_cid = 0;

static void xjs_class_trace_tramp(void *opaque, void *native_ptr, XjsMarkFn mark_fn, void *mark_ctx)
{
    XjsQjsClassSlot *slot = xjs_tag_to_slot(opaque, NULL);
    if (!slot || !slot->def.gc_mark || !slot->rt) return;
    JSValue sentinel = 0xFFFA0000FFFFFFFFULL;
    JSValue prev_v = g_fin_val;
    void *prev_p = g_fin_ptr;
    JSClassID prev_c = g_fin_cid;
    XjsMarkFn prev_m = g_gc_mark_fn;
    void *prev_mc = g_gc_mark_ctx;
    g_fin_val = sentinel;
    g_fin_ptr = native_ptr;
    g_fin_cid = slot->qjs_class_id;
    g_gc_mark_fn = mark_fn;
    g_gc_mark_ctx = mark_ctx;
    slot->def.gc_mark(slot->rt, sentinel, NULL);
    g_fin_val = prev_v;
    g_fin_ptr = prev_p;
    g_fin_cid = prev_c;
    g_gc_mark_fn = prev_m;
    g_gc_mark_ctx = prev_mc;
}

static void xjs_class_finalizer_tramp(void *opaque, void *native_ptr)
{
    XjsQjsClassSlot *slot = xjs_tag_to_slot(opaque, NULL);
    if (!slot || !slot->def.finalizer || !slot->rt) return;
    JSValue sentinel = 0xFFFA0000FFFFFFFFULL;
    JSValue prev_v = g_fin_val;
    void *prev_p = g_fin_ptr;
    JSClassID prev_c = g_fin_cid;
    g_fin_val = sentinel;
    g_fin_ptr = native_ptr;
    g_fin_cid = slot->qjs_class_id;
    slot->def.finalizer(slot->rt, sentinel);
    g_fin_val = prev_v;
    g_fin_ptr = prev_p;
    g_fin_cid = prev_c;
}

uint16_t xjs_qjs_ensure_host_class(JSContext *ctx, JSClassID cid)
{
    if (!ctx || !ctx->rt || !ctx->vm || cid == 0) return 0;
    XjsQjsClassSlot *slot = xjs_qjs_get_class_slot(ctx->rt, cid);
    if (!slot) return 0;
    if (cid >= ctx->host_class_ids_cap) {
        uint32_t ncap = ctx->host_class_ids_cap ? ctx->host_class_ids_cap * 2 : 64;
        while (ncap <= cid) ncap *= 2;
        uint16_t *nh = (uint16_t *)realloc(ctx->host_class_ids, ncap * sizeof(uint16_t));
        if (!nh) return 0;
        memset(nh + ctx->host_class_ids_cap, 0, (ncap - ctx->host_class_ids_cap) * sizeof(uint16_t));
        ctx->host_class_ids = nh;
        ctx->host_class_ids_cap = ncap;
    }
    if (ctx->host_class_ids[cid] == 0) {
        slot->rt = ctx->rt;
        slot->qjs_class_id = cid;
        if (!slot->tag) {
            slot->tag = (XjsQjsClassTag *)malloc(sizeof(XjsQjsClassTag));
            if (slot->tag) {
                slot->tag->rt = ctx->rt;
                slot->tag->cid = cid;
            }
        }
        uint16_t hid = xjs_register_host_class(ctx->vm, slot->tag,
                                               slot->def.gc_mark ? xjs_class_trace_tramp : NULL,
                                               xjs_class_finalizer_tramp);
        ctx->host_class_ids[cid] = hid;
        slot->xjs_host_class_id = hid;
        if (slot->has_exotic && hid != 0) {
            xjs_set_host_class_exotic(ctx->vm, hid,
                                      xjs_exotic_get_tramp, xjs_exotic_set_tramp,
                                      xjs_exotic_has_tramp, xjs_exotic_del_tramp,
                                      xjs_exotic_keys_tramp);
        }
    }
    return ctx->host_class_ids[cid];
}

int JS_NewClass(JSRuntime *rt, JSClassID class_id, const JSClassDef *class_def)
{
    XjsQjsClassSlot *slot = xjs_qjs_get_class_slot(rt, class_id);
    if (!slot || !class_def) return -1;
    slot->registered = true;
    slot->def = *class_def;
    slot->rt = rt;
    slot->qjs_class_id = class_id;
    if (class_def->exotic) {
        slot->exotic_copy = *class_def->exotic;
        slot->has_exotic = true;
    } else {
        slot->has_exotic = false;
    }
    if (rt->primary_ctx) (void)xjs_qjs_ensure_host_class(rt->primary_ctx, class_id);
    return 0;
}

int JS_IsRegisteredClass(JSRuntime *rt, JSClassID class_id)
{
    if (!rt || class_id == 0 || class_id >= rt->classes_cap) return 0;
    return rt->classes[class_id].registered ? 1 : 0;
}

void JS_SetClassProto(JSContext *ctx, JSClassID class_id, JSValue obj)
{
    xjs_qjs_set_active(ctx);
    if (!ctx || class_id == 0) return;
    if (class_id >= ctx->class_protos_cap) {
        uint32_t ncap = ctx->class_protos_cap ? ctx->class_protos_cap * 2 : 64;
        while (ncap <= class_id) ncap *= 2;
        JSValue *np = (JSValue *)realloc(ctx->class_protos, ncap * sizeof(JSValue));
        if (!np) return;
        for (uint32_t i = ctx->class_protos_cap; i < ncap; i++) np[i] = JS_NULL;
        ctx->class_protos = np;
        ctx->class_protos_cap = ncap;
    }
    if (ctx->class_protos[class_id] != JS_NULL) xjs_unpin(ctx->vm, ctx->class_protos[class_id]);
    ctx->class_protos[class_id] = obj;
    xjs_pin(ctx->vm, obj);
}

JSValue JS_GetClassProto(JSContext *ctx, JSClassID class_id)
{
    xjs_qjs_set_active(ctx);
    if (!ctx || class_id == 0 || class_id >= ctx->class_protos_cap) return JS_NULL;
    JSValue p = ctx->class_protos[class_id];
    xjs_pin(ctx->vm, p);
    return p;
}

JSClassID JS_GetClassID(JSValueConst v)
{
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->vm || !xjs_is_object(v)) return JS_INVALID_CLASS_ID;
    uint16_t hid = xjs_obj_get_class_id(ctx->vm, v);
    if (hid == 0) return JS_INVALID_CLASS_ID;
    for (uint32_t i = 1; i < ctx->host_class_ids_cap; i++) {
        if (ctx->host_class_ids[i] == hid) return i;
    }
    return JS_INVALID_CLASS_ID;
}

int JS_SetOpaque(JSValue obj, void *opaque)
{
    if (g_fin_val != 0 && obj == g_fin_val) { g_fin_ptr = opaque; return 0; }
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->vm || !xjs_is_object(obj)) return -1;
    uint16_t hid = xjs_obj_get_class_id(ctx->vm, obj);
    xjs_obj_set_native(ctx->vm, obj, hid, opaque);
    return 0;
}

void *JS_GetOpaque(JSValueConst obj, JSClassID class_id)
{
    if (g_fin_val != 0 && obj == g_fin_val) {
        if (class_id == 0 || class_id == g_fin_cid) return g_fin_ptr;
        return NULL;
    }
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->vm || !xjs_is_object(obj)) return NULL;
    if (class_id == 0) return xjs_get_native_ptr(ctx->vm, obj, 0);
    uint16_t hid = (class_id < ctx->host_class_ids_cap) ? ctx->host_class_ids[class_id] : 0;
    if (hid == 0) return NULL;
    return xjs_get_native_ptr(ctx->vm, obj, hid);
}

void *JS_GetOpaque2(JSContext *ctx, JSValueConst obj, JSClassID class_id)
{
    xjs_qjs_set_active(ctx);
    void *p = JS_GetOpaque(obj, class_id);
    if (!p) {
        const char *exp = (ctx && ctx->rt && class_id < ctx->rt->classes_cap && ctx->rt->classes[class_id].def.class_name)
            ? ctx->rt->classes[class_id].def.class_name : "?";
        JSClassID got_cid = JS_GetClassID(obj);
        const char *got = (ctx && ctx->rt && got_cid != JS_INVALID_CLASS_ID && got_cid < ctx->rt->classes_cap && ctx->rt->classes[got_cid].def.class_name)
            ? ctx->rt->classes[got_cid].def.class_name
            : (JS_IsUndefined(obj) ? "undefined" : JS_IsNull(obj) ? "null" : JS_IsObject(obj) ? "Object" : "non-object");
        JS_ThrowTypeError(ctx, "invalid receiver (expected %s, got %s)", exp, got);
    }
    return p;
}

/* ─── Objects & Properties ──────────────────────────────────────────────── */

JSValue JS_GetGlobalObject(JSContext *ctx)
{
    xjs_qjs_set_active(ctx);
    return ctx && ctx->vm ? xjs_global_object(ctx->vm) : JS_UNDEFINED;
}

JSValue JS_NewObjectProtoClass(JSContext *ctx, JSValueConst proto, JSClassID class_id)
{
    xjs_qjs_set_active(ctx);
    if (!ctx || !ctx->vm) return JS_EXCEPTION;
    JSValue obj = xjs_new_object_proto(ctx->vm, proto);
    if (class_id > 0) {
        uint16_t hid = xjs_qjs_ensure_host_class(ctx, class_id);
        xjs_obj_set_native(ctx->vm, obj, hid, NULL);
        XjsQjsClassSlot *slot = xjs_qjs_get_class_slot(ctx->rt, class_id);
        if (slot && slot->has_exotic)
            xjs_obj_set_special(ctx->vm, obj, XJS_OBJ_EXOTIC, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED, 0.0);
        if (hid != 0) xjs_pin(ctx->vm, obj);
    }
    return obj;
}

JSValue JS_NewObjectClass(JSContext *ctx, int class_id)
{
    xjs_qjs_set_active(ctx);
    JSValue proto = (class_id > 0 && (uint32_t)class_id < ctx->class_protos_cap)
        ? ctx->class_protos[class_id] : xjs_class_get_proto(ctx->vm, xjs_get_global(ctx->vm, "Object"));
    return JS_NewObjectProtoClass(ctx, proto, (JSClassID)class_id);
}

JSValue JS_NewObjectProto(JSContext *ctx, JSValueConst proto)
{
    xjs_qjs_set_active(ctx);
    return xjs_new_object_proto(ctx->vm, proto);
}

JSValue JS_NewObject(JSContext *ctx)
{
    xjs_qjs_set_active(ctx);
    return xjs_new_object(ctx->vm);
}

JSValue JS_NewArray(JSContext *ctx)
{
    xjs_qjs_set_active(ctx);
    return xjs_new_array(ctx->vm);
}

JSValue JS_GetPropertyInternal(JSContext *ctx, JSValueConst obj, JSAtom prop,
                               JSValueConst receiver, JS_BOOL throw_ref_error)
{
    (void)receiver; (void)throw_ref_error;
    xjs_qjs_set_active(ctx);
    XjsVal v;
    if (ctx && ctx->rt && prop > 0 && prop < ctx->rt->atoms_len && !ctx->rt->atoms[prop].is_symbol) {
        v = xjs_obj_get(ctx->vm, obj, ctx->rt->atoms[prop].str);
    } else {
        XjsVal k = xjs_qjs_atom_to_xjs_key(ctx, prop);
        v = xjs_obj_get_val(ctx->vm, obj, k);
    }
    if (xjs_has_exception(ctx->vm)) return JS_EXCEPTION;
    xjs_qjs_own_host(ctx, v);
    return v;
}

JSValue JS_GetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop)
{
    xjs_qjs_set_active(ctx);
    XjsVal v = xjs_obj_get(ctx->vm, this_obj, prop ? prop : "");
    if (xjs_has_exception(ctx->vm)) return JS_EXCEPTION;
    xjs_qjs_own_host(ctx, v);
    return v;
}

JSValue JS_GetPropertyUint32(JSContext *ctx, JSValueConst this_obj, uint32_t idx)
{
    xjs_qjs_set_active(ctx);
    XjsVal v = xjs_obj_get_val(ctx->vm, this_obj, xjs_i32((int32_t)idx));
    if (xjs_has_exception(ctx->vm)) return JS_EXCEPTION;
    xjs_qjs_own_host(ctx, v);
    return v;
}

int JS_SetPropertyInternal(JSContext *ctx, JSValueConst this_obj, JSAtom prop,
                           JSValue val, JSValueConst receiver, int flags)
{
    (void)receiver; (void)flags;
    xjs_qjs_set_active(ctx);
    bool ok;
    if (ctx && ctx->rt && prop > 0 && prop < ctx->rt->atoms_len && !ctx->rt->atoms[prop].is_symbol) {
        ok = xjs_obj_set(ctx->vm, this_obj, ctx->rt->atoms[prop].str, val);
    } else {
        XjsVal k = xjs_qjs_atom_to_xjs_key(ctx, prop);
        ok = xjs_obj_set_val(ctx->vm, this_obj, k, val);
    }
    xjs_qjs_consume_host(ctx, val);
    return xjs_has_exception(ctx->vm) ? -1 : (ok ? 1 : 0);
}

int JS_SetPropertyStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val)
{
    xjs_qjs_set_active(ctx);
    bool ok = xjs_obj_set(ctx->vm, this_obj, prop ? prop : "", val);
    xjs_qjs_consume_host(ctx, val);
    return xjs_has_exception(ctx->vm) ? -1 : (ok ? 1 : 0);
}

int JS_SetPropertyUint32(JSContext *ctx, JSValueConst this_obj, uint32_t idx, JSValue val)
{
    xjs_qjs_set_active(ctx);
    bool ok = xjs_obj_set_val(ctx->vm, this_obj, xjs_i32((int32_t)idx), val);
    xjs_qjs_consume_host(ctx, val);
    return xjs_has_exception(ctx->vm) ? -1 : (ok ? 1 : 0);
}

int JS_HasProperty(JSContext *ctx, JSValueConst this_obj, JSAtom prop)
{
    xjs_qjs_set_active(ctx);
    return xjs_obj_has(ctx->vm, this_obj, xjs_qjs_atom_to_xjs_key(ctx, prop)) ? 1 : 0;
}

int JS_DeleteProperty(JSContext *ctx, JSValueConst obj, JSAtom prop, int flags)
{
    (void)flags;
    xjs_qjs_set_active(ctx);
    bool ok = xjs_obj_delete(ctx->vm, obj, xjs_qjs_atom_to_xjs_key(ctx, prop));
    return xjs_has_exception(ctx->vm) ? -1 : (ok ? 1 : 0);
}

int JS_SetPrototype(JSContext *ctx, JSValueConst obj, JSValueConst proto_val)
{
    xjs_qjs_set_active(ctx);
    return xjs_set_proto(ctx->vm, obj, proto_val) ? 1 : 0;
}

JSValue JS_GetPrototype(JSContext *ctx, JSValueConst val)
{
    xjs_qjs_set_active(ctx);
    return xjs_get_proto(ctx->vm, val);
}

int JS_IsExtensible(JSContext *ctx, JSValueConst obj)
{
    xjs_qjs_set_active(ctx);
    return xjs_obj_is_extensible(ctx->vm, obj) ? 1 : 0;
}

int JS_PreventExtensions(JSContext *ctx, JSValueConst obj)
{
    xjs_qjs_set_active(ctx);
    xjs_obj_prevent_extensions(ctx->vm, obj);
    return 1;
}

int JS_GetOwnPropertyNames(JSContext *ctx, JSPropertyEnum **ptab, uint32_t *plen,
                           JSValueConst obj, int flags)
{
    xjs_qjs_set_active(ctx);
    uint8_t inc_non_enum = (flags & JS_GPN_ENUM_ONLY) ? 0 : 1;
    uint8_t sym_mode = 0;
    if ((flags & JS_GPN_STRING_MASK) && (flags & JS_GPN_SYMBOL_MASK)) sym_mode = 1;
    else if (flags & JS_GPN_SYMBOL_MASK) sym_mode = 2;
    else sym_mode = 0;
    XjsVal keys = xjs_obj_own_keys(ctx->vm, obj, inc_non_enum, sym_mode);
    uint32_t n = xjs_is_array(keys) ? xjs_arr_len(ctx->vm, keys) : 0;
    JSPropertyEnum *tab = n ? (JSPropertyEnum *)js_malloc(ctx, n * sizeof(JSPropertyEnum)) : NULL;
    for (uint32_t i = 0; i < n; i++) {
        tab[i].atom = xjs_qjs_xjs_key_to_atom(ctx, xjs_arr_get(ctx->vm, keys, i));
        tab[i].is_enumerable = 1;
    }
    if (ptab) *ptab = tab;
    if (plen) *plen = n;
    return 0;
}

void JS_FreePropertyEnum(JSContext *ctx, JSPropertyEnum *tab, uint32_t len)
{
    if (!tab) return;
    for (uint32_t i = 0; i < len; i++) JS_FreeAtom(ctx, tab[i].atom);
    js_free(ctx, tab);
}

int JS_GetOwnProperty(JSContext *ctx, JSPropertyDescriptor *desc, JSValueConst obj, JSAtom prop)
{
    xjs_qjs_set_active(ctx);
    uint8_t xf = 0;
    XjsVal v = JS_UNDEFINED, g = JS_UNDEFINED, s = JS_UNDEFINED;
    if (!xjs_obj_get_desc(ctx->vm, obj, xjs_qjs_atom_to_xjs_key(ctx, prop), &xf, &v, &g, &s))
        return 0;
    if (desc) {
        int qf = 0;
        if (xf & XJS_PROP_CONFIGURABLE) qf |= JS_PROP_CONFIGURABLE;
        if (xf & XJS_PROP_WRITABLE)     qf |= JS_PROP_WRITABLE;
        if (xf & XJS_PROP_ENUMERABLE)   qf |= JS_PROP_ENUMERABLE;
        if (xf & XJS_PROP_ACCESSOR)     qf |= JS_PROP_GETSET;
        desc->flags = qf;
        desc->value = v;
        desc->getter = g;
        desc->setter = s;
    }
    return 1;
}

static uint8_t qjs_flags_to_xjs(int qf)
{
    uint8_t xf = 0;
    if (qf & JS_PROP_WRITABLE)     xf |= XJS_PROP_WRITABLE;
    if (qf & JS_PROP_ENUMERABLE)   xf |= XJS_PROP_ENUMERABLE;
    if (qf & JS_PROP_CONFIGURABLE) xf |= XJS_PROP_CONFIGURABLE;
    if ((qf & JS_PROP_GETSET) || (qf & (JS_PROP_HAS_GET | JS_PROP_HAS_SET))) xf |= XJS_PROP_ACCESSOR;
    return xf;
}

int JS_DefineProperty(JSContext *ctx, JSValueConst this_obj, JSAtom prop,
                      JSValueConst val, JSValueConst getter, JSValueConst setter, int flags)
{
    xjs_qjs_set_active(ctx);
    XjsVal k = xjs_qjs_atom_to_xjs_key(ctx, prop);
    uint8_t cur_f = 0;
    XjsVal cur_v = JS_UNDEFINED, cur_g = JS_UNDEFINED, cur_s = JS_UNDEFINED;
    bool ex = xjs_obj_get_desc(ctx->vm, this_obj, k, &cur_f, &cur_v, &cur_g, &cur_s);
    uint8_t xf = ex ? cur_f : 0;
    XjsVal fv = ex ? cur_v : JS_UNDEFINED, fg = ex ? cur_g : JS_UNDEFINED, fs = ex ? cur_s : JS_UNDEFINED;
    if (flags & (JS_PROP_HAS_GET | JS_PROP_HAS_SET)) {
        xf |= XJS_PROP_ACCESSOR;
        xf &= (uint8_t)~XJS_PROP_WRITABLE;
        if (flags & JS_PROP_HAS_GET) fg = getter;
        if (flags & JS_PROP_HAS_SET) fs = setter;
    } else if (flags & (JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE)) {
        xf &= (uint8_t)~XJS_PROP_ACCESSOR;
        if (flags & JS_PROP_HAS_VALUE) fv = val;
        if (flags & JS_PROP_HAS_WRITABLE) {
            if (flags & JS_PROP_WRITABLE) xf |= XJS_PROP_WRITABLE;
            else xf &= (uint8_t)~XJS_PROP_WRITABLE;
        }
    }
    if (flags & JS_PROP_HAS_ENUMERABLE) {
        if (flags & JS_PROP_ENUMERABLE) xf |= XJS_PROP_ENUMERABLE;
        else xf &= (uint8_t)~XJS_PROP_ENUMERABLE;
    }
    if (flags & JS_PROP_HAS_CONFIGURABLE) {
        if (flags & JS_PROP_CONFIGURABLE) xf |= XJS_PROP_CONFIGURABLE;
        else xf &= (uint8_t)~XJS_PROP_CONFIGURABLE;
    }
    return xjs_obj_define_prop(ctx->vm, this_obj, k, xf, fv, fg, fs) ? 1 : -1;
}

int JS_DefinePropertyValue(JSContext *ctx, JSValueConst this_obj, JSAtom prop, JSValue val, int flags)
{
    xjs_qjs_set_active(ctx);
    bool ok = xjs_obj_define_prop(ctx->vm, this_obj, xjs_qjs_atom_to_xjs_key(ctx, prop),
                                  qjs_flags_to_xjs(flags), val, JS_UNDEFINED, JS_UNDEFINED);
    xjs_qjs_consume_host(ctx, val);
    return ok ? 1 : -1;
}

int JS_DefinePropertyValueUint32(JSContext *ctx, JSValueConst this_obj, uint32_t idx, JSValue val, int flags)
{
    xjs_qjs_set_active(ctx);
    bool ok = xjs_is_array(this_obj)
        ? xjs_arr_set(ctx->vm, this_obj, idx, val)
        : xjs_obj_define_prop(ctx->vm, this_obj, xjs_i32((int32_t)idx),
                              qjs_flags_to_xjs(flags), val, JS_UNDEFINED, JS_UNDEFINED);
    xjs_qjs_consume_host(ctx, val);
    return ok ? 1 : -1;
}

int JS_DefinePropertyValueStr(JSContext *ctx, JSValueConst this_obj, const char *prop, JSValue val, int flags)
{
    xjs_qjs_set_active(ctx);
    bool ok = xjs_obj_define_prop(ctx->vm, this_obj, xjs_qjs_name_to_xjs_key(ctx, prop),
                                  qjs_flags_to_xjs(flags), val, JS_UNDEFINED, JS_UNDEFINED);
    xjs_qjs_consume_host(ctx, val);
    return ok ? 1 : -1;
}

int JS_DefinePropertyGetSet(JSContext *ctx, JSValueConst this_obj, JSAtom prop,
                            JSValue getter, JSValue setter, int flags)
{
    xjs_qjs_set_active(ctx);
    uint8_t xf = (qjs_flags_to_xjs(flags) | XJS_PROP_ACCESSOR) & (uint8_t)~XJS_PROP_WRITABLE;
    return xjs_obj_define_prop(ctx->vm, this_obj, xjs_qjs_atom_to_xjs_key(ctx, prop),
                               xf, JS_UNDEFINED, getter, setter) ? 1 : -1;
}

/* ─── C Function Trampolines & Property Lists ───────────────────────────── */

static XjsVal xjs_cfunc_tramp(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv)
{
    (void)vm;
    XjsQjsCFuncData *c = (XjsQjsCFuncData *)ud;
    JSContext *prev = xjs_qjs_tls_ctx;
    xjs_qjs_set_active(c->ctx);
    JSValue res = JS_UNDEFINED;
    if (c->data_fn) {
        res = c->data_fn(c->ctx, this_v, argc, (JSValueConst *)argv, c->magic, c->data);
    } else {
        switch (c->cproto) {
            case JS_CFUNC_generic:
            case JS_CFUNC_constructor:
            case JS_CFUNC_constructor_or_func:
                res = c->fn.generic(c->ctx, this_v, argc, (JSValueConst *)argv);
                break;
            case JS_CFUNC_generic_magic:
            case JS_CFUNC_constructor_magic:
            case JS_CFUNC_constructor_or_func_magic:
                res = c->fn.generic_magic(c->ctx, this_v, argc, (JSValueConst *)argv, c->magic);
                break;
            case JS_CFUNC_getter:
                res = c->fn.getter(c->ctx, this_v);
                break;
            case JS_CFUNC_setter:
                res = c->fn.setter(c->ctx, this_v, argc > 0 ? argv[0] : JS_UNDEFINED);
                break;
            case JS_CFUNC_getter_magic:
                res = c->fn.getter_magic(c->ctx, this_v, c->magic);
                break;
            case JS_CFUNC_setter_magic:
                res = c->fn.setter_magic(c->ctx, this_v, argc > 0 ? argv[0] : JS_UNDEFINED, c->magic);
                break;
            default:
                break;
        }
    }
    xjs_qjs_tls_ctx = prev;
    if (JS_IsException(res)) {
        if (!xjs_has_exception(c->ctx->vm)) xjs_throw(c->ctx->vm, xjs_new_error(c->ctx->vm, 0, "native exception"));
        return JS_UNDEFINED;
    }
    xjs_qjs_consume_host(c->ctx, res);
    return res;
}

static XjsQjsCFuncData *alloc_cfunc_rec(JSContext *ctx)
{
    XjsQjsCFuncData *c = (XjsQjsCFuncData *)calloc(1, sizeof(XjsQjsCFuncData));
    if (!c) return NULL;
    c->ctx = ctx;
    c->next = ctx->cfuncs_head;
    ctx->cfuncs_head = c;
    return c;
}

JSValue JS_NewCFunction2(JSContext *ctx, JSCFunction *func, const char *name,
                         int length, JSCFunctionEnum cproto, int magic)
{
    xjs_qjs_set_active(ctx);
    XjsQjsCFuncData *c = alloc_cfunc_rec(ctx);
    if (!c) return JS_EXCEPTION;
    c->cproto = cproto;
    c->magic = magic;
    c->length = length;
    c->fn.generic = func;
    bool is_ctor = (cproto == JS_CFUNC_constructor || cproto == JS_CFUNC_constructor_magic ||
                    cproto == JS_CFUNC_constructor_or_func || cproto == JS_CFUNC_constructor_or_func_magic);
    XjsVal fv = is_ctor
        ? xjs_new_native_ctor(ctx->vm, xjs_cfunc_tramp, c, name ? name : "")
        : xjs_new_native_function(ctx->vm, xjs_cfunc_tramp, c);
    if (name && !is_ctor) {
        xjs_obj_define_prop(ctx->vm, fv, xjs_string(ctx->vm, "name", 4), XJS_PROP_CONFIGURABLE,
                            xjs_string(ctx->vm, name, strlen(name)), JS_UNDEFINED, JS_UNDEFINED);
    }
    xjs_obj_define_prop(ctx->vm, fv, xjs_string(ctx->vm, "length", 6), XJS_PROP_CONFIGURABLE,
                        xjs_i32(length), JS_UNDEFINED, JS_UNDEFINED);
    return fv;
}

JSValue JS_NewCFunctionData(JSContext *ctx, JSCFunctionData *func,
                            int length, int magic, int data_len, JSValueConst *data)
{
    xjs_qjs_set_active(ctx);
    XjsQjsCFuncData *c = alloc_cfunc_rec(ctx);
    if (!c) return JS_EXCEPTION;
    c->data_fn = func;
    c->magic = magic;
    c->length = length;
    c->data_len = data_len;
    if (data_len > 0 && data) {
        c->data = (JSValue *)malloc((size_t)data_len * sizeof(JSValue));
        for (int i = 0; i < data_len; i++) {
            c->data[i] = data[i];
            xjs_pin(ctx->vm, data[i]);
        }
    }
    return xjs_new_native_function(ctx->vm, xjs_cfunc_tramp, c);
}

int JS_SetConstructor(JSContext *ctx, JSValueConst func_obj, JSValueConst proto)
{
    xjs_qjs_set_active(ctx);
    xjs_class_set_proto(ctx->vm, func_obj, proto);
    xjs_obj_define_prop(ctx->vm, func_obj, xjs_string(ctx->vm, "prototype", 9), 0, proto, JS_UNDEFINED, JS_UNDEFINED);
    xjs_obj_define_prop(ctx->vm, proto, xjs_string(ctx->vm, "constructor", 11),
                        XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE, func_obj, JS_UNDEFINED, JS_UNDEFINED);
    return 0;
}

int JS_SetPropertyFunctionList(JSContext *ctx, JSValueConst obj,
                               const JSCFunctionListEntry *tab, int len)
{
    xjs_qjs_set_active(ctx);
    for (int i = 0; i < len; i++) {
        const JSCFunctionListEntry *e = &tab[i];
        XjsVal key = xjs_qjs_name_to_xjs_key(ctx, e->name);
        uint8_t xf = qjs_flags_to_xjs(e->prop_flags);
        switch (e->def_type) {
            case JS_DEF_CFUNC: {
                JSValue fv = JS_NewCFunction2(ctx, e->u.func.cfunc.generic, e->name,
                                              e->u.func.length, (JSCFunctionEnum)e->u.func.cproto, e->magic);
                xjs_obj_define_prop(ctx->vm, obj, key, xf, fv, JS_UNDEFINED, JS_UNDEFINED);
                break;
            }
            case JS_DEF_CGETSET:
            case JS_DEF_CGETSET_MAGIC: {
                bool is_m = (e->def_type == JS_DEF_CGETSET_MAGIC);
                JSValue g = JS_UNDEFINED, s = JS_UNDEFINED;
                if (e->u.getset.get.generic)
                    g = JS_NewCFunction2(ctx, e->u.getset.get.generic, e->name, 0,
                                         is_m ? JS_CFUNC_getter_magic : JS_CFUNC_getter, e->magic);
                if (e->u.getset.set.generic)
                    s = JS_NewCFunction2(ctx, e->u.getset.set.generic, e->name, 1,
                                         is_m ? JS_CFUNC_setter_magic : JS_CFUNC_setter, e->magic);
                xjs_obj_define_prop(ctx->vm, obj, key, (xf | XJS_PROP_ACCESSOR) & (uint8_t)~XJS_PROP_WRITABLE,
                                    JS_UNDEFINED, g, s);
                break;
            }
            case JS_DEF_PROP_STRING:
                xjs_obj_define_prop(ctx->vm, obj, key, xf, JS_NewString(ctx, e->u.str), JS_UNDEFINED, JS_UNDEFINED);
                break;
            case JS_DEF_PROP_INT32:
                xjs_obj_define_prop(ctx->vm, obj, key, xf, JS_NewInt32(ctx, e->u.i32), JS_UNDEFINED, JS_UNDEFINED);
                break;
            case JS_DEF_PROP_INT64:
                xjs_obj_define_prop(ctx->vm, obj, key, xf, JS_NewInt64(ctx, e->u.i64), JS_UNDEFINED, JS_UNDEFINED);
                break;
            case JS_DEF_PROP_DOUBLE:
                xjs_obj_define_prop(ctx->vm, obj, key, xf, JS_NewFloat64(ctx, e->u.f64), JS_UNDEFINED, JS_UNDEFINED);
                break;
            case JS_DEF_PROP_BOOL:
                xjs_obj_define_prop(ctx->vm, obj, key, xf, JS_NewBool(ctx, e->u.i32), JS_UNDEFINED, JS_UNDEFINED);
                break;
            case JS_DEF_PROP_UNDEFINED:
                xjs_obj_define_prop(ctx->vm, obj, key, xf, JS_UNDEFINED, JS_UNDEFINED, JS_UNDEFINED);
                break;
            case JS_DEF_OBJECT: {
                JSValue sub = JS_NewObject(ctx);
                JS_SetPropertyFunctionList(ctx, sub, e->u.prop_list.tab, e->u.prop_list.len);
                xjs_obj_define_prop(ctx->vm, obj, key, xf, sub, JS_UNDEFINED, JS_UNDEFINED);
                break;
            }
            case JS_DEF_ALIAS: {
                XjsVal target = obj;
                if (e->u.alias.base == 1) {
                    /* base == 1 in QuickJS means Array.prototype[from] */
                    target = xjs_class_get_proto(ctx->vm, xjs_get_global(ctx->vm, "Array"));
                }
                XjsVal av = xjs_obj_get(ctx->vm, target, e->u.alias.name);
                xjs_obj_define_prop(ctx->vm, obj, key, xf, av, JS_UNDEFINED, JS_UNDEFINED);
                break;
            }
            default:
                break;
        }
    }
    return 0;
}

/* ─── Calls, Eval, Bytecode Serialization & JSON ────────────────────────── */

JSValue JS_Call(JSContext *ctx, JSValueConst func_obj, JSValueConst this_obj, int argc, JSValueConst *argv)
{
    JSContext *prev = xjs_qjs_tls_ctx;
    xjs_qjs_set_active(ctx);
    XjsVal out = JS_UNDEFINED;
    XjsStatus st = xjs_call(ctx->vm, func_obj, this_obj, argc, (const XjsVal *)argv, &out);
    if (st == XJS_OK) xjs_qjs_own_host(ctx, out);
    xjs_qjs_tls_ctx = prev;
    return st == XJS_OK ? out : JS_EXCEPTION;
}

JSValue JS_Invoke(JSContext *ctx, JSValueConst this_val, JSAtom atom, int argc, JSValueConst *argv)
{
    JSValue fn = JS_GetProperty(ctx, this_val, atom);
    if (JS_IsException(fn)) return JS_EXCEPTION;
    return JS_Call(ctx, fn, this_val, argc, argv);
}

JSValue JS_CallConstructor(JSContext *ctx, JSValueConst func_obj, int argc, JSValueConst *argv)
{
    JSContext *prev = xjs_qjs_tls_ctx;
    xjs_qjs_set_active(ctx);
    XjsVal out = JS_UNDEFINED;
    XjsStatus st = xjs_construct(ctx->vm, func_obj, argc, (const XjsVal *)argv, &out);
    xjs_qjs_tls_ctx = prev;
    return st == XJS_OK ? out : JS_EXCEPTION;
}

JSValue JS_CallConstructor2(JSContext *ctx, JSValueConst func_obj, JSValueConst new_target, int argc, JSValueConst *argv)
{
    JSValue res = JS_CallConstructor(ctx, func_obj, argc, argv);
    if (!JS_IsException(res) && JS_IsObject(res) && new_target != func_obj) {
        JSValue np = JS_GetPropertyStr(ctx, new_target, "prototype");
        if (JS_IsObject(np)) JS_SetPrototype(ctx, res, np);
    }
    return res;
}

XjsQjsCompiledUnit *xjs_qjs_get_unit(JSContext *ctx, JSValueConst v)
{
    if (!ctx || !ctx->vm || !xjs_is_object(v)) return NULL;
    return (XjsQjsCompiledUnit *)xjs_get_native_ptr(ctx->vm, v, ctx->unit_host_class);
}

JSValue xjs_qjs_make_unit(JSContext *ctx, XjsQjsCompiledUnit *u)
{
    return xjs_new_host_object(ctx->vm, ctx->unit_host_class, u);
}

JSValue xjs_qjs_eval_source_internal(JSContext *ctx, const char *input, size_t len,
                                     const char *filename, int eval_flags, uint32_t line_no, uint32_t col_no)
{
    JSContext *prev = xjs_qjs_tls_ctx;
    xjs_qjs_set_active(ctx);
    char *old_fn = ctx->cur_filename;
    int old_line = ctx->cur_line, old_col = ctx->cur_col, old_muted = ctx->cur_muted;
    ctx->cur_filename = filename ? strdup(filename) : NULL;
    ctx->cur_line = (int)line_no;
    ctx->cur_col = (int)col_no;
    ctx->cur_muted = (eval_flags & (1 << 10)) ? 1 : 0; /* ASTER_QJS_EVAL_MUTED */

    JSValue result = JS_UNDEFINED;
    if (eval_flags & JS_EVAL_FLAG_COMPILE_ONLY) {
        XjsVal fn = JS_UNDEFINED;
        XjsStatus st = xjs_compile_script(ctx->vm, input ? input : "", len, &fn);
        if (st != XJS_OK) {
            result = JS_ThrowSyntaxError(ctx, "%s", xjs_last_error_msg(ctx->vm));
        } else {
            XjsQjsCompiledUnit *u = (XjsQjsCompiledUnit *)calloc(1, sizeof(XjsQjsCompiledUnit));
            u->src = (char *)malloc(len + 1);
            if (len && input) memcpy(u->src, input, len);
            u->src[len] = '\0';
            u->len = len;
            u->owns_src = true;
            u->filename = filename ? strdup(filename) : strdup("<eval>");
            u->is_module = ((eval_flags & JS_EVAL_TYPE_MASK) == JS_EVAL_TYPE_MODULE);
            u->muted = ctx->cur_muted != 0;
            u->compiled_ok = true;
            u->fn_val = fn;
            u->namespace_obj = JS_UNDEFINED;
            u->import_meta = JS_UNDEFINED;
            u->json_val = JS_UNDEFINED;
            result = xjs_qjs_make_unit(ctx, u);
        }
    } else {
        XjsVal out = JS_UNDEFINED;
        XjsStatus st = xjs_eval(ctx->vm, input ? input : "", len, &out);
        if (st == XJS_ERR_SYNTAX) {
            result = JS_ThrowSyntaxError(ctx, "%s", xjs_last_error_msg(ctx->vm));
        } else if (st != XJS_OK) {
            free(ctx->err_filename);
            ctx->err_filename = ctx->cur_filename ? strdup(ctx->cur_filename) : NULL;
            ctx->err_line = ctx->cur_line;
            ctx->err_col = ctx->cur_col;
            ctx->err_muted = ctx->cur_muted;
            ctx->err_captured = 1;
            result = JS_EXCEPTION;
        } else {
            result = out;
        }
    }

    free(ctx->cur_filename);
    ctx->cur_filename = old_fn;
    ctx->cur_line = old_line;
    ctx->cur_col = old_col;
    ctx->cur_muted = old_muted;
    if (!JS_IsException(result) && !(eval_flags & JS_EVAL_FLAG_COMPILE_ONLY)) xjs_qjs_own_host(ctx, result);
    xjs_qjs_tls_ctx = prev;
    return result;
}

JSValue JS_Eval(JSContext *ctx, const char *input, size_t input_len, const char *filename, int eval_flags)
{
    return xjs_qjs_eval_source_internal(ctx, input, input_len, filename, eval_flags, 1, 1);
}

JSValue JS_EvalFunction(JSContext *ctx, JSValue fun_obj)
{
    xjs_qjs_set_active(ctx);
    XjsQjsCompiledUnit *u = xjs_qjs_get_unit(ctx, fun_obj);
    if (u) {
        if (u->is_json_module) {
            u->evaluated = true;
            return JS_UNDEFINED;
        }
        JSValue r = xjs_qjs_eval_source_internal(ctx, u->src, u->len, u->filename,
                                                 u->muted ? (1 << 10) : 0, 1, 1);
        u->evaluated = true;
        return r;
    }
    if (JS_IsFunction(ctx, fun_obj)) return JS_Call(ctx, fun_obj, JS_UNDEFINED, 0, NULL);
    return fun_obj;
}

/* Builtin blob format: "XJSB" (4) + u32 name_len + u32 src_len + name + src
   Arbitrary value format: "XJSU" (undefined) or "XJSJ" + JSON UTF-8 bytes */
uint8_t *JS_WriteObject(JSContext *ctx, size_t *psize, JSValueConst obj, int flags)
{
    (void)flags;
    xjs_qjs_set_active(ctx);
    XjsQjsCompiledUnit *u = xjs_qjs_get_unit(ctx, obj);
    if (u) {
        uint32_t nl = u->filename ? (uint32_t)strlen(u->filename) : 0;
        uint32_t sl = (uint32_t)u->len;
        size_t total = 12u + nl + sl;
        uint8_t *buf = (uint8_t *)js_malloc(ctx, total);
        if (!buf) return NULL;
        memcpy(buf, "XJSB", 4);
        memcpy(buf + 4, &nl, 4);
        memcpy(buf + 8, &sl, 4);
        if (nl) memcpy(buf + 12, u->filename, nl);
        if (sl) memcpy(buf + 12 + nl, u->src, sl);
        if (psize) *psize = total;
        return buf;
    }
    if (JS_IsUndefined(obj)) {
        uint8_t *buf = (uint8_t *)js_malloc(ctx, 4);
        if (!buf) return NULL;
        memcpy(buf, "XJSU", 4);
        if (psize) *psize = 4;
        return buf;
    }
    XjsVal js = xjs_json_stringify_val(ctx->vm, obj);
    if (xjs_is_undefined(js)) {
        uint8_t *buf = (uint8_t *)js_malloc(ctx, 4);
        if (!buf) return NULL;
        memcpy(buf, "XJSU", 4);
        if (psize) *psize = 4;
        return buf;
    }
    size_t l = 0;
    const char *s = xjs_as_cstr(ctx->vm, js, &l);
    uint8_t *buf = (uint8_t *)js_malloc(ctx, 4u + l);
    if (!buf) return NULL;
    memcpy(buf, "XJSJ", 4);
    if (s && l) memcpy(buf + 4, s, l);
    if (psize) *psize = 4u + l;
    return buf;
}

JSValue JS_ReadObject(JSContext *ctx, const uint8_t *buf, size_t buf_len, int flags)
{
    xjs_qjs_set_active(ctx);
    if (!buf || buf_len < 4) return JS_ThrowSyntaxError(ctx, "invalid bytecode object");
    if (memcmp(buf, "XJSU", 4) == 0) return JS_UNDEFINED;
    if (memcmp(buf, "XJSJ", 4) == 0) {
        return JS_ParseJSON(ctx, (const char *)(buf + 4), buf_len - 4, "<storage>");
    }
    if (buf_len >= 12 && memcmp(buf, "XJSB", 4) == 0) {
        uint32_t nl = 0, sl = 0;
        memcpy(&nl, buf + 4, 4);
        memcpy(&sl, buf + 8, 4);
        if (12u + (size_t)nl + (size_t)sl > buf_len) return JS_ThrowSyntaxError(ctx, "truncated XJSB");
        XjsQjsCompiledUnit *u = (XjsQjsCompiledUnit *)calloc(1, sizeof(XjsQjsCompiledUnit));
        u->filename = (char *)malloc(nl + 1);
        if (nl) memcpy(u->filename, buf + 12, nl);
        u->filename[nl] = '\0';
        u->len = sl;
        if (flags & JS_READ_OBJ_ROM_DATA) {
            u->src = (char *)(buf + 12 + nl);
            u->owns_src = false;
        } else {
            u->src = (char *)malloc(sl + 1);
            if (sl) memcpy(u->src, buf + 12 + nl, sl);
            u->src[sl] = '\0';
            u->owns_src = true;
        }
        u->namespace_obj = JS_UNDEFINED;
        u->import_meta = JS_UNDEFINED;
        u->json_val = JS_UNDEFINED;
        return xjs_qjs_make_unit(ctx, u);
    }
    return JS_ThrowSyntaxError(ctx, "unsupported serialized object format");
}

JSValue JS_ParseJSON(JSContext *ctx, const char *buf, size_t buf_len, const char *filename)
{
    (void)filename;
    xjs_qjs_set_active(ctx);
    XjsVal sv = xjs_string(ctx->vm, buf ? buf : "", buf_len);
    XjsVal res = xjs_json_parse_val(ctx->vm, sv);
    return xjs_has_exception(ctx->vm) ? JS_EXCEPTION : res;
}

JSValue JS_JSONStringify(JSContext *ctx, JSValueConst obj, JSValueConst replacer, JSValueConst space0)
{
    (void)replacer; (void)space0;
    xjs_qjs_set_active(ctx);
    XjsVal res = xjs_json_stringify_val(ctx->vm, obj);
    return xjs_has_exception(ctx->vm) ? JS_EXCEPTION : res;
}

/* ─── ArrayBuffers & TypedArrays ────────────────────────────────────────── */

static uint8_t qjs_ta_to_xjs_kind(JSTypedArrayEnum t)
{
    switch (t) {
        case JS_TYPED_ARRAY_UINT8:      return 0;
        case JS_TYPED_ARRAY_INT32:      return 1;
        case JS_TYPED_ARRAY_FLOAT32:    return 2;
        case JS_TYPED_ARRAY_FLOAT64:    return 3;
        case JS_TYPED_ARRAY_UINT32:     return 4;
        case JS_TYPED_ARRAY_INT8:       return 5;
        case JS_TYPED_ARRAY_UINT8C:     return 6;
        case JS_TYPED_ARRAY_INT16:      return 7;
        case JS_TYPED_ARRAY_UINT16:     return 8;
        case JS_TYPED_ARRAY_BIG_INT64:  return 9;
        case JS_TYPED_ARRAY_BIG_UINT64: return 10;
        default:                        return 0;
    }
}

static int xjs_kind_to_qjs_ta(uint8_t k)
{
    switch (k) {
        case 0:  return JS_TYPED_ARRAY_UINT8;
        case 1:  return JS_TYPED_ARRAY_INT32;
        case 2:  return JS_TYPED_ARRAY_FLOAT32;
        case 3:  return JS_TYPED_ARRAY_FLOAT64;
        case 4:  return JS_TYPED_ARRAY_UINT32;
        case 5:  return JS_TYPED_ARRAY_INT8;
        case 6:  return JS_TYPED_ARRAY_UINT8C;
        case 7:  return JS_TYPED_ARRAY_INT16;
        case 8:  return JS_TYPED_ARRAY_UINT16;
        case 9:  return JS_TYPED_ARRAY_BIG_INT64;
        case 10: return JS_TYPED_ARRAY_BIG_UINT64;
        default: return -1;
    }
}

static size_t xjs_kind_bpe(uint8_t k)
{
    if (k == 7 || k == 8) return 2;
    if (k == 1 || k == 2 || k == 4) return 4;
    if (k == 3 || k == 9 || k == 10) return 8;
    return 1;
}

JSValue JS_NewArrayBufferCopy(JSContext *ctx, const uint8_t *buf, size_t len)
{
    xjs_qjs_set_active(ctx);
    XjsVal ab = xjs_new_typed_array(ctx->vm, 12 /* TYPED_ARRAYBUF */, (uint32_t)len);
    uint8_t *dst = xjs_typed_data(ctx->vm, ab, NULL);
    if (dst && buf && len) memcpy(dst, buf, len);
    return ab;
}

JSValue JS_NewArrayBuffer(JSContext *ctx, uint8_t *buf, size_t len,
                          JSFreeArrayBufferDataFunc *free_func, void *opaque, JS_BOOL is_shared)
{
    (void)is_shared;
    JSValue ab = JS_NewArrayBufferCopy(ctx, buf, len);
    if (free_func) free_func(ctx->rt, opaque, buf);
    return ab;
}

void JS_DetachArrayBuffer(JSContext *ctx, JSValueConst obj) { (void)ctx; (void)obj; }

JS_BOOL JS_IsArrayBuffer(JSValueConst obj)
{
    JSContext *ctx = xjs_qjs_tls_ctx;
    return (ctx && ctx->vm && xjs_is_typed_array(obj) && xjs_typed_kind(ctx->vm, obj) == 12) ? 1 : 0;
}

uint8_t *JS_GetArrayBuffer(JSContext *ctx, size_t *psize, JSValueConst obj)
{
    xjs_qjs_set_active(ctx);
    if (!xjs_is_typed_array(obj) || xjs_typed_kind(ctx->vm, obj) != 12) {
        if (psize) *psize = 0;
        return NULL;
    }
    return xjs_typed_data(ctx->vm, obj, psize);
}

JSValue JS_NewTypedArray(JSContext *ctx, int argc, JSValueConst *argv, JSTypedArrayEnum array_type)
{
    xjs_qjs_set_active(ctx);
    static const char *names[12] = {
        "Uint8ClampedArray", "Int8Array", "Uint8Array", "Int16Array", "Uint16Array",
        "Int32Array", "Uint32Array", "BigInt64Array", "BigUint64Array",
        "Float32Array", "Float32Array", "Float64Array"
    };
    int idx = (int)array_type;
    if (idx < 0 || idx >= 12) idx = 2;
    XjsVal ctor = xjs_get_global(ctx->vm, names[idx]);
    XjsVal out = JS_UNDEFINED;
    if (xjs_construct(ctx->vm, ctor, argc, (const XjsVal *)argv, &out) != XJS_OK)
        return xjs_new_typed_array(ctx->vm, qjs_ta_to_xjs_kind(array_type), 0);
    return out;
}

JSValue JS_GetTypedArrayBuffer(JSContext *ctx, JSValueConst obj, size_t *pbyte_offset,
                               size_t *pbyte_length, size_t *pbytes_per_element)
{
    xjs_qjs_set_active(ctx);
    uint8_t kind = 0; uint32_t len = 0, blen = 0, boff = 0; XjsVal backing = JS_UNDEFINED;
    if (!xjs_typed_info(ctx->vm, obj, &kind, &len, &blen, &boff, &backing) || kind == 12) {
        return JS_ThrowTypeError(ctx, "not a TypedArray");
    }
    if (pbyte_offset) *pbyte_offset = boff;
    if (pbyte_length) *pbyte_length = blen;
    if (pbytes_per_element) *pbytes_per_element = xjs_kind_bpe(kind);
    if (xjs_typed_kind(ctx->vm, backing) != 12) {
        return xjs_new_typed_view(ctx->vm, 12 /* TYPED_ARRAYBUF */, backing, 0, blen);
    }
    return backing;
}

int JS_GetTypedArrayType(JSValueConst obj)
{
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->vm || !xjs_is_typed_array(obj)) return -1;
    return xjs_kind_to_qjs_ta((uint8_t)xjs_typed_kind(ctx->vm, obj));
}

/* ─── Promises, Jobs & Modules ──────────────────────────────────────────── */

static XjsVal qjs_prom_resolver_fn(XjsVm *vm, void *ud, XjsVal this_v, int argc, const XjsVal *argv)
{
    int is_rej = (int)(intptr_t)ud;
    XjsVal v = argc > 0 ? argv[0] : JS_UNDEFINED;
    if (is_rej) xjs_promise_reject(vm, this_v, v);
    else xjs_promise_resolve(vm, this_v, v);
    return JS_UNDEFINED;
}

JSValue JS_NewPromiseCapability(JSContext *ctx, JSValue *resolving_funcs)
{
    xjs_qjs_set_active(ctx);
    XjsVal p = xjs_new_promise(ctx->vm);
    if (resolving_funcs) {
        for (int i = 0; i < 2; i++) {
            XjsVal raw = xjs_new_native_function(ctx->vm, qjs_prom_resolver_fn, (void *)(intptr_t)i);
            XjsVal bf = xjs_new_object(ctx->vm);
            xjs_obj_set_special(ctx->vm, bf, XJS_OBJ_BOUND_FN, raw, p, xjs_new_array(ctx->vm), 0.0);
            resolving_funcs[i] = bf;
        }
    }
    return p;
}

JSPromiseStateEnum JS_PromiseState(JSContext *ctx, JSValue promise)
{
    int st = (ctx && ctx->vm) ? xjs_promise_state(ctx->vm, promise) : 0;
    if (st == 1) return JS_PROMISE_FULFILLED;
    if (st == 2) return JS_PROMISE_REJECTED;
    return JS_PROMISE_PENDING;
}

JSValue JS_PromiseResult(JSContext *ctx, JSValue promise)
{
    return (ctx && ctx->vm) ? xjs_promise_result(ctx->vm, promise) : JS_UNDEFINED;
}

void JS_SetHostPromiseRejectionTracker(JSRuntime *rt, JSHostPromiseRejectionTracker *cb, void *opaque)
{
    if (rt) { rt->rej_tracker = cb; rt->rej_opaque = opaque; }
}

static int xjs_qjs_interrupt_tramp(void *opaque)
{
    JSRuntime *rt = (JSRuntime *)opaque;
    if (!rt || !rt->interrupt_fn) return 0;
    return rt->interrupt_fn(rt, rt->interrupt_opaque);
}

void JS_SetInterruptHandler(JSRuntime *rt, JSInterruptHandler *cb, void *opaque)
{
    if (!rt) return;
    rt->interrupt_fn = cb;
    rt->interrupt_opaque = opaque;
    if (rt->primary_ctx && rt->primary_ctx->vm) {
        xjs_set_interrupt_handler(rt->primary_ctx->vm,
            cb ? xjs_qjs_interrupt_tramp : NULL, rt);
    }
}

void JS_SetModuleLoaderFunc(JSRuntime *rt, JSModuleNormalizeFunc *module_normalize,
                            JSModuleLoaderFunc *module_loader, void *opaque)
{
    if (rt) { rt->mod_norm = module_normalize; rt->mod_loader = module_loader; rt->mod_loader2 = NULL; rt->mod_opaque = opaque; }
}

void JS_SetModuleLoaderFunc2(JSRuntime *rt, JSModuleNormalizeFunc *module_normalize,
                             JSModuleLoaderFunc2 *module_loader,
                             JSModuleCheckSupportedImportAttributes *module_check_attrs, void *opaque)
{
    if (rt) { rt->mod_norm = module_normalize; rt->mod_loader2 = module_loader; rt->mod_check_attrs = module_check_attrs; rt->mod_opaque = opaque; }
}

static XjsQjsCompiledUnit *xjs_mod_to_unit(JSContext *ctx, JSModuleDef *m)
{
    if (!m) return NULL;
    uintptr_t raw = (uintptr_t)m;
    if ((raw & 0xFFFF000000000000ULL) == 0xFFFA000000000000ULL)
        return xjs_qjs_get_unit(ctx, (JSValue)raw);
    return (XjsQjsCompiledUnit *)m;
}

JSValue JS_GetImportMeta(JSContext *ctx, JSModuleDef *m)
{
    xjs_qjs_set_active(ctx);
    XjsQjsCompiledUnit *u = xjs_mod_to_unit(ctx, m);
    if (u) {
        if (JS_IsUndefined(u->import_meta)) {
            u->import_meta = JS_NewObjectProto(ctx, JS_NULL);
            if (u->filename) JS_SetPropertyStr(ctx, u->import_meta, "url", JS_NewString(ctx, u->filename));
        }
        return u->import_meta;
    }
    return JS_NewObjectProto(ctx, JS_NULL);
}

JSAtom JS_GetModuleName(JSContext *ctx, JSModuleDef *m)
{
    XjsQjsCompiledUnit *u = xjs_mod_to_unit(ctx, m);
    return JS_NewAtom(ctx, (u && u->filename) ? u->filename : "");
}

JSValue JS_GetModuleNamespace(JSContext *ctx, JSModuleDef *m)
{
    xjs_qjs_set_active(ctx);
    XjsQjsCompiledUnit *u = xjs_mod_to_unit(ctx, m);
    if (u) {
        if (JS_IsUndefined(u->namespace_obj)) {
            u->namespace_obj = JS_NewObjectProto(ctx, JS_NULL);
            if (u->is_json_module) JS_SetPropertyStr(ctx, u->namespace_obj, "default", u->json_val);
        }
        return u->namespace_obj;
    }
    return JS_NewObjectProto(ctx, JS_NULL);
}

int JS_ResolveModule(JSContext *ctx, JSValueConst obj) { (void)ctx; (void)obj; return 0; }

int JS_EnqueueJob(JSContext *ctx, JSJobFunc *job_func, int argc, JSValueConst *argv)
{
    if (!ctx || !ctx->rt || !job_func) return -1;
    XjsQjsJob *j = (XjsQjsJob *)calloc(1, sizeof(XjsQjsJob));
    if (!j) return -1;
    j->ctx = ctx;
    j->fn = job_func;
    j->argc = argc;
    if (argc > 0 && argv) {
        j->argv = (JSValue *)malloc((size_t)argc * sizeof(JSValue));
        for (int i = 0; i < argc; i++) {
            j->argv[i] = argv[i];
            xjs_pin(ctx->vm, argv[i]);
        }
    }
    if (ctx->rt->jobs_tail) ctx->rt->jobs_tail->next = j;
    else ctx->rt->jobs_head = j;
    ctx->rt->jobs_tail = j;
    return 0;
}

JS_BOOL JS_IsJobPending(JSRuntime *rt)
{
    if (!rt) return 0;
    if (rt->jobs_head) return 1;
    if (rt->primary_ctx && rt->primary_ctx->vm && xjs_has_pending_jobs(rt->primary_ctx->vm)) return 1;
    return 0;
}

int JS_ExecutePendingJob(JSRuntime *rt, JSContext **pctx)
{
    if (!rt) return 0;
    if (rt->jobs_head) {
        XjsQjsJob *j = rt->jobs_head;
        rt->jobs_head = j->next;
        if (!rt->jobs_head) rt->jobs_tail = NULL;
        JSContext *ctx = j->ctx;
        if (pctx) *pctx = ctx;
        JSContext *prev = xjs_qjs_tls_ctx;
        xjs_qjs_set_active(ctx);
        JSValue r = j->fn(ctx, j->argc, (JSValueConst *)j->argv);
        xjs_qjs_tls_ctx = prev;
        for (int i = 0; i < j->argc; i++) xjs_unpin(ctx->vm, j->argv[i]);
        free(j->argv);
        free(j);
        return JS_IsException(r) ? -1 : 1;
    }
    if (rt->primary_ctx && rt->primary_ctx->vm && xjs_has_pending_jobs(rt->primary_ctx->vm)) {
        if (pctx) *pctx = rt->primary_ctx;
        JSContext *prev = xjs_qjs_tls_ctx;
        xjs_qjs_set_active(rt->primary_ctx);
        int rc = xjs_step_microtask(rt->primary_ctx->vm);
        xjs_qjs_tls_ctx = prev;
        return rc;
    }
    if (pctx) *pctx = NULL;
    return 0;
}
