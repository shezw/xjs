/*
 * XJS Engine — Internal Shared State for QuickJS-API Shim & Aster Hooks
 * projects/xjs/bridge/qjs_compat/xjs_qjs_internal.h
 */
#ifndef XJS_QJS_INTERNAL_H
#define XJS_QJS_INTERNAL_H

#include "quickjs.h"
#include "xjs.h"
#include "xjs_stdlib.h"
#include <stdlib.h>

typedef struct XjsQjsAtomEntry {
    char    *str;
    size_t   len;
    bool     is_symbol;
    uint32_t sym_id;
    uint32_t refcount;
} XjsQjsAtomEntry;

typedef struct XjsQjsClassTag {
    JSRuntime *rt;
    JSClassID  cid;
} XjsQjsClassTag;

typedef struct XjsQjsClassSlot {
    bool                 registered;
    bool                 index_only_exotic;
    JSClassDef           def;
    JSClassExoticMethods exotic_copy;
    bool                 has_exotic;
    bool                 in_exotic_get;
    bool                 in_exotic_set;
    bool                 in_exotic_has;
    bool                 in_exotic_del;
    bool                 in_exotic_keys;
    uint16_t             xjs_host_class_id;
    JSRuntime           *rt;
    JSClassID            qjs_class_id;
    XjsQjsClassTag      *tag;
} XjsQjsClassSlot;

typedef struct XjsQjsJob {
    JSContext       *ctx;
    JSJobFunc       *fn;
    int              argc;
    JSValue         *argv;
    struct XjsQjsJob *next;
} XjsQjsJob;

typedef struct XjsQjsCFuncData {
    JSContext       *ctx;
    JSCFunctionEnum  cproto;
    int              magic;
    int              length;
    JSCFunctionType  fn;
    JSCFunctionData *data_fn;
    int              data_len;
    JSValue         *data;
    struct XjsQjsCFuncData *next;
} XjsQjsCFuncData;

typedef struct XjsQjsCompiledUnit {
    char   *src;
    size_t  len;
    char   *filename;
    bool    owns_src;
    bool    is_module;
    bool    muted;
    bool    compiled_ok;
    XjsVal  fn_val;
    /* Minimal ES module graph metadata */
    char  **req_specs;
    size_t  req_count;
    JSValue *req_deps;
    JSValue namespace_obj;
    JSValue import_meta;
    JSValue json_val;
    bool    is_json_module;
    bool    evaluated;
} XjsQjsCompiledUnit;

typedef struct XjsQjsReportedNode {
    JSValue promise;
    int     reported;
    struct XjsQjsReportedNode *next;
} XjsQjsReportedNode;

struct JSRuntime {
    JSMallocFunctions mf;
    JSMallocState     malloc_state;
    bool              has_custom_mf;
    void             *opaque;
    size_t            memory_limit;
    size_t            gc_threshold;
    size_t            max_stack_size;
    int               strip_flags;
    bool              lazy_compile;

    XjsQjsAtomEntry  *atoms;
    uint32_t          atoms_len;
    uint32_t          atoms_cap;
    uint32_t         *atom_ht;
    uint32_t          atom_ht_cap;

    XjsQjsClassSlot  *classes;
    uint32_t          classes_cap;

    JSContext        *primary_ctx;

    JSHostPromiseRejectionTracker *rej_tracker;
    void             *rej_opaque;
    JSInterruptHandler *interrupt_fn;
    void             *interrupt_opaque;

    JSModuleNormalizeFunc *mod_norm;
    JSModuleLoaderFunc    *mod_loader;
    JSModuleLoaderFunc2   *mod_loader2;
    JSModuleCheckSupportedImportAttributes *mod_check_attrs;
    void                  *mod_opaque;

    void (*dyn_import_fn)(JSContext *, const char *, const char *, JSValueConst, JSValueConst[2], void *);
    void *dyn_import_opaque;

    XjsQjsJob        *jobs_head;
    XjsQjsJob        *jobs_tail;

    XjsQjsReportedNode *reported_list;
};

struct JSContext {
    JSRuntime        *rt;
    XjsVm            *vm;
    void             *opaque;
    uint32_t          refcount;

    JSValue          *class_protos;
    uint32_t          class_protos_cap;

    uint16_t         *host_class_ids;
    uint32_t          host_class_ids_cap;

    uint16_t          unit_host_class;
    uint16_t          module_host_class;

    XjsQjsCFuncData  *cfuncs_head;

    /* Current script / error site tracking */
    char             *cur_filename;
    int               cur_line;
    int               cur_col;
    int               cur_muted;
    int               err_captured;
    char             *err_filename;
    int               err_line;
    int               err_col;
    int               err_muted;
};

/* Thread-local active context for context-less QuickJS & aster_qjs_* calls */
extern _Thread_local JSContext *xjs_qjs_tls_ctx;

static inline void xjs_qjs_set_active(JSContext *ctx)
{
    if (ctx) xjs_qjs_tls_ctx = ctx;
}

XjsVal xjs_qjs_atom_to_xjs_key(JSContext *ctx, JSAtom atom);
JSAtom xjs_qjs_xjs_key_to_atom(JSContext *ctx, XjsVal key);
XjsVal xjs_qjs_name_to_xjs_key(JSContext *ctx, const char *name);
XjsQjsClassSlot *xjs_qjs_get_class_slot(JSRuntime *rt, JSClassID cid);
uint16_t xjs_qjs_ensure_host_class(JSContext *ctx, JSClassID cid);
XjsQjsCompiledUnit *xjs_qjs_get_unit(JSContext *ctx, JSValueConst v);
JSValue xjs_qjs_make_unit(JSContext *ctx, XjsQjsCompiledUnit *u);
JSValue xjs_qjs_eval_source_internal(JSContext *ctx, const char *input, size_t len,
                                     const char *filename, int eval_flags, uint32_t line_no, uint32_t col_no);

#endif /* XJS_QJS_INTERNAL_H */
