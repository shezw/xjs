/*
 * XJS Engine
 * src/core/module_loader.c    2026-12-30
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

#if defined(XJS_MODULE_LOADER)
static void str_buf_string_literal(StrBuf *self, const uint8_t *p, uint32_t len);
static void loader_discard_from(ModuleLoader *self, uint32_t first);
static uint32_t loader_take_name(ModuleLoader *self, Compiler *lx, bool local);
static void loader_scan_body(ModuleLoader *self, uint32_t mid, Compiler *lx, uint32_t *copied,
                             uint32_t nesting);
static uint64_t resolve_import(XjsVm *vm, void *data, JsVal receiver, int32_t argc, const JsVal *argv);

static void str_buf_destroy(StrBuf *self) {
    {
        uint8_t *p = self->data;
        if (p) {
            free(p);
            self->data = NULL;
        }
    }
    self->len = 0;
    self->cap = 0;
}

static void str_buf_push_bytes(StrBuf *self, const uint8_t *s, uint32_t n) {
    if (self->failed || n == 0) {
        return;
    }
    if (n > 0x3FFFFFFFu - self->len) {
        self->failed = true;
        return;
    }
    if (self->len + n + 1 > self->cap) {
        uint32_t cap = self->cap == 0 ? 512 : self->cap;
        while (cap < self->len + n + 1) {
            cap *= 2;
        }
        void *p = realloc((void *)self->data, (size_t)cap);
        if (p != NULL) {
            self->data = (uint8_t *)p;
            self->cap = cap;
        } else {
            self->failed = true;
            return;
        }
    }
    memcpy(&self->data[self->len], s, (size_t)n);
    self->len += n;
    self->data[self->len] = 0;
}

static void str_buf_push(StrBuf *self, StrView s) {
    str_buf_push_bytes(self, s.ptr, (uint32_t)s.len);
}

static void str_buf_atom(StrBuf *self, SharedModule *m, uint32_t id) {
    str_buf_push_bytes(self, module_atom_ptr(m, id), module_atom_len(m, id));
}

// Public export names are strings, not necessarily identifiers.
static void str_buf_quoted(StrBuf *self, SharedModule *m, uint32_t id) {
    str_buf_string_literal(self, module_atom_ptr(m, id), module_atom_len(m, id));
}

static void str_buf_string_literal(StrBuf *self, const uint8_t *p, uint32_t len) {
    str_buf_push(self, STR("\""));
    for (uint32_t i = 0; i < len; i++) {
        uint8_t c = p[i];
        if (c < 32 || c == 34 || c == 92) {
            char buf[5] = {0};
            snprintf(buf, 5, "\\x%02X", (uint32_t)c);
            str_buf_push_bytes(self, (const uint8_t *)buf, 4);
        } else {
            str_buf_push_bytes(self, &p[i], 1);
        }
    }
    str_buf_push(self, STR("\""));
}

static void str_buf_number(StrBuf *self, uint32_t v) {
    char buf[16] = {0};
    int32_t n = snprintf(buf, 16, "%u", v);
    if (n > 0) {
        str_buf_push_bytes(self, (const uint8_t *)buf, (uint32_t)n);
    }
}

static void str_buf_url(StrBuf *self, const char *path) {
    str_buf_push(self, STR("file://"));
    for (size_t i = 0; path[i] != '\0'; i++) {
        uint8_t c = (uint8_t)path[i];
        if ((c >= 65 && c <= 90) || (c >= 97 && c <= 122) || (c >= 48 && c <= 57) || c == 47 || c == 45 ||
            c == 46 || c == 95 || c == 126) {
            str_buf_push_bytes(self, &c, 1);
        } else {
            char hex[4] = {0};
            snprintf(hex, 4, "%%%02X", (uint32_t)c);
            str_buf_push_bytes(self, (const uint8_t *)hex, 3);
        }
    }
}

static void mod_node_set_defaults(ModNode *self) {
    self->kind = MOD_JS;
}

static void mod_node_add_dependency(ModNode *self, uint32_t dep) {
    for (uint32_t i = 0; i < self->count; i++) {
        if (self->deps[checked_index(i, 64)] == dep) {
            return;
        }
    }
    self->deps[checked_index(self->count, 64)] = (uint8_t)dep;
    self->count += 1;
}

XJS_LOCAL void loader_set_defaults(ModuleLoader *self) {
    for (size_t index = 0; index < 64u; index++) {
        mod_node_set_defaults(&self->mods[index]);
    }
    for (size_t index = 0; index < 64u; index++) {
        module_scope_set_defaults(&self->scopes[index]);
    }
    self->script_start = MOD_NONE;
    self->resolver = MOD_NONE;
}

XJS_LOCAL void loader_print_error(ModuleLoader *self) {
    if (self->resolution_error) {
        printf("Module error: resolution: %s\n", &self->err_msg[0]);
    } else {
        printf("Module error: %s\n", &self->err_msg[0]);
    }
}

static void loader_fail(ModuleLoader *self, const char *msg) {
    if (!self->has_error) {
        self->has_error = true;
        snprintf(&self->err_msg[0], 256, "%s", msg);
    }
}

XJS_LOCAL void loader_destroy(ModuleLoader *self) {
    str_buf_destroy(&self->routes);
    loader_discard_from(self, 0);
}

static void loader_discard_from(ModuleLoader *self, uint32_t first) {
    for (uint32_t i = first; i < self->mod_count; i++) {
        {
            char *p = self->mods[checked_index(i, 64)].path;
            if (p) {
                free(p);
            }
        }
        {
            ModuleBinding *p = self->scopes[checked_index(i, 64)].bindings;
            if (p) {
                free(p);
            }
        }
        str_buf_destroy(&self->mods[checked_index(i, 64)].body);
    }
    self->mod_count = first;
}

// Canonicalize before interning. An already registered module may still
// be loading, including a back-edge in a cyclic graph.
static uint32_t loader_register_module(ModuleLoader *self, uint32_t from, const uint8_t *spec, uint32_t n,
                                       bool lazy, uint8_t kind) {
    StrBuf path = {0};
    if (n == 0 || memchr(spec, 0, (size_t)n) != NULL) {
        if (!lazy) {
            loader_fail(self, "invalid module path");
        }
        uint32_t result = MOD_NONE;
        str_buf_destroy(&path);
        return result;
    }
    if (from != MOD_NONE && spec[0] != (uint8_t)'/') {
        const char *base = (const char *)self->mods[checked_index(from, 64)].path;
        uint32_t end = (uint32_t)strlen(base);
        while (end > 0 && base[end - 1] != '/') {
            end -= 1;
        }
        str_buf_push_bytes(&path, (const uint8_t *)base, end);
    }
    str_buf_push_bytes(&path, spec, n);
    if (path.failed) {
        loader_fail(self, "cannot allocate module path");
        uint32_t result2 = MOD_NONE;
        str_buf_destroy(&path);
        return result2;
    }
    char *canonical = realpath((const char *)path.data, NULL);
    if (canonical == NULL) {
        if (!lazy) {
            self->has_error = true;
            snprintf(&self->err_msg[0], 256, "cannot open module: %s", (const char *)path.data);
        }
        uint32_t result3 = MOD_NONE;
        str_buf_destroy(&path);
        return result3;
    }
    for (uint32_t i = 0; i < self->mod_count; i++) {
        if ((self->script_entry && i == 0) || kind != self->mods[checked_index(i, 64)].kind) {
            continue;
        }
        if (strcmp((const char *)self->mods[checked_index(i, 64)].path, (const char *)canonical) == 0) {
            free(canonical);
            uint32_t result4 = i;
            str_buf_destroy(&path);
            return result4;
        }
    }
    if (self->mod_count >= 64) {
        free(canonical);
        loader_fail(self, "too many ES modules (max 64)");
        uint32_t result5 = MOD_NONE;
        str_buf_destroy(&path);
        return result5;
    }
    uint32_t id = self->mod_count;
    self->mod_count += 1;
    ModNode node = {.kind = MOD_JS};
    ModuleScope info = {.namespace_pos = 0xFFFFFFFFu, .proto = 0xFFFFFFFFu};
    node.path = canonical;
    node.kind = kind;
    self->mods[checked_index(id, 64)] = node;
    self->scopes[checked_index(id, 64)] = info;
    uint32_t result6 = id;
    str_buf_destroy(&path);
    return result6;
}

static uint8_t *loader_read_file(const char *path, uint32_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    uint8_t *buf = NULL;
    if (fseek(fp, 0, SEEK_END)) goto done;
    long size = ftell(fp);
    if (size < 0 || size > 0x3fffffff || fseek(fp, 0, SEEK_SET)) goto done;
    buf = malloc((size_t)size + 1);
    if (!buf) goto done;
    if (fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        free(buf);
        buf = NULL;
        goto done;
    }
    buf[size] = 0;
    *out_len = (uint32_t)size;
done:
    fclose(fp);
    return buf;
}

static uint8_t loader_attribute_kind(Compiler *lx, uint32_t atom) {
    if (compiler_match_atom(lx, atom, STR("json"))) {
        return MOD_JSON;
    }
    if (compiler_match_atom(lx, atom, STR("text"))) {
        return MOD_TEXT;
    }
    return MOD_UNKNOWN;
}

static uint8_t loader_attributes(ModuleLoader *self, Compiler *lx) {
    compiler_next_token(lx);
    if (lx->cur.kind != TK_LBRACE) {
        loader_fail(self, "expected import attribute list");
        return MOD_UNKNOWN;
    }
    compiler_next_token(lx);
    uint32_t keys[64] = {0};
    uint32_t count = 0;
    uint8_t kind = MOD_JS;
    while (!self->has_error && lx->cur.kind != TK_RBRACE) {
        uint32_t key = loader_take_name(self, lx, false);
        if (self->has_error) {
            return MOD_UNKNOWN;
        }
        if (count == 64) {
            loader_fail(self, "too many import attributes");
            return MOD_UNKNOWN;
        }
        for (uint32_t i = 0; i < count; i++) {
            if (keys[checked_index(i, 64)] == key) {
                loader_fail(self, "duplicate import attribute");
                return MOD_UNKNOWN;
            }
        }
        keys[checked_index(count, 64)] = key;
        count += 1;
        if (lx->cur.kind != TK_COLON) {
            loader_fail(self, "missing import attribute value");
            return MOD_UNKNOWN;
        }
        compiler_next_token(lx);
        if (lx->cur.kind != TK_STR) {
            loader_fail(self, "expected string import attribute");
            return MOD_UNKNOWN;
        }
        uint32_t val = compiler_intern_escaped_str(lx, lx->cur.start, lx->cur.len, false, false, false);
        kind = (count == 1 && compiler_match_atom(lx, key, STR("type"))) ? loader_attribute_kind(lx, val)
                                                                         : MOD_UNKNOWN;
        compiler_next_token(lx);
        if (lx->cur.kind != TK_COMMA) {
            break;
        }
        compiler_next_token(lx);
    }
    if (lx->cur.kind != TK_RBRACE) {
        loader_fail(self, "expected '}' after import attributes");
    }
    return kind;
}

// Offline code can only include statically identifiable resources.
// Never evaluate the options expression while scanning the graph.
static uint8_t loader_literal_options(Compiler *lx) {
    if (lx->cur.kind != TK_COMMA) {
        return MOD_JS;
    }
    compiler_next_token(lx);
    if (lx->cur.kind != TK_LBRACE) {
        return MOD_JS;
    }
    compiler_next_token(lx);
    if (lx->cur.kind != TK_WITH &&
        !(lx->cur.kind == TK_STR && compiler_match_kw(lx, lx->cur.start, lx->cur.len, STR("with")))) {
        return MOD_JS;
    }
    compiler_next_token(lx);
    if (lx->cur.kind != TK_COLON) {
        return MOD_JS;
    }
    compiler_next_token(lx);
    if (lx->cur.kind != TK_LBRACE) {
        return MOD_JS;
    }
    compiler_next_token(lx);
    if ((lx->cur.kind != TK_STR && lx->cur.kind != TK_IDENT) ||
        !compiler_match_kw(lx, lx->cur.start, lx->cur.len, STR("type"))) {
        return MOD_JS;
    }
    compiler_next_token(lx);
    if (lx->cur.kind != TK_COLON) {
        return MOD_JS;
    }
    compiler_next_token(lx);
    if (lx->cur.kind != TK_STR) {
        return MOD_JS;
    }
    return loader_attribute_kind(
        lx, compiler_intern_escaped_str(lx, lx->cur.start, lx->cur.len, false, false, false));
}

static uint32_t loader_specifier(ModuleLoader *self, uint32_t mid, Compiler *lx, bool lazy, uint8_t kind) {
    if (self->has_error) {
        return MOD_NONE;
    }
    if (lx->cur.kind != TK_STR || lx->pos != lx->cur.start + lx->cur.len + 1) {
        loader_fail(self, "expected a string literal module specifier");
        return MOD_NONE;
    }
    uint32_t atom = compiler_intern_escaped_str(lx, lx->cur.start, lx->cur.len, false, false, false);
    if (!lazy) {
        uint32_t end = lx->pos;
        int32_t line = lx->line;
        Token last = {.line = 1, .before = 1};
        token_copy_from(&last, &lx->cur);
        compiler_next_token(lx);
        if (lx->cur.kind == TK_WITH) {
            kind = loader_attributes(self, lx);
            if (self->has_error) {
                return MOD_NONE;
            }
            end = lx->pos;
            line = lx->line;
            token_copy_from(&last, &lx->cur);
            compiler_next_token(lx);
        }
        if (lx->cur.kind != TK_SEMI && lx->cur.kind != TK_EOF && lx->cur.line == line) {
            loader_fail(self, "missing module statement separator");
            return MOD_NONE;
        }
        lx->pos = end;
        lx->line = line;
        token_copy_from(&lx->cur, &last);
        lx->prev_can_end_expr = true;
    }
    if (kind == MOD_UNKNOWN) {
        if (!lazy) {
            self->resolution_error = true;
            loader_fail(self, "unsupported import attributes");
        }
        return MOD_NONE;
    }
    uint32_t dep = loader_register_module(self, mid, module_atom_ptr(self->m, atom),
                                          module_atom_len(self->m, atom), lazy, kind);
    if (dep == MOD_NONE) {
        return MOD_NONE;
    }
    if (!lazy) {
        mod_node_add_dependency(&self->mods[checked_index(mid, 64)], dep);
    }
    if (!self->runtime_lookup) {
        str_buf_push(&self->routes, STR("if(from==="));
        str_buf_number(&self->routes, mid);
        str_buf_push(&self->routes, STR("&&key==="));
        str_buf_quoted(&self->routes, self->m, atom);
        str_buf_push(&self->routes, STR("&&kind==="));
        str_buf_number(&self->routes, (uint32_t)kind);
        str_buf_push(&self->routes, STR(")return "));
        str_buf_number(&self->routes, dep);
        str_buf_push(&self->routes, STR(";\n"));
    }
    return dep;
}

static uint32_t loader_take_name(ModuleLoader *self, Compiler *lx, bool local) {
    if (!local && lx->cur.kind == TK_STR) {
        uint32_t label = compiler_intern_escaped_str(lx, lx->cur.start, lx->cur.len, false, false, false);
        uint32_t i = 0;
        while (i < module_atom_len(self->m, label)) {
            uint32_t cp = utf8_next(module_atom_ptr(self->m, label), module_atom_len(self->m, label), &i);
            if (cp >= 0xD800u && cp <= 0xDFFFu) {
                loader_fail(self, "unpaired surrogate in export name");
                return MOD_NONE;
            }
        }
        compiler_next_token(lx);
        return label;
    }
    if ((local && lx->cur.kind != TK_IDENT) || !compiler_is_prop_name_tok(lx->cur.kind)) {
        loader_fail(self, "expected an identifier in module declaration");
        return MOD_NONE;
    }
    uint32_t atom = compiler_current_atom(lx);
    compiler_next_token(lx);
    return atom;
}

static void loader_bind(ModuleLoader *self, uint32_t mid, bool imported, uint32_t name, uint32_t source) {
    if (self->has_error) {
        return;
    }
    ModuleScope *info = &self->scopes[checked_index(mid, 64)];
    if (module_scope_find(info, name, imported) >= 0) {
        if (imported) {
            loader_fail(self, "duplicate module import");
        } else {
            loader_fail(self, "duplicate module export");
        }
        return;
    }
    ModuleBinding b = {.source = 0xFFFFFFFFu, .dep = 0xFFFFFFFFu};
    b.name = name;
    b.source = source;
    b.imported = imported;
    if (!module_scope_append(info, &b)) {
        loader_fail(self, "cannot allocate module binding");
    }
}

// Both import and re-export lists map a public source to a new name.
// A local export list ends at '}', even if the next statement has no ';'.
static uint32_t loader_parse_list(ModuleLoader *self, uint32_t mid, Compiler *lx, bool imported) {
    ModuleScope *info = &self->scopes[checked_index(mid, 64)];
    uint32_t first = info->count;
    bool star = false;
    if (imported && lx->cur.kind == TK_STR) {
        loader_specifier(self, mid, lx, false, MOD_JS);
        return lx->pos;
    }
    bool list = true;
    if (imported && lx->cur.kind == TK_IDENT) {
        uint32_t name = loader_take_name(self, lx, true);
        loader_bind(self, mid, true, name, self->default_atom);
        list = lx->cur.kind == TK_COMMA;
        if (list) {
            compiler_next_token(lx);
        }
    }
    if (list && lx->cur.kind == TK_STAR) {
        compiler_next_token(lx);
        if (compiler_is_cur_kw(lx, STR("as"))) {
            compiler_next_token(lx);
            loader_bind(self, mid, imported, loader_take_name(self, lx, imported), MOD_NONE);
        } else if (!imported) {
            star = true;
        } else {
            loader_fail(self, "expected 'as' after import *");
        }
    } else if (list && lx->cur.kind == TK_LBRACE) {
        bool needs_from = false;
        compiler_next_token(lx);
        while (lx->cur.kind != TK_RBRACE && !self->has_error) {
            bool identifier = lx->cur.kind == TK_IDENT;
            if (!identifier) {
                needs_from = true;
            }
            uint32_t source = loader_take_name(self, lx, false);
            uint32_t name = source;
            if (compiler_is_cur_kw(lx, STR("as"))) {
                compiler_next_token(lx);
                name = loader_take_name(self, lx, imported);
            } else if (imported && !identifier) {
                loader_fail(self, "expected an import alias");
            }
            loader_bind(self, mid, imported, name, source);
            if (lx->cur.kind != TK_COMMA) {
                break;
            }
            compiler_next_token(lx);
        }
        if (lx->cur.kind != TK_RBRACE) {
            loader_fail(self, "expected '}' in module declaration");
            return lx->pos;
        }
        uint32_t end = lx->pos;
        compiler_next_token(lx);
        if (!imported && !compiler_is_cur_kw(lx, STR("from"))) {
            if (needs_from) {
                loader_fail(self, "expected a local binding in export");
                return end;
            }
            if (lx->cur.kind != TK_SEMI && lx->cur.kind != TK_EOF && lx->cur.line == lx->cur.before) {
                loader_fail(self, "missing export statement separator");
                return end;
            }
            lx->pos = end;
            lx->cur.kind = TK_RBRACE;
            return end;
        }
    } else if (list) {
        loader_fail(self, "invalid module declaration");
        return lx->pos;
    }
    if (!compiler_is_cur_kw(lx, STR("from"))) {
        loader_fail(self, "expected 'from' in module declaration");
        return lx->pos;
    }
    compiler_next_token(lx);
    uint32_t dep = loader_specifier(self, mid, lx, false, MOD_JS);
    if (dep == MOD_NONE) {
        return lx->pos;
    }
    if (star) {
        self->mods[checked_index(mid, 64)].stars |= (uint64_t)1 << dep;
    }
    for (uint32_t i = first; i < info->count; i++) {
        info->bindings[i].dep = dep;
    }
    return lx->pos;
}

// Record names with a lookahead cursor. The actual declaration stays in
// the body and gets normal block scoping, hoisting and TDZ checks.
static bool loader_declaration(ModuleLoader *self, uint32_t mid, Compiler *lx, bool is_default, uint32_t *end) {
    Compiler look = {0};
    compiler_set_defaults(&look);
    look.src = lx->src;
    look.src_len = lx->src_len;
    look.mod = self->m;
    look.line = lx->line;
    look.pos = lx->cur.start;
    compiler_next_token(&look);
    if (!is_default && (look.cur.kind == TK_VAR || look.cur.kind == TK_LET || look.cur.kind == TK_CONST)) {
        look.export_names = &self->scopes[checked_index(mid, 64)];
        while (!look.has_error) {
            compiler_next_token(&look);
            if (look.cur.kind != TK_IDENT && look.cur.kind != TK_LBRACE && look.cur.kind != TK_LBRACK) {
                loader_fail(self, "expected an exported binding");
                return false;
            }
            compiler_prescan_pattern_idents(&look, BIND_CONST);
            if (look.cur.kind == TK_ASSIGN) {
                compiler_next_token(&look);
                compiler_skip_decl_init_expr(&look);
            }
            if (look.cur.kind != TK_COMMA) {
                break;
            }
        }
        if (look.has_error) {
            loader_fail(self, &look.err_msg[0]);
        }
        return false;
    }
    if (compiler_is_cur_async(&look)) {
        compiler_next_token(&look);
    }
    if (look.cur.kind == TK_FUNC || look.cur.kind == TK_CLASS) {
        compiler_next_token(&look);
        if (look.cur.kind == TK_STAR) {
            compiler_next_token(&look);
        }
        if (look.cur.kind == TK_IDENT) {
            uint32_t name = loader_take_name(self, &look, true);
            loader_bind(self, mid, false, is_default ? self->default_atom : name, name);
            return false;
        }
        if (is_default) {
            // Preserve the declaration grammar. An anonymous class or
            // function can be followed by another statement on this line.
            loader_bind(self, mid, false, self->default_atom, module_intern_cstr(self->m, STR("@value")));
            str_buf_push_bytes(&self->mods[checked_index(mid, 64)].body, &lx->src[lx->cur.start],
                               look.cur.start - lx->cur.start);
            str_buf_push(&self->mods[checked_index(mid, 64)].body, STR(" @value "));
            *end = look.cur.start;
            return false;
        }
    }
    if (!is_default) {
        loader_fail(self, "expected an exported declaration");
        return false;
    }
    loader_bind(self, mid, false, self->default_atom, module_intern_cstr(self->m, STR("@value")));
    return true;
}

static void loader_scan_template(ModuleLoader *self, uint32_t mid, Compiler *lx, uint32_t *copied,
                                 uint32_t nesting) {
    if (nesting > 64) {
        loader_fail(self, "module template nesting limit exceeded");
        return;
    }
    while (lx->pos < lx->src_len && !self->has_error) {
        uint8_t c = lx->src[lx->pos];
        lx->pos += 1;
        if (c == 96) {
            lx->prev_can_end_expr = true;
            return;
        }
        if (c == 92 && lx->pos < lx->src_len) {
            lx->pos += 1;
            continue;
        }
        if (c == 10) {
            lx->line += 1;
        }
        if (c == 36 && lx->pos < lx->src_len && lx->src[lx->pos] == 123) {
            lx->pos += 1;
            lx->prev_can_end_expr = false;
            loader_scan_body(self, mid, lx, copied, nesting + 1);
        }
    }
    loader_fail(self, "unterminated module template");
}

// Record only literal dependencies. Keep the entire call in source
// so the parser sees the original argument list and evaluation order.
static void loader_dynamic_site(ModuleLoader *self, uint32_t mid, Compiler *lx) {
    self->dynamic = true;
    if (lx->cur.kind != TK_LPAREN) {
        loader_fail(self, "expected '(' in dynamic import");
        return;
    }
    if (self->runtime_lookup) {
        return;
    }
    compiler_next_token(lx);
    if (lx->cur.kind != TK_STR || lx->pos != lx->cur.start + lx->cur.len + 1) {
        return;
    }
    Token spec = {.line = 1, .before = 1};
    token_copy_from(&spec, &lx->cur);
    uint32_t end = lx->pos;
    compiler_next_token(lx);
    if (lx->cur.kind != TK_COMMA && lx->cur.kind != TK_RPAREN) {
        return;
    }
    uint8_t kind = loader_literal_options(lx);
    token_copy_from(&lx->cur, &spec);
    lx->pos = end;
    loader_specifier(self, mid, lx, true, kind);
}

static void loader_scan_body(ModuleLoader *self, uint32_t mid, Compiler *lx, uint32_t *copied,
                             uint32_t nesting) {
    ModNode *node = &self->mods[checked_index(mid, 64)];
    uint32_t depth = 0;
    int32_t prev = TK_SEMI;
    bool control_head = false;
    while (!self->has_error && !lx->has_error) {
        compiler_next_token(lx);
        int32_t k = lx->cur.kind;
        if (k == TK_EOF) {
            break;
        }
        if (k == TK_BACKTICK) {
            loader_scan_template(self, mid, lx, copied, nesting);
            prev = TK_STR;
            continue;
        }
        if (depth == 0 && k == TK_LPAREN) {
            control_head = prev == TK_IF || prev == TK_WHILE || prev == TK_FOR || prev == TK_WITH;
        }
        if (k == TK_LBRACE || k == TK_LBRACK || k == TK_LPAREN) {
            depth += 1;
        }
        if (k == TK_RBRACE || k == TK_RBRACK || k == TK_RPAREN) {
            if (depth == 0) {
                if (nesting != 0 && k == TK_RBRACE) {
                    return;
                }
                loader_fail(self, "unexpected closing delimiter in module");
                return;
            }
            depth -= 1;
        }
        bool top = depth == 0 && nesting == 0;
        if ((k != TK_IMPORT && k != TK_EXPORT) || prev == TK_DOT || prev == TK_QUEST_DOT) {
            prev = k;
            continue;
        }
        uint32_t start = lx->cur.start;
        uint32_t end = lx->pos;
        int32_t line = lx->line;
        compiler_next_token(lx);
        bool expr = k == TK_IMPORT && (lx->cur.kind == TK_DOT || lx->cur.kind == TK_LPAREN);
        if (!top && !expr) {
            lx->pos = end;
            lx->line = line;
            lx->prev_can_end_expr = true;
            prev = k;
            continue;
        }
        str_buf_push_bytes(&node->body, &lx->src[*copied], start - *copied);
        if (expr && lx->cur.kind == TK_DOT) {
            compiler_next_token(lx);
            if (compiler_is_cur_kw(lx, STR("meta"))) {
                if (self->script_entry && mid == 0) {
                    loader_fail(self, "import.meta outside module");
                    return;
                }
                node->meta = true;
                str_buf_push(&node->body, STR("@meta"));
                *copied = lx->pos;
                lx->prev_can_end_expr = true;
                prev = TK_IDENT;
                continue;
            }
            if (!compiler_is_cur_kw(lx, STR("source")) && !compiler_is_cur_kw(lx, STR("defer"))) {
                loader_fail(self, "invalid import expression");
                return;
            }
            compiler_next_token(lx);
        }
        if (expr) {
            loader_dynamic_site(self, mid, lx);
            *copied = start;
            lx->pos = end;
            lx->line = line;
            lx->prev_can_end_expr = false;
            prev = k;
            continue;
        }
        if (prev == TK_ELSE || prev == TK_DO || prev == TK_COLON || (prev == TK_RPAREN && control_head)) {
            loader_fail(self, "module declaration outside top level");
            return;
        }
        if (self->script_entry && mid == 0) {
            loader_fail(self, "unexpected module declaration in script");
            return;
        }
        if (k == TK_IMPORT || lx->cur.kind == TK_LBRACE || lx->cur.kind == TK_STAR) {
            end = loader_parse_list(self, mid, lx, k == TK_IMPORT);
            str_buf_push(&node->body, STR(";\n"));
        } else {
            bool is_default = lx->cur.kind == TK_DEFAULT;
            if (is_default) {
                end = lx->pos;
                line = lx->line;
                compiler_next_token(lx);
            }
            if (loader_declaration(self, mid, lx, is_default, &end)) {
                str_buf_push(&node->body, STR("const @value = "));
            }
            lx->pos = end;
            lx->line = line;
        }
        *copied = end;
        lx->prev_can_end_expr = expr;
        prev = expr ? TK_RPAREN : TK_SEMI;
    }
    if (lx->has_error) {
        loader_fail(self, &lx->err_msg[0]);
    }
    if (depth != 0 || nesting != 0) {
        loader_fail(self, "unclosed delimiter in module");
    }
}

static void loader_scan_source(ModuleLoader *self, uint32_t mid, const uint8_t *src, uint32_t n) {
    ModNode *node = &self->mods[checked_index(mid, 64)];
    Compiler lx = {0};
    compiler_set_defaults(&lx);
    lx.src = src;
    lx.src_len = n;
    lx.mod = self->m;
    uint32_t copied = 0;
    loader_scan_body(self, mid, &lx, &copied, 0);
    if (!self->has_error) {
        str_buf_push_bytes(&node->body, &src[copied], n - copied);
    }
    if (node->body.failed) {
        loader_fail(self, "cannot allocate module body");
    }
}

static void loader_scan_resource(ModuleLoader *self, uint32_t mid, const uint8_t *src, uint32_t n) {
    ModNode *node = &self->mods[checked_index(mid, 64)];
    if (n >= 3 && src[0] == 0xEF && src[1] == 0xBB && src[2] == 0xBF) {
        src = &src[3];
        n -= 3;
    }
    if (node->kind == MOD_JSON) {
        // Reject bad JSON at link time before executing any dependency.
        // The eventual value belongs to the target VM, never this heap.
        XjsMem mem = {.limit = 8 * 1024 * 1024};
        IsolateHeap check = {0};
        heap_set_defaults(&check);
        heap_init_with_mem(&check, &mem);
        JsVal result = xjs_json_parse(&check, (const SharedModule *)self->m, NULL, src, n, FREE_NONE);
        if (check.mem.oom || result == JS_EXCEPTION_V) {
            loader_fail(self, check.mem.oom ? "JSON module too large" : "invalid JSON module");
            heap_destroy(&check);
            return;
        }
        heap_destroy(&check);
    }
    loader_bind(self, mid, false, self->default_atom, module_intern_cstr(self->m, STR("@value")));
    str_buf_push(&node->body, node->kind == MOD_JSON ? STR("const @value=@json(") : STR("const @value=("));
    str_buf_string_literal(&node->body, src, n);
    str_buf_push(&node->body, STR(");\n"));
    if (node->body.failed) {
        loader_fail(self, "cannot allocate module resource");
    }
}

static void loader_scan_module(ModuleLoader *self, uint32_t mid) {
    ModNode *node = &self->mods[checked_index(mid, 64)];
    uint32_t n = 0;
    {
        uint8_t *src = loader_read_file((const char *)node->path, &n);
        if (src) {
            void *saved_ptr = (void *)src;
            if (node->kind == MOD_JS) {
                loader_scan_source(self, mid, src, n);
            } else {
                loader_scan_resource(self, mid, src, n);
            }
            free(saved_ptr);
        } else {
            self->has_error = true;
            snprintf(&self->err_msg[0], 256, "cannot read module: %s", (const char *)node->path);
        }
    }
}

static void loader_collect_star_names(ModuleLoader *self) {
    // A star never forwards default. Explicit exports have already been
    // installed and win over candidates, regardless of source order.
    bool changed = true;
    while (changed && !self->has_error) {
        changed = false;
        for (uint32_t mid = 0; mid < self->mod_count; mid++) {
            ModuleScope *info = &self->scopes[checked_index(mid, 64)];
            uint64_t stars = self->mods[checked_index(mid, 64)].stars;
            if (stars == 0) {
                continue;
            }
            for (uint32_t d = 0; d < self->mod_count; d++) {
                if ((stars & (uint64_t)1 << d) == 0) {
                    continue;
                }
                ModuleScope *other = &self->scopes[checked_index(d, 64)];
                for (uint32_t i = 0; i < other->count; i++) {
                    ModuleBinding *e = &other->bindings[i];
                    if (e->imported || e->name == self->default_atom ||
                        module_scope_find(info, e->name, false) >= 0) {
                        continue;
                    }
                    ModuleBinding b = {.source = 0xFFFFFFFFu, .dep = 0xFFFFFFFFu};
                    b.name = e->name;
                    b.source = e->name;
                    b.dep = d;
                    b.via_star = true;
                    if (!module_scope_append(info, &b)) {
                        loader_fail(self, "cannot allocate export list");
                        return;
                    }
                    changed = true;
                }
            }
        }
    }
}

// Resolve to (module, local name), not to an intermediate export alias.
// Two paths through a diamond can legally name the very same binding.
static uint64_t loader_origin(ModuleLoader *self, uint32_t mid, uint32_t name, uint32_t depth) {
    if (self->mods[checked_index(mid, 64)].invalid) {
        return MOD_MISSING;
    }
    if (name == MOD_NONE) {
        return (uint64_t)mid << 32 | (uint64_t)MOD_NONE;
    }
    ModuleScope *info = &self->scopes[checked_index(mid, 64)];
    int32_t idx = module_scope_find(info, name, false);
    if (idx < 0) {
        return MOD_MISSING;
    }
    ModuleBinding *e = &info->bindings[(uint32_t)idx];
    // Visit each (module, export) once per lookup, including shared
    // tails of export-star diamonds. Revisiting every path is exponential.
    if (depth == 0) {
        self->search_id += 1;
    }
    if (e->search_id == self->search_id) {
        return MOD_MISSING;
    }
    if (depth >= 256) {
        loader_fail(self, "module re-export chain too deep");
        return MOD_MISSING;
    }
    e->search_id = self->search_id;
    uint64_t result = MOD_MISSING;
    if (e->via_star) {
        uint64_t stars = self->mods[checked_index(mid, 64)].stars;
        for (uint32_t d = 0; d < self->mod_count; d++) {
            if ((stars & (uint64_t)1 << d) == 0) {
                continue;
            }
            uint64_t target = loader_origin(self, d, name, depth + 1);
            if (target == MOD_MISSING) {
                continue;
            }
            if (result != MOD_MISSING && target != result) {
                result = MOD_AMBIGUOUS;
                break;
            }
            result = target;
        }
    } else if (e->dep != MOD_NONE) {
        result = loader_origin(self, e->dep, e->source, depth + 1);
    } else {
        int32_t alias = module_scope_find(info, e->source, true);
        if (alias >= 0) {
            ModuleBinding *link = &info->bindings[(uint32_t)alias];
            result = loader_origin(self, link->dep, link->source, depth + 1);
        } else {
            result = (uint64_t)mid << 32 | (uint64_t)e->source;
        }
    }
    return result;
}

// Static dependencies participate in entry linking. A module
// reachable only through import() rejects that call instead.
static void loader_mark_required(ModuleLoader *self) {
    self->mods[0].required = true;
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t i = 0; i < self->mod_count; i++) {
            ModNode *node = &self->mods[checked_index(i, 64)];
            if (!node->required) {
                continue;
            }
            for (uint32_t j = 0; j < node->count; j++) {
                ModNode *dep = &self->mods[checked_index(node->deps[checked_index(j, 64)], 64)];
                if (!dep->required) {
                    dep->required = true;
                    changed = true;
                }
            }
        }
    }
}

static void loader_propagate_link_errors(ModuleLoader *self) {
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t i = 0; i < self->mod_count; i++) {
            ModNode *node = &self->mods[checked_index(i, 64)];
            if (node->invalid) {
                continue;
            }
            for (uint32_t j = 0; j < node->count; j++) {
                if (self->mods[checked_index(node->deps[checked_index(j, 64)], 64)].invalid) {
                    node->invalid = true;
                    changed = true;
                    break;
                }
            }
        }
    }
}

static void loader_link(ModuleLoader *self, uint32_t first) {
    loader_collect_star_names(self);
    for (uint32_t mid = first; mid < self->mod_count && !self->has_error; mid++) {
        if (self->mods[checked_index(mid, 64)].invalid) {
            continue;
        }
        ModuleScope *info = &self->scopes[checked_index(mid, 64)];
        for (uint32_t i = 0; i < info->count; i++) {
            ModuleBinding *e = &info->bindings[i];
            if (e->dep == MOD_NONE) {
                continue;
            }
            uint64_t target =
                e->via_star ? loader_origin(self, mid, e->name, 0) : loader_origin(self, e->dep, e->source, 0);
            if (target == MOD_AMBIGUOUS && e->via_star) {
                e->ambiguous = true;
                continue;
            }
            if (target == MOD_AMBIGUOUS || target == MOD_MISSING) {
                if (!self->mods[checked_index(mid, 64)].required) {
                    self->mods[checked_index(mid, 64)].invalid = true;
                    break;
                }
                self->has_error = true;
                self->resolution_error = true;
                (snprintf(&self->err_msg[0], 256, "%s export '%.*s' imported by %s",
                          (const char *)(target == MOD_MISSING ? STR("missing") : STR("ambiguous")).ptr,
                          (int32_t)module_atom_len(self->m, e->source), module_atom_ptr(self->m, e->source),
                          (const char *)self->mods[checked_index(mid, 64)].path));
                return;
            }
            // Forward reads directly to an actual exported local. This
            // also breaks cycles of forwarding namespace getters.
            uint32_t owner = (uint32_t)(target >> 32);
            uint32_t local = (uint32_t)target;
            e->dep = owner;
            e->via_star = false;
            if (local == MOD_NONE) {
                e->source = MOD_NONE;
                continue;
            }
            ModuleScope *remote = &self->scopes[checked_index(owner, 64)];
            for (uint32_t j = 0; j < remote->count; j++) {
                ModuleBinding *src = &remote->bindings[j];
                if (!src->imported && src->dep == MOD_NONE && src->source == local) {
                    e->source = src->name;
                    break;
                }
            }
        }
    }
}

static bool loader_before(ModuleLoader *self, uint32_t a, uint32_t b) {
    return utf16_compare(module_atom_ptr(self->m, a), module_atom_len(self->m, a), module_atom_ptr(self->m, b),
                         module_atom_len(self->m, b)) < 0;
}

static void loader_emit_namespace(ModuleLoader *self, uint32_t mid, StrBuf *out) {
    ModuleScope *info = &self->scopes[checked_index(mid, 64)];
    // Insert keys in namespace enumeration order.
    for (uint32_t i = 1; i < info->count; i++) {
        uint32_t j = i;
        while (j > 0 && loader_before(self, info->bindings[j].name, info->bindings[j - 1].name)) {
            ModuleBinding temp = {.source = 0xFFFFFFFFu, .dep = 0xFFFFFFFFu};
            temp = info->bindings[j];
            info->bindings[j] = *(&info->bindings[j - 1]);
            info->bindings[j - 1] = temp;
            j -= 1;
        }
    }
    str_buf_push(out, STR("@ns["));
    str_buf_number(out, mid);
    str_buf_push(out, STR("]=@freeze("));
    info->namespace_pos = out->len;
    str_buf_push(out, STR("{"));
    for (uint32_t i = 0; i < info->count; i++) {
        ModuleBinding *e = &info->bindings[i];
        if (e->imported || e->ambiguous) {
            continue;
        }
        str_buf_push(out, STR("get "));
        str_buf_quoted(out, self->m, e->name);
        str_buf_push(out, STR("(){return "));
        if (e->dep == MOD_NONE) {
            str_buf_atom(out, self->m, e->source);
        } else {
            str_buf_push(out, STR("@ns["));
            str_buf_number(out, e->dep);
            str_buf_push(out, STR("]"));
            if (e->source != MOD_NONE) {
                str_buf_push(out, STR("["));
                str_buf_quoted(out, self->m, e->source);
                str_buf_push(out, STR("]"));
            }
        }
        str_buf_push(out, STR(";},"));
    }
    str_buf_push(out, STR("});\n"));
}

static void loader_emit_module(ModuleLoader *self, uint32_t mid, StrBuf *out) {
    ModuleScope *info = &self->scopes[checked_index(mid, 64)];
    ModNode *node = &self->mods[checked_index(mid, 64)];
    str_buf_push(out, STR("@fn["));
    str_buf_number(out, mid);
    str_buf_push(out, STR("]=function()"));
    info->proto = MOD_NONE;
    info->top_await = false;
    if (node->invalid) {
        info->brace_pos = MOD_NONE;
        str_buf_push(out, STR("{throw new SyntaxError('Invalid module dependency');};\n"));
        return;
    }
    info->brace_pos = out->len;
    str_buf_push(out, STR("{\n"));
    if (node->meta) {
        str_buf_push(out, STR("const @meta={url:'"));
        str_buf_url(out, (const char *)node->path);
        str_buf_push(out, STR("'};\n"));
    }
    for (uint32_t i = 0; i < info->count; i++) {
        ModuleBinding *e = &info->bindings[i];
        if (!e->imported) {
            continue;
        }
        str_buf_push(out, STR("const "));
        str_buf_atom(out, self->m, e->name);
        str_buf_push(out, STR("=@ns;\n"));
    }
    loader_emit_namespace(self, mid, out);
    // Publish the namespace before traversing edges. A cyclic reader can
    // call hoisted functions now, while uninitialized lexicals still throw.
    if (node->count == 1) {
        str_buf_push(out, STR("const @job=@start("));
        str_buf_number(out, (uint32_t)node->deps[0]);
        str_buf_push(out, STR(","));
        str_buf_number(out, mid);
        str_buf_push(out, STR(");if(@job) await @job;\n"));
    } else if (node->count > 1) {
        str_buf_push(out, STR("const @wait=[];let @job;\n"));
        for (uint32_t i = 0; i < node->count; i++) {
            str_buf_push(out, STR("@job=@start("));
            str_buf_number(out, (uint32_t)node->deps[checked_index(i, 64)]);
            str_buf_push(out, STR(","));
            str_buf_number(out, mid);
            str_buf_push(out, STR(");if(@job)@wait.push(@job);\n"));
        }
        str_buf_push(out,
                     STR("if(@wait.length===1) await @wait[0]; else if(@wait.length) await @all(@wait);\n"));
    }
    info->body_pos = out->len;
    str_buf_push_bytes(out, (const uint8_t *)node->body.data, node->body.len);
    str_buf_push(out, STR("\n};\n"));
    node->body_end = out->len;
}

// Members of a strongly connected component share the evaluation
// result seen by external importers. Inside the component a back edge
// must still see the in-progress member to avoid awaiting its own job.
static void loader_emit_cycles(ModuleLoader *self, StrBuf *out, uint32_t first) {
    uint64_t reachable[64] = {0};
    for (uint32_t i = first; i < self->mod_count; i++) {
        reachable[checked_index(i, 64)] = 0;
        ModNode *node = &self->mods[checked_index(i, 64)];
        for (uint32_t j = 0; j < node->count; j++) {
            reachable[checked_index(i, 64)] |= (uint64_t)1 << node->deps[checked_index(j, 64)];
        }
    }
    for (uint32_t k = first; k < self->mod_count; k++) {
        for (uint32_t i = first; i < self->mod_count; i++) {
            if ((reachable[checked_index(i, 64)] & (uint64_t)1 << k) != 0) {
                reachable[checked_index(i, 64)] |= reachable[checked_index(k, 64)];
            }
        }
    }
    for (uint32_t i = first; i < self->mod_count; i++) {
        for (uint32_t j = first; j <= i; j++) {
            if ((reachable[checked_index(i, 64)] & (uint64_t)1 << j) == 0 ||
                (reachable[checked_index(j, 64)] & (uint64_t)1 << i) == 0) {
                continue;
            }
            str_buf_push(out, STR("@group["));
            str_buf_number(out, i);
            str_buf_push(out, STR("]="));
            str_buf_number(out, j);
            str_buf_push(out, STR(";\n"));
            break;
        }
    }
}

static void loader_emit_bundle(ModuleLoader *self, StrBuf *out) {
    if (self->script_entry) {
        str_buf_push(out, STR("const @dynamic=(function(){\"use strict\";\n"));
    } else {
        str_buf_push(out, STR("\"use strict\";\n(function(){\n"));
    }
    str_buf_push(out, STR("const @ns=[],@fn=[],@jobs=[],@seen=[];\n"));
    str_buf_push(out,
                 STR("const @freeze=o=>{Object.defineProperty(o,Symbol.toStringTag,{value:'Module'});return "
                     "Object.freeze(Object.setPrototypeOf(o,null));};\n"));
    str_buf_push(out, STR("const @all=a=>Promise.all(a);\n"));
    if (self->dynamic) {
        str_buf_push(out, STR("const @failed=[],@errors=[];\n"));
    }
    str_buf_push(out, STR("const @group=[],@root=[];\n"));
    loader_emit_cycles(self, out, 0);
    str_buf_push(out, STR("function @start(i,parent){\n"));
    str_buf_push(out, STR("const g=@group[i];if(g!==undefined){if(@root[g]===undefined)@root[g]=i;else "
                          "if(@group[parent]!==g)i=@root[g];}\n"));
    if (self->dynamic) {
        str_buf_push(out, STR("if(@failed[i])throw @errors[i];\n"));
    }
    str_buf_push(out, STR("if(@seen[i])return @jobs[i];@seen[i]=true;const f=@fn[i];\n"));
    if (self->dynamic) {
        str_buf_push(out, STR("try{"));
    }
    str_buf_push(out, STR("const job=f();@jobs[i]=job;return job;"));
    if (self->dynamic) {
        str_buf_push(out, STR("}catch(err){@errors[i]=err;@failed[i]=true;throw err;}"));
    }
    str_buf_push(out, STR("}\n"));
    if (self->dynamic) {
        if (!self->runtime_lookup) {
            str_buf_push(out, STR("function @resolve(from,key,kind){\n"));
            str_buf_push_bytes(out, (const uint8_t *)self->routes.data, self->routes.len);
            str_buf_push(out, STR("return -1;}\n"));
        }
        str_buf_push(out, STR("const @keys=Object.keys;\n"));
        str_buf_push(out, STR("async function @dynamic(spec,opts,phase,from){\n"));
        str_buf_push(out, STR("const key=`${spec}`;let kind=0;\n"));
        str_buf_push(out, STR("if(opts!==undefined){\n"));
        str_buf_push(out, STR("if(opts===null||typeof opts!=='object'&&typeof opts!=='function')throw new "
                              "TypeError('Invalid import options');\n"));
        str_buf_push(out, STR("const attrs=opts.with;\n"));
        str_buf_push(out, STR("if(attrs!==undefined){\n"));
        str_buf_push(out, STR("if(attrs===null||typeof attrs!=='object'&&typeof attrs!=='function')throw new "
                              "TypeError('Invalid import attributes');\n"));
        str_buf_push(out, STR("const names=@keys(attrs);let invalid=false;\n"));
        str_buf_push(out, STR("for(let i=0;i<names.length;i++){let k=names[i],v=attrs[k];\n"));
        str_buf_push(out, STR("if(k==='type'&&v==='json')kind=1;else if(k==='type'&&v==='text')kind=2;else "
                              "invalid=true;}\n"));
        str_buf_push(out, STR("if(invalid)throw new TypeError('Unsupported import attributes');\n"));
        str_buf_push(out, STR("}}\n"));
        if (self->runtime_lookup) {
            str_buf_push(out, STR("await 0;const ref=@lookup(from,key,kind);\n"));
            str_buf_push(out,
                         STR("const id=typeof "
                             "ref==='function'?ref()(@ns,@fn,@start,@dynamic,@freeze,@all,@group):ref;\n"));
            str_buf_push(out, STR("if(id===-2)throw new SyntaxError('Invalid module dependency');\n"));
        } else {
            str_buf_push(out, STR("const id=@resolve(from,key,kind);await 0;\n"));
        }
        str_buf_push(out, STR("if(id<0)throw new TypeError('Module not found');\n"));
        str_buf_push(out,
                     STR("if(phase===1)throw new SyntaxError('No source object for a JavaScript module');\n"));
        str_buf_push(out, STR("if(phase===2)throw new TypeError('Deferred import is unavailable');\n"));
        str_buf_push(out, STR("await @start(id);return @ns[id];}\n"));
    }
    for (uint32_t i = self->script_entry ? 1 : 0; i < self->mod_count; i++) {
        loader_emit_module(self, i, out);
    }
    if (self->script_entry) {
        str_buf_push(out, STR("return @dynamic;\n})();\n"));
        self->script_start = out->len;
        str_buf_push_bytes(out, (const uint8_t *)self->mods[0].body.data, self->mods[0].body.len);
    } else {
        str_buf_push(out, STR("return @start(0);\n})()\n"));
    }
}

static void loader_emit_extension(ModuleLoader *self, StrBuf *out, uint32_t first) {
    str_buf_push(out, STR("(function(@ns,@fn,@start,@dynamic,@freeze,@all,@group){\"use strict\";\n"));
    loader_emit_cycles(self, out, first);
    for (uint32_t i = 0; i < first; i++) {
        self->scopes[checked_index(i, 64)].brace_pos = MOD_NONE;
    }
    for (uint32_t i = first; i < self->mod_count; i++) {
        loader_emit_module(self, i, out);
    }
    str_buf_push(out, STR("return "));
    str_buf_number(out, first);
    str_buf_push(out, STR(";})\n"));
}

static void loader_mark_async_modules(ModuleLoader *self, uint32_t first) {
    // The compiler records actual top-level awaits, excluding nested
    // functions and the conditional awaits in generated dependency code.
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t i = 0; i < self->mod_count; i++) {
            if (self->scopes[checked_index(i, 64)].top_await) {
                continue;
            }
            for (uint32_t j = 0; j < self->mods[checked_index(i, 64)].count; j++) {
                if (self->scopes[checked_index(self->mods[checked_index(i, 64)].deps[checked_index(j, 64)], 64)]
                        .top_await) {
                    self->scopes[checked_index(i, 64)].top_await = true;
                    changed = true;
                    break;
                }
            }
        }
    }
    for (uint32_t i = 0; i < self->mod_count; i++) {
        if (i < first || (self->script_entry && i == 0) || self->mods[checked_index(i, 64)].invalid) {
            continue;
        }
        if (self->scopes[checked_index(i, 64)].proto >= self->m->protos_len) {
            loader_fail(self, "missing module body");
            return;
        }
        if (self->scopes[checked_index(i, 64)].top_await) {
            self->m->protos[self->scopes[checked_index(i, 64)].proto].flags |= FN_FLAG_ASYNC;
        }
    }
    if (first == 0 && !self->script_entry) {
        self->m->protos[self->m->entry_proto].flags |= FN_FLAG_MODULE;
    }
}

// Scripts keep their own top-level scope, including any strict
// directive. Only the linked module graph runs inside the factory.
XJS_LOCAL bool loader_needs_loader(ModuleLoader *self, const char *path, const uint8_t *src, uint32_t len,
                                   bool script_only) {
    self->script_entry = false;
    size_t n = strlen(path);
    if (!script_only && n >= 4 && strcmp(&path[n - 4], ".mjs") == 0) {
        return true;
    }
    // Most scripts contain neither keyword. Avoid a redundant lexer
    // pass, including for scripts evaluated through a file host.
    bool keyword = false;
    for (uint32_t i = 0; i + 6 <= len; i++) {
        if ((src[i] == 105 && memcmp(&src[i], "import", 6) == 0) ||
            (!script_only && src[i] == 101 && memcmp(&src[i], "export", 6) == 0)) {
            keyword = true;
            break;
        }
    }
    if (!keyword) {
        return false;
    }
    Compiler lx = {0};
    compiler_set_defaults(&lx);
    lx.src = src;
    lx.src_len = len;
    int32_t prev = TK_SEMI;
    uint32_t depth = 0;
    bool dynamic = false;
    while (!lx.has_error) {
        compiler_next_token(&lx);
        int32_t k = lx.cur.kind;
        if (k == TK_EOF) {
            break;
        }
        if (k == TK_BACKTICK) {
            uint32_t start = lx.pos;
            compiler_skip_template_literal(&lx);
            for (uint32_t i = start; i + 6 <= lx.pos; i++) {
                if (memcmp(&src[i], "import", 6) == 0) {
                    dynamic = true;
                    break;
                }
            }
        }
        if (k == TK_LBRACE || k == TK_LBRACK || k == TK_LPAREN) {
            depth += 1;
        }
        if (prev != TK_DOT && prev != TK_QUEST_DOT) {
            if (script_only && compiler_is_cur_kw(&lx, STR("eval"))) {
                dynamic = true;
            }
            if (!script_only && depth == 0 && k == TK_EXPORT) {
                return true;
            }
            if (k == TK_IMPORT) {
                uint32_t saved = lx.pos;
                int32_t line = lx.line;
                compiler_next_token(&lx);
                if (lx.cur.kind == TK_LPAREN || lx.cur.kind == TK_DOT) {
                    if (lx.cur.kind == TK_DOT) {
                        compiler_next_token(&lx);
                        if (compiler_is_cur_kw(&lx, STR("meta")) && !script_only) {
                            return true;
                        }
                    }
                    dynamic = true;
                } else if (!script_only && depth == 0) {
                    return true;
                }
                lx.pos = saved;
                lx.line = line;
                lx.prev_can_end_expr = false;
            }
        }
        if (depth > 0 && (k == TK_RBRACE || k == TK_RBRACK || k == TK_RPAREN)) {
            depth -= 1;
        }
        prev = k;
    }
    self->script_entry = dynamic;
    return dynamic;
}

// On a syntax error in a lazy dependency discard the partial code
// and emit a rejecting stub. Atom IDs remain interned and stable.
static bool loader_compile_graph(ModuleLoader *self, SharedModule *m, bool script_eval, uint32_t first) {
    loader_propagate_link_errors(self);
    StrBuf bundled = {0};
    if (first != 0) {
        loader_emit_extension(self, &bundled, first);
    } else {
        loader_emit_bundle(self, &bundled);
    }
    if (bundled.failed || self->routes.failed) {
        loader_fail(self, "cannot allocate module bundle");
        str_buf_destroy(&bundled);
        return false;
    }
    Compiler compiler = {0};
    compiler_set_defaults(&compiler);
    compiler.regexp_driver = self->regexp_driver;
    compiler.modules = &self->scopes[0];
    compiler.module_count = self->mod_count;
    compiler.script_start = first != 0 ? MOD_NONE : self->script_start;
    compiler.is_eval_mode = script_eval;
    uint32_t code = m->code_len;
    uint32_t consts = m->consts_len;
    uint32_t globals = m->globals_len;
    uint32_t protos = m->protos_len;
    uint32_t upvals = m->upvals_len;
    uint32_t ics = m->ic_total;
    uint32_t entry = m->entry_proto;
    if (compiler_compile(&compiler, m, (const uint8_t *)bundled.data, bundled.len)) {
        loader_mark_async_modules(self, first);
        str_buf_destroy(&bundled);
        return true;
    }
    m->code_len = code;
    m->consts_len = consts;
    m->globals_len = globals;
    m->protos_len = protos;
    m->upvals_len = upvals;
    m->ic_total = ics;
    m->entry_proto = entry;
    for (uint32_t i = first == 0 ? 1 : first; i < self->mod_count; i++) {
        ModNode *node = &self->mods[checked_index(i, 64)];
        if (node->invalid || compiler.error_pos < self->scopes[checked_index(i, 64)].brace_pos ||
            compiler.error_pos >= node->body_end) {
            continue;
        }
        if (node->required) {
            self->resolution_error = true;
            break;
        }
        node->invalid = true;
        str_buf_destroy(&bundled);
        return false;
    }
    loader_fail(self, &compiler.err_msg[0]);
    str_buf_destroy(&bundled);
    return false;
}

// Only a source-file host installs this resolver. Offline bytecode
// contains its own routes and never needs access to the filesystem.
XJS_LOCAL void loader_attach(ModuleLoader *self, VmIsolate *iso) {
    if (!self->runtime_lookup || !self->dynamic || self->m == NULL) {
        return;
    }
    int32_t slot = module_find_global(self->m, module_intern_cstr(self->m, STR("@lookup")));
    if (slot < 0 || (uint32_t)slot >= iso->globals_len) {
        return;
    }
    self->owner = iso;
    self->resolver = heap_register_host_native(&iso->heap, resolve_import, (void *)self);
    if (self->resolver == MOD_NONE) {
        return;
    }
    iso->globals[(uint32_t)slot] = val_native_func(self->resolver);
}

XJS_LOCAL void loader_detach(ModuleLoader *self) {
    {
        VmIsolate *iso = self->owner;
        if (iso) {
            if (self->resolver != MOD_NONE) {
                iso->heap.host_natives[self->resolver - HOST_NATIVE_BASE].user_data = NULL;
            }
        }
    }
    self->owner = NULL;
}

// Return an existing module id or a compiled function that extends
// the same namespace/job tables. Publication happens in the calling
// JS frame, before any dependency starts evaluating.
static JsVal loader_load_relative(ModuleLoader *self, uint32_t from, JsVal spec, uint8_t kind) {
    if (self->owner == NULL || self->m == NULL || from >= self->mod_count) {
        return val_i32(-1);
    }
    VmIsolate *iso = self->owner;
    SharedModule *m = self->m;
    const uint8_t *src = NULL;
    uint32_t len = 0;
    vm_get_str_slice(iso, spec, &src, &len);
    if (src == NULL || len == 0) {
        return val_i32(-1);
    }
    uint32_t first = self->mod_count;
    self->has_error = false;
    self->resolution_error = false;
    uint32_t id = loader_register_module(self, from, src, len, true, kind);
    if (id == MOD_NONE) {
        return val_i32(-1);
    }
    if (id < first) {
        return val_u32(id);
    }
    for (uint32_t i = first; i < self->mod_count && !self->has_error; i++) {
        loader_scan_module(self, i);
    }
    if (!self->has_error) {
        loader_link(self, first);
    }
    uint32_t entry = m->entry_proto;
    while (!self->has_error) {
        if (loader_compile_graph(self, m, false, first)) {
            break;
        }
    }
    uint32_t proto = m->entry_proto;
    m->entry_proto = entry;
    if (self->has_error) {
        loader_discard_from(self, first);
        return val_i32(-2);
    }
    vm_sync_module(iso, m);
    return val_func(proto);
}

XJS_LOCAL bool loader_compile_entry(ModuleLoader *self, SharedModule *m, const char *entry_path,
                                    const uint8_t *script, uint32_t len) {
    self->m = m;
    self->has_error = false;
    self->resolution_error = false;
    self->dynamic = self->script_entry;
    self->script_start = MOD_NONE;
    self->default_atom = module_intern_cstr(m, STR("default"));
    loader_register_module(self, MOD_NONE, (const uint8_t *)entry_path, (uint32_t)strlen(entry_path), false,
                           MOD_JS);
    for (uint32_t i = 0; i < self->mod_count && !self->has_error; i++) {
        if (i == 0 && script != NULL) {
            loader_scan_source(self, 0, script, len);
        } else {
            loader_scan_module(self, i);
        }
        if (i > 0 && self->has_error) {
            // A scan may discover a static edge into an earlier lazy
            // import. Wait for the complete graph before classifying it.
            self->mods[checked_index(i, 64)].invalid = true;
            self->has_error = false;
            self->resolution_error = false;
        }
    }
    if (self->has_error) {
        return false;
    }
    loader_mark_required(self);
    for (uint32_t i = 1; i < self->mod_count; i++) {
        if (self->mods[checked_index(i, 64)].invalid && self->mods[checked_index(i, 64)].required) {
            self->has_error = true;
            self->resolution_error = true;
            return false;
        }
    }
    loader_link(self, 0);
    while (!self->has_error) {
        if (loader_compile_graph(self, m, script != NULL, 0)) {
            break;
        }
    }
    return !self->has_error;
}

static uint64_t resolve_import(XjsVm *vm, void *data, JsVal receiver, int32_t argc, const JsVal *argv) {
    (void)vm;
    (void)receiver;
    if (data == NULL || argc != 3 || argv == NULL || !val_is_num(argv[0]) || !val_is_str(argv[1]) ||
        !val_is_num(argv[2])) {
        return val_i32(-1);
    }
    ModuleLoader *loader = (ModuleLoader *)data;
    return loader_load_relative(loader, (uint32_t)val_to_i32(argv[0]), argv[1], (uint8_t)val_to_i32(argv[2]));
}
#endif
