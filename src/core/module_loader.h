/*
 * XJS Engine
 * src/core/module_loader.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_MODULE_LOADER_H
#define XJS_CORE_MODULE_LOADER_H

#define MOD_NONE      0xFFFFFFFFu
#define MOD_MISSING   0xFFFFFFFFFFFFFFFFull
#define MOD_AMBIGUOUS 0xFFFFFFFFFFFFFFFEull

enum {
    MOD_JS = 0,
    MOD_JSON = 1,
    MOD_TEXT = 2,
    MOD_UNKNOWN = 3,
};

struct StrBuf {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
    bool failed;
};

struct ModNode {
    char *path;
    uint8_t kind;
    StrBuf body;
    uint8_t deps[64];
    uint32_t count;
    uint64_t stars;
    bool meta;
    bool required;
    bool invalid;
    uint32_t body_end;
};

struct ModuleLoader {
    ModNode mods[64];
    ModuleScope scopes[64];
    SharedModule *m;
    uint32_t mod_count;
    uint32_t default_atom;
    uint32_t search_id;
    bool dynamic;
    bool script_entry;
    uint32_t script_start;
    StrBuf routes;
    bool runtime_lookup;
    VmIsolate *owner;
    uint32_t resolver;
    bool has_error;
    bool resolution_error;
    void *regexp_driver;
    char err_msg[256];
};

XJS_LOCAL void loader_set_defaults(ModuleLoader *self);
XJS_LOCAL void loader_print_error(ModuleLoader *self);
XJS_LOCAL void loader_destroy(ModuleLoader *self);
XJS_LOCAL bool loader_needs_loader(ModuleLoader *self, const char *path, const uint8_t *src, uint32_t len,
                                   bool script_only);
XJS_LOCAL void loader_attach(ModuleLoader *self, VmIsolate *iso);
XJS_LOCAL void loader_detach(ModuleLoader *self);
XJS_LOCAL bool loader_compile_entry(ModuleLoader *self, SharedModule *m, const char *entry_path,
                                    const uint8_t *script, uint32_t len);

#endif
