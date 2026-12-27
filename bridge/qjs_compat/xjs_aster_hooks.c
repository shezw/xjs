/*
 * XJS Engine — Aster-Specific QuickJS Extension Hooks (`xjs_aster_hooks.c`)
 * projects/xjs/bridge/qjs_compat/xjs_aster_hooks.c
 *
 * Implements all `aster_qjs_*` symbols declared in Aster's `qjs_modules.h`
 * and `qjs_encoding.h` on top of XJS.
 */
#include "xjs_qjs_internal.h"
#include "qjs_modules.h"
#include "qjs_encoding.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ─── Script Evaluation, Content Functions, Error Sites ─────────────────── */

JSValue aster_qjs_eval_at(JSContext *ctx, const char *input, size_t len,
                          const char *filename, int eval_flags, uint32_t line, uint32_t col)
{
    return xjs_qjs_eval_source_internal(ctx, input, len, filename, eval_flags, line, col);
}

JSValue aster_qjs_content_function(JSContext *ctx, int argc, JSValueConst *argv, const char *filename)
{
    (void)filename;
    xjs_qjs_set_active(ctx);
    XjsVal fn_ctor = xjs_get_global(ctx->vm, "Function");
    XjsVal out = JS_UNDEFINED;
    if (xjs_construct(ctx->vm, fn_ctor, argc, (const XjsVal *)argv, &out) != XJS_OK)
        return JS_EXCEPTION;
    return out;
}

int aster_qjs_running_script_muted(JSContext *ctx)
{
    return ctx ? ctx->cur_muted : 0;
}

AsterQJSErrorSite aster_qjs_take_error_site(JSContext *ctx)
{
    AsterQJSErrorSite s;
    memset(&s, 0, sizeof(s));
    if (!ctx || !ctx->err_captured) return s;
    s.filename = ctx->err_filename ? JS_NewAtom(ctx, ctx->err_filename) : JS_ATOM_NULL;
    s.line = ctx->err_line;
    s.column = ctx->err_col;
    s.muted = ctx->err_muted;
    s.captured = 1;
    ctx->err_captured = 0;
    return s;
}

AsterQJSErrorSite aster_qjs_current_site(JSContext *ctx)
{
    AsterQJSErrorSite s;
    memset(&s, 0, sizeof(s));
    if (!ctx || !ctx->cur_filename) return s;
    s.filename = JS_NewAtom(ctx, ctx->cur_filename);
    s.line = ctx->cur_line;
    s.column = ctx->cur_col;
    s.muted = ctx->cur_muted;
    s.captured = 1;
    return s;
}

JSValue aster_qjs_error_text(JSContext *ctx, JSValueConst err)
{
    xjs_qjs_set_active(ctx);
    if (JS_IsObject(err)) {
        XjsVal nv = xjs_obj_get(ctx->vm, err, "name");
        XjsVal mv = xjs_obj_get(ctx->vm, err, "message");
        if (xjs_is_string(nv) || xjs_is_string(mv)) {
            size_t nl = 0, ml = 0;
            const char *ns = xjs_is_string(nv) ? xjs_as_cstr(ctx->vm, nv, &nl) : "Error";
            if (!xjs_is_string(nv)) nl = 5;
            const char *ms = xjs_is_string(mv) ? xjs_as_cstr(ctx->vm, mv, &ml) : "";
            char buf[512];
            int n = ml > 0
                ? snprintf(buf, sizeof(buf), "%.*s: %.*s", (int)(nl < 100 ? nl : 100), ns, (int)(ml < 380 ? ml : 380), ms)
                : snprintf(buf, sizeof(buf), "%.*s", (int)(nl < 100 ? nl : 100), ns);
            return xjs_string(ctx->vm, buf, (size_t)n);
        }
    }
    return JS_ToString(ctx, err);
}

JSValue aster_qjs_error_stack(JSContext *ctx, JSValueConst err)
{
    xjs_qjs_set_active(ctx);
    if (JS_IsObject(err)) {
        XjsVal sv = xjs_obj_get(ctx->vm, err, "stack");
        if (xjs_is_string(sv)) return sv;
    }
    return JS_UNDEFINED;
}

void aster_qjs_consume_module_rejection(JSContext *ctx, JSValueConst val)
{
    (void)ctx; (void)val;
}

int aster_qjs_promise_handled(JSValueConst val)
{
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->vm) return 0;
    return xjs_promise_is_handled(ctx->vm, val) ? 1 : 0;
}

int aster_qjs_exchange_reported(JSValueConst val, int new_val)
{
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->rt) return 0;
    for (XjsQjsReportedNode *n = ctx->rt->reported_list; n; n = n->next) {
        if (n->promise == val) {
            int old = n->reported;
            n->reported = new_val;
            return old;
        }
    }
    XjsQjsReportedNode *nn = (XjsQjsReportedNode *)calloc(1, sizeof(XjsQjsReportedNode));
    if (nn) {
        nn->promise = val;
        nn->reported = new_val;
        nn->next = ctx->rt->reported_list;
        ctx->rt->reported_list = nn;
    }
    return 0;
}

/* ─── Strings, UTF-16, Latin-1, Encoding ────────────────────────────────── */

AsterQJSStringView aster_qjs_string_view(JSValueConst val)
{
    AsterQJSStringView v;
    memset(&v, 0, sizeof(v));
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->vm || !xjs_is_string(val)) return v;
    size_t l = 0;
    const char *s = xjs_as_cstr(ctx->vm, val, &l);
    v.bytes = (const uint8_t *)s;
    v.length = l;
    v.wide = NULL;
    return v;
}

JSValue aster_qjs_from_utf16(JSContext *ctx, const uint16_t *u16, size_t length)
{
    xjs_qjs_set_active(ctx);
    if (!u16 || length == 0) return xjs_string(ctx->vm, "", 0);
    size_t cap = length * 3 + 4, pos = 0;
    char *out = (char *)malloc(cap);
    if (!out) return JS_ThrowOutOfMemory(ctx);
    for (size_t i = 0; i < length; i++) {
        uint32_t cp = u16[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < length && u16[i + 1] >= 0xDC00 && u16[i + 1] <= 0xDFFF) {
            cp = 0x10000u + (((cp - 0xD800u) << 10) | (u16[i + 1] - 0xDC00u));
            i++;
        }
        if (cp < 0x80) out[pos++] = (char)cp;
        else if (cp < 0x800) {
            out[pos++] = (char)(0xC0 | (cp >> 6));
            out[pos++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out[pos++] = (char)(0xE0 | (cp >> 12));
            out[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (cp & 0x3F));
        } else {
            out[pos++] = (char)(0xF0 | (cp >> 18));
            out[pos++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    JSValue res = xjs_string(ctx->vm, out, pos);
    free(out);
    return res;
}

JSValue aster_qjs_new_latin1(JSContext *ctx, size_t length, uint8_t **bytes)
{
    xjs_qjs_set_active(ctx);
    /* Allocate a zeroed XJS string of length bytes and return mutable pointer to its backing storage */
    char *tmp = (char *)calloc(length + 1, 1);
    JSValue sv = xjs_string(ctx->vm, tmp ? tmp : "", length);
    free(tmp);
    size_t out_l = 0;
    const char *p = xjs_as_cstr(ctx->vm, sv, &out_l);
    if (bytes) *bytes = (uint8_t *)(uintptr_t)p;
    return sv;
}

int aster_qjs_encoding_bytes(JSValueConst input, int uint8_only, uint8_t **bytes, size_t *length)
{
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->vm || !xjs_is_typed_array(input)) return 0;
    uint8_t kind = 0; uint32_t elen = 0, blen = 0;
    uint8_t *p = xjs_typed_info(ctx->vm, input, &kind, &elen, &blen, NULL, NULL);
    if (!p) return 0;
    if (uint8_only && kind != 0 /* TYPED_UINT8 */) return 0;
    if (bytes) *bytes = p;
    if (length) *length = blen;
    return 1;
}

int aster_qjs_buffer_source(JSValueConst input, const uint8_t **bytes, size_t *length)
{
    uint8_t *p = NULL;
    if (!aster_qjs_encoding_bytes(input, 0, &p, length)) return 0;
    if (bytes) *bytes = p;
    return 1;
}

AsterQJSViewKind aster_qjs_fixed_view(JSValueConst val, uint8_t **bytes, size_t *length)
{
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->vm || !xjs_is_typed_array(val)) return ASTER_QJS_INVALID_VIEW;
    uint8_t kind = 0; uint32_t elen = 0, blen = 0;
    uint8_t *p = xjs_typed_info(ctx->vm, val, &kind, &elen, &blen, NULL, NULL);
    if (!p || kind == 12 /* ArrayBuffer, not a view */) return ASTER_QJS_INVALID_VIEW;
    if (bytes) *bytes = p;
    if (length) *length = blen;
    if (kind == 0 || kind == 1 || kind == 4 || kind == 5 || kind == 6 || kind == 7 || kind == 8 || kind == 9 || kind == 10)
        return ASTER_QJS_INTEGER_VIEW;
    return ASTER_QJS_OTHER_VIEW;
}

JSValue aster_qjs_own_string_name(JSContext *ctx, JSValueConst obj)
{
    xjs_qjs_set_active(ctx);
    if (!JS_IsObject(obj)) return JS_UNDEFINED;
    uint8_t flags = 0; XjsVal v = JS_UNDEFINED;
    if (xjs_obj_get_desc(ctx->vm, obj, xjs_string(ctx->vm, "name", 4), &flags, &v, NULL, NULL) &&
        !(flags & XJS_PROP_ACCESSOR) && xjs_is_string(v)) {
        return v;
    }
    return JS_UNDEFINED;
}

JSValue aster_qjs_decode(JSContext *ctx, AsterTextDecoder *dec, const uint8_t *data, size_t len, int stream)
{
    (void)stream;
    xjs_qjs_set_active(ctx);
    if (!data || len == 0) return xjs_string(ctx->vm, "", 0);
    if (!dec || dec->encoding == ASTER_UTF8) {
        size_t off = 0;
        if (!dec || (!dec->ignore_bom && !dec->state.bom_seen)) {
            if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) off = 3;
            if (dec) dec->state.bom_seen = 1;
        }
        return xjs_string(ctx->vm, (const char *)(data + off), len - off);
    }
    /* UTF-16LE / UTF-16BE */
    size_t ulen = len / 2;
    uint16_t *tmp = (uint16_t *)malloc((ulen + 1) * sizeof(uint16_t));
    if (!tmp) return JS_ThrowOutOfMemory(ctx);
    bool be = (dec->encoding == ASTER_UTF16BE);
    for (size_t i = 0; i < ulen; i++) {
        tmp[i] = be ? (uint16_t)((data[2*i] << 8) | data[2*i + 1])
                    : (uint16_t)(data[2*i] | (data[2*i + 1] << 8));
    }
    size_t off = 0;
    if (!dec->ignore_bom && !dec->state.bom_seen && ulen > 0 && tmp[0] == 0xFEFF) {
        off = 1; dec->state.bom_seen = 1;
    }
    JSValue r = aster_qjs_from_utf16(ctx, tmp + off, ulen - off);
    free(tmp);
    return r;
}

size_t aster_qjs_encode(AsterQJSStringView v, uint8_t *out, size_t capacity, size_t *read)
{
    if (!v.bytes || v.length == 0 || capacity == 0) {
        if (read) *read = 0;
        return 0;
    }
    size_t n = v.length < capacity ? v.length : capacity;
    if (out) memcpy(out, v.bytes, n);
    if (read) *read = n;
    return n;
}

/* ─── Property / Constructor / Exotic / RegExp Helpers ──────────────────── */

void aster_qjs_set_index_only_exotic(JSRuntime *rt, JSClassID cid)
{
    XjsQjsClassSlot *slot = xjs_qjs_get_class_slot(rt, cid);
    if (slot) slot->index_only_exotic = true;
}

int aster_qjs_readonly_property(JSContext *ctx, int flags, JSAtom prop)
{
    (void)prop;
    if (flags & JS_PROP_THROW) {
        JS_ThrowTypeError(ctx, "property is read-only");
        return -1;
    }
    return 0;
}

int aster_qjs_atom_array_index(JSContext *ctx, JSAtom atom, uint32_t *out_idx)
{
    if (!ctx || !ctx->rt || atom == 0 || atom >= ctx->rt->atoms_len) return 0;
    XjsQjsAtomEntry *e = &ctx->rt->atoms[atom];
    if (e->is_symbol || !e->str || e->len == 0 || e->len > 10) return 0;
    if (e->len > 1 && e->str[0] == '0') return 0;
    uint64_t acc = 0;
    for (size_t i = 0; i < e->len; i++) {
        if (e->str[i] < '0' || e->str[i] > '9') return 0;
        acc = acc * 10u + (uint64_t)(e->str[i] - '0');
        if (acc >= 0xFFFFFFFFu) return 0;
    }
    if (out_idx) *out_idx = (uint32_t)acc;
    return 1;
}

JSValue aster_qjs_object_from_constructor(JSContext *ctx, JSValueConst new_target, JSClassID class_id)
{
    xjs_qjs_set_active(ctx);
    JSValue proto = JS_UNDEFINED;
    if (JS_IsObject(new_target) || JS_IsFunction(ctx, new_target)) {
        proto = JS_GetPropertyStr(ctx, new_target, "prototype");
    }
    if (!JS_IsObject(proto)) {
        proto = (class_id < ctx->class_protos_cap) ? ctx->class_protos[class_id]
                                                   : xjs_class_get_proto(ctx->vm, xjs_get_global(ctx->vm, "Object"));
    }
    return JS_NewObjectProtoClass(ctx, proto, class_id);
}

int aster_qjs_enable_regexp_captures(JSContext *ctx) { (void)ctx; return 0; }

int lre_check_stack_overflow(void *opaque, size_t alloca_size)
{
    (void)opaque; (void)alloca_size;
    return 0;
}

/* ─── Structured Clone & IndexedDB Key Helpers ──────────────────────────── */

JSValue aster_qjs_structured_clone(JSContext *ctx, JSValueConst value, JSValueConst options, int *uncloneable)
{
    (void)options;
    xjs_qjs_set_active(ctx);
    if (uncloneable) *uncloneable = 0;
    if (JS_IsUndefined(value) || JS_IsNull(value) || JS_IsBool(value) || JS_IsNumber(value) || JS_IsString(value))
        return value;
    if (JS_IsFunction(ctx, value) || JS_IsSymbol(value)) {
        if (uncloneable) *uncloneable = 1;
        return JS_ThrowTypeError(ctx, "Value cannot be cloned");
    }
    if (xjs_is_typed_array(value)) {
        uint8_t kind = 0; uint32_t len = 0, blen = 0;
        uint8_t *sp = xjs_typed_info(ctx->vm, value, &kind, &len, &blen, NULL, NULL);
        XjsVal copy = xjs_new_typed_array(ctx->vm, kind, len);
        uint8_t *dp = xjs_typed_data(ctx->vm, copy, NULL);
        if (sp && dp && blen) memcpy(dp, sp, blen);
        return copy;
    }
    /* Deep JSON clone for plain objects & arrays */
    XjsVal js = xjs_json_stringify_val(ctx->vm, value);
    if (!xjs_is_string(js)) return JS_UNDEFINED;
    return xjs_json_parse_val(ctx->vm, js);
}

uint8_t *aster_qjs_write_storage(JSContext *ctx, size_t *psize, JSValueConst val, int *uncloneable)
{
    xjs_qjs_set_active(ctx);
    if (uncloneable) *uncloneable = 0;
    if (JS_IsFunction(ctx, val) || JS_IsSymbol(val)) {
        if (uncloneable) *uncloneable = 1;
        return NULL;
    }
    XjsVal js = xjs_json_stringify_val(ctx->vm, val);
    size_t l = 0;
    const char *s = xjs_is_string(js) ? xjs_as_cstr(ctx->vm, js, &l) : "null";
    if (!xjs_is_string(js)) l = 4;
    uint8_t *buf = (uint8_t *)js_malloc(ctx, l + 4);
    if (!buf) return NULL;
    memcpy(buf, "XJSJ", 4);
    memcpy(buf + 4, s, l);
    if (psize) *psize = l + 4;
    return buf;
}

int aster_qjs_idb_key_object(JSValueConst val)
{
    JSContext *ctx = xjs_qjs_tls_ctx;
    if (!ctx || !ctx->vm) return 0;
    if (xjs_is_array(val) || xjs_is_typed_array(val)) return 1;
    uint8_t sk = 0;
    if (xjs_is_object(val) && xjs_obj_get_special(ctx->vm, val, &sk, NULL, NULL, NULL, NULL) && sk == XJS_OBJ_DATE)
        return 1;
    return 0;
}

JSValue aster_qjs_idb_key(JSContext *ctx, JSValueConst val)
{
    xjs_qjs_set_active(ctx);
    XjsVal js = xjs_json_stringify_val(ctx->vm, val);
    size_t l = 0;
    const char *s = xjs_is_string(js) ? xjs_as_cstr(ctx->vm, js, &l) : "";
    return JS_NewArrayBufferCopy(ctx, (const uint8_t *)s, l);
}

JSValue aster_qjs_idb_read_key(JSContext *ctx, const uint8_t *buf, size_t len)
{
    return JS_ParseJSON(ctx, (const char *)buf, len, "<idb-key>");
}

/* ─── ES Module Graph Hooks ─────────────────────────────────────────────── */

void aster_qjs_set_dynamic_import(JSRuntime *rt, AsterQJSDynamicImport *fn, void *opaque)
{
    if (rt) { rt->dyn_import_fn = fn; rt->dyn_import_opaque = opaque; }
}

int aster_qjs_module_request_count(JSValueConst mod)
{
    XjsQjsCompiledUnit *u = xjs_qjs_get_unit(xjs_qjs_tls_ctx, mod);
    return u ? (int)u->req_count : 0;
}

JSValue aster_qjs_module_request(JSContext *ctx, JSValueConst mod, unsigned index)
{
    XjsQjsCompiledUnit *u = xjs_qjs_get_unit(ctx, mod);
    if (!u || index >= u->req_count) return JS_UNDEFINED;
    return JS_NewString(ctx, u->req_specs[index]);
}

JSValue aster_qjs_module_request_attributes(JSContext *ctx, JSValueConst mod, unsigned index)
{
    (void)ctx; (void)mod; (void)index;
    return JS_UNDEFINED;
}

JSValue aster_qjs_new_json_module(JSContext *ctx, const char *name, JSValue val)
{
    xjs_qjs_set_active(ctx);
    XjsQjsCompiledUnit *u = (XjsQjsCompiledUnit *)calloc(1, sizeof(XjsQjsCompiledUnit));
    u->filename = name ? strdup(name) : strdup("<json>");
    u->is_module = true;
    u->is_json_module = true;
    u->json_val = val;
    u->namespace_obj = JS_UNDEFINED;
    u->import_meta = JS_UNDEFINED;
    return xjs_qjs_make_unit(ctx, u);
}

int aster_qjs_module_bind(JSValueConst module, unsigned index, JSValueConst dependency)
{
    XjsQjsCompiledUnit *u = xjs_qjs_get_unit(xjs_qjs_tls_ctx, module);
    if (!u || index >= u->req_count) return -1;
    if (!u->req_deps) u->req_deps = (JSValue *)calloc(u->req_count, sizeof(JSValue));
    u->req_deps[index] = dependency;
    return 0;
}

int aster_qjs_module_ready(JSValueConst module)
{
    XjsQjsCompiledUnit *u = xjs_qjs_get_unit(xjs_qjs_tls_ctx, module);
    return u ? 1 : 0;
}

JSValue aster_qjs_module_namespace_promise(JSContext *ctx, JSValueConst module, JSValueConst evaluation)
{
    (void)evaluation;
    XjsQjsCompiledUnit *u = xjs_qjs_get_unit(ctx, module);
    JSValue ns = JS_GetModuleNamespace(ctx, (JSModuleDef *)u);
    JSValue res[2];
    JSValue p = JS_NewPromiseCapability(ctx, res);
    JS_Call(ctx, res[0], JS_UNDEFINED, 1, &ns);
    return p;
}

/* ─── PBT-NATV / Bytecode Inspection Stubs (when ASTER_PBT_JIT_ENABLE=OFF) ─ */

int aster_qjs_inspect_bytecode(JSContext *ctx, JSValueConst obj, AsterQJSBcStats *stats,
                               AsterQJSFuncVisitor visitor, void *opaque)
{
    (void)ctx; (void)obj; (void)visitor; (void)opaque;
    if (stats) memset(stats, 0, sizeof(*stats));
    return 0;
}

void aster_qjs_get_layout(AsterQJSLayout *out)
{
    if (out) memset(out, 0, sizeof(*out));
}

uint64_t aster_qjs_layout_hash(const AsterQJSLayout *lay)
{
    (void)lay;
    return UINT64_C(0x584A535F4C415931); /* "XJS_LAY1" */
}

const AsterJsAbiTable *aster_qjs_get_abi_table(void)
{
    static const AsterJsAbiTable empty_abi = { 0 };
    return &empty_abi;
}

int aster_qjs_collect_funcs(JSContext *ctx, JSValueConst obj, AsterQJSTreeFunc **out_funcs, uint32_t *out_count)
{
    (void)ctx; (void)obj;
    if (out_funcs) *out_funcs = NULL;
    if (out_count) *out_count = 0;
    return 0;
}

void aster_qjs_free_funcs(JSContext *ctx, AsterQJSTreeFunc *funcs) { (void)ctx; free(funcs); }
void aster_qjs_bind_jit_entry(void *func_bc, AsterJitEntry entry) { (void)func_bc; (void)entry; }
void aster_qjs_register_jit_pool(JSRuntime *rt, void *base, size_t len, void (*free_fn)(void *, size_t))
{ (void)rt; (void)base; (void)len; (void)free_fn; }
