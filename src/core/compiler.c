/*
 * XJS Engine
 * src/core/compiler.c    2026-12-30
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

#if !defined(XJS_RUNTIME_ONLY)
static void compiler_fail(Compiler *self, StrView msg);
static bool compiler_adjacent_identifier(Compiler *self, uint32_t pos);
static bool compiler_strict_directive(Compiler *self, bool block);
static int32_t compiler_find_hoisted_fn(Compiler *self, uint32_t atom);
static uint8_t compiler_alloc_ic(Compiler *self, uint32_t atom_id);
static uint32_t compiler_emit(Compiler *self, uint32_t ins);
static void compiler_skip_param_default_expr(Compiler *self);
static void compiler_compile_expr_into(Compiler *self, uint8_t dst);
static void compiler_emit_store_binding(Compiler *self, uint32_t name_atom, uint8_t val_reg);
static void compiler_emit_store_raw(Compiler *self, uint32_t name_atom, uint8_t val_reg);
static void compiler_compile_assign_target(Compiler *self, uint8_t val_reg, uint8_t src, uint8_t operand,
                                           uint8_t op);
static void compiler_compile_assign_pattern(Compiler *self, uint8_t src_reg);
static void compiler_mark_anonymous(Compiler *self, uint32_t start, uint32_t proto);
static void compiler_compile_named_assign(Compiler *self, uint8_t dst, uint32_t name);
static uint32_t compiler_accessor_name(Compiler *self, uint32_t name, bool setter);
static void compiler_compile_assign_into(Compiler *self, uint8_t dst);
static void compiler_compile_prec_into(Compiler *self, uint8_t dst, int min_prec);
static void compiler_compile_call_args_or_spread(Compiler *self, uint8_t call_base, uint8_t recv_reg,
                                                 bool is_method, bool is_construct, uint8_t dst, bool is_super);
static void compiler_compile_unary_into(Compiler *self, uint8_t dst);
static uint32_t compiler_constant(Compiler *self, JsVal value);
static void compiler_emit_constant(Compiler *self, uint8_t op, uint8_t dst, uint32_t index);
static void compiler_emit_load_int(Compiler *self, uint8_t dst, int64_t v);
static bool compiler_top_temporary(Compiler *self, uint8_t dst);
static void compiler_compile_postfix_into(Compiler *self, uint8_t dst);
static void compiler_compile_postfix_tail(Compiler *self, uint8_t dst, uint32_t start);
static void compiler_compile_tagged_template(Compiler *self, uint8_t dst, uint32_t method_atom, bool is_method);
static void compiler_emit_load_var(Compiler *self, uint32_t atom, uint8_t dst, bool safe);
static void compiler_emit_load_binding(Compiler *self, uint32_t atom, uint8_t dst);
static void compiler_emit_load_raw(Compiler *self, uint32_t atom, uint8_t dst);
static void compiler_compile_primary_into(Compiler *self, uint8_t dst);
static void compiler_compile_function_block(Compiler *self);
static bool compiler_binding_identifier(Compiler *self, bool allow_let);
static uint8_t compiler_using_kind(Compiler *self, bool loop);
static void compiler_compile_scanned_block(Compiler *self);
static uint8_t compiler_pattern_tmp(Compiler *self, uint32_t atom, bool is_const);
static void compiler_init_pattern(Compiler *self, uint32_t atom, uint8_t tmp);
static void compiler_compile_binding_pattern(Compiler *self, uint8_t src_reg, bool is_const);
static void compiler_prescan_loop_bindings(Compiler *self, uint8_t kind);
static void compiler_compile_nested_fn_decl(Compiler *self, bool is_async);
static void compiler_finish_statement(Compiler *self);
static void compiler_clear_completion(Compiler *self);
static void compiler_compile_stmt(Compiler *self, uint8_t context);
static void compiler_skip_function_decl(Compiler *self, bool scanning);

static void token_set_defaults(Token *self) {
    self->line = 1;
    self->before = 1;
}

// The lexer owns one cursor. Lookahead needs a snapshot, never an alias.
static inline void token_write(Token *self, int32_t k, uint32_t offset, uint32_t size, int32_t ln,
                               int64_t integer, double number) {
    self->kind = k;
    self->start = offset;
    self->len = size;
    self->line = ln;
    self->ival = integer;
    self->fval = number;
}

XJS_LOCAL void token_copy_from(Token *self, Token *src) {
    *self = *src;
}

XJS_LOCAL void module_scope_set_defaults(ModuleScope *self) {
    self->namespace_pos = 0xFFFFFFFFu;
    self->proto = 0xFFFFFFFFu;
}

XJS_LOCAL int32_t module_scope_find(ModuleScope *self, uint32_t name, bool imported) {
    for (uint32_t i = 0; i < self->count; i++) {
        if (self->bindings[i].name == name && self->bindings[i].imported == imported) {
            return (int32_t)i;
        }
    }
    return -1;
}

XJS_LOCAL bool module_scope_append(ModuleScope *self, ModuleBinding *binding) {
    if (self->count == self->capacity) {
        uint32_t cap = self->capacity == 0 ? 8 : self->capacity * 2;
        if (cap > 65536) {
            return false;
        }
        void *p = realloc((void *)self->bindings, (size_t)cap * sizeof(ModuleBinding));
        if (p != NULL) {
            self->bindings = (ModuleBinding *)p;
            self->capacity = cap;
        } else {
            return false;
        }
    }
    self->bindings[self->count] = *binding;
    self->count += 1;
    return true;
}

static void scope_reset(FuncScope *self, uint32_t pidx, uint32_t satom, uint32_t sup_atom, uint8_t ar) {
    self->proto_idx = pidx;
    self->anonymous_end = 0;
    self->member_end = 0;
    self->optional_end = 0;
    self->deleting = false;
    self->delete_target = 255;
    self->oom = false;
    self->line_count = 0;
    self->self_atom = satom;
    self->self_referenced = false;
    self->super_atom = sup_atom;
    self->arity = ar;
    self->is_async = false;
    self->is_generator = false;
    self->is_arrow = false;
    self->has_rest = false;
    self->has_args = false;
    self->local_updates = false;
    self->is_derived_ctor = false;
    self->this_reg = 255;
    self->emitted_super = false;
    self->static_method = false;
    self->class_initializer = false;
    self->in_params = false;
    self->module_slot = 0;
    self->ctor_init_reg = 0xFFFFFFFFu;
    self->code_len = 0;
    self->ic_count = 0;
    self->upval_count = 0;
    self->reg_top = 0;
    self->max_regs = 0;
    self->local_limit = 0;
    memset(self->captured_regs, 0, sizeof(self->captured_regs));
    self->scope_depth = 0;
    self->local_count = 0;
    self->spill_count = 0;
    self->spill_reg = 255;
    self->callee_init = 0;
    self->eval_result = 255;
    self->hoisted_fn_count = 0;
    self->loop_depth = 0;
    self->handler_depth = 0;
    self->in_body = false;
}

static void scope_free_buffers(FuncScope *self) {
    for (uint32_t i = 0; i < 16; i++) {
        LoopPatch *p = self->loops[checked_index(i, 16)].patches;
        if (p) {
            free(p);
        }
    }
    {
        uint32_t *p = self->code_buf;
        if (p) {
            free(p);
            self->code_buf = NULL;
        }
    }
    {
        uint32_t *p = self->ic_buf;
        if (p) {
            free(p);
            self->ic_buf = NULL;
        }
    }
    {
        SpillVar *p = self->spills;
        if (p) {
            free(p);
            self->spills = NULL;
        }
    }
    {
        NestedFn *p = self->nested_fns;
        if (p) {
            free(p);
            self->nested_fns = NULL;
        }
    }
    if (self->line_pcs) {
        free(self->line_pcs);
        self->line_pcs = NULL;
    }
    if (self->line_nums) {
        free(self->line_nums);
        self->line_nums = NULL;
    }
    self->line_count = 0;
    self->line_cap = 0;
    self->code_len = 0;
    self->code_cap = 0;
    self->ic_count = 0;
    self->ic_cap = 0;
    self->spill_count = 0;
    self->spill_cap = 0;
    self->hoisted_fn_count = 0;
    self->hoisted_fn_cap = 0;
}

static uint32_t scope_emit(FuncScope *self, uint32_t ins) {
    if (self->oom) {
        return 0;
    }
    if (self->code_len + 1 > self->code_cap) {
        uint32_t ncap = self->code_cap == 0 ? 64 : self->code_cap * 2;
        uint32_t *nb = (uint32_t *)realloc((void *)self->code_buf, (size_t)ncap * sizeof(uint32_t));
        if (nb == NULL) {
            self->oom = true;
            return 0;
        }
        self->code_buf = nb;
        self->code_cap = ncap;
    }
    uint32_t idx = self->code_len;
    self->code_buf[idx] = ins;
    self->code_len += 1;
    return idx;
}

static uint8_t scope_add_ic(FuncScope *self, uint32_t atom_id) {
    if (self->oom) {
        return 255;
    }
    if (self->ic_count >= 128) {
        for (uint16_t i = 0; i < self->ic_count; i++) {
            if (self->ic_buf[i] == atom_id) {
                return (uint8_t)i;
            }
        }
    }
    if (self->ic_count >= 255) {
        return 255;
    }
    if (self->ic_count + 1 > self->ic_cap) {
        uint16_t ncap = self->ic_cap == 0 ? 16 : self->ic_cap * 2;
        uint32_t *nb = (uint32_t *)realloc((void *)self->ic_buf, (size_t)ncap * sizeof(uint32_t));
        if (nb == NULL) {
            self->oom = true;
            return 255;
        }
        self->ic_buf = nb;
        self->ic_cap = ncap;
    }
    uint8_t idx = (uint8_t)self->ic_count;
    self->ic_buf[self->ic_count] = atom_id;
    self->ic_count += 1;
    return idx;
}

static int32_t scope_add_upval(FuncScope *self, uint8_t is_local, uint8_t index) {
    for (uint16_t i = 0; i < self->upval_count; i++) {
        if (self->upvals[checked_index(i, 256)].is_local == is_local &&
            self->upvals[checked_index(i, 256)].index == index) {
            return (int32_t)i;
        }
    }
    if (self->upval_count >= 256) {
        return -1;
    }
    uint16_t id = self->upval_count;
    UpvalDesc record = {0};
    record.is_local = is_local;
    record.index = index;
    record.pad = 0;
    self->upvals[checked_index(id, 256)] = record;
    self->upval_count += 1;
    return (int32_t)id;
}

XJS_LOCAL void compiler_set_defaults(Compiler *self) {
    self->oom = false;
    self->base_line = 0;
    self->file_atom = 0xFFFFFFFFu;
    self->source_atom = 0xFFFFFFFFu;
    self->line = 1;
    token_set_defaults(&self->cur);
    self->script_start = 0xFFFFFFFFu;
    self->sp = -1;
    self->pending_label = 0xFFFFFFFFu;
}

XJS_LOCAL bool compiler_is_cur_async(Compiler *self) {
    return self->cur.kind == TK_IDENT && compiler_match_kw(self, self->cur.start, self->cur.len, STR("async"));
}

XJS_LOCAL bool compiler_is_cur_kw(Compiler *self, StrView kw) {
    return self->cur.kind == TK_IDENT && compiler_match_kw(self, self->cur.start, self->cur.len, kw);
}

XJS_LOCAL bool compiler_is_prop_name_tok(int32_t k) {
    return k == TK_IDENT || k == TK_ESCAPED_WORD || (k >= TK_LET && k <= TK_THIS) ||
           (k >= TK_SUPER && k <= TK_AWAIT) || (k >= TK_IN && k <= TK_EXPORT);
}

static uint32_t compiler_intern_priv_atom(Compiler *self, uint32_t start, uint32_t len) {
    if (self->class_priv_depth == 0) {
        compiler_fail(self, STR("private name outside class"));
        return 0;
    }
    return compiler_intern_escaped_str(self, start, len, false, false, false);
}

static FuncScope *compiler_fs(Compiler *self) {
    return self->scopes[checked_index((uint32_t)self->sp, 64)].ptr;
}

static void compiler_fail(Compiler *self, StrView msg) {
    if (!self->has_error) {
        self->has_error = true;
        self->error_pos = self->cur.start;
        uint32_t cs = self->cur.start >= 16 ? self->cur.start - 16 : 0;
        uint32_t ce = self->cur.start + 24 < self->src_len ? self->cur.start + 24 : self->src_len;
        snprintf(&self->err_msg[0], 256, "line %d: %.*s near '%.*s'", (int)self->line, (int)msg.len,
                 (const char *)msg.ptr, (int)(ce - cs), (const char *)&self->src[cs]);
    }
}

static bool compiler_in_module_code(Compiler *self) {
    return self->module_count != 0 && self->pos < self->script_start;
}

// Bit 1: ASCII/high-byte ident start ('$', '_', 'A'-'Z', 'a'-'z', >= 0x80)
// Bit 2: ident part (Bit 1 | '0'-'9')
static const uint8_t k_ident_lut[256] = {
    0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
    0,0,0,0,3,0,0,0, 0,0,0,0,0,0,0,0, 2,2,2,2,2,2,2,2, 2,2,0,0,0,0,0,0,
    0,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,0,0,0,0,3,
    0,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,0,0,0,0,0,
    3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3,
    3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3,
};

static inline bool compiler_is_ident_start(Compiler *self, uint8_t c) {
    return (k_ident_lut[c] & 1u) != 0 || (c == (uint8_t)'@' && compiler_in_module_code(self));
}

static inline bool compiler_is_ident_part(Compiler *self, uint8_t c) {
    return (k_ident_lut[c] & 2u) != 0 || (c == (uint8_t)'@' && compiler_in_module_code(self));
}

static void compiler_bigint_token(Compiler *self, uint32_t start, uint32_t prefix, int32_t line) {
    token_write(&self->cur, TK_BIGINT, start, self->pos - start, line, 0, 0.0);
    uint32_t end = self->pos - 1;
    uint32_t first = start + prefix;
    if (end == first || (prefix == 0 && self->src[first] == 48 && end > first + 1) ||
        compiler_adjacent_identifier(self, self->pos)) {
        compiler_fail(self, STR("Invalid BigInt literal"));
        return;
    }
    for (uint32_t i = first; i < end; i++) {
        if (self->src[i] == 95 && (i == first || i + 1 == end || self->src[i - 1] == 95)) {
            compiler_fail(self, STR("Invalid BigInt separator"));
            return;
        }
    }
}

static inline bool compiler_is_digit(uint8_t c) {
    return c >= (uint8_t)'0' && c <= (uint8_t)'9';
}

static inline int32_t compiler_hex_val(uint8_t c) {
    if (c >= (uint8_t)'0' && c <= (uint8_t)'9') {
        return c - (uint8_t)'0';
    }
    if (c >= (uint8_t)'a' && c <= (uint8_t)'f') {
        return c - (uint8_t)'a' + 10;
    }
    if (c >= (uint8_t)'A' && c <= (uint8_t)'F') {
        return c - (uint8_t)'A' + 10;
    }
    return -1;
}

XJS_HOT_INLINE bool compiler_match_kw(Compiler *self, uint32_t start, uint32_t len, StrView kw) {
    if ((size_t)len != kw.len) {
        return false;
    }
    return memcmp(&self->src[start], kw.ptr, kw.len) == 0;
}

// Keep byte offsets for lookahead and diagnostics, but compare escaped
// identifiers by their decoded spelling throughout the compiler.
XJS_LOCAL uint32_t compiler_current_atom(Compiler *self) {
    if (self->cur.ival > 0 &&
        (self->cur.kind == TK_IDENT || self->cur.kind == TK_ESCAPED_WORD || self->cur.kind == TK_PRIV_IDENT)) {
        return (uint32_t)(self->cur.ival - 1);
    }
    return module_intern_atom(self->mod, &self->src[self->cur.start], self->cur.len);
}

static uint32_t compiler_identifier_escape(Compiler *self) {
    self->pos += 1;
    if (self->pos >= self->src_len || self->src[self->pos] != 117) {
        return UTF_END;
    }
    self->pos += 1;
    bool braces = self->pos < self->src_len && self->src[self->pos] == 123;
    if (braces) {
        self->pos += 1;
    }
    uint32_t begin = self->pos;
    uint32_t cp = 0;
    while (self->pos < self->src_len && (braces || self->pos - begin < 4)) {
        int32_t digit = compiler_hex_val(self->src[self->pos]);
        if (digit < 0) {
            break;
        }
        if (cp > 0x10FFFu) {
            return UTF_END;
        }
        cp = cp << 4 | (uint32_t)digit;
        self->pos += 1;
    }
    if (braces) {
        if (self->pos == begin || self->pos >= self->src_len || self->src[self->pos] != 125) {
            return UTF_END;
        }
        self->pos += 1;
    } else if (self->pos - begin != 4) {
        return UTF_END;
    }
    return cp;
}

static bool compiler_scan_identifier(Compiler *self) {
    const uint8_t *src = self->src;
    uint32_t src_len = self->src_len;
    uint32_t begin = self->pos;
    if (begin < src_len && src[begin] < 128 && src[begin] != 92 && compiler_is_ident_start(self, src[begin])) {
        uint32_t p = begin + 1u;
        while (p < src_len) {
            uint8_t c = src[p];
            if (c >= 128 || c == 92) {
                break;
            }
            if (!compiler_is_ident_part(self, c)) {
                self->pos = p;
                return false;
            }
            p += 1u;
        }
        self->pos = p;
        if (p >= src_len) {
            return false;
        }
    }
    bool escaped = false;
    while (self->pos < self->src_len) {
        uint8_t c = self->src[self->pos];
        bool first = self->pos == begin;
        if (c < 128 && c != 92) {
            if (!compiler_is_ident_part(self, c)) {
                break;
            }
            self->pos += 1;
            continue;
        }
        uint32_t cp = 0;
        if (c == 92) {
            escaped = true;
            cp = compiler_identifier_escape(self);
        } else {
            uint32_t next = self->pos;
            cp = utf8_next(self->src, self->src_len, &next);
            if (js_whitespace(cp)) {
                break;
            }
            self->pos = next;
        }
        if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu) || js_whitespace(cp) ||
            (cp < 128 ? (cp == 64 || !(first ? compiler_is_ident_start(self, (uint8_t)cp)
                                             : compiler_is_ident_part(self, (uint8_t)cp)))
                      : xjs_rx_identifier(self->regexp_driver, cp, first ? 1 : 0) == 0)) {
            compiler_fail(self, STR("invalid identifier character"));
            break;
        }
    }
    return escaped;
}

XJS_LOCAL bool compiler_match_atom(Compiler *self, uint32_t atom, StrView word) {
    return module_atom_len(self->mod, atom) == word.len &&
           memcmp(module_atom_ptr(self->mod, atom), word.ptr, word.len) == 0;
}

static bool compiler_escaped_keyword(Compiler *self, uint32_t atom, bool strict) {
    uint32_t n = module_atom_len(self->mod, atom);
    if (n > 10 || n < 2) {
        return false;
    }
    char word[13] = {0};
    word[0] = ' ';
    memcpy(&word[1], module_atom_ptr(self->mod, atom), (size_t)n);
    word[checked_index((n + 1), 13)] = ' ';
    word[checked_index((n + 2), 13)] = (char)0;
    if (strstr(" break case catch class const continue debugger default delete do else enum export extends "
               "false finally for function if import in instanceof new null return super switch this throw "
               "true try typeof var void while with ",
               word) != NULL) {
        return true;
    }
    if (self->sp >= 0) {
        if ((strict || compiler_fs(self)->strict) &&
            strstr(" implements interface let package private protected public static yield ", word) != NULL) {
            return true;
        }
        if (compiler_fs(self)->is_generator && strstr(" yield ", word) != NULL) {
            return true;
        }
        if ((compiler_fs(self)->is_async || compiler_in_module_code(self)) && strstr(" await ", word) != NULL) {
            return true;
        }
    }
    return false;
}

static void compiler_skip_comment(Compiler *self, bool block) {
    while (self->pos < self->src_len) {
        uint8_t c = self->src[self->pos];
        if (block && c == 42 && self->pos + 1 < self->src_len && self->src[self->pos + 1] == 47) {
            self->pos += 2;
            return;
        }
        bool separator = c == 0xE2u && self->pos + 2 < self->src_len && self->src[self->pos + 1] == 0x80u &&
                         (self->src[self->pos + 2] == 0xA8u || self->src[self->pos + 2] == 0xA9u);
        if (c == 10 || c == 13 || separator) {
            if (!block) {
                return;
            }
            self->line += 1;
            self->pos += separator ? 3 : 1;
            if (c == 13 && self->pos < self->src_len && self->src[self->pos] == 10) {
                self->pos += 1;
            }
        } else {
            self->pos += 1;
        }
    }
    if (block) {
        compiler_fail(self, STR("unterminated comment"));
    }
}

static inline void compiler_skip_ws_and_comments(Compiler *self) {
    while (self->pos < self->src_len) {
        uint8_t c = self->src[self->pos];
        if (c == (uint8_t)' ' || c == (uint8_t)'\t' || c == 0x0Cu || c == 0x0Bu) {
            self->pos += 1;
        } else if (c == 13) {
            self->pos += 1;
            if (self->pos >= self->src_len || self->src[self->pos] != 10) {
                self->line += 1;
            }
        } else if (c == (uint8_t)'\n') {
            self->pos += 1;
            self->line += 1;
        } else if (c >= 128) {
            uint32_t next = self->pos;
            uint32_t cp = utf8_next(self->src, self->src_len, &next);
            if (!js_whitespace(cp)) {
                break;
            }
            if (cp == 0x2028u || cp == 0x2029u) {
                self->line += 1;
            }
            self->pos = next;
        } else if (c == (uint8_t)'<' && self->pos + 3 < self->src_len &&
                   self->src[self->pos + 1] == (uint8_t)'!' && self->src[self->pos + 2] == (uint8_t)'-' &&
                   self->src[self->pos + 3] == (uint8_t)'-') {
            if (compiler_in_module_code(self)) {
                compiler_fail(self, STR("HTML comments are not permitted in modules"));
                return;
            }
            self->pos += 4;
            compiler_skip_comment(self, false);
        } else if (c == (uint8_t)'#' && self->pos == 0 && self->pos + 1 < self->src_len &&
                   self->src[self->pos + 1] == (uint8_t)'!') {
            compiler_skip_comment(self, false);
        } else if (c == (uint8_t)'/' && self->pos + 1 < self->src_len &&
                   (self->src[self->pos + 1] == (uint8_t)'/' || self->src[self->pos + 1] == (uint8_t)'*')) {
            self->pos += 2;
            compiler_skip_comment(self, self->src[self->pos - 1] == (uint8_t)'*');
        } else {
            break;
        }
    }
}

static bool compiler_regex_line_break(Compiler *self, uint32_t p) {
    uint8_t c = self->src[p];
    return c == 10 || c == 13 ||
           (c == 0xE2 && p + 2 < self->src_len && self->src[p + 1] == 0x80 &&
            (self->src[p + 2] == 0xA8 || self->src[p + 2] == 0xA9));
}

static bool compiler_scan_regex_at(Compiler *self, uint32_t start, uint32_t *out_pat_start,
                                   uint32_t *out_pat_len, uint32_t *out_flags_start, uint32_t *out_flags_len) {
    uint32_t p = start + 1;
    bool in_class = false;
    while (p < self->src_len) {
        uint8_t ch = self->src[p];
        if (compiler_regex_line_break(self, p)) {
            return false;
        }
        if (ch == 92 && p + 1 < self->src_len) {
            if (compiler_regex_line_break(self, p + 1)) {
                return false;
            }
            p += 2;
            continue;
        }
        if (ch == (uint8_t)'[') {
            in_class = true;
            p += 1;
            continue;
        }
        if (ch == (uint8_t)']') {
            in_class = false;
            p += 1;
            continue;
        }
        if (ch == (uint8_t)'/' && !in_class) {
            *out_pat_start = start + 1;
            *out_pat_len = p - (start + 1);
            p += 1;
            uint32_t fs = p;
            while (p < self->src_len && self->src[p] < 128 && compiler_is_ident_part(self, self->src[p])) {
                p += 1;
            }
            if (compiler_adjacent_identifier(self, p)) {
                compiler_fail(self, STR("invalid regular expression flag"));
                return false;
            }
            *out_flags_start = fs;
            *out_flags_len = p - fs;
            self->pos = p;
            return true;
        }
        p += 1;
    }
    return false;
}

// Bit 1: token can end an expression (subsequent '/' is division, not regex).
// Bit 2: token prevents a statement-level declaration immediately after it.
static const uint8_t k_tok_flags[128] = {
    [TK_INT] = 1,      [TK_FLOAT] = 1,    [TK_STR] = 1,         [TK_IDENT] = 1,      [TK_PRIV_IDENT] = 1,
    [TK_BIGINT] = 1,   [TK_REGEX] = 1,    [TK_TRUE] = 1,        [TK_FALSE] = 1,      [TK_NULL] = 1,
    [TK_UNDEFINED] = 1,[TK_THIS] = 1,     [TK_RPAREN] = 1,      [TK_RBRACK] = 1,     [TK_PLUSPLUS] = 1,
    [TK_MINUSMINUS] = 1,[TK_SUPER] = 1,   [TK_BACKTICK] = 1,
    [TK_DOT] = 2,      [TK_QUEST_DOT] = 2,[TK_ASSIGN] = 2,      [TK_COMMA] = 2,      [TK_COLON] = 2,
    [TK_RETURN] = 2,   [TK_QUEST] = 2,    [TK_OR] = 2,          [TK_AND] = 2,        [TK_QUEST_QUEST] = 2,
    [TK_NOT] = 2,      [TK_PLUS] = 2,     [TK_MINUS] = 2,       [TK_VOID] = 2,       [TK_TYPEOF] = 2,
    [TK_AWAIT] = 2,    [TK_NEW] = 2,      [TK_LPAREN] = 2,      [TK_LBRACK] = 2,     [TK_ARROW] = 2,
};

static inline void compiler_update_can_end_expr(Compiler *self, int32_t k) {
    self->prev_can_end_expr = (uint32_t)k < 128u && (k_tok_flags[k] & 1u) != 0;
}

static bool compiler_adjacent_identifier(Compiler *self, uint32_t pos) {
    if (pos >= self->src_len) {
        return false;
    }
    uint8_t c = self->src[pos];
    if (c < 128) {
        return compiler_is_ident_part(self, c) || c == 92;
    }
    uint32_t next = pos;
    uint32_t cp = utf8_next(self->src, self->src_len, &next);
    return !js_whitespace(cp);
}

// Each component has its own digit run. A separator must be between
// two digits of that run, never next to a prefix, point or exponent.
static bool compiler_scan_digits(Compiler *self, uint32_t base, bool separators) {
    uint32_t first = self->pos;
    bool after_digit = false;
    while (self->pos < self->src_len) {
        uint8_t c = self->src[self->pos];
        if (c == 95) {
            if (!separators || !after_digit) {
                compiler_fail(self, STR("Invalid numeric separator"));
            }
            after_digit = false;
        } else {
            int32_t digit = compiler_hex_val(c);
            if (digit < 0 || (uint32_t)digit >= base) {
                break;
            }
            after_digit = true;
        }
        self->pos += 1;
    }
    if (self->pos == first) {
        return false;
    }
    if (!after_digit) {
        compiler_fail(self, STR("Trailing numeric separator"));
    }
    return true;
}

static void compiler_radix_token(Compiler *self, uint32_t start, uint32_t prefix, uint32_t bits, int32_t line) {
    uint32_t len = self->pos - start;
    JsVal value = radix_number(&self->src[start + prefix], len - prefix, bits, true);
    if (val_is_i32(value)) {
        token_write(&self->cur, TK_INT, start, len, line, (int64_t)val_as_i32(value), 0.0);
    } else {
        token_write(&self->cur, TK_FLOAT, start, len, line, 0, val_as_f64(value));
    }
}

static void compiler_numeric_token(Compiler *self, uint32_t start, int32_t line) {
    uint8_t c = self->src[start];
    bool legacy = false;
    if (c == 48 && start + 1 < self->src_len) {
        uint32_t next = (uint32_t)self->src[start + 1] | 32u;
        uint32_t bits = next == 120 ? 4u : (next == 98 ? 1u : (next == 111 ? 3u : 0u));
        if (bits != 0) {
            self->pos += 2;
            if (!compiler_scan_digits(self, 1u << bits, true)) {
                compiler_fail(self, STR("Missing digits after numeric prefix"));
            }
            if (self->pos < self->src_len && self->src[self->pos] == 110) {
                self->pos += 1;
                compiler_bigint_token(self, start, 2, line);
            } else {
                if (compiler_adjacent_identifier(self, self->pos)) {
                    compiler_fail(self, STR("Invalid base-prefixed integer"));
                }
                if (self->skip_num_parse) {
                    token_write(&self->cur, TK_INT, start, self->pos - start, line, 0, 0.0);
                } else {
                    compiler_radix_token(self, start, 2, bits, line);
                }
            }
            return;
        }
        legacy = compiler_is_digit(self->src[start + 1]);
    }
    if (legacy && (compiler_in_module_code(self) || self->class_priv_depth != 0 ||
                   (self->sp >= 0 ? compiler_fs(self)->strict : self->script_strict))) {
        compiler_fail(self, STR("Leading zero in strict mode"));
    }
    bool octal = legacy;
    if (c != 46) {
        compiler_scan_digits(self, 10, c != 48);
        if (legacy) {
            for (uint32_t i = start + 1; i < self->pos; i++) {
                if (self->src[i] >= 56) {
                    octal = false;
                    break;
                }
            }
        }
    }
    bool is_float = false;
    if (!octal && self->pos < self->src_len && self->src[self->pos] == 46) {
        is_float = true;
        self->pos += 1;
        compiler_scan_digits(self, 10, true);
    }
    if (!octal && self->pos < self->src_len && (self->src[self->pos] == 101 || self->src[self->pos] == 69)) {
        is_float = true;
        self->pos += 1;
        if (self->pos < self->src_len && (self->src[self->pos] == 43 || self->src[self->pos] == 45)) {
            self->pos += 1;
        }
        if (!compiler_scan_digits(self, 10, true)) {
            compiler_fail(self, STR("Missing exponent digits"));
        }
    }
    if (self->pos < self->src_len && self->src[self->pos] == 110) {
        self->pos += 1;
        compiler_bigint_token(self, start, 0, line);
        if (is_float) {
            compiler_fail(self, STR("Invalid BigInt literal"));
        }
        return;
    }
    if (compiler_adjacent_identifier(self, self->pos)) {
        compiler_fail(self, STR("Invalid character after number"));
    }
    if (self->skip_num_parse) {
        token_write(&self->cur, is_float ? TK_FLOAT : TK_INT, start, self->pos - start, line, 0, 0.0);
        return;
    }
    if (octal) {
        compiler_radix_token(self, start, 0, 3, line);
        return;
    }
    uint32_t nlen = self->pos - start;
    if (!is_float && nlen <= 9) {
        int64_t iv = 0;
        bool has_sep = false;
        for (uint32_t pi = start; pi < self->pos; pi++) {
            uint8_t dc = self->src[pi];
            if (dc == (uint8_t)'_') {
                has_sep = true;
                continue;
            }
            iv = iv * 10 + (int64_t)(dc - (uint8_t)'0');
        }
        (void)has_sep;
        token_write(&self->cur, TK_INT, start, nlen, line, iv, 0.0);
        return;
    }
    char local[64];
    char *nbuf = &local[0];
    if (nlen >= 64) {
        void *p = malloc((size_t)nlen + 1);
        if (p == NULL) {
            compiler_fail(self, STR("Number literal out of memory"));
            return;
        }
        nbuf = (char *)p;
    }
    uint32_t ni = 0;
    for (uint32_t pi = start; pi < self->pos; pi++) {
        if (self->src[pi] != (uint8_t)'_') {
            nbuf[ni] = (char)self->src[pi];
            ni += 1;
        }
    }
    nbuf[ni] = '\0';
    if (is_float || ni > 10) {
        token_write(&self->cur, TK_FLOAT, start, nlen, line, 0, strtod(nbuf, NULL));
    } else {
        int64_t iv = strtoll(nbuf, NULL, 10);
        if (iv > 2147483647) {
            token_write(&self->cur, TK_FLOAT, start, nlen, line, 0, (double)iv);
        } else {
            token_write(&self->cur, TK_INT, start, nlen, line, iv, 0.0);
        }
    }
    if (nlen >= 64) {
        free(nbuf);
    }
}

XJS_LOCAL void compiler_next_token(Compiler *self) {
    self->cur.leading = self->pos;
    self->cur.before = self->line;
    compiler_skip_ws_and_comments(self);
    if (self->pos >= self->src_len) {
        token_write(&self->cur, TK_EOF, self->pos, 0, self->line, 0, 0.0);
        self->prev_can_end_expr = false;
        return;
    }
    uint32_t start = self->pos;
    int32_t line = self->line;
    uint8_t c = self->src[self->pos];
    // Numeric literals (including leading dot `.5`, hex `0x`, bin `0b`, oct `0o`, `_` sep, `n` BigInt)
    if (compiler_is_digit(c) ||
        (c == (uint8_t)'.' && self->pos + 1 < self->src_len && compiler_is_digit(self->src[self->pos + 1]))) {
        compiler_numeric_token(self, start, line);
        self->prev_can_end_expr = true;
        return;
    }
    if (c == (uint8_t)'"' || c == (uint8_t)'\'') {
        uint8_t quote = c;
        self->pos += 1;
        uint32_t str_start = self->pos;
        while (self->pos < self->src_len && self->src[self->pos] != quote) {
            if (self->src[self->pos] == (uint8_t)'\\' && self->pos + 1 < self->src_len) {
                if (self->src[self->pos + 1] == (uint8_t)'\n') {
                    self->line += 1;
                }
                self->pos += 2;
            } else {
                if (self->src[self->pos] == (uint8_t)'\n') {
                    self->line += 1;
                }
                self->pos += 1;
            }
        }
        uint32_t slen = self->pos - str_start;
        if (self->pos < self->src_len) {
            self->pos += 1;
        } else {
            compiler_fail(self, STR("unterminated string"));
        }
        token_write(&self->cur, TK_STR, str_start, slen, line, 0, 0.0);
        self->prev_can_end_expr = true;
        return;
    }
    // Private class identifier including the leading '#'.
    if (c == (uint8_t)'#' && self->pos + 1 < self->src_len &&
        (compiler_is_ident_start(self, self->src[self->pos + 1]) || self->src[self->pos + 1] == 92)) {
        self->pos += 1;
        bool escaped = compiler_scan_identifier(self);
        uint32_t len = self->pos - start;
        int64_t data = 0;
        if (escaped && self->mod != NULL && !self->has_error) {
            uint32_t atom = compiler_intern_escaped_str(self, start, len, false, false, false);
            data = (int64_t)atom + 1;
        }
        token_write(&self->cur, TK_PRIV_IDENT, start, len, line, data, 0.0);
        self->prev_can_end_expr = true;
        return;
    }
    if (compiler_is_ident_start(self, c) || c == 92) {
        bool escaped = compiler_scan_identifier(self);
        uint32_t len = self->pos - start;
        if (escaped && self->mod != NULL && !self->has_error) {
            uint32_t atom = compiler_intern_escaped_str(self, start, len, false, false, false);
            int32_t token = compiler_escaped_keyword(self, atom, false) ? TK_ESCAPED_WORD : TK_IDENT;
            if (atom == self->atom_arguments) {
                self->arguments_seen += 1;
            }
            token_write(&self->cur, token, start, len, line, (int64_t)atom + 1, 0.0);
            compiler_update_can_end_expr(self, token);
            return;
        }
        int32_t kind = TK_IDENT;
        if (len >= 2 && len <= 10 && c >= (uint8_t)'a' && c <= (uint8_t)'y') {
            switch (c) {
            case 'a':
                if (len == 5 && compiler_match_kw(self, start, len, STR("await")) &&
                    (compiler_in_module_code(self) ||
                     (self->sp >= 0 && (compiler_fs(self)->is_async || compiler_fs(self)->class_initializer)))) {
                    kind = TK_AWAIT;
                } else if (len == 9 && compiler_match_kw(self, start, len, STR("arguments"))) {
                    self->arguments_seen += 1;
                }
                break;
            case 'b':
                if (len == 5 && compiler_match_kw(self, start, len, STR("break"))) kind = TK_BREAK;
                break;
            case 'c':
                if (len == 5 && compiler_match_kw(self, start, len, STR("const"))) kind = TK_CONST;
                else if (len == 5 && compiler_match_kw(self, start, len, STR("class"))) kind = TK_CLASS;
                else if (len == 5 && compiler_match_kw(self, start, len, STR("catch"))) kind = TK_CATCH;
                else if (len == 4 && compiler_match_kw(self, start, len, STR("case"))) kind = TK_CASE;
                else if (len == 8 && compiler_match_kw(self, start, len, STR("continue"))) kind = TK_CONTINUE;
                break;
            case 'd':
                if (len == 6 && compiler_match_kw(self, start, len, STR("delete"))) kind = TK_DELETE;
                else if (len == 7 && compiler_match_kw(self, start, len, STR("default"))) kind = TK_DEFAULT;
                else if (len == 2 && compiler_match_kw(self, start, len, STR("do"))) kind = TK_DO;
                else if (len == 8 && compiler_match_kw(self, start, len, STR("debugger"))) kind = TK_DEBUGGER;
                break;
            case 'e':
                if (len == 4 && compiler_match_kw(self, start, len, STR("else"))) kind = TK_ELSE;
                else if (len == 7 && compiler_match_kw(self, start, len, STR("extends"))) kind = TK_EXTENDS;
                else if (len == 6 && compiler_match_kw(self, start, len, STR("export"))) kind = TK_EXPORT;
                else if (len == 4 && compiler_match_kw(self, start, len, STR("enum"))) kind = TK_ESCAPED_WORD;
                break;
            case 'f':
                if (len == 8 && compiler_match_kw(self, start, len, STR("function"))) kind = TK_FUNC;
                else if (len == 3 && compiler_match_kw(self, start, len, STR("for"))) kind = TK_FOR;
                else if (len == 5 && compiler_match_kw(self, start, len, STR("false"))) kind = TK_FALSE;
                else if (len == 7 && compiler_match_kw(self, start, len, STR("finally"))) kind = TK_FINALLY;
                break;
            case 'i':
                if (len == 2 && compiler_match_kw(self, start, len, STR("if"))) kind = TK_IF;
                else if (len == 2 && compiler_match_kw(self, start, len, STR("in"))) kind = TK_IN;
                else if (len == 10 && compiler_match_kw(self, start, len, STR("instanceof"))) kind = TK_INSTANCEOF;
                else if (len == 6 && compiler_match_kw(self, start, len, STR("import"))) kind = TK_IMPORT;
                break;
            case 'l':
                if (len == 3 && compiler_match_kw(self, start, len, STR("let"))) kind = TK_LET;
                break;
            case 'n':
                if (len == 4 && compiler_match_kw(self, start, len, STR("null"))) kind = TK_NULL;
                else if (len == 3 && compiler_match_kw(self, start, len, STR("new"))) kind = TK_NEW;
                break;
            case 'r':
                if (len == 6 && compiler_match_kw(self, start, len, STR("return"))) kind = TK_RETURN;
                break;
            case 's':
                if (len == 5 && compiler_match_kw(self, start, len, STR("super"))) kind = TK_SUPER;
                else if (len == 6 && compiler_match_kw(self, start, len, STR("switch"))) kind = TK_SWITCH;
                break;
            case 't':
                if (len == 4 && compiler_match_kw(self, start, len, STR("this"))) kind = TK_THIS;
                else if (len == 4 && compiler_match_kw(self, start, len, STR("true"))) kind = TK_TRUE;
                else if (len == 6 && compiler_match_kw(self, start, len, STR("typeof"))) kind = TK_TYPEOF;
                else if (len == 3 && compiler_match_kw(self, start, len, STR("try"))) kind = TK_TRY;
                else if (len == 5 && compiler_match_kw(self, start, len, STR("throw"))) kind = TK_THROW;
                break;
            case 'v':
                if (len == 3 && compiler_match_kw(self, start, len, STR("var"))) kind = TK_VAR;
                else if (len == 4 && compiler_match_kw(self, start, len, STR("void"))) kind = TK_VOID;
                break;
            case 'w':
                if (len == 5 && compiler_match_kw(self, start, len, STR("while"))) kind = TK_WHILE;
                else if (len == 4 && compiler_match_kw(self, start, len, STR("with"))) kind = TK_WITH;
                break;
            case 'y':
                if (len == 5 && compiler_match_kw(self, start, len, STR("yield")) && self->sp >= 0 &&
                    (compiler_fs(self)->is_generator || compiler_fs(self)->strict)) {
                    kind = TK_YIELD;
                }
                break;
            default:
                break;
            }
        }
        token_write(&self->cur, kind, start, len, line, 0, 0.0);
        compiler_update_can_end_expr(self, kind);
        return;
    }
    self->pos += 1;
    uint8_t n1 = self->pos < self->src_len ? self->src[self->pos] : 0;
    uint8_t n2 = self->pos + 1 < self->src_len ? self->src[self->pos + 1] : 0;
    uint8_t n3 = self->pos + 2 < self->src_len ? self->src[self->pos + 2] : 0;
    int32_t kind = TK_EOF;
    switch (c) {
    case '(': kind = TK_LPAREN; break;
    case ')': kind = TK_RPAREN; break;
    case '{': kind = TK_LBRACE; break;
    case '}': kind = TK_RBRACE; break;
    case '[': kind = TK_LBRACK; break;
    case ']': kind = TK_RBRACK; break;
    case ',': kind = TK_COMMA; break;
    case ';': kind = TK_SEMI; break;
    case ':': kind = TK_COLON; break;
    case '`': kind = TK_BACKTICK; break;
    case '~': kind = TK_BIT_NOT; break;
    case '.':
        if (n1 == (uint8_t)'.' && n2 == (uint8_t)'.') { self->pos += 2; kind = TK_DOTDOTDOT; }
        else kind = TK_DOT;
        break;
    case '?':
        if (n1 == (uint8_t)'?' && n2 == (uint8_t)'=') { self->pos += 2; kind = TK_NULLISH_EQ; }
        else if (n1 == (uint8_t)'?') { self->pos += 1; kind = TK_QUEST_QUEST; }
        else if (n1 == (uint8_t)'.' && !compiler_is_digit(n2)) { self->pos += 1; kind = TK_QUEST_DOT; }
        else kind = TK_QUEST;
        break;
    case '^':
        if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_BIT_XOR_EQ; }
        else kind = TK_BIT_XOR;
        break;
    case '+':
        if (n1 == (uint8_t)'+') { self->pos += 1; kind = TK_PLUSPLUS; }
        else if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_PLUS_EQ; }
        else kind = TK_PLUS;
        break;
    case '-':
        if (n1 == (uint8_t)'-') { self->pos += 1; kind = TK_MINUSMINUS; }
        else if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_MINUS_EQ; }
        else kind = TK_MINUS;
        break;
    case '*':
        if (n1 == (uint8_t)'*' && n2 == (uint8_t)'=') { self->pos += 2; kind = TK_POW_EQ; }
        else if (n1 == (uint8_t)'*') { self->pos += 1; kind = TK_POW; }
        else if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_STAR_EQ; }
        else kind = TK_STAR;
        break;
    case '/':
        if (!self->prev_can_end_expr) {
            uint32_t ps = 0, pl = 0, fs = 0, fl = 0;
            if (compiler_scan_regex_at(self, start, &ps, &pl, &fs, &fl)) {
                token_write(&self->cur, TK_REGEX, start, self->pos - start, line, 0, 0.0);
                self->prev_can_end_expr = true;
                return;
            }
            self->pos = start + 1;
        }
        if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_SLASH_EQ; }
        else kind = TK_SLASH;
        break;
    case '%':
        if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_MOD_EQ; }
        else kind = TK_PERCENT;
        break;
    case '=':
        if (n1 == (uint8_t)'>') { self->pos += 1; kind = TK_ARROW; }
        else if (n1 == (uint8_t)'=') {
            self->pos += 1;
            if (n2 == (uint8_t)'=') { self->pos += 1; kind = TK_EQ; }
            else kind = TK_LOOSE_EQ;
        } else kind = TK_ASSIGN;
        break;
    case '!':
        if (n1 == (uint8_t)'=') {
            self->pos += 1;
            if (n2 == (uint8_t)'=') { self->pos += 1; kind = TK_NE; }
            else kind = TK_LOOSE_NE;
        } else kind = TK_NOT;
        break;
    case '<':
        if (n1 == (uint8_t)'<' && n2 == (uint8_t)'=') { self->pos += 2; kind = TK_SHL_EQ; }
        else if (n1 == (uint8_t)'<') { self->pos += 1; kind = TK_SHL; }
        else if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_LE; }
        else kind = TK_LT;
        break;
    case '>':
        if (n1 == (uint8_t)'>' && n2 == (uint8_t)'>' && n3 == (uint8_t)'=') { self->pos += 3; kind = TK_USHR_EQ; }
        else if (n1 == (uint8_t)'>' && n2 == (uint8_t)'>') { self->pos += 2; kind = TK_USHR; }
        else if (n1 == (uint8_t)'>' && n2 == (uint8_t)'=') { self->pos += 2; kind = TK_SHR_EQ; }
        else if (n1 == (uint8_t)'>') { self->pos += 1; kind = TK_SHR; }
        else if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_GE; }
        else kind = TK_GT;
        break;
    case '&':
        if (n1 == (uint8_t)'&' && n2 == (uint8_t)'=') { self->pos += 2; kind = TK_AND_EQ; }
        else if (n1 == (uint8_t)'&') { self->pos += 1; kind = TK_AND; }
        else if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_BIT_AND_EQ; }
        else kind = TK_BIT_AND;
        break;
    case '|':
        if (n1 == (uint8_t)'|' && n2 == (uint8_t)'=') { self->pos += 2; kind = TK_OR_EQ; }
        else if (n1 == (uint8_t)'|') { self->pos += 1; kind = TK_OR; }
        else if (n1 == (uint8_t)'=') { self->pos += 1; kind = TK_BIT_OR_EQ; }
        else kind = TK_BIT_OR;
        break;
    default:
        if (!self->has_error) {
            self->has_error = true;
            self->error_pos = start;
            uint32_t ctx_s = start >= 16 ? start - 16 : 0;
            uint32_t ctx_e = start + 24 < self->src_len ? start + 24 : self->src_len;
            snprintf(&self->err_msg[0], 256, "line %d: unexpected character 0x%02x near '%.*s'", (int)line,
                     (unsigned)c, (int)(ctx_e - ctx_s), (const char *)&self->src[ctx_s]);
        }
        break;
    }
    token_write(&self->cur, kind, start, self->pos - start, line, 0, 0.0);
    compiler_update_can_end_expr(self, kind);
}

static void compiler_expect(Compiler *self, int32_t kind, StrView msg) {
    if (self->cur.kind != kind) {
        compiler_fail(self, msg);
        return;
    }
    compiler_next_token(self);
}

XJS_LOCAL uint32_t compiler_intern_escaped_str(Compiler *self, uint32_t start, uint32_t len, bool template_text,
                                               bool tagged, bool raw) {
    bool has_esc = false;
    for (uint32_t i = 0; i < len; i++) {
        if ((!raw && self->src[start + i] == 92) || self->src[start + i] == 13 || self->src[start + i] == 10) {
            has_esc = true;
            break;
        }
    }
    if (!has_esc) {
        return module_intern_atom(self->mod, &self->src[start], len);
    }
    void *mem = malloc((size_t)len + 1);
    if (mem == NULL) {
        compiler_fail(self, STR("out of memory decoding string"));
        return 0;
    }
    uint8_t *tmp = (uint8_t *)mem;
    bool invalid = false;
    uint32_t di = 0;
    uint32_t si = 0;
    while (si < len) {
        uint8_t c = self->src[start + si];
        if (c == 13 || c == 10) {
            if (!template_text) {
                invalid = true;
                break;
            }
            tmp[di] = 10;
            di += 1;
            si += 1;
            if (c == 13 && si < len && self->src[start + si] == 10) {
                si += 1;
            }
        } else if (!raw && c == 92 && si + 1 < len) {
            si += 1;
            uint8_t e = self->src[start + si];
            if (e == (uint8_t)'n') {
                tmp[di] = (uint8_t)'\n';
                di += 1;
                si += 1;
            } else if (e == (uint8_t)'r') {
                tmp[di] = (uint8_t)'\r';
                di += 1;
                si += 1;
            } else if (e == (uint8_t)'t') {
                tmp[di] = (uint8_t)'\t';
                di += 1;
                si += 1;
            } else if (e == (uint8_t)'b') {
                tmp[di] = 8u;
                di += 1;
                si += 1;
            } else if (e == (uint8_t)'f') {
                tmp[di] = 12u;
                di += 1;
                si += 1;
            } else if (e == (uint8_t)'v') {
                tmp[di] = 11u;
                di += 1;
                si += 1;
            } else if (compiler_is_digit(e)) {
                bool octal = e != 48 || (si + 1 < len && compiler_is_digit(self->src[start + si + 1]));
                if (octal &&
                    (template_text || (self->sp >= 0 ? compiler_fs(self)->strict : self->script_strict))) {
                    invalid = true;
                    break;
                }
                si += 1;
                if (e >= 56) {
                    tmp[di] = e;
                    di += 1;
                } else {
                    uint32_t unit = (uint32_t)(e - 48);
                    uint32_t more = e <= 51 ? 2 : 1;
                    while (more != 0 && si < len && self->src[start + si] >= 48 &&
                           self->src[start + si] <= 55) {
                        unit = unit * 8 + (uint32_t)(self->src[start + si] - 48);
                        si += 1;
                        more -= 1;
                    }
                    utf8_append(tmp, &di, unit);
                }
            } else if (e == 0xE2 && si + 2 < len && self->src[start + si + 1] == 0x80 &&
                       (self->src[start + si + 2] == 0xA8 || self->src[start + si + 2] == 0xA9)) {
                si += 3;
            } else if (e == (uint8_t)'\n') {
                si += 1;
            } else if (e == (uint8_t)'\r') {
                si += 1;
                if (si < len && self->src[start + si] == (uint8_t)'\n') {
                    si += 1;
                }
            } else if (e == (uint8_t)'x' && si + 2 < len) {
                int32_t h1 = compiler_hex_val(self->src[start + si + 1]);
                int32_t h2 = compiler_hex_val(self->src[start + si + 2]);
                if (h1 >= 0 && h2 >= 0) {
                    utf8_append(tmp, &di, (uint32_t)(h1 << 4 | h2));
                    si += 3;
                } else {
                    invalid = true;
                    break;
                }
            } else if (e == (uint8_t)'u' && si + 1 < len && self->src[start + si + 1] == (uint8_t)'{') {
                uint32_t p2 = si + 2;
                uint32_t cp = 0;
                while (p2 < len && self->src[start + p2] != (uint8_t)'}') {
                    int32_t h = compiler_hex_val(self->src[start + p2]);
                    if (h < 0 || cp > 0x10FFFu) {
                        break;
                    }
                    cp = cp << 4 | (uint32_t)h;
                    p2 += 1;
                }
                if (p2 > si + 2 && p2 < len && self->src[start + p2] == (uint8_t)'}') {
                    utf8_append(tmp, &di, cp);
                    si = p2 + 1;
                } else {
                    invalid = true;
                    break;
                }
            } else if (e == (uint8_t)'u' && si + 4 < len) {
                int32_t h1 = compiler_hex_val(self->src[start + si + 1]);
                int32_t h2 = compiler_hex_val(self->src[start + si + 2]);
                int32_t h3 = compiler_hex_val(self->src[start + si + 3]);
                int32_t h4 = compiler_hex_val(self->src[start + si + 4]);
                if (h1 >= 0 && h2 >= 0 && h3 >= 0 && h4 >= 0) {
                    uint32_t cp = (uint32_t)(((h1 << 12 | h2 << 8) | h3 << 4) | h4);
                    utf8_append(tmp, &di, cp);
                    si += 5;
                } else {
                    invalid = true;
                    break;
                }
            } else if (e == (uint8_t)'u' || e == (uint8_t)'x') {
                invalid = true;
                break;
            } else {
                tmp[di] = e;
                di += 1;
                si += 1;
            }
        } else {
            tmp[di] = c;
            di += 1;
            si += 1;
        }
    }
    if (invalid) {
        if (tagged) {
            uint32_t result = 0xFFFFFFFFu;
            free(mem);
            return result;
        }
        compiler_fail(self, STR("invalid string escape or line break"));
        free(mem);
        return 0;
    }
    if (!raw) {
        di = utf8_pair_surrogates(tmp, di);
    }
    uint32_t result2 = module_intern_atom(self->mod, (const uint8_t *)tmp, di);
    free(mem);
    return result2;
}

static void compiler_free_compile_state(Compiler *self) {
    {
        uint32_t *slots = self->const_slots;
        if (slots) {
            free(slots);
            self->const_slots = NULL;
            self->const_capacity = 0;
        }
    }
    for (uint32_t i = 0; i < self->scopes_len; i++) {
        FuncScope *scope = self->scopes[checked_index(i, 64)].ptr;
        if (scope) {
            scope_free_buffers(scope);
            free(scope);
            self->scopes[checked_index(i, 64)].ptr = NULL;
        }
    }
    self->scopes_len = 0;
    {
        HoistedFn *hp = self->hoisted;
        if (hp) {
            free(hp);
            self->hoisted = NULL;
            self->hoisted_cap = 0;
        }
    }
}

static bool compiler_push_fn_scope(Compiler *self, uint32_t proto_idx, uint32_t self_atom, uint32_t sup_atom,
                                   uint8_t arity) {
    if (self->sp + 1 >= 64) {
        compiler_fail(self, STR("function nesting too deep"));
        return false;
    }
    uint32_t depth = (uint32_t)(self->sp + 1);
    if (depth == self->scopes_len) {
        void *mem = calloc(1, sizeof(FuncScope));
        if (mem == NULL) {
            compiler_fail(self, STR("out of memory allocating function scope"));
            return false;
        }
        self->scopes[checked_index(depth, 64)].ptr = (FuncScope *)mem;
        self->scopes_len += 1;
    }
    bool strict = self->sp >= 0 ? compiler_fs(self)->strict : self->script_strict;
    self->sp += 1;
    scope_reset(compiler_fs(self), proto_idx, self_atom, sup_atom, arity);
    compiler_fs(self)->strict = strict || self->class_priv_depth != 0;
    return true;
}

static bool compiler_branch_op(uint8_t op) {
    return op == OP_JMP || op == OP_JMP_TRUE || op == OP_JMP_FALSE || op == OP_FOR_LT_INC ||
           op == OP_JMP_NOT_NULLISH || op == OP_JMP_NOT_UNDEF || op == OP_TRY_PUSH || op == OP_FINALLY_PUSH ||
           op == OP_LEAVE;
}

static bool compiler_call_or_frame_op(uint8_t op) {
    return op == OP_CALL || op == OP_CALL_DIRECT || op == OP_CALL_METHOD || op == OP_CONSTRUCT ||
           op == OP_SUPER_CALL || op == OP_CALL_BUILTIN || op == OP_CALL_SPREAD ||
           op == OP_CONSTRUCT_SPREAD || op == OP_SUPER_APPLY || op == OP_NEW_PROMISE;
}

static bool compiler_local_unaliased(const FuncScope *f, uint8_t r) {
    if (r >= f->local_limit || r == f->spill_reg || r == f->eval_result || r == f->this_reg) {
        return false;
    }
    if (r < f->arity && f->has_args) {
        return false;
    }
    return (f->captured_regs[r >> 6] & (UINT64_C(1) << (r & 63))) == 0;
}

static bool compiler_ins_writes_reg(uint32_t ins, uint8_t reg) {
    uint8_t op = dec_op(ins);
    uint8_t a = dec_a(ins);
    switch (op) {
    case OP_NOP:
    case OP_CONST_HIGH:
    case OP_JMP:
    case OP_JMP_FALSE:
    case OP_JMP_TRUE:
    case OP_JMP_NOT_NULLISH:
    case OP_JMP_NOT_UNDEF:
    case OP_SET_PROP:
    case OP_SET_ELEM:
    case OP_ARR_PUSH:
    case OP_SET_GLOBAL:
    case OP_RET:
    case OP_RET_UNDEF:
    case OP_SET_UPVAL:
    case OP_DEF_METHOD:
    case OP_TRY_POP:
    case OP_THROW:
    case OP_ARR_SPREAD:
    case OP_OBJ_SPREAD:
    case OP_DEF_STATIC:
    case OP_DEF_GETTER:
    case OP_DEF_SETTER:
    case OP_DEF_STATIC_GET:
    case OP_DEF_STATIC_SET:
    case OP_DEF_COMP_METHOD:
    case OP_DEF_COMP_GET:
    case OP_DEF_COMP_SET:
    case OP_SET_PRIV:
    case OP_INIT_PRIV:
    case OP_DEF_STATIC_COMP:
    case OP_WITH_PUSH:
    case OP_WITH_POP:
    case OP_RETHROW:
    case OP_DEF_CLASS_GET:
    case OP_DEF_CLASS_SET:
    case OP_DEF_CLASS_CGET:
    case OP_DEF_CLASS_CSET:
    case OP_DEF_STATIC_CGET:
    case OP_DEF_STATIC_CSET:
    case OP_SET_PROP_WIDE:
    case OP_CLOSE_UPVALS:
    case OP_CHECK_BINDING:
    case OP_DECLARE_GLOBAL:
    case OP_INIT_GLOBAL:
    case OP_ARR_HOLE:
    case OP_PRIV_WRITE:
    case OP_PRIV_INIT:
    case OP_PRIV_GETTER:
    case OP_PRIV_SETTER:
    case OP_DEF_FIELD:
    case OP_FINALLY_END:
    case OP_LEAVE:
    case OP_ITER_CLOSE:
    case OP_DELEGATE_END:
    case OP_REQUIRE_OBJECT:
    case OP_WITH_SET:
        return false;
    case OP_CALL:
    case OP_CALL_DIRECT:
    case OP_CALL_METHOD:
    case OP_CONSTRUCT:
    case OP_SUPER_CALL:
    case OP_CALL_BUILTIN:
    case OP_CALL_SPREAD:
    case OP_CONSTRUCT_SPREAD:
    case OP_SUPER_APPLY:
        return reg >= a;
    case OP_ADDI:
        return reg == a || reg == dec_b(ins);
    case OP_GET_ELEM:
        return reg == a || reg == dec_c(ins);
    case OP_ITER_OPEN:
        return reg >= a && (uint32_t)reg <= (uint32_t)a + 5u;
    case OP_ITER_TAKE: {
        uint8_t b = dec_b(ins);
        return reg == a || (reg >= b && (uint32_t)reg <= (uint32_t)b + 5u);
    }
    case OP_FINALLY_PUSH:
    case OP_ITER_READ:
    case OP_YIELD_DELEGATE:
    case OP_SUPPRESS:
        return reg == a || (uint32_t)reg == (uint32_t)a + 1u;
    case OP_USING:
        return reg >= a && (uint32_t)reg <= (uint32_t)a + 2u;
    default:
        return reg == a;
    }
}

static bool compiler_ins_reads_reg(uint32_t ins, uint8_t reg, bool prev_const_high) {
    uint8_t op = dec_op(ins);
    uint8_t a = dec_a(ins);
    uint8_t b = dec_b(ins);
    uint8_t c = dec_c(ins);
    if (prev_const_high) {
        return (op == OP_SET_GLOBAL || op == OP_INIT_GLOBAL) && reg == a;
    }
    switch (op) {
    case OP_NOP:
    case OP_CONST_HIGH:
    case OP_LOADK:
    case OP_LOADI:
    case OP_LOAD_PRIM:
    case OP_JMP:
    case OP_NEW_OBJ:
    case OP_NEW_ARR:
    case OP_GET_GLOBAL:
    case OP_GET_GLOBAL_SAFE:
    case OP_RET_UNDEF:
    case OP_CLOSURE:
    case OP_FRESH_CLOSURE:
    case OP_GET_UPVAL:
    case OP_THIS:
    case OP_NEW_TARGET:
    case OP_ARGUMENTS:
    case OP_CALLEE:
    case OP_TRY_PUSH:
    case OP_TRY_POP:
    case OP_BIN_COUNT:
    case OP_WITH_POP:
    case OP_CLOSE_UPVALS:
    case OP_DECLARE_GLOBAL:
    case OP_LOAD_BIGINT:
    case OP_GEN_START:
    case OP_FINALLY_PUSH:
    case OP_LEAVE:
    case OP_TEMPLATE:
    case OP_DEL_GLOBAL:
        return false;
    case OP_NEW_MAP:
    case OP_NEW_SET:
        return c != 0 && reg == b;
    case OP_NEW_CLASS:
        return c != 0xFFu && reg == c;
    case OP_NEW_TYPED:
        return reg == c;
    case OP_JMP_FALSE:
    case OP_JMP_TRUE:
    case OP_JMP_NOT_NULLISH:
    case OP_JMP_NOT_UNDEF:
    case OP_SET_GLOBAL:
    case OP_INIT_GLOBAL:
    case OP_RET:
    case OP_THROW:
    case OP_WITH_PUSH:
    case OP_CHECK_BINDING:
    case OP_ARR_HOLE:
    case OP_REQUIRE_OBJECT:
    case OP_TO_OBJECT:
    case OP_STRICT_EVAL:
        return reg == a;
    case OP_FOR_LT_INC:
    case OP_FINALLY_END:
        return reg == a || (uint32_t)reg == (uint32_t)a + 1u;
    case OP_MOV:
    case OP_ADDI:
    case OP_NEG:
    case OP_NOT:
    case OP_GET_PROP:
    case OP_NEW_ARR_LEN:
    case OP_LEN:
    case OP_SET_UPVAL:
    case OP_SUPER_METHOD:
    case OP_TYPEOF:
    case OP_IS_ARRAY:
    case OP_SQRT:
    case OP_ROUND:
    case OP_FLOOR:
    case OP_ABS:
    case OP_BIN_FIELD:
    case OP_AWAIT:
    case OP_NEW_PROMISE:
    case OP_ARR_SLICE_FROM:
    case OP_ITER_TO_ARR:
    case OP_TO_STR:
    case OP_BIT_NOT:
    case OP_TO_NUM:
    case OP_DEL_PROP:
    case OP_HAS_PRIV:
    case OP_FOR_IN_KEYS:
    case OP_YIELD:
    case OP_CLASS_PROTO:
    case OP_GET_PROP_WIDE:
    case OP_JS_ADDI:
    case OP_SUBI:
    case OP_PRIVATE_KEY:
    case OP_ITER_OPEN:
    case OP_ITER_STEP:
    case OP_ITER_READ:
    case OP_YIELD_DELEGATE:
    case OP_TO_KEY:
        return reg == b;
    case OP_SET_PROP:
    case OP_ARR_PUSH:
    case OP_DEF_METHOD:
    case OP_ARR_SPREAD:
    case OP_OBJ_SPREAD:
    case OP_DEF_STATIC:
    case OP_DEF_GETTER:
    case OP_DEF_SETTER:
    case OP_DEF_STATIC_GET:
    case OP_DEF_STATIC_SET:
    case OP_SET_PRIV:
    case OP_INIT_PRIV:
    case OP_RETHROW:
    case OP_DEF_CLASS_GET:
    case OP_DEF_CLASS_SET:
    case OP_SET_PROP_WIDE:
    case OP_ITER_CLOSE:
    case OP_DELEGATE_END:
    case OP_SUPPRESS:
        return reg == a || reg == b;
    case OP_ADD:
    case OP_SUB:
    case OP_MUL:
    case OP_DIV:
    case OP_MOD:
    case OP_BIT_AND:
    case OP_BIT_OR:
    case OP_BIT_XOR:
    case OP_SHL:
    case OP_SHR:
    case OP_USHR:
    case OP_POW:
    case OP_LT:
    case OP_LE:
    case OP_EQ:
    case OP_NE:
    case OP_LOOSE_EQ:
    case OP_LOOSE_NE:
    case OP_IN:
    case OP_GET_ELEM:
    case OP_DEL_ELEM:
    case OP_INSTANCEOF:
    case OP_NEW_REGEX:
    case OP_GET_PRIV:
    case OP_SUPER_GET_ELEM:
    case OP_PRIV_READ:
    case OP_PRIV_HAS:
    case OP_OBJ_REST:
    case OP_WITH_BASE:
    case OP_WITH_GET:
        return reg == b || reg == c;
    case OP_SET_ELEM:
    case OP_DEF_COMP_METHOD:
    case OP_DEF_COMP_GET:
    case OP_DEF_COMP_SET:
    case OP_DEF_STATIC_COMP:
    case OP_DEF_CLASS_CGET:
    case OP_DEF_CLASS_CSET:
    case OP_DEF_STATIC_CGET:
    case OP_DEF_STATIC_CSET:
    case OP_PRIV_WRITE:
    case OP_PRIV_INIT:
    case OP_PRIV_GETTER:
    case OP_PRIV_SETTER:
    case OP_DEF_FIELD:
    case OP_SUPER_READ:
    case OP_SUPER_STATIC:
    case OP_WITH_SET:
        return reg == a || reg == b || reg == c;
    case OP_CALL:
    case OP_CONSTRUCT:
        return reg >= a && (uint32_t)reg <= (uint32_t)a + (uint32_t)b;
    case OP_CALL_DIRECT:
        return (uint32_t)reg >= (uint32_t)a + 1u && (uint32_t)reg <= (uint32_t)a + (uint32_t)c;
    case OP_CALL_METHOD:
        return reg == b || (reg >= a && (uint32_t)reg <= (uint32_t)a + (uint32_t)c);
    case OP_CALL_BUILTIN:
        return reg == a || ((uint32_t)reg >= (uint32_t)a + 1u && (uint32_t)reg <= (uint32_t)a + (uint32_t)c);
    case OP_SUPER_CALL:
        return reg == c || ((uint32_t)reg >= (uint32_t)a + 1u && (uint32_t)reg <= (uint32_t)a + (uint32_t)b);
    case OP_CALL_SPREAD:
        return reg == a || reg == b || (c != 0xFFu && reg == c);
    case OP_CONSTRUCT_SPREAD:
        return reg == a || reg == b;
    case OP_SUPER_APPLY:
        return reg == a || (b != 0xFFu && reg == b) || reg == c;
    default:
        return true;
    }
}

static bool compiler_ins_pure_overwrites_reg(uint32_t ins, uint8_t reg, bool prev_const_high) {
    uint8_t op = dec_op(ins);
    if (dec_a(ins) != reg) {
        return false;
    }
    if (prev_const_high) {
        return op == OP_LOADK || op == OP_GET_GLOBAL || op == OP_GET_GLOBAL_SAFE || op == OP_LOAD_BIGINT ||
               op == OP_TEMPLATE || op == OP_DEL_GLOBAL;
    }
    switch (op) {
    case OP_MOV:
        return dec_b(ins) != reg;
    case OP_LOADK:
    case OP_LOADI:
    case OP_LOAD_PRIM:
    case OP_NEW_OBJ:
    case OP_NEW_ARR:
    case OP_GET_GLOBAL:
    case OP_GET_GLOBAL_SAFE:
    case OP_CLOSURE:
    case OP_FRESH_CLOSURE:
    case OP_GET_UPVAL:
    case OP_THIS:
    case OP_NEW_TARGET:
    case OP_BIN_COUNT:
    case OP_LOAD_BIGINT:
    case OP_TEMPLATE:
    case OP_DEL_GLOBAL:
        return true;
    default:
        return !compiler_ins_reads_reg(ins, reg, false) && compiler_ins_writes_reg(ins, reg) &&
               !compiler_branch_op(op) && op != OP_TRY_PUSH && op != OP_FINALLY_PUSH;
    }
}

static bool compiler_try_rewrite_read(uint32_t *ins_ptr, uint8_t old_r, uint8_t new_r, bool prev_const_high) {
    uint32_t ins = *ins_ptr;
    uint8_t op = dec_op(ins);
    uint8_t a = dec_a(ins);
    uint8_t b = dec_b(ins);
    uint8_t c = dec_c(ins);
    if (prev_const_high) {
        if ((op == OP_SET_GLOBAL || op == OP_INIT_GLOBAL) && a == old_r) {
            *ins_ptr = enc_abx(op, new_r, dec_bx(ins));
            return true;
        }
        return !compiler_ins_reads_reg(ins, old_r, true);
    }
    switch (op) {
    case OP_MOV:
    case OP_NEG:
    case OP_NOT:
    case OP_BIT_NOT:
    case OP_TYPEOF:
    case OP_IS_ARRAY:
    case OP_SQRT:
    case OP_ROUND:
    case OP_FLOOR:
    case OP_ABS:
    case OP_TO_STR:
    case OP_TO_NUM:
    case OP_LEN:
    case OP_GET_PROP:
    case OP_DEL_PROP:
    case OP_JS_ADDI:
    case OP_SUBI:
    case OP_BIN_FIELD:
    case OP_SET_UPVAL:
        if (b == old_r) {
            *ins_ptr = enc_abc(op, a, new_r, c);
        }
        return true;
    case OP_ADD:
    case OP_SUB:
    case OP_MUL:
    case OP_DIV:
    case OP_MOD:
    case OP_BIT_AND:
    case OP_BIT_OR:
    case OP_BIT_XOR:
    case OP_SHL:
    case OP_SHR:
    case OP_USHR:
    case OP_POW:
    case OP_LT:
    case OP_LE: {
        uint8_t nb = b == old_r ? new_r : b;
        uint8_t nc = c == old_r ? new_r : c;
        if ((c == a) != (nc == a)) {
            return false;
        }
        *ins_ptr = enc_abc(op, a, nb, nc);
        return true;
    }
    case OP_EQ:
    case OP_NE:
    case OP_LOOSE_EQ:
    case OP_LOOSE_NE:
    case OP_IN:
    case OP_INSTANCEOF:
    case OP_DEL_ELEM:
        *ins_ptr = enc_abc(op, a, b == old_r ? new_r : b, c == old_r ? new_r : c);
        return true;
    case OP_GET_ELEM:
        if (c == old_r) {
            return false;
        }
        if (b == old_r) {
            *ins_ptr = enc_abc(op, a, new_r, c);
        }
        return true;
    case OP_SET_PROP:
    case OP_ARR_PUSH:
        *ins_ptr = enc_abc(op, a == old_r ? new_r : a, b == old_r ? new_r : b, c);
        return true;
    case OP_SET_ELEM:
        *ins_ptr = enc_abc(op, a == old_r ? new_r : a, b == old_r ? new_r : b, c == old_r ? new_r : c);
        return true;
    case OP_RET:
        if (a == old_r) {
            *ins_ptr = enc_abc(op, new_r, 0, 0);
        }
        return true;
    case OP_JMP_FALSE:
    case OP_JMP_TRUE:
    case OP_JMP_NOT_NULLISH:
    case OP_JMP_NOT_UNDEF:
        if (a == old_r) {
            *ins_ptr = enc_asbx(op, new_r, dec_sbx(ins));
        }
        return true;
    case OP_SET_GLOBAL:
    case OP_INIT_GLOBAL:
        if (a == old_r) {
            *ins_ptr = enc_abx(op, new_r, dec_bx(ins));
        }
        return true;
    case OP_CALL_METHOD:
        if (old_r >= a && (uint32_t)old_r <= (uint32_t)a + (uint32_t)c) {
            return false;
        }
        if (b == old_r) {
            *ins_ptr = enc_abc(op, a, new_r, c);
        }
        return true;
    default:
        return !compiler_ins_reads_reg(ins, old_r, false);
    }
}

static bool compiler_temp_dead_at(const FuncScope *f, const uint32_t *target, bool has_try, uint8_t tmp,
                                  uint32_t start_pc, uint32_t def_pc) {
    bool straight_ok = !has_try;
    for (uint32_t q = def_pc; straight_ok && q < start_pc && q < f->code_len; q++) {
        uint8_t qop = dec_op(f->code_buf[q]);
        if (compiler_branch_op(qop) || qop == OP_RET || qop == OP_RET_UNDEF || qop == OP_THROW ||
            qop == OP_FINALLY_END || qop == OP_YIELD || qop == OP_YIELD_DELEGATE || qop == OP_AWAIT) {
            straight_ok = false;
        }
    }
    if (straight_ok) {
        for (uint32_t k = start_pc; k < f->code_len; k++) {
            uint32_t ins = f->code_buf[k];
            uint8_t op = dec_op(ins);
            bool prev_ch = k > 0 && dec_op(f->code_buf[k - 1]) == OP_CONST_HIGH;
            if (op == OP_NOP || op == OP_CONST_HIGH) {
                continue;
            }
            if (compiler_ins_reads_reg(ins, tmp, prev_ch)) {
                return false;
            }
            if (compiler_ins_pure_overwrites_reg(ins, tmp, prev_ch)) {
                return true;
            }
            if (op == OP_RET_UNDEF || (op == OP_RET && dec_a(ins) != tmp)) {
                return true;
            }
            if (compiler_branch_op(op) || op == OP_THROW || op == OP_FINALLY_END || op == OP_YIELD ||
                op == OP_YIELD_DELEGATE || op == OP_AWAIT) {
                break;
            }
        }
    }
    for (uint32_t m = 0; m < f->code_len; m++) {
        if (m > def_pc && m < start_pc) {
            continue;
        }
        uint32_t ins = f->code_buf[m];
        bool prev_ch = m > 0 && dec_op(f->code_buf[m - 1]) == OP_CONST_HIGH;
        if (!compiler_ins_reads_reg(ins, tmp, prev_ch)) {
            continue;
        }
        bool killed_before_m = false;
        uint32_t p = m;
        while (p > 0) {
            if (target[p] != 0) {
                break;
            }
            p -= 1;
            uint32_t pins = f->code_buf[p];
            uint8_t pop = dec_op(pins);
            if (pop == OP_NOP || pop == OP_CONST_HIGH) {
                continue;
            }
            if (compiler_branch_op(pop) || pop == OP_THROW || pop == OP_FINALLY_END || pop == OP_YIELD ||
                pop == OP_YIELD_DELEGATE || pop == OP_AWAIT) {
                break;
            }
            bool p_prev_ch = p > 0 && dec_op(f->code_buf[p - 1]) == OP_CONST_HIGH;
            if (p != def_pc && compiler_ins_pure_overwrites_reg(pins, tmp, p_prev_ch)) {
                killed_before_m = true;
                break;
            }
            if (p == def_pc || compiler_ins_writes_reg(pins, tmp)) {
                break;
            }
        }
        if (!killed_before_m) {
            return false;
        }
    }
    return true;
}

// A later nested function can close over the target, even when the
// assignment occurs earlier in the source. Decide after the entire
// scope has been compiled. MOV's unused C field records the distance
// to a local compound update in the compiler buffer only.
static void compiler_finish_local_updates(Compiler *self, FuncScope *f) {
    (void)self;
    for (uint32_t i = 0; i < f->code_len; i++) {
        uint32_t save = f->code_buf[i];
        if (dec_op(save) != OP_MOV || dec_c(save) == 0) {
            continue;
        }
        uint8_t tmp = dec_a(save);
        uint8_t target = dec_b(save);
        uint32_t end = i + (uint32_t)dec_c(save);
        f->code_buf[i] = enc_abc(OP_MOV, tmp, target, 0);
        if (!compiler_local_unaliased(f, target) || end >= f->code_len) {
            continue;
        }
        bool safe = true;
        for (uint32_t j = i + 1; j < end; j++) {
            uint32_t ins = f->code_buf[j];
            uint8_t op = dec_op(ins);
            bool prev_ch = j > 0 && dec_op(f->code_buf[j - 1]) == OP_CONST_HIGH;
            if (compiler_branch_op(op) || op == OP_THROW || op == OP_YIELD || op == OP_YIELD_DELEGATE ||
                op == OP_AWAIT || compiler_ins_writes_reg(ins, target) ||
                compiler_ins_writes_reg(ins, tmp) || compiler_ins_reads_reg(ins, tmp, prev_ch)) {
                safe = false;
                break;
            }
        }
        uint32_t update = f->code_buf[end];
        if (safe && dec_a(update) == target && dec_b(update) == tmp) {
            f->code_buf[i] = enc_abc(OP_NOP, 0, 0, 0);
            f->code_buf[end] = enc_abc(dec_op(update), target, target, dec_c(update));
        }
    }
}

static void compiler_compact_proto_slice(SharedModule *mod, uint32_t pidx) {
    FnProto *p = &mod->protos[pidx];
    uint32_t off = p->code_off;
    uint32_t len = p->code_len;
    if (len == 0) {
        return;
    }
    bool has_nop = false;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t op = dec_op(mod->code[off + i]);
        if (op == OP_CONST_HIGH) {
            return;
        }
        if (op == OP_NOP) {
            has_nop = true;
        }
    }
    if (!has_nop) {
        return;
    }
    uint32_t *pc = (uint32_t *)calloc((size_t)len + 1u, sizeof(uint32_t));
    if (pc == NULL) {
        return;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < len; i++) {
        pc[i] = n;
        if (dec_op(mod->code[off + i]) != OP_NOP) {
            n += 1;
        }
    }
    pc[len] = n;
    for (uint32_t i = 0; i < len; i++) {
        uint32_t ins = mod->code[off + i];
        uint8_t op = dec_op(ins);
        if (op == OP_NOP) {
            continue;
        }
        if (compiler_branch_op(op)) {
            uint32_t dest = (uint32_t)((int32_t)i + 1 + dec_sbx(ins));
            if (dest <= len) {
                ins = enc_asbx(op, dec_a(ins), (int32_t)pc[dest] - (int32_t)pc[i] - 1);
            }
        }
        mod->code[off + pc[i]] = ins;
    }
    for (uint32_t i = n; i < len; i++) {
        mod->code[off + i] = enc_abc(OP_NOP, 0, 0, 0);
    }
    p->code_len = n;
    free(pc);
}

static bool compiler_find_matching_call(const uint32_t *code, uint32_t len, const uint32_t *target,
                                        uint32_t def_pc, uint8_t call_base, uint32_t *out_call_pc) {
    for (uint32_t k = def_pc + 1; k < len; k++) {
        if (target[k] != 0) {
            return false;
        }
        uint32_t ins = code[k];
        uint8_t op = dec_op(ins);
        if (op == OP_NOP) {
            continue;
        }
        if (op == OP_CALL && dec_a(ins) == call_base) {
            *out_call_pc = k;
            return true;
        }
        bool prev_ch = k > 0 && dec_op(code[k - 1]) == OP_CONST_HIGH;
        if (compiler_branch_op(op) || op == OP_THROW || op == OP_YIELD || op == OP_YIELD_DELEGATE ||
            op == OP_AWAIT || compiler_ins_reads_reg(ins, call_base, prev_ch) ||
            compiler_ins_writes_reg(ins, call_base)) {
            return false;
        }
    }
    return false;
}

static void compiler_devirt_local_fns(Compiler *self, FuncScope *f) {
    if ((self->is_eval_mode && f->proto_idx == self->mod->entry_proto) || f->has_args ||
        f->spill_reg != 255 || f->eval_result != 255 || f->is_async || f->is_generator ||
        f->proto_idx + 1 >= self->mod->protos_len || f->code_len == 0) {
        return;
    }
    uint32_t *f_target = (uint32_t *)calloc((size_t)f->code_len + 1u, sizeof(uint32_t));
    if (f_target == NULL) {
        return;
    }
    for (uint32_t i = 0; i < f->code_len; i++) {
        uint32_t ins = f->code_buf[i];
        uint8_t op = dec_op(ins);
        if (op == OP_CONST_HIGH || op == OP_WITH_PUSH || op == OP_STRICT_EVAL || op == OP_TRY_PUSH ||
            op == OP_FINALLY_PUSH) {
            free(f_target);
            return;
        }
        if (compiler_branch_op(op)) {
            uint32_t dest = (uint32_t)((int32_t)i + 1 + dec_sbx(ins));
            if (dest <= f->code_len) {
                f_target[dest] = 1;
            }
        }
    }
    int32_t cand_proto[256];
    uint32_t cand_def_pc[256];
    for (uint32_t r = 0; r < 256; r++) {
        cand_proto[r] = -1;
        cand_def_pc[r] = 0;
    }
    uint32_t num_cands = 0;
    for (uint32_t i = 0; i < f->code_len; i++) {
        if (i > 0 && f_target[i] != 0) {
            break;
        }
        uint32_t ins = f->code_buf[i];
        uint8_t op = dec_op(ins);
        if (compiler_branch_op(op) || compiler_call_or_frame_op(op) || op == OP_RET || op == OP_RET_UNDEF ||
            op == OP_THROW || op == OP_YIELD || op == OP_AWAIT) {
            break;
        }
        uint8_t lreg = dec_a(ins);
        int32_t pidx = -1;
        if (op == OP_CLOSURE) {
            pidx = (int32_t)dec_bx(ins);
        } else if (op == OP_LOADK) {
            uint16_t kidx = dec_bx(ins);
            if (kidx < self->mod->consts_len) {
                JsVal kv = self->mod->consts[kidx];
                if (val_is_func(kv) && (val_as_u32(kv) & FUNC_KIND_MASK) == 0) {
                    pidx = (int32_t)val_as_u32(kv);
                }
            }
        }
        if (pidx <= (int32_t)f->proto_idx || (uint32_t)pidx >= self->mod->protos_len || pidx >= 256 ||
            lreg < f->arity || lreg >= f->local_limit) {
            continue;
        }
        FnProto *p = &self->mod->protos[pidx];
        if ((p->flags & (FN_FLAG_ASYNC | FN_FLAG_GENERATOR | FN_FLAG_HAS_ARGS)) != 0) {
            continue;
        }
        bool unique_def = true;
        for (uint32_t k = 0; k < f->code_len; k++) {
            if (k < i && compiler_ins_reads_reg(f->code_buf[k], lreg, false)) {
                unique_def = false;
                break;
            }
            if (k != i && compiler_ins_writes_reg(f->code_buf[k], lreg)) {
                unique_def = false;
                break;
            }
        }
        if (unique_def) {
            cand_proto[lreg] = pidx;
            cand_def_pc[lreg] = i;
            num_cands += 1;
        }
    }
    if (num_cands == 0) {
        free(f_target);
        return;
    }

    // One-time pre-filter of candidate body ops and caller call-site uses.
    for (uint32_t r = 0; r < f->local_limit; r++) {
        int32_t pidx = cand_proto[r];
        if (pidx < 0) {
            continue;
        }
        bool ok = true;
        FnProto *p = &self->mod->protos[pidx];
        for (uint16_t u = 0; u < p->upval_count; u++) {
            UpvalDesc ud = self->mod->upvals[p->upval_base + u];
            if (ud.is_local != 1 || cand_proto[ud.index] < 0) {
                ok = false;
                break;
            }
        }
        for (uint32_t k = 0; ok && k < p->code_len; k++) {
            uint8_t pop = dec_op(self->mod->code[p->code_off + k]);
            if (pop == OP_CONST_HIGH || pop == OP_TRY_PUSH || pop == OP_FINALLY_PUSH ||
                pop == OP_WITH_PUSH || pop == OP_STRICT_EVAL || pop == OP_CALLEE ||
                pop == OP_SET_UPVAL) {
                ok = false;
            }
        }
        for (uint32_t k = 0; ok && k < f->code_len; k++) {
            if (k == cand_def_pc[r]) {
                continue;
            }
            uint32_t ins = f->code_buf[k];
            if (!compiler_ins_reads_reg(ins, (uint8_t)r, false)) {
                continue;
            }
            uint32_t call_pc = 0;
            if (dec_op(ins) != OP_MOV || dec_b(ins) != r || dec_a(ins) < f->local_limit ||
                !compiler_find_matching_call(f->code_buf, f->code_len, f_target, k, dec_a(ins),
                                             &call_pc)) {
                ok = false;
            }
        }
        if (!ok) {
            cand_proto[r] = -1;
            num_cands -= 1;
        }
    }
    if (num_cands == 0) {
        free(f_target);
        return;
    }

    // Pre-validate each candidate child's upvalue call-only usage once (never inside the fixpoint loop).
    uint8_t cand_uv_bad[256] = {0};
    bool cand_scanned[256] = {false};
    for (uint32_t cp = f->proto_idx + 1; cp < self->mod->protos_len; cp++) {
        FnProto *child = &self->mod->protos[cp];
        bool captures_cand = false;
        for (uint16_t u = 0; u < child->upval_count; u++) {
            UpvalDesc ud = self->mod->upvals[child->upval_base + u];
            if (ud.is_local == 1 && cand_proto[ud.index] >= 0) {
                captures_cand = true;
                break;
            }
        }
        if (!captures_cand) {
            continue;
        }
        bool child_is_cand = false;
        for (uint32_t cr = 0; cr < f->local_limit; cr++) {
            if (cand_proto[cr] == (int32_t)cp) {
                child_is_cand = true;
                break;
            }
        }
        if (!child_is_cand) {
            for (uint16_t u = 0; u < child->upval_count; u++) {
                UpvalDesc ud = self->mod->upvals[child->upval_base + u];
                if (ud.is_local == 1 && cand_proto[ud.index] >= 0) {
                    cand_proto[ud.index] = -1;
                }
            }
            continue;
        }
        if (cp < 256 && !cand_scanned[cp]) {
            cand_scanned[cp] = true;
            uint32_t *c_target = (uint32_t *)calloc((size_t)child->code_len + 1u, sizeof(uint32_t));
            if (c_target == NULL) {
                for (uint16_t u = 0; u < child->upval_count; u++) {
                    UpvalDesc ud = self->mod->upvals[child->upval_base + u];
                    if (ud.is_local == 1 && cand_proto[ud.index] >= 0) {
                        cand_proto[ud.index] = -1;
                    }
                }
            } else {
                const uint32_t *ccode = &self->mod->code[child->code_off];
                for (uint32_t ck = 0; ck < child->code_len; ck++) {
                    if (compiler_branch_op(dec_op(ccode[ck]))) {
                        uint32_t dest = (uint32_t)((int32_t)ck + 1 + dec_sbx(ccode[ck]));
                        if (dest <= child->code_len) {
                            c_target[dest] = 1;
                        }
                    }
                }
                for (uint32_t ck = 0; ck < child->code_len; ck++) {
                    uint32_t cins = ccode[ck];
                    uint8_t cop = dec_op(cins);
                    if (cop == OP_SET_UPVAL && dec_a(cins) < child->upval_count) {
                        UpvalDesc ud = self->mod->upvals[child->upval_base + dec_a(cins)];
                        if (ud.is_local == 1) {
                            cand_proto[ud.index] = -1;
                        }
                    } else if (cop == OP_GET_UPVAL && dec_b(cins) < child->upval_count) {
                        UpvalDesc ud = self->mod->upvals[child->upval_base + dec_b(cins)];
                        if (ud.is_local == 1 && cand_proto[ud.index] >= 0) {
                            uint32_t call_pc = 0;
                            if (!compiler_find_matching_call(ccode, child->code_len, c_target, ck,
                                                             dec_a(cins), &call_pc)) {
                                cand_proto[ud.index] = -1;
                            }
                        }
                    }
                }
                free(c_target);
            }
        }
    }

    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t r = 0; r < f->local_limit; r++) {
            int32_t pidx = cand_proto[r];
            if (pidx < 0) {
                continue;
            }
            bool ok = !(pidx < 256 && cand_uv_bad[pidx]);
            FnProto *p = &self->mod->protos[pidx];
            for (uint16_t u = 0; ok && u < p->upval_count; u++) {
                UpvalDesc ud = self->mod->upvals[p->upval_base + u];
                if (ud.is_local != 1 || cand_proto[ud.index] < 0) {
                    ok = false;
                }
            }
            if (!ok) {
                cand_proto[r] = -1;
                changed = true;
            }
        }
        for (uint32_t cp = f->proto_idx + 1; cp < self->mod->protos_len; cp++) {
            FnProto *child = &self->mod->protos[cp];
            if (child->upval_count == 0) {
                continue;
            }
            bool child_alive = false;
            if (cp < 256) {
                for (uint32_t cr = 0; cr < f->local_limit; cr++) {
                    if (cand_proto[cr] == (int32_t)cp) {
                        child_alive = true;
                        break;
                    }
                }
            }
            if (!child_alive) {
                for (uint16_t u = 0; u < child->upval_count; u++) {
                    UpvalDesc ud = self->mod->upvals[child->upval_base + u];
                    if (ud.is_local == 1 && cand_proto[ud.index] >= 0) {
                        cand_proto[ud.index] = -1;
                        changed = true;
                    }
                }
            }
        }
    }

    bool any_left = false;
    for (uint32_t r = 0; r < f->local_limit; r++) {
        if (cand_proto[r] >= 0) {
            any_left = true;
            break;
        }
    }
    if (!any_left) {
        free(f_target);
        return;
    }

    for (uint32_t r = 0; r < f->local_limit; r++) {
        int32_t pidx = cand_proto[r];
        if (pidx < 0) {
            continue;
        }
        FnProto *p = &self->mod->protos[pidx];
        if (p->upval_count > 0) {
            uint32_t *c_target = (uint32_t *)calloc((size_t)p->code_len + 1u, sizeof(uint32_t));
            if (c_target != NULL) {
                uint32_t *ccode = &self->mod->code[p->code_off];
                for (uint32_t ck = 0; ck < p->code_len; ck++) {
                    if (compiler_branch_op(dec_op(ccode[ck]))) {
                        uint32_t dest = (uint32_t)((int32_t)ck + 1 + dec_sbx(ccode[ck]));
                        if (dest <= p->code_len) {
                            c_target[dest] = 1;
                        }
                    }
                }
                for (uint32_t ck = 0; ck < p->code_len; ck++) {
                    uint32_t cins = ccode[ck];
                    if (dec_op(cins) == OP_GET_UPVAL) {
                        uint8_t u = dec_b(cins);
                        if (u < p->upval_count) {
                            uint8_t ureg = self->mod->upvals[p->upval_base + u].index;
                            int32_t target_pidx = cand_proto[ureg];
                            uint32_t call_pc = 0;
                            if (target_pidx >= 0 &&
                                compiler_find_matching_call(ccode, p->code_len, c_target, ck, dec_a(cins),
                                                            &call_pc)) {
                                uint8_t argc = dec_b(ccode[call_pc]);
                                ccode[ck] = enc_abc(OP_NOP, 0, 0, 0);
                                ccode[call_pc] =
                                    enc_abc(OP_CALL_DIRECT, dec_a(cins), (uint8_t)target_pidx, argc);
                            }
                        }
                    }
                }
                free(c_target);
                p->upval_count = 0;
                compiler_compact_proto_slice(self->mod, (uint32_t)pidx);
            }
        }
        f->code_buf[cand_def_pc[r]] = enc_abc(OP_NOP, 0, 0, 0);
        for (uint32_t k = 0; k < f->code_len; k++) {
            uint32_t ins = f->code_buf[k];
            if (dec_op(ins) == OP_MOV && dec_b(ins) == r) {
                uint32_t call_pc = 0;
                if (compiler_find_matching_call(f->code_buf, f->code_len, f_target, k, dec_a(ins),
                                                &call_pc)) {
                    uint8_t argc = dec_b(f->code_buf[call_pc]);
                    f->code_buf[k] = enc_abc(OP_NOP, 0, 0, 0);
                    f->code_buf[call_pc] = enc_abc(OP_CALL_DIRECT, dec_a(ins), (uint8_t)pidx, argc);
                }
            }
        }
        bool still_captured = false;
        for (uint32_t cp = f->proto_idx + 1; cp < self->mod->protos_len; cp++) {
            FnProto *child = &self->mod->protos[cp];
            for (uint16_t u = 0; u < child->upval_count; u++) {
                UpvalDesc ud = self->mod->upvals[child->upval_base + u];
                if (ud.is_local == 1 && ud.index == r) {
                    still_captured = true;
                    break;
                }
            }
        }
        if (!still_captured) {
            f->captured_regs[r >> 6] &= ~(UINT64_C(1) << (r & 63));
        }
    }
    if ((f->captured_regs[0] | f->captured_regs[1] | f->captured_regs[2] | f->captured_regs[3]) == 0) {
        for (uint32_t k = 0; k < f->code_len; k++) {
            if (dec_op(f->code_buf[k]) == OP_CLOSE_UPVALS) {
                f->code_buf[k] = enc_abc(OP_NOP, 0, 0, 0);
            }
        }
    }
    free(f_target);
}

// Forward a temporary into its next consumer when the instruction
// replaces the temporary or returns. Never change a join, a captured
// binding, the key modified by GET_ELEM, or either operand of ADDI.
static void compiler_fold_moves(FuncScope *f, uint32_t *target) {
    bool has_try = false;
    for (uint32_t i = 0; i < f->code_len; i++) {
        uint32_t ins = f->code_buf[i];
        uint8_t op = dec_op(ins);
        if (op == OP_TRY_PUSH || op == OP_FINALLY_PUSH) {
            has_try = true;
        }
        if (compiler_branch_op(op)) {
            uint32_t dest = (uint32_t)((int32_t)i + 1 + dec_sbx(ins));
            if (dest <= f->code_len) {
                target[dest] = 1;
            }
        }
    }

    for (uint32_t i = 1; i < f->code_len; i++) {
        uint32_t prev = f->code_buf[i - 1];
        uint32_t cur = f->code_buf[i];
        if (target[i] == 0 && dec_op(prev) == OP_SET_UPVAL && dec_op(cur) == OP_GET_UPVAL &&
            dec_a(prev) == dec_b(cur)) {
            uint8_t dst_r = dec_a(cur);
            uint8_t src_r = dec_b(prev);
            f->code_buf[i] = dst_r == src_r ? enc_abc(OP_NOP, 0, 0, 0) : enc_abc(OP_MOV, dst_r, src_r, 0);
        }
    }

    // Drop redundant limit refreshes on fused OP_FOR_LT_INC loops when
    // the limit source local is unaliased and invariant across the loop.
    for (uint32_t i = 1; i < f->code_len; i++) {
        uint32_t back = f->code_buf[i];
        if (dec_op(back) != OP_FOR_LT_INC || dec_sbx(back) >= 0) {
            continue;
        }
        uint32_t body_start = (uint32_t)((int32_t)i + 1 + dec_sbx(back));
        if (body_start > i) {
            continue;
        }
        uint8_t idx_reg = dec_a(back);
        uint32_t prev = f->code_buf[i - 1];
        if (dec_op(prev) == OP_MOV && dec_a(prev) == (uint8_t)(idx_reg + 1u)) {
            uint8_t src = dec_b(prev);
            if (compiler_local_unaliased(f, src)) {
                bool written = false;
                for (uint32_t k = body_start; k <= i; k++) {
                    if (compiler_ins_writes_reg(f->code_buf[k], src)) {
                        written = true;
                        break;
                    }
                }
                if (!written) {
                    f->code_buf[i - 1] = enc_abc(OP_NOP, 0, 0, 0);
                }
            }
        }
    }

    for (uint32_t i = 1; i < f->code_len; i++) {
        uint32_t mov = f->code_buf[i - 1];
        if (dec_op(mov) != OP_MOV || target[i] != 0) {
            continue;
        }
        uint8_t tmp = dec_a(mov);
        if (tmp < f->local_limit || tmp < f->arity || tmp == f->spill_reg || tmp == f->eval_result) {
            continue;
        }
        uint32_t use = i;
        uint32_t ins = f->code_buf[use];
        uint8_t op = dec_op(ins);
        if (op == OP_ADDI && dec_b(ins) == tmp && dec_a(ins) == dec_b(mov) &&
            compiler_local_unaliased(f, dec_a(ins)) &&
            compiler_temp_dead_at(f, target, has_try, tmp, use + 1, use)) {
            f->code_buf[use] = enc_abc(OP_ADDI, dec_a(ins), dec_a(ins), dec_c(ins));
            f->code_buf[i - 1] = enc_abc(OP_NOP, 0, 0, 0);
            continue;
        }
        // Loading a literal into an independent register cannot run a
        // getter or change either copy. Do not cross a branch target.
        if (op >= OP_LOADK && op <= OP_LOAD_PRIM && dec_a(ins) != tmp && dec_a(ins) != dec_b(mov) &&
            i + 1 < f->code_len && target[i + 1] == 0) {
            use += 1;
            ins = f->code_buf[use];
            op = dec_op(ins);
        }
        if (dec_a(ins) != tmp) {
            continue;
        }
        if (op == OP_RET) {
            f->code_buf[use] = enc_abc(OP_RET, dec_b(mov), 0, 0);
        } else if (dec_b(ins) == tmp) {
            bool binary = (op >= OP_ADD && op <= OP_MOD) || (op >= OP_BIT_AND && op <= OP_NE) ||
                          op == OP_USHR || op == OP_POW || op == OP_LOOSE_EQ || op == OP_LOOSE_NE;
            if (op == OP_GET_ELEM) {
                binary = true;
            }
            if (binary && dec_c(ins) == tmp) {
                continue;
            }
            if (!binary && op != OP_GET_PROP && op != OP_LEN && op != OP_TYPEOF && op != OP_NOT &&
                op != OP_NEG && op != OP_BIT_NOT && op != OP_JS_ADDI && op != OP_SUBI && op != OP_SQRT &&
                op != OP_ROUND && op != OP_FLOOR && op != OP_ABS && op != OP_TO_NUM && op != OP_TO_STR &&
                op != OP_IS_ARRAY) {
                continue;
            }
            f->code_buf[use] = enc_abc(op, tmp, dec_b(mov), dec_c(ins));
        } else {
            continue;
        }
        f->code_buf[i - 1] = enc_abc(OP_NOP, 0, 0, 0);
    }

    // Copy-propagate temporary copies of unaliased locals (or call return
    // temporaries) across straight-line blocks, and drop dead temporary MOVs.
    for (uint32_t i = 0; i < f->code_len; i++) {
        uint32_t mov = f->code_buf[i];
        if (dec_op(mov) != OP_MOV) {
            continue;
        }
        uint8_t tmp = dec_a(mov);
        uint8_t src = dec_b(mov);
        if (tmp < f->local_limit || tmp < f->arity || tmp == f->spill_reg || tmp == f->eval_result ||
            (f->captured_regs[tmp >> 6] & (UINT64_C(1) << (tmp & 63))) != 0) {
            continue;
        }
        if (tmp == src || compiler_temp_dead_at(f, target, has_try, tmp, i + 1, i)) {
            f->code_buf[i] = enc_abc(OP_NOP, 0, 0, 0);
            continue;
        }
        bool src_safe = compiler_local_unaliased(f, src) ||
                        (src >= f->local_limit && src >= f->arity && src != f->spill_reg &&
                         src != f->eval_result &&
                         (f->captured_regs[src >> 6] & (UINT64_C(1) << (src & 63))) == 0);
        if (!src_safe) {
            continue;
        }
        uint32_t end_k = 0;
        bool can_prop = false;
        for (uint32_t k = i + 1; k < f->code_len; k++) {
            if (target[k] != 0) {
                break;
            }
            uint32_t ins = f->code_buf[k];
            uint8_t op = dec_op(ins);
            if (op == OP_NOP) {
                continue;
            }
            bool prev_ch = k > 0 && dec_op(f->code_buf[k - 1]) == OP_CONST_HIGH;
            if (compiler_ins_pure_overwrites_reg(ins, tmp, prev_ch)) {
                end_k = k;
                can_prop = true;
                break;
            }
            uint32_t test_ins = ins;
            if (compiler_ins_reads_reg(ins, tmp, prev_ch)) {
                if (!compiler_try_rewrite_read(&test_ins, tmp, src, prev_ch)) {
                    break;
                }
            }
            if (compiler_ins_writes_reg(ins, tmp)) {
                if (dec_a(ins) == tmp && op != OP_ADDI && op != OP_GET_ELEM &&
                    !compiler_call_or_frame_op(op) && op != OP_ITER_OPEN && op != OP_ITER_READ &&
                    op != OP_ITER_TAKE && op != OP_FINALLY_PUSH && op != OP_YIELD_DELEGATE &&
                    op != OP_USING && op != OP_SUPPRESS) {
                    end_k = k + 1;
                    can_prop = true;
                }
                break;
            }
            if (compiler_ins_writes_reg(ins, src) || compiler_branch_op(op) || op == OP_RET ||
                op == OP_RET_UNDEF || op == OP_THROW || op == OP_FINALLY_END || op == OP_YIELD ||
                op == OP_YIELD_DELEGATE || op == OP_AWAIT) {
                if ((compiler_branch_op(op) || op == OP_RET || op == OP_RET_UNDEF) &&
                    !compiler_ins_writes_reg(ins, src) &&
                    compiler_temp_dead_at(f, target, has_try, tmp, k + 1, i)) {
                    end_k = k + 1;
                    can_prop = true;
                }
                break;
            }
            if (compiler_temp_dead_at(f, target, has_try, tmp, k + 1, i)) {
                end_k = k + 1;
                can_prop = true;
                break;
            }
        }
        if (can_prop && end_k > i) {
            for (uint32_t k = i + 1; k < end_k; k++) {
                uint32_t ins = f->code_buf[k];
                if (dec_op(ins) == OP_NOP) {
                    continue;
                }
                bool prev_ch = k > 0 && dec_op(f->code_buf[k - 1]) == OP_CONST_HIGH;
                if (compiler_ins_reads_reg(ins, tmp, prev_ch)) {
                    compiler_try_rewrite_read(&f->code_buf[k], tmp, src, prev_ch);
                }
            }
            f->code_buf[i] = enc_abc(OP_NOP, 0, 0, 0);
            for (uint32_t k = i + 1; k <= end_k && k < f->code_len; k++) {
                uint32_t ins = f->code_buf[k];
                if (dec_op(ins) == OP_MOV) {
                    uint8_t dtmp = dec_a(ins);
                    if (dtmp >= f->local_limit && dtmp >= f->arity && dtmp != f->spill_reg &&
                        dtmp != f->eval_result &&
                        (f->captured_regs[dtmp >> 6] & (UINT64_C(1) << (dtmp & 63))) == 0 &&
                        (dtmp == dec_b(ins) ||
                         compiler_temp_dead_at(f, target, has_try, dtmp, k + 1, k))) {
                        f->code_buf[k] = enc_abc(OP_NOP, 0, 0, 0);
                    }
                }
            }
        }
    }
}

static void compiler_hoist_loop_consts(FuncScope *f) {
    if (f->is_async || f->is_generator || f->spill_reg != 255 || f->eval_result != 255 || f->code_len < 6 ||
        f->max_regs >= 232) {
        return;
    }
    bool has_for_lt = false;
    for (uint32_t i = 0; i < f->code_len; i++) {
        uint8_t op = dec_op(f->code_buf[i]);
        if (op == OP_CONST_HIGH || op == OP_TRY_PUSH || op == OP_FINALLY_PUSH || op == OP_WITH_PUSH ||
            op == OP_LEAVE) {
            return;
        }
        if (op == OP_FOR_LT_INC) {
            has_for_lt = true;
        }
    }
    if (!has_for_lt) {
        return;
    }

    for (uint32_t back_pc = 0; back_pc < f->code_len; back_pc++) {
        if (dec_op(f->code_buf[back_pc]) != OP_FOR_LT_INC || dec_sbx(f->code_buf[back_pc]) >= 0) {
            continue;
        }
        uint32_t body_start = (uint32_t)((int32_t)back_pc + 1 + dec_sbx(f->code_buf[back_pc]));
        if (body_start < 2 || body_start >= back_pc) {
            continue;
        }
        uint32_t guard_ins = f->code_buf[body_start - 1];
        if (dec_op(guard_ins) != OP_JMP_FALSE ||
            (uint32_t)((int32_t)(body_start - 1) + 1 + dec_sbx(guard_ins)) <= back_pc) {
            continue;
        }
        bool loop_clean = true;
        for (uint32_t k = 0; k < f->code_len; k++) {
            uint32_t ins = f->code_buf[k];
            uint8_t op = dec_op(ins);
            if (k >= body_start && k <= back_pc) {
                if (compiler_call_or_frame_op(op) || op == OP_CLOSURE || op == OP_FRESH_CLOSURE ||
                    op == OP_CLOSE_UPVALS || op == OP_YIELD || op == OP_AWAIT) {
                    loop_clean = false;
                    break;
                }
            } else if (compiler_branch_op(op)) {
                uint32_t dest = (uint32_t)((int32_t)k + 1 + dec_sbx(ins));
                if (dest >= body_start && dest <= back_pc) {
                    loop_clean = false;
                    break;
                }
            }
        }
        if (!loop_clean) {
            continue;
        }

        uint32_t *target = (uint32_t *)calloc((size_t)f->code_len + 1u, sizeof(uint32_t));
        if (target == NULL) {
            return;
        }
        for (uint32_t k = 0; k < f->code_len; k++) {
            uint32_t ins = f->code_buf[k];
            if (compiler_branch_op(dec_op(ins))) {
                uint32_t dest = (uint32_t)((int32_t)k + 1 + dec_sbx(ins));
                if (dest <= f->code_len) {
                    target[dest] = 1;
                }
            }
        }

        uint32_t preheader[32];
        uint8_t pre_op[32];
        uint16_t pre_bx[32];
        uint8_t pre_reg[32];
        uint32_t pre_count = 0;

        for (uint32_t k = body_start; k < back_pc && pre_count < 32 && f->max_regs < 236; k++) {
            uint32_t ins = f->code_buf[k];
            uint8_t op = dec_op(ins);
            if (op != OP_LOADI && op != OP_LOADK) {
                continue;
            }
            uint8_t r = dec_a(ins);
            uint16_t bx = dec_bx(ins);
            if (compiler_local_unaliased(f, r) && r >= f->arity) {
                bool single_const_local = true;
                for (uint32_t m = 0; m < f->code_len; m++) {
                    if (m != k && compiler_ins_writes_reg(f->code_buf[m], r)) {
                        single_const_local = false;
                        break;
                    }
                    if ((m < k || m > back_pc) && compiler_ins_reads_reg(f->code_buf[m], r, false)) {
                        single_const_local = false;
                        break;
                    }
                }
                if (single_const_local) {
                    preheader[pre_count] = ins;
                    pre_op[pre_count] = op;
                    pre_bx[pre_count] = bx;
                    pre_reg[pre_count] = r;
                    pre_count += 1;
                    f->code_buf[k] = enc_abc(OP_NOP, 0, 0, 0);
                    continue;
                }
            }
            if (r < f->local_limit || r < f->arity || r == f->spill_reg || r == f->eval_result ||
                k + 1 >= back_pc || target[k + 1] != 0) {
                continue;
            }
            uint32_t next_ins = f->code_buf[k + 1];
            if (!compiler_ins_reads_reg(next_ins, r, false)) {
                continue;
            }
            bool killed_by_next = compiler_ins_writes_reg(next_ins, r) && dec_a(next_ins) == r &&
                                  !compiler_branch_op(dec_op(next_ins));
            if (!killed_by_next && !compiler_temp_dead_at(f, target, false, r, k + 2, k)) {
                continue;
            }
            uint8_t creg = 255;
            for (uint32_t p = 0; p < pre_count; p++) {
                if (pre_op[p] == op && pre_bx[p] == bx) {
                    creg = pre_reg[p];
                    break;
                }
            }
            uint8_t use_reg = creg != 255 ? creg : f->max_regs;
            uint32_t rewritten = next_ins;
            if (!compiler_try_rewrite_read(&rewritten, r, use_reg, false)) {
                continue;
            }
            if (creg == 255) {
                creg = f->max_regs;
                f->max_regs += 1;
                preheader[pre_count] = enc_abx(op, creg, bx);
                pre_op[pre_count] = op;
                pre_bx[pre_count] = bx;
                pre_reg[pre_count] = creg;
                pre_count += 1;
            }
            f->code_buf[k + 1] = rewritten;
            f->code_buf[k] = enc_abc(OP_NOP, 0, 0, 0);
        }

        if (pre_count == 0) {
            free(target);
            continue;
        }

        uint32_t old_len = f->code_len;
        uint32_t max_new_len = old_len + pre_count;
        if (max_new_len > f->code_cap) {
            uint32_t ncap = f->code_cap == 0 ? 64u : f->code_cap * 2u;
            while (ncap < max_new_len) {
                ncap *= 2u;
            }
            void *nb = realloc(f->code_buf, (size_t)ncap * sizeof(uint32_t));
            if (nb == NULL) {
                free(target);
                return;
            }
            f->code_buf = (uint32_t *)nb;
            f->code_cap = ncap;
        }
        uint32_t *new_buf = (uint32_t *)malloc((size_t)max_new_len * sizeof(uint32_t));
        uint32_t *new_pc = (uint32_t *)calloc((size_t)old_len + 1u, sizeof(uint32_t));
        if (new_buf == NULL || new_pc == NULL) {
            free(new_buf);
            free(new_pc);
            free(target);
            return;
        }

        uint32_t out_len = 0;
        for (uint32_t i = 0; i < body_start; i++) {
            new_pc[i] = out_len;
            if (dec_op(f->code_buf[i]) != OP_NOP) {
                new_buf[out_len++] = f->code_buf[i];
            }
        }
        uint32_t preheader_pc = out_len;
        for (uint32_t p = 0; p < pre_count; p++) {
            new_buf[out_len++] = preheader[p];
        }
        uint32_t new_body_start = out_len;
        for (uint32_t i = body_start; i < old_len; i++) {
            new_pc[i] = out_len;
            if (dec_op(f->code_buf[i]) != OP_NOP) {
                new_buf[out_len++] = f->code_buf[i];
            }
        }
        new_pc[old_len] = out_len;

        bool range_ok = true;
        for (uint32_t i = 0; i < old_len; i++) {
            uint32_t ins = f->code_buf[i];
            uint8_t op = dec_op(ins);
            if (op == OP_NOP || !compiler_branch_op(op)) {
                continue;
            }
            uint32_t old_dest = (uint32_t)((int32_t)i + 1 + dec_sbx(ins));
            if (old_dest > old_len) {
                range_ok = false;
                break;
            }
            uint32_t mapped = new_pc[old_dest];
            if (old_dest == body_start) {
                mapped = (i >= body_start && i <= back_pc) ? new_body_start : preheader_pc;
            }
            int32_t off = (int32_t)mapped - (int32_t)new_pc[i] - 1;
            if (off < -32768 || off > 32767) {
                range_ok = false;
                break;
            }
            new_buf[new_pc[i]] = enc_asbx(op, dec_a(ins), off);
        }

        if (range_ok) {
            memcpy(f->code_buf, new_buf, (size_t)out_len * sizeof(uint32_t));
            f->code_len = out_len;
            back_pc = new_pc[back_pc];
        }
        free(new_buf);
        free(new_pc);
        free(target);
    }
}

// Forward references are known only after compiling the whole scope.
// Discard unused TDZ slots and loop placeholders, then rebase branches.
static void compiler_compact_code(Compiler *self, FuncScope *f) {
    compiler_devirt_local_fns(self, f);
    if (f->local_updates) {
        compiler_finish_local_updates(self, f);
    }
    void *raw = calloc((size_t)f->code_len + 1, sizeof(uint32_t));
    if (raw == NULL) {
        return; // leaving a NOP in place is always safe
    }
    void *saved_raw = raw;
    uint32_t *pc = raw;
    compiler_fold_moves(f, pc);
    uint32_t n = 0;
    for (uint32_t i = 0; i < f->code_len; i++) {
        pc[i] = n;
        if (dec_op(f->code_buf[i]) != OP_NOP) {
            n += 1;
        }
    }
    pc[f->code_len] = n;
    for (uint32_t i = 0; i < f->code_len; i++) {
        uint32_t ins = f->code_buf[i];
        uint8_t op = dec_op(ins);
        if (op == OP_NOP) {
            continue;
        }
        if (compiler_branch_op(op)) {
            uint32_t target = (uint32_t)((int32_t)i + 1 + dec_sbx(ins));
            if (target > f->code_len) {
                compiler_fail(self, STR("invalid branch target"));
                free(saved_raw);
                return;
            }
            ins = enc_asbx(op, dec_a(ins), (int32_t)pc[target] - (int32_t)pc[i] - 1);
        }
        f->code_buf[pc[i]] = ins;
    }
    if (f->line_count > 0) {
        uint32_t out_l = 0;
        for (uint32_t k = 0; k < f->line_count; k++) {
            uint32_t raw_idx = f->line_pcs[k];
            uint32_t mapped_pc = raw_idx <= f->code_len ? pc[raw_idx] : n;
            if (out_l > 0 && f->line_pcs[out_l - 1] == mapped_pc) {
                f->line_nums[out_l - 1] = f->line_nums[k];
            } else if (out_l == 0 || f->line_nums[out_l - 1] != f->line_nums[k]) {
                f->line_pcs[out_l] = mapped_pc;
                f->line_nums[out_l] = f->line_nums[k];
                out_l += 1;
            }
        }
        f->line_count = out_l;
    }
    f->code_len = n;
    free(saved_raw);
    if (!self->debug_lines) {
        compiler_hoist_loop_consts(f);
    }
}

// Redirect the final producer of a straight-line initializer. Never
// write to a binding before a branch or a call that can observe its TDZ.
static void compiler_init_local(Compiler *self, uint32_t atom, int32_t idx, uint8_t tmp, uint32_t start) {
    FuncScope *f = compiler_fs(self);
    if (idx >= 0 && f->code_len > start) {
        uint32_t last = f->code_len - 1;
        uint32_t ins = f->code_buf[last];
        uint8_t op = dec_op(ins);
        bool direct = dec_a(ins) == tmp &&
                      (op == OP_MOV || op == OP_LOADK || op == OP_LOADI || op == OP_LOAD_PRIM ||
                       op == OP_GET_ELEM || op == OP_GET_PROP || op == OP_NEW_ARR || op == OP_NEW_OBJ ||
                       op == OP_LEN || op == OP_ADD || op == OP_SUB || op == OP_MUL || op == OP_DIV ||
                       op == OP_JS_ADDI || op == OP_SUBI || op == OP_BIT_AND || op == OP_SHR);
        if (direct && f->locals[checked_index((uint32_t)idx, 240)].pending) {
            direct = dec_op(f->code_buf[f->locals[checked_index((uint32_t)idx, 240)].init_pc]) == OP_NOP;
        }
        for (uint32_t i = start; direct && i < last; i++) {
            if (compiler_branch_op(dec_op(f->code_buf[i]))) {
                direct = false;
            }
        }
        if (direct) {
            f->code_buf[last] = enc_abx(op, f->locals[checked_index((uint32_t)idx, 240)].reg, dec_bx(ins));
            return;
        }
    }
    compiler_emit_store_raw(self, atom, tmp);
}

static CompiledFunction compiler_finish_and_pop_fn_scope(Compiler *self, uint32_t start, int32_t line) {
    FuncScope *f = compiler_fs(self);
    scope_emit(f, enc_abc(OP_RET_UNDEF, 0, 0, 0));
    if (!self->has_error && !f->oom) {
        compiler_compact_code(self, f);
    }
    // All branches are relative. Emit the prologue once captures and
    // spills are known, without placeholders on the interpreter hot path.
    // Non-executable NOPs before code_off keep legacy XJB readers and
    // the 28-byte function record unchanged. A line costs one word.
    // When requested, store a slice of a single source atom per script.
    if (self->debug_lines) {
        int32_t eff_line = line > 0 ? line + (int32_t)self->base_line
                                    : (f->line_count > 0 ? (int32_t)f->line_nums[0] : (int32_t)self->base_line + 1);
        if (eff_line > 0 && eff_line < 0x400000) {
            uint32_t marker = (uint32_t)eff_line << 8;
            uint32_t prolog = (f->spill_reg != 255 ? 1u : 0u) + (f->callee_init != 0 ? 1u : 0u);
            if (f->line_count > 0 && f->line_count < 0x100000u) {
                for (uint32_t k = 0; k < f->line_count; k++) {
                    module_emit(self->mod, ((f->line_pcs[k] + prolog) & 0xFFFFFFu) << 8);
                    module_emit(self->mod, (f->line_nums[k] & 0xFFFFFFu) << 8);
                }
                module_emit(self->mod, f->line_count << 8);
                marker |= 0x40000000u;
            }
            uint32_t end = self->cur.leading;
            if (self->debug_source && start < end && end <= self->src_len && self->src_len < 0x1000000) {
                if (self->source_atom == 0xFFFFFFFFu) {
                    self->source_atom = module_intern_atom(self->mod, self->src, self->src_len);
                }
                if (self->source_atom < 0x1000000) {
                    module_emit(self->mod, self->source_atom << 8);
                    module_emit(self->mod, start << 8);
                    module_emit(self->mod, end << 8);
                    marker |= 0x80000000u;
                }
            }
            module_emit(self->mod, marker);
        }
    }
    uint32_t code_off = self->mod->code_len;
    if (f->spill_reg != 255) {
        module_emit(self->mod, enc_abc(OP_NEW_OBJ, f->spill_reg, 0, 0));
        if (f->max_regs <= f->spill_reg) {
            f->max_regs = f->spill_reg + 1;
        }
    }
    if (f->callee_init != 0) {
        module_emit(self->mod, f->callee_init);
    }
    for (uint32_t i = 0; i < f->code_len; i++) {
        module_emit(self->mod, f->code_buf[i]);
    }
    uint32_t ic_base = self->mod->ic_total;
    for (uint16_t i = 0; i < f->ic_count; i++) {
        module_add_ic_atom(self->mod, f->ic_buf[i]);
    }
    uint32_t uv_base = self->mod->upvals_len;
    for (uint16_t i = 0; i < f->upval_count; i++) {
        module_add_upval_desc(self->mod, f->upvals[checked_index(i, 256)].is_local,
                              f->upvals[checked_index(i, 256)].index);
    }
    FnProto *p = &self->mod->protos[f->proto_idx];
    p->arity = f->arity;
    p->max_regs = f->max_regs < 4 ? 4 : f->max_regs;
    p->ic_base = ic_base;
    p->ic_count = f->ic_count;
    p->code_off = code_off;
    p->code_len = self->mod->code_len - code_off;
    p->upval_base = uv_base;
    p->upval_count = f->upval_count;
    p->flags = (uint16_t)((((((f->is_async ? FN_FLAG_ASYNC : 0) | (f->has_rest ? FN_FLAG_HAS_REST : 0)) |
                             (f->is_generator ? FN_FLAG_GENERATOR : 0)) |
                            (f->is_arrow ? FN_FLAG_ARROW : 0)) |
                           (f->has_args ? FN_FLAG_HAS_ARGS : 0)) |
                          (f->strict ? FN_FLAG_STRICT : 0));
    uint32_t pidx = f->proto_idx;
    uint16_t uvc = f->upval_count;
    if (self->file_atom != 0xFFFFFFFFu && !self->mod->oom) {
        if (pidx >= self->mod->proto_files_cap) {
            uint32_t ncap = self->mod->proto_files_cap == 0 ? 32u : self->mod->proto_files_cap * 2u;
            while (ncap <= pidx) {
                ncap *= 2u;
            }
            uint32_t *nf = (uint32_t *)realloc(self->mod->proto_files, (size_t)ncap * sizeof(uint32_t));
            if (nf != NULL) {
                for (uint32_t k = self->mod->proto_files_cap; k < ncap; k++) {
                    nf[k] = 0xFFFFFFFFu;
                }
                self->mod->proto_files = nf;
                self->mod->proto_files_cap = ncap;
            } else {
                self->mod->oom = true;
            }
        }
        if (pidx < self->mod->proto_files_cap) {
            self->mod->proto_files[pidx] = self->file_atom;
        }
    }
    if (f->oom || self->mod->oom) {
        self->oom = true;
        self->has_error = true;
    }
    self->sp -= 1;
    return (CompiledFunction){pidx, uvc};
}

static uint8_t compiler_alloc_reg(Compiler *self) {
    FuncScope *f = compiler_fs(self);
    uint8_t r = f->reg_top;
    if (r >= 248) {
        compiler_fail(self, STR("register overflow"));
        return 0;
    }
    f->reg_top += 1;
    if (f->reg_top > f->max_regs) {
        f->max_regs = f->reg_top;
    }
    return r;
}

static void compiler_free_regs_to(Compiler *self, uint8_t mark) {
    FuncScope *f = compiler_fs(self);
    if (f->spill_reg != 255 && mark <= f->spill_reg) {
        mark = (uint8_t)(f->spill_reg + 1);
    }
    f->reg_top = mark;
}

static uint8_t compiler_ensure_spill_reg_in(Compiler *self, int32_t sidx) {
    FuncScope *f = self->scopes[checked_index((uint32_t)sidx, 64)].ptr;
    if (f->spill_reg == 255) {
        uint8_t r = f->reg_top;
        if (r >= 248) {
            compiler_fail(self, STR("register overflow"));
            return 0;
        }
        f->reg_top = (uint8_t)(r + 1);
        if (f->reg_top > f->max_regs) {
            f->max_regs = f->reg_top;
        }
        f->spill_reg = r;
        if (r >= f->local_limit) {
            f->local_limit = (uint8_t)(r + 1);
        }
    }
    return f->spill_reg;
}

static void compiler_add_spill(Compiler *self, uint32_t atom, bool is_const) {
    FuncScope *f = compiler_fs(self);
    compiler_ensure_spill_reg_in(self, self->sp);
    if (f->spill_count >= f->spill_cap) {
        uint32_t ncap = f->spill_cap == 0 ? 64 : f->spill_cap * 2;
        void *np = realloc((void *)f->spills, (size_t)ncap * sizeof(SpillVar));
        if (np == NULL) {
            compiler_fail(self, STR("out of memory"));
            return;
        }
        f->spills = (SpillVar *)np;
        f->spill_cap = ncap;
    }
    SpillVar spill = {0};
    spill.atom = atom;
    spill.depth = f->scope_depth;
    spill.is_const = is_const;
    f->spills[f->spill_count] = spill;
    f->spill_count += 1;
}

static bool compiler_find_spill_in(Compiler *self, int32_t sidx, uint32_t atom) {
    FuncScope *f = self->scopes[checked_index((uint32_t)sidx, 64)].ptr;
    if (f->spills == NULL) {
        return false;
    }
    int32_t i = (int32_t)f->spill_count - 1;
    while (i >= 0) {
        if (f->spills[(uint32_t)i].atom == atom) {
            return true;
        }
        i -= 1;
    }
    return false;
}

static int32_t compiler_capture_reg_from(Compiler *self, int32_t cur_sidx, int32_t target_sidx,
                                         uint8_t target_reg) {
    if (cur_sidx <= target_sidx) {
        return -1;
    }
    if (cur_sidx == target_sidx + 1) {
        FuncScope *parent = self->scopes[checked_index((uint32_t)target_sidx, 64)].ptr;
        parent->captured_regs[target_reg >> 6] |= UINT64_C(1) << (target_reg & 63);
        for (uint32_t i = parent->local_count; i > 0; i--) {
            if (parent->locals[checked_index((i - 1), 240)].reg == target_reg) {
                parent->locals[checked_index((i - 1), 240)].captured = true;
                break;
            }
        }
        return scope_add_upval(self->scopes[checked_index((uint32_t)cur_sidx, 64)].ptr, 1, target_reg);
    }
    int32_t parent_uv = compiler_capture_reg_from(self, cur_sidx - 1, target_sidx, target_reg);
    if (parent_uv >= 0) {
        return scope_add_upval(self->scopes[checked_index((uint32_t)cur_sidx, 64)].ptr, 0, (uint8_t)parent_uv);
    }
    return -1;
}

static int32_t compiler_resolve_spill_upval(Compiler *self, int32_t sidx, uint32_t atom) {
    int32_t s = sidx - 1;
    while (s >= 0) {
        if (compiler_find_spill_in(self, s, atom)) {
            uint8_t sreg = compiler_ensure_spill_reg_in(self, s);
            return compiler_capture_reg_from(self, sidx, s, sreg);
        }
        s -= 1;
    }
    return -1;
}

static uint8_t compiler_add_local(Compiler *self, uint32_t atom, bool is_const) {
    FuncScope *f = compiler_fs(self);
    uint8_t reg = compiler_alloc_reg(self);
    uint32_t idx = f->local_count;
    if (idx >= 240) {
        compiler_fail(self, STR("too many locals"));
        return reg;
    }
    LocalVar local = {0};
    local.atom = atom;
    local.reg = reg;
    local.depth = f->scope_depth;
    local.is_const = is_const;
    f->locals[checked_index(idx, 240)] = local;
    f->local_count += 1;
    if (reg >= f->local_limit) {
        f->local_limit = reg + 1;
    }
    return reg;
}

static void compiler_emit_get_prop_atom(Compiler *self, uint8_t dst, uint8_t obj_reg, uint32_t prop_atom) {
    uint8_t ic = compiler_alloc_ic(self, prop_atom);
    if (ic < 255) {
        compiler_emit(self, enc_abc(OP_GET_PROP, dst, obj_reg, ic));
    } else {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t kreg = compiler_alloc_reg(self);
        uint32_t k = compiler_constant(self, val_shared_str(prop_atom));
        compiler_emit_constant(self, OP_LOADK, kreg, k);
        compiler_emit(self, enc_abc(OP_GET_ELEM, dst, obj_reg, kreg));
        compiler_free_regs_to(self, mark);
    }
}

static void compiler_emit_set_prop_atom(Compiler *self, uint8_t obj_reg, uint8_t val_reg, uint32_t prop_atom) {
    uint8_t ic = compiler_alloc_ic(self, prop_atom);
    if (ic < 255) {
        compiler_emit(self, enc_abc(OP_SET_PROP, obj_reg, val_reg, ic));
    } else {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t kreg = compiler_alloc_reg(self);
        uint32_t k = compiler_constant(self, val_shared_str(prop_atom));
        compiler_emit_constant(self, OP_LOADK, kreg, k);
        compiler_emit(self, enc_abc(OP_SET_ELEM, obj_reg, kreg, val_reg));
        compiler_free_regs_to(self, mark);
    }
}

static int32_t compiler_find_local_in(Compiler *self, int32_t sidx, uint32_t atom) {
    FuncScope *f = self->scopes[checked_index((uint32_t)sidx, 64)].ptr;
    int32_t i = (int32_t)f->local_count - 1;
    while (i >= 0) {
        if (f->locals[checked_index((uint32_t)i, 240)].atom == atom) {
            if (atom == f->self_atom) {
                f->self_referenced = true;
            }
            return i;
        }
        i -= 1;
    }
    return -1;
}

static int32_t compiler_find_local(Compiler *self, uint32_t atom) {
    return compiler_find_local_in(self, self->sp, atom);
}

static int32_t compiler_find_local_at_depth(Compiler *self, uint32_t atom, int32_t target_depth) {
    FuncScope *f = compiler_fs(self);
    int32_t i = (int32_t)f->local_count - 1;
    while (i >= 0) {
        if (f->locals[checked_index((uint32_t)i, 240)].depth < target_depth) {
            break;
        }
        if (f->locals[checked_index((uint32_t)i, 240)].depth == target_depth &&
            f->locals[checked_index((uint32_t)i, 240)].atom == atom) {
            return i;
        }
        i -= 1;
    }
    return -1;
}

static void compiler_check_strict_name(Compiler *self, uint32_t atom, bool directive) {
    if (atom < self->mod->atoms_len && (compiler_fs(self)->strict || directive) &&
        (atom == self->atom_arguments || compiler_match_atom(self, atom, STR("eval")) ||
         compiler_escaped_keyword(self, atom, true))) {
        compiler_fail(self, STR("invalid binding or assignment in strict mode"));
    }
}

static void compiler_check_params(Compiler *self, const ParamSpec *params, uint8_t count, bool expression) {
    bool directive = !expression && compiler_strict_directive(self, true);
    if (directive) {
        compiler_fs(self)->strict = true;
    }
    bool simple = true;
    for (uint8_t a = 0; a < count; a++) {
        if ((compiler_fs(self)->is_async || compiler_in_module_code(self)) && !params[a].is_pattern &&
            compiler_match_atom(self, params[a].atom, STR("await"))) {
            compiler_fail(self, STR("invalid await binding"));
            return;
        }
        if ((compiler_fs(self)->strict || compiler_fs(self)->is_generator) && !params[a].is_pattern &&
            params[a].atom < self->mod->atoms_len && module_atom_len(self->mod, params[a].atom) == 5 &&
            memcmp(module_atom_ptr(self->mod, params[a].atom), "yield", 5) == 0) {
            compiler_fail(self, STR("invalid yield binding"));
            return;
        }
        if (params[a].is_rest || params[a].is_pattern || params[a].has_default) {
            simple = false;
        }
    }
    if (directive && !simple) {
        compiler_fail(self, STR("use strict with non-simple parameters"));
        return;
    }
    if (simple && !compiler_fs(self)->strict && !compiler_fs(self)->is_arrow) {
        return;
    }
    for (uint8_t a = 0; a < count; a++) {
        if (params[a].is_pattern) {
            continue;
        }
        compiler_check_strict_name(self, params[a].atom, false);
        for (uint8_t j = 0; j < a; j++) {
            if (!params[j].is_pattern && params[a].atom == params[j].atom) {
                compiler_fail(self, STR("duplicate parameter"));
                return;
            }
        }
    }
}

static void compiler_predeclare_binding(Compiler *self, uint32_t atom, uint8_t kind) {
    {
        ModuleScope *names = self->export_names;
        if (names) {
            ModuleBinding e = {.source = 0xFFFFFFFFu, .dep = 0xFFFFFFFFu};
            e.name = atom;
            e.source = atom;
            if (module_scope_find(names, atom, false) >= 0) {
                compiler_fail(self, STR("duplicate module export"));
            } else if (!module_scope_append(names, &e)) {
                compiler_fail(self, STR("cannot allocate module export"));
            }
            return;
        }
    }
    compiler_check_strict_name(self, atom, false);
    FuncScope *f = compiler_fs(self);
    bool lexical = kind != BIND_VAR;
    bool immutable = kind == BIND_CONST;
    if (f->scope_depth == 0 && self->sp == 0 && f->proto_idx == self->mod->entry_proto) {
        if (lexical && compiler_find_hoisted_fn(self, atom) >= 0) {
            compiler_fail(self, STR("duplicate declaration"));
            return;
        }
        if (self->is_eval_mode || module_find_global(self->mod, atom) >= 0) {
            uint16_t idx = module_intern_global(self->mod, atom);
            for (uint32_t i = 0; i < f->code_len; i++) {
                uint32_t ins = f->code_buf[i];
                if (dec_op(ins) == OP_DECLARE_GLOBAL && dec_bx(ins) == idx && dec_a(ins) != BIND_CHECK_FN) {
                    if (lexical || (dec_a(ins) != BIND_VAR && dec_a(ins) != BIND_EVAL_VAR)) {
                        compiler_fail(self, STR("duplicate declaration"));
                    }
                    return;
                }
            }
            compiler_emit(
                self, enc_abx(OP_DECLARE_GLOBAL, (self->eval_code && !lexical) ? BIND_EVAL_VAR : kind, idx));
            return;
        }
    }
    int32_t prev = compiler_find_local_at_depth(self, atom, f->scope_depth);
    if (prev >= 0) {
        if (lexical || f->locals[checked_index((uint32_t)prev, 240)].lexical) {
            compiler_fail(self, STR("duplicate declaration"));
        }
        return;
    }
    if (f->scope_depth == 1 && f->proto_idx != self->mod->entry_proto) {
        int32_t param = compiler_find_local_at_depth(self, atom, 0);
        if (param >= 0 && atom != f->self_atom) {
            if (lexical) {
                compiler_fail(self, STR("duplicate parameter binding"));
            }
            return;
        }
    }
    if (f->local_count >= 180) {
        for (uint32_t i = 0; i < f->spill_count; i++) {
            if (f->spills[i].atom == atom && f->spills[i].depth == f->scope_depth) {
                if (lexical || f->spills[i].lexical) {
                    compiler_fail(self, STR("duplicate declaration"));
                }
                return;
            }
        }
        compiler_add_spill(self, atom, immutable);
        if (self->has_error) {
            return;
        }
        SpillVar *s = &f->spills[f->spill_count - 1];
        s->lexical = lexical;
        s->pending = lexical;
        if (lexical) {
            uint8_t mark = f->reg_top;
            uint8_t tmp = compiler_alloc_reg(self);
            compiler_emit(self, enc_abc(OP_LOAD_PRIM, tmp, 5, 0));
            compiler_emit_set_prop_atom(self, f->spill_reg, tmp, atom);
            compiler_free_regs_to(self, mark);
        }
    } else {
        uint8_t reg = compiler_add_local(self, atom, immutable);
        if (self->has_error) {
            return;
        }
        LocalVar *local = &f->locals[checked_index((f->local_count - 1), 240)];
        local->lexical = lexical;
        local->pending = lexical;
        if (lexical) {
            local->init_pc = compiler_emit(self, enc_abc(OP_NOP, reg, 0, 0));
        }
    }
}

// A function compiled before the declaration can be called on either
// side of initialization. Check its captured value at execution time.
static uint8_t compiler_binding_flags(Compiler *self, uint32_t atom, uint32_t *module_slot) {
    int32_t s = self->sp;
    while (s >= 0) {
        FuncScope *f = self->scopes[checked_index((uint32_t)s, 64)].ptr;
        int32_t idx = compiler_find_local_in(self, s, atom);
        if (idx >= 0) {
            LocalVar *v = &f->locals[checked_index((uint32_t)idx, 240)];
            if (v->pending) {
                f->code_buf[v->init_pc] = enc_abc(OP_LOAD_PRIM, v->reg, 5, 0);
            }
            if (atom == f->self_atom && v->depth == 0 && v->is_const) {
                return BIND_CONST | BIND_FUNCTION_NAME;
            }
            if (v->depth == 1) {
                uint32_t *slot = module_slot;
                if (slot) {
                    *slot = f->module_slot;
                }
            }
            return (v->is_const ? BIND_CONST : BIND_LET) | (v->pending ? BIND_PENDING : 0);
        }
        uint32_t i = f->spill_count;
        while (i != 0) {
            i -= 1;
            SpillVar *v = &f->spills[i];
            if (v->atom == atom) {
                if (v->depth == 1) {
                    uint32_t *slot = module_slot;
                    if (slot) {
                        *slot = f->module_slot;
                    }
                }
                return (v->is_const ? BIND_CONST : BIND_LET) | (v->pending ? BIND_PENDING : 0);
            }
        }
        s -= 1;
    }
    return 0;
}

static void compiler_finish_binding(Compiler *self, uint32_t atom) {
    int32_t idx = compiler_find_local_at_depth(self, atom, compiler_fs(self)->scope_depth);
    if (idx >= 0) {
        LocalVar *v = &compiler_fs(self)->locals[checked_index((uint32_t)idx, 240)];
        if (!v->conditional) {
            v->pending = false;
        }
        return;
    }
    uint32_t i = compiler_fs(self)->spill_count;
    while (i != 0) {
        i -= 1;
        if (compiler_fs(self)->spills[i].atom == atom) {
            compiler_fs(self)->spills[i].pending = false;
            return;
        }
    }
}

static bool compiler_try_jump_hoisted_nested_fn(Compiler *self, uint32_t start_pos) {
    FuncScope *f = compiler_fs(self);
    for (uint32_t i = 0; i < f->hoisted_fn_count; i++) {
        if (f->nested_fns[i].start == start_pos) {
            if (f->nested_fns[i].has_end) {
                self->pos = f->nested_fns[i].end_pos;
                self->line = f->nested_fns[i].end_line;
                token_copy_from(&self->cur, &f->nested_fns[i].end_tok);
                self->prev_can_end_expr = f->nested_fns[i].end_ce;
            } else {
                compiler_skip_function_decl(self, false);
            }
            return true;
        }
    }
    return false;
}

static int32_t compiler_record_hoisted_nested_fn(Compiler *self, Token *token, bool is_async) {
    FuncScope *f = compiler_fs(self);
    if (f->hoisted_fn_count >= f->hoisted_fn_cap) {
        uint32_t ncap = f->hoisted_fn_cap == 0 ? 4 : f->hoisted_fn_cap * 2;
        void *np = realloc((void *)f->nested_fns, (size_t)ncap * sizeof(NestedFn));
        if (np == NULL) {
            compiler_fail(self, STR("out of memory scanning functions"));
            return -1;
        }
        f->nested_fns = (NestedFn *)np;
        f->hoisted_fn_cap = ncap;
    }
    NestedFn decl = {.line = 1};
    decl.start = token->start;
    decl.line = token->line;
    decl.is_async = is_async;
    int32_t idx = (int32_t)f->hoisted_fn_count;
    f->nested_fns[f->hoisted_fn_count] = decl;
    f->hoisted_fn_count += 1;
    return idx;
}

XJS_LOCAL void compiler_prescan_pattern_idents(Compiler *self, uint8_t kind) {
    if (self->cur.kind == TK_LBRACK) {
        compiler_next_token(self);
        while (self->cur.kind != TK_RBRACK && self->cur.kind != TK_EOF) {
            if (self->cur.kind == TK_COMMA) {
                compiler_next_token(self);
                continue;
            }
            if (self->cur.kind == TK_DOTDOTDOT) {
                compiler_next_token(self);
            }
            if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
                compiler_prescan_pattern_idents(self, kind);
            } else if (self->cur.kind == TK_IDENT) {
                uint32_t a = compiler_current_atom(self);
                compiler_predeclare_binding(self, a, kind);
                compiler_next_token(self);
            } else {
                compiler_next_token(self);
                continue;
            }
            if (self->cur.kind == TK_ASSIGN) {
                compiler_next_token(self);
                compiler_skip_param_default_expr(self);
            }
            if (self->cur.kind == TK_COMMA) {
                compiler_next_token(self);
            } else {
                break;
            }
        }
        if (self->cur.kind == TK_RBRACK) {
            compiler_next_token(self);
        }
        return;
    }
    if (self->cur.kind == TK_LBRACE) {
        compiler_next_token(self);
        while (self->cur.kind != TK_RBRACE && self->cur.kind != TK_EOF) {
            if (self->cur.kind == TK_DOTDOTDOT) {
                compiler_next_token(self);
                if (self->cur.kind == TK_IDENT) {
                    uint32_t a = compiler_current_atom(self);
                    compiler_predeclare_binding(self, a, kind);
                    compiler_next_token(self);
                }
                if (self->cur.kind == TK_COMMA) {
                    compiler_next_token(self);
                }
                break;
            }
            if (self->cur.kind == TK_LBRACK) {
                int32_t d = 1;
                compiler_next_token(self);
                while (d > 0 && self->cur.kind != TK_EOF) {
                    if (self->cur.kind == TK_BACKTICK) {
                        compiler_skip_template_literal(self);
                        compiler_next_token(self);
                        continue;
                    }
                    if (self->cur.kind == TK_LBRACK) {
                        d += 1;
                    } else if (self->cur.kind == TK_RBRACK) {
                        d -= 1;
                    }
                    compiler_next_token(self);
                }
                if (self->cur.kind == TK_COLON) {
                    compiler_next_token(self);
                    compiler_prescan_pattern_idents(self, kind);
                }
            } else if (compiler_is_prop_name_tok(self->cur.kind) || self->cur.kind == TK_STR ||
                       self->cur.kind == TK_INT || self->cur.kind == TK_FLOAT || self->cur.kind == TK_BIGINT) {
                bool is_id = self->cur.kind == TK_IDENT;
                uint32_t a = is_id ? compiler_current_atom(self) : 0xFFFFFFFFu;
                compiler_next_token(self);
                if (self->cur.kind == TK_COLON) {
                    compiler_next_token(self);
                    compiler_prescan_pattern_idents(self, kind);
                } else if (is_id) {
                    compiler_predeclare_binding(self, a, kind);
                }
            } else {
                compiler_next_token(self);
                continue;
            }
            if (self->cur.kind == TK_ASSIGN) {
                compiler_next_token(self);
                compiler_skip_param_default_expr(self);
            }
            if (self->cur.kind == TK_COMMA) {
                compiler_next_token(self);
            } else {
                break;
            }
        }
        if (self->cur.kind == TK_RBRACE) {
            compiler_next_token(self);
        }
        return;
    }
    if (compiler_binding_identifier(self, kind == BIND_VAR)) {
        uint32_t a = compiler_current_atom(self);
        compiler_predeclare_binding(self, a, kind);
        compiler_next_token(self);
    }
}

XJS_LOCAL void compiler_skip_decl_init_expr(Compiler *self) {
    bool prev_skip = self->skip_num_parse;
    self->skip_num_parse = true;
    int32_t d = 0;
    int32_t last_line = self->cur.line;
    int32_t prev_k = TK_ASSIGN;
    while (self->cur.kind != TK_EOF) {
        if (self->cur.kind == TK_BACKTICK) {
            compiler_skip_template_literal(self);
            last_line = self->line;
            prev_k = TK_STR;
            compiler_next_token(self);
            continue;
        }
        if (d == 0) {
            if (self->cur.kind == TK_COMMA || self->cur.kind == TK_SEMI || self->cur.kind == TK_RBRACE ||
                self->cur.kind == TK_RPAREN) {
                self->skip_num_parse = prev_skip;
                return;
            }
            if (self->cur.line > last_line && prev_k != TK_ASSIGN && prev_k != TK_PLUS && prev_k != TK_MINUS &&
                prev_k != TK_STAR && prev_k != TK_SLASH && prev_k != TK_OR && prev_k != TK_AND &&
                prev_k != TK_QUEST && prev_k != TK_COLON && prev_k != TK_QUEST_QUEST && prev_k != TK_ARROW &&
                prev_k != TK_DOT && prev_k != TK_QUEST_DOT) {
                int32_t k = self->cur.kind;
                if (k == TK_LET || k == TK_CONST || k == TK_VAR || k == TK_FUNC || k == TK_CLASS ||
                    k == TK_IF || k == TK_FOR || k == TK_WHILE || k == TK_DO || k == TK_SWITCH || k == TK_TRY ||
                    k == TK_RETURN || k == TK_THROW || k == TK_BREAK || k == TK_CONTINUE || k == TK_EXPORT ||
                    k == TK_IMPORT) {
                    self->skip_num_parse = prev_skip;
                    return;
                }
            }
        }
        if (self->cur.kind == TK_LBRACE || self->cur.kind == TK_LPAREN || self->cur.kind == TK_LBRACK) {
            d += 1;
        } else if (self->cur.kind == TK_RBRACE || self->cur.kind == TK_RPAREN || self->cur.kind == TK_RBRACK) {
            if (d == 0) {
                self->skip_num_parse = prev_skip;
                return;
            }
            d -= 1;
        }
        last_line = self->cur.line;
        prev_k = self->cur.kind;
        compiler_next_token(self);
    }
    self->skip_num_parse = prev_skip;
}

static bool compiler_strict_directive(Compiler *self, bool block) {
    uint32_t pos = self->pos;
    int32_t line = self->line;
    Token tok = {.line = 1, .before = 1};
    token_copy_from(&tok, &self->cur);
    bool ce = self->prev_can_end_expr;
    if (block) {
        compiler_next_token(self);
    }
    bool strict = false;
    while (self->cur.kind == TK_STR) {
        bool match = compiler_match_kw(self, self->cur.start, self->cur.len, STR("use strict"));
        int32_t last = self->cur.line;
        compiler_next_token(self);
        if (self->cur.kind == TK_SEMI) {
            compiler_next_token(self);
        } else if (self->cur.kind != TK_EOF && self->cur.kind != TK_RBRACE && self->cur.line == last) {
            break;
        }
        if (match) {
            strict = true;
            break;
        }
    }
    self->pos = pos;
    self->line = line;
    token_copy_from(&self->cur, &tok);
    self->prev_can_end_expr = ce;
    return strict;
}

// A label (or case) permits a declaration. A conditional expression's
// second arm must keep any named function expression local to itself.
static int32_t compiler_preceding_token(Compiler *self, bool top, uint32_t *conditional) {
    if (top && self->cur.kind == TK_QUEST) {
        conditional[0] += 1;
    }
    if (top && self->cur.kind == TK_COLON) {
        if (conditional[0] == 0) {
            return TK_SEMI;
        }
        conditional[0] -= 1;
    }
    return self->cur.kind;
}

static void compiler_prescan_bindings(Compiler *self, bool script, bool body) {
    uint32_t before_args = self->arguments_seen;
    if (!script && self->cur.kind != TK_LBRACE) {
        return;
    }
    uint32_t save_pos = self->pos;
    int32_t save_line = self->line;
    Token save_tok = {.line = 1, .before = 1};
    token_copy_from(&save_tok, &self->cur);
    bool save_ce = self->prev_can_end_expr;
    if (!script) {
        compiler_fs(self)->scope_depth += 1;
    }
    // Retain positions in the function's existing hoist list. Blocks
    // without declarations allocate no temporary buffers.
    uint32_t first_decl = compiler_fs(self)->hoisted_fn_count;
    if (!script) {
        compiler_next_token(self);
    }
    int32_t bdepth = 1;
    int32_t pdepth = 0;
    int32_t kdepth = 0;
    int32_t prev_kind = TK_LBRACE;
    bool control_head = false;
    uint32_t conditional_depth = 0;
    while (bdepth > 0 && self->cur.kind != TK_EOF && !self->has_error) {
        if (self->cur.kind == TK_BACKTICK) {
            compiler_skip_template_literal(self);
            prev_kind = TK_STR;
            compiler_next_token(self);
            continue;
        }
        if (!script && !body && bdepth > 1) {
            if (self->cur.kind == TK_LBRACE) {
                bdepth += 1;
            } else if (self->cur.kind == TK_RBRACE) {
                bdepth -= 1;
            }
            prev_kind = self->cur.kind;
            compiler_next_token(self);
            continue;
        }
        bool is_prop = prev_kind == TK_DOT || prev_kind == TK_QUEST_DOT;
        bool can_decl = (uint32_t)prev_kind >= 128u || (k_tok_flags[prev_kind] & 2u) == 0;
        bool single = (prev_kind == TK_RPAREN && control_head) || prev_kind == TK_DO || prev_kind == TK_ELSE;
        bool at_body_top = bdepth == 1 && pdepth == 0 && kdepth == 0 && !single && can_decl;
        if (pdepth == 0 && self->cur.kind != TK_LPAREN &&
            !(prev_kind == TK_FOR && self->cur.kind == TK_AWAIT)) {
            control_head = self->cur.kind == TK_IF || self->cur.kind == TK_WHILE || self->cur.kind == TK_FOR ||
                           self->cur.kind == TK_WITH;
        }
        bool async_decl = false;
        if (!is_prop && compiler_is_cur_async(self)) {
            uint32_t sp2 = self->pos;
            int32_t sl2 = self->line;
            Token st2 = {.line = 1, .before = 1};
            token_copy_from(&st2, &self->cur);
            bool sce2 = self->prev_can_end_expr;
            compiler_next_token(self);
            if (self->cur.kind == TK_FUNC && self->cur.line == st2.line) {
                async_decl = true;
            } else {
                self->pos = sp2;
                self->line = sl2;
                token_copy_from(&self->cur, &st2);
                self->prev_can_end_expr = sce2;
            }
        }
        if (!is_prop && self->cur.kind == TK_FUNC) {
            int32_t rec_idx = -1;
            if (!script && at_body_top) {
                uint32_t fn_sp = self->pos;
                int32_t fn_sl = self->line;
                Token fn_st = {.line = 1, .before = 1};
                token_copy_from(&fn_st, &self->cur);
                bool fn_sce = self->prev_can_end_expr;
                compiler_next_token(self);
                if (self->cur.kind == TK_STAR) {
                    compiler_next_token(self);
                }
                if (self->cur.kind == TK_IDENT) {
                    uint32_t fa = compiler_current_atom(self);
                    bool lexical = compiler_fs(self)->module_slot != 0 || (!body && compiler_fs(self)->strict);
                    compiler_predeclare_binding(self, fa, lexical ? BIND_LET : BIND_VAR);
                    rec_idx = compiler_record_hoisted_nested_fn(self, &fn_st, async_decl);
                }
                self->pos = fn_sp;
                self->line = fn_sl;
                token_copy_from(&self->cur, &fn_st);
                self->prev_can_end_expr = fn_sce;
            }
            compiler_skip_function_decl(self, true);
            if (rec_idx >= 0 && (uint32_t)rec_idx < compiler_fs(self)->hoisted_fn_count) {
                NestedFn *nf = &compiler_fs(self)->nested_fns[rec_idx];
                nf->end_pos = self->pos;
                nf->end_line = self->line;
                token_copy_from(&nf->end_tok, &self->cur);
                nf->end_ce = self->prev_can_end_expr;
                nf->has_end = true;
            }
            prev_kind = TK_RBRACE;
            continue;
        }
        // Skip any nested `class` (pre-declaring name if declaration at body top)
        if (!is_prop && self->cur.kind == TK_CLASS) {
            compiler_next_token(self);
            if (at_body_top && self->cur.kind == TK_IDENT) {
                uint32_t ca = compiler_current_atom(self);
                compiler_predeclare_binding(self, ca, BIND_LET);
                compiler_next_token(self);
            }
            bool prev_skip = self->skip_num_parse;
            self->skip_num_parse = true;
            int32_t cd = 0;
            while (self->cur.kind != TK_EOF) {
                if (self->cur.kind == TK_BACKTICK) {
                    compiler_skip_template_literal(self);
                    compiler_next_token(self);
                    continue;
                }
                if (self->cur.kind == TK_LBRACE && cd == 0) {
                    int32_t bd = 1;
                    compiler_next_token(self);
                    while (bd > 0 && self->cur.kind != TK_EOF) {
                        if (self->cur.kind == TK_BACKTICK) {
                            compiler_skip_template_literal(self);
                            compiler_next_token(self);
                            continue;
                        }
                        if (self->cur.kind == TK_LBRACE) {
                            bd += 1;
                        } else if (self->cur.kind == TK_RBRACE) {
                            bd -= 1;
                        }
                        compiler_next_token(self);
                    }
                    break;
                }
                if (self->cur.kind == TK_LPAREN || self->cur.kind == TK_LBRACK) {
                    cd += 1;
                } else if (self->cur.kind == TK_RPAREN || self->cur.kind == TK_RBRACK) {
                    if (cd > 0) {
                        cd -= 1;
                    }
                }
                compiler_next_token(self);
            }
            self->skip_num_parse = prev_skip;
            prev_kind = TK_RBRACE;
            continue;
        }
        // Skip arrow function `{ ... }` bodies so inner `var` doesn't leak out
        if (self->cur.kind == TK_ARROW) {
            bool prev_skip = self->skip_num_parse;
            self->skip_num_parse = true;
            compiler_next_token(self);
            if (self->cur.kind == TK_LBRACE) {
                int32_t bd = 1;
                compiler_next_token(self);
                while (bd > 0 && self->cur.kind != TK_EOF) {
                    if (self->cur.kind == TK_BACKTICK) {
                        compiler_skip_template_literal(self);
                        compiler_next_token(self);
                        continue;
                    }
                    if (self->cur.kind == TK_LBRACE) {
                        bd += 1;
                    } else if (self->cur.kind == TK_RBRACE) {
                        bd -= 1;
                    }
                    compiler_next_token(self);
                }
                self->skip_num_parse = prev_skip;
                prev_kind = TK_RBRACE;
                continue;
            }
            self->skip_num_parse = prev_skip;
            prev_kind = TK_ARROW;
            continue;
        }
        if (at_body_top && !script && !is_prop) {
            uint8_t resource = compiler_using_kind(self, false);
            if (resource == 2) {
                compiler_next_token(self);
            }
            if (resource != 0) {
                self->cur.kind = TK_CONST;
            }
        }
        // Pre-declare `var` (anywhere in this function) and `let`/`const` (at body top)
        if (!is_prop && ((body && self->cur.kind == TK_VAR) ||
                         (at_body_top && (self->cur.kind == TK_LET || self->cur.kind == TK_CONST)))) {
            uint8_t kind =
                self->cur.kind == TK_CONST ? BIND_CONST : (self->cur.kind == TK_VAR ? BIND_VAR : BIND_LET);
            compiler_next_token(self);
            while (self->cur.kind != TK_EOF) {
                if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
                    compiler_prescan_pattern_idents(self, kind);
                } else if (compiler_binding_identifier(self, kind == BIND_VAR)) {
                    uint32_t a = compiler_current_atom(self);
                    compiler_predeclare_binding(self, a, kind);
                    compiler_next_token(self);
                } else {
                    break;
                }
                if (self->cur.kind == TK_ASSIGN) {
                    compiler_next_token(self);
                    compiler_skip_decl_init_expr(self);
                }
                if (self->cur.kind == TK_COMMA) {
                    compiler_next_token(self);
                    continue;
                }
                break;
            }
            prev_kind = TK_SEMI;
            continue;
        }
        if (self->cur.kind == TK_LBRACE) {
            bdepth += 1;
        } else if (self->cur.kind == TK_RBRACE) {
            bdepth -= 1;
            if (bdepth == 0) {
                break;
            }
        } else if (self->cur.kind == TK_LPAREN) {
            pdepth += 1;
        } else if (self->cur.kind == TK_RPAREN) {
            if (pdepth > 0) {
                pdepth -= 1;
            }
        } else if (self->cur.kind == TK_LBRACK) {
            kdepth += 1;
        } else if (self->cur.kind == TK_RBRACK) {
            if (kdepth > 0) {
                kdepth -= 1;
            }
        }
        prev_kind =
            compiler_preceding_token(self, bdepth == 1 && pdepth == 0 && kdepth == 0, &conditional_depth);
        compiler_next_token(self);
    }
    // In sloppy functions arguments is a mutable binding. Keep it in a
    // normal local so a write (also in a pattern) is visible to arrows.
    if (!script && body && before_args != self->arguments_seen && !compiler_fs(self)->strict &&
        !compiler_fs(self)->is_arrow && compiler_fs(self)->module_slot == 0 && !self->has_error &&
        compiler_find_local(self, self->atom_arguments) < 0 &&
        !compiler_find_spill_in(self, self->sp, self->atom_arguments)) {
        uint8_t reg = compiler_add_local(self, self->atom_arguments, false);
        compiler_fs(self)->has_args = true;
        compiler_emit(self, enc_abc(OP_ARGUMENTS, reg, 0, 0));
    }
    // Resolve captures only once every binding in this block is known.
    uint32_t end_decl = compiler_fs(self)->hoisted_fn_count;
    for (uint32_t i = first_decl; i < end_decl && !self->has_error; i++) {
        NestedFn *decl = &compiler_fs(self)->nested_fns[i];
        self->pos = decl->start;
        self->line = decl->line;
        compiler_next_token(self);
        compiler_compile_nested_fn_decl(self, decl->is_async);
    }
    if (!script) {
        compiler_fs(self)->scope_depth -= 1;
    }
    self->pos = save_pos;
    self->line = save_line;
    token_copy_from(&self->cur, &save_tok);
    self->prev_can_end_expr = save_ce;
}

static int32_t compiler_resolve_upval(Compiler *self, int32_t sidx, uint32_t atom) {
    if (sidx <= 0) {
        return -1;
    }
    int32_t parent_local = compiler_find_local_in(self, sidx - 1, atom);
    if (parent_local >= 0) {
        FuncScope *pf = self->scopes[checked_index((uint32_t)(sidx - 1), 64)].ptr;
        LocalVar *local = &pf->locals[checked_index((uint32_t)parent_local, 240)];
        local->captured = true;
        uint8_t preg = local->reg;
        pf->captured_regs[preg >> 6] |= UINT64_C(1) << (preg & 63);
        return scope_add_upval(self->scopes[checked_index((uint32_t)sidx, 64)].ptr, 1, preg);
    }
    int32_t parent_uv = compiler_resolve_upval(self, sidx - 1, atom);
    if (parent_uv >= 0) {
        return scope_add_upval(self->scopes[checked_index((uint32_t)sidx, 64)].ptr, 0, (uint8_t)parent_uv);
    }
    return -1;
}

static int32_t compiler_find_hoisted_fn(Compiler *self, uint32_t atom) {
    for (uint32_t i = 0; i < self->hoisted_count; i++) {
        if (self->hoisted[i].atom == atom) {
            return (int32_t)self->hoisted[i].proto_idx;
        }
    }
    return -1;
}

static uint8_t compiler_alloc_ic(Compiler *self, uint32_t atom_id) {
    return scope_add_ic(compiler_fs(self), atom_id);
}

static void compiler_emit_private(Compiler *self, uint8_t op, uint8_t a, uint8_t b, uint32_t atom) {
    int32_t idx = compiler_find_local(self, atom);
    if (idx >= 0) {
        compiler_emit(self,
                      enc_abc(op, a, b, compiler_fs(self)->locals[checked_index((uint32_t)idx, 240)].reg));
        return;
    }
    int32_t uv = compiler_resolve_upval(self, self->sp, atom);
    if (uv < 0) {
        compiler_fail(self, STR("undeclared private name"));
        return;
    }
    uint8_t key = compiler_alloc_reg(self);
    compiler_emit(self, enc_abc(OP_GET_UPVAL, key, (uint8_t)uv, 0));
    compiler_emit(self, enc_abc(op, a, b, key));
    compiler_free_regs_to(self, key);
}

static uint32_t compiler_emit(Compiler *self, uint32_t ins) {
    FuncScope *f = compiler_fs(self);
    if (self->debug_lines && !f->oom && dec_op(ins) != OP_NOP) {
        int32_t raw_line = self->cur.line > 0 ? self->cur.line : self->line;
        uint32_t cur_line = (raw_line > 0 ? (uint32_t)raw_line : 1u) + self->base_line;
        if (f->line_count == 0 || f->line_nums[f->line_count - 1] != cur_line) {
            if (f->line_count > 0 && f->line_pcs[f->line_count - 1] == f->code_len) {
                f->line_nums[f->line_count - 1] = cur_line;
            } else {
                if (f->line_count + 1 > f->line_cap) {
                    uint32_t ncap = f->line_cap == 0 ? 32u : f->line_cap * 2u;
                    uint32_t *np = (uint32_t *)realloc(f->line_pcs, (size_t)ncap * sizeof(uint32_t));
                    uint32_t *nl = np != NULL ? (uint32_t *)realloc(f->line_nums, (size_t)ncap * sizeof(uint32_t)) : NULL;
                    if (np != NULL) {
                        f->line_pcs = np;
                    }
                    if (nl != NULL) {
                        f->line_nums = nl;
                        f->line_cap = ncap;
                    } else {
                        f->oom = true;
                    }
                }
                if (!f->oom) {
                    f->line_pcs[f->line_count] = f->code_len;
                    f->line_nums[f->line_count] = cur_line;
                    f->line_count += 1;
                }
            }
        }
    }
    uint32_t idx = scope_emit(f, ins);
    if (f->oom || self->mod->oom) {
        self->oom = true;
        self->has_error = true;
    }
    return idx;
}

static uint32_t compiler_cur_code_len(Compiler *self) {
    return compiler_fs(self)->code_len;
}

static void compiler_patch_jmp(Compiler *self, uint32_t ins_idx, uint32_t target_idx) {
    FuncScope *f = compiler_fs(self);
    if (f->oom || ins_idx >= f->code_len) {
        return;
    }
    uint32_t old = f->code_buf[ins_idx];
    int32_t offset = (int32_t)target_idx - ((int32_t)ins_idx + 1);
    f->code_buf[ins_idx] = enc_asbx(dec_op(old), dec_a(old), offset);
}

// A nested closure may outlive a lexical block even while its parent
// function is running. Close the captured slots before reusing them.
static uint8_t compiler_first_scope_capture(Compiler *self, int32_t depth) {
    FuncScope *f = compiler_fs(self);
    uint8_t first = 255;
    for (uint32_t i = f->local_count; i > 0; i--) {
        LocalVar *v = &f->locals[checked_index((i - 1), 240)];
        if (v->depth < depth) {
            break;
        }
        if (v->captured && v->reg < first) {
            first = v->reg;
        }
    }
    return first;
}

static void compiler_pop_scope_locals(Compiler *self) {
    FuncScope *f = compiler_fs(self);
    uint8_t first = compiler_first_scope_capture(self, f->scope_depth);
    if (first != 255) {
        compiler_emit(self, enc_abc(OP_CLOSE_UPVALS, first, 0, 0));
    }
    while (f->local_count > 0) {
        if (f->locals[checked_index((f->local_count - 1), 240)].depth < f->scope_depth) {
            break;
        }
        f->local_count -= 1;
    }
    while (f->spill_count > 0 && f->spills != NULL) {
        if (f->spills[f->spill_count - 1].depth < f->scope_depth) {
            break;
        }
        f->spill_count -= 1;
    }
    uint8_t top = f->local_count == 0 ? 0 : f->locals[checked_index((f->local_count - 1), 240)].reg + 1;
    if (f->spill_reg != 255 && top <= f->spill_reg) {
        top = (uint8_t)(f->spill_reg + 1);
    }
    f->reg_top = top;
}

// Map builtin method atom to BM_* id (or 255 if ordinary property/method)
static uint8_t compiler_lookup_builtin_method(Compiler *self, uint32_t atom) {
    if (atom == self->atom_includes) {
        return BM_INCLUDES;
    }
    if (atom == self->atom_indexOf) {
        return BM_INDEX_OF;
    }
    if (atom == self->atom_slice) {
        return BM_SLICE;
    }
    if (atom == self->atom_startsWith) {
        return BM_STARTS_WITH;
    }
    if (atom == self->atom_endsWith) {
        return BM_ENDS_WITH;
    }
    if (atom == self->atom_charCodeAt) {
        return BM_CHAR_CODE;
    }
    if (atom == self->atom_split) {
        return BM_SPLIT;
    }
    if (atom == self->atom_join) {
        return BM_JOIN;
    }
    if (atom == self->atom_pop) {
        return BM_POP;
    }
    if (atom == self->atom_fill) {
        return BM_FILL;
    }
    if (atom == self->atom_map) {
        return BM_MAP;
    }
    if (atom == self->atom_filter) {
        return BM_FILTER;
    }
    if (atom == self->atom_forEach) {
        return BM_FOREACH;
    }
    if (atom == self->atom_reduce) {
        return BM_REDUCE;
    }
    if (atom == self->atom_then) {
        return BM_THEN;
    }
    if (atom == self->atom_catch) {
        return BM_CATCH;
    }
    if (atom == self->atom_finally) {
        return BM_FINALLY;
    }
    if (atom == self->atom_push) {
        return BM_PUSH;
    }
    return 255;
}

// Skip balanced expression tokens inside a parameter default value `(a = foo(1, {b:2}), c)`
static void compiler_skip_param_default_expr(Compiler *self) {
    bool prev_skip = self->skip_num_parse;
    self->skip_num_parse = true;
    int32_t depth = 0;
    while (self->cur.kind != TK_EOF) {
        if (self->cur.kind == TK_BACKTICK) {
            compiler_skip_template_literal(self);
            compiler_next_token(self);
            continue;
        }
        if (self->cur.kind == TK_LPAREN || self->cur.kind == TK_LBRACE || self->cur.kind == TK_LBRACK) {
            depth += 1;
        } else if (self->cur.kind == TK_RPAREN || self->cur.kind == TK_RBRACE || self->cur.kind == TK_RBRACK) {
            if (depth == 0) {
                break;
            }
            depth -= 1;
        } else if (depth == 0 && self->cur.kind == TK_COMMA) {
            break;
        }
        compiler_next_token(self);
    }
    self->skip_num_parse = prev_skip;
}

// Parse parameter list after '(' up to ')' supporting defaults (`b = 10`), rest (`...args`), and destructuring (`{a, b}`, `[x, y]`)
static bool compiler_parse_param_list(Compiler *self, ParamSpec *out_params, uint8_t *out_total,
                                      uint8_t *out_arity, bool *out_has_rest) {
    uint8_t total = 0;
    uint8_t arity = 0;
    bool has_rest = false;
    while (self->cur.kind != TK_RPAREN && self->cur.kind != TK_EOF) {
        if (total >= 64) {
            return false;
        }
        bool is_r = false;
        if (self->cur.kind == TK_DOTDOTDOT) {
            is_r = true;
            has_rest = true;
            compiler_next_token(self);
        }
        bool is_pat = false;
        uint32_t patom = 0xFFFFFFFFu;
        uint32_t ppos = 0;
        int32_t pline = 1;
        if (self->cur.kind == TK_LBRACE || self->cur.kind == TK_LBRACK) {
            is_pat = true;
            ppos = self->cur.start;
            pline = self->cur.line;
            int32_t depth = 1;
            compiler_next_token(self);
            while (depth > 0 && self->cur.kind != TK_EOF) {
                if (self->cur.kind == TK_BACKTICK) {
                    compiler_skip_template_literal(self);
                    compiler_next_token(self);
                    continue;
                }
                if (self->cur.kind == TK_LBRACE || self->cur.kind == TK_LBRACK || self->cur.kind == TK_LPAREN) {
                    depth += 1;
                } else if (self->cur.kind == TK_RBRACE || self->cur.kind == TK_RBRACK ||
                           self->cur.kind == TK_RPAREN) {
                    depth -= 1;
                }
                compiler_next_token(self);
            }
        } else if (self->cur.kind == TK_IDENT || self->cur.kind == TK_AWAIT) {
            patom = compiler_current_atom(self);
            compiler_next_token(self);
        } else {
            return false;
        }
        bool has_def = false;
        uint32_t dpos = 0;
        int32_t dline = 1;
        if (!is_r && self->cur.kind == TK_ASSIGN) {
            has_def = true;
            dpos = self->pos;
            dline = self->line;
            compiler_next_token(self);
            compiler_skip_param_default_expr(self);
        }
        ParamSpec record = {.pat_line = 1, .def_line = 1};
        record.atom = patom;
        record.has_default = has_def;
        record.is_rest = is_r;
        record.is_pattern = is_pat;
        record.pat_pos = ppos;
        record.pat_line = pline;
        record.def_pos = dpos;
        record.def_line = dline;
        out_params[total] = record;
        total += 1;
        if (!is_r) {
            arity += 1;
        } else if (self->cur.kind != TK_RPAREN) {
            return false;
        }
        if (self->cur.kind == TK_COMMA) {
            compiler_next_token(self);
        } else {
            break;
        }
    }
    *out_total = total;
    *out_arity = arity;
    *out_has_rest = has_rest;
    return self->cur.kind == TK_RPAREN;
}

// Defaults can read earlier parameters, but later parameters are still
// uninitialized even when the caller supplied an argument for them.
static void compiler_set_function_length(Compiler *self, uint32_t proto, const ParamSpec *params,
                                         uint8_t count) {
    for (uint8_t i = 0; i < count; i++) {
        if (params[i].has_default) {
            self->mod->protos[proto].flags |= (uint16_t)(((uint16_t)i + 1) << 8);
            break;
        }
    }
}

static bool compiler_declare_params(Compiler *self, const ParamSpec *params, uint8_t count) {
    bool separate = false;
    for (uint8_t i = 0; i < count; i++) {
        if (params[i].is_pattern || params[i].has_default) {
            separate = true;
        }
    }
    if (!separate) {
        for (uint8_t i = 0; i < count; i++) {
            compiler_add_local(self, params[i].atom, false);
        }
        return false;
    }
    for (uint8_t i = 0; i < count; i++) {
        compiler_alloc_reg(self);
    }
    uint32_t pos = self->pos;
    int32_t line = self->line;
    Token tok = {.line = 1, .before = 1};
    token_copy_from(&tok, &self->cur);
    bool ce = self->prev_can_end_expr;
    for (uint8_t i = 0; i < count && !self->has_error; i++) {
        if (params[i].is_pattern) {
            self->pos = params[i].pat_pos;
            self->line = params[i].pat_line;
            compiler_next_token(self);
            compiler_prescan_pattern_idents(self, BIND_LET);
        } else {
            compiler_predeclare_binding(self, params[i].atom, BIND_LET);
        }
    }
    self->pos = pos;
    self->line = line;
    token_copy_from(&self->cur, &tok);
    self->prev_can_end_expr = ce;
    return true;
}

static void compiler_emit_param_defaults(Compiler *self, const ParamSpec *params, uint8_t total_params) {
    compiler_fs(self)->in_params = true;
    uint32_t save_pos = self->pos;
    int32_t save_line = self->line;
    Token save_tok = {.line = 1, .before = 1};
    token_copy_from(&save_tok, &self->cur);
    bool save_ce = self->prev_can_end_expr;
    for (uint8_t i = 0; i < total_params; i++) {
        if (params[i].has_default) {
            uint8_t preg = i;
            uint32_t jskip = compiler_emit(self, enc_asbx(OP_JMP_NOT_UNDEF, preg, 0));
            self->pos = params[i].def_pos;
            self->line = params[i].def_line;
            compiler_next_token(self);
            if (params[i].is_pattern) {
                compiler_compile_assign_into(self, preg);
            } else {
                compiler_compile_named_assign(self, preg, params[i].atom);
            }
            compiler_patch_jmp(self, jskip, compiler_cur_code_len(self));
        }
        if (params[i].is_pattern) {
            self->pos = params[i].pat_pos;
            self->line = params[i].pat_line;
            compiler_next_token(self);
            compiler_compile_binding_pattern(self, i, false);
        } else {
            compiler_emit_store_raw(self, params[i].atom, i);
            compiler_finish_binding(self, params[i].atom);
        }
    }
    self->pos = save_pos;
    self->line = save_line;
    token_copy_from(&self->cur, &save_tok);
    self->prev_can_end_expr = save_ce;
    compiler_fs(self)->in_params = false;
}

static void compiler_get_class_capture(Compiler *self, uint8_t dst, uint8_t reg) {
    if (self->sp > 0) {
        FuncScope *pf = self->scopes[checked_index((uint32_t)(self->sp - 1), 64)].ptr;
        pf->captured_regs[reg >> 6] |= UINT64_C(1) << (reg & 63);
    }
    int32_t uv = scope_add_upval(compiler_fs(self), 1, reg);
    if (uv < 0) {
        compiler_fail(self, STR("too many class captures"));
        return;
    }
    compiler_emit(self, enc_abc(OP_GET_UPVAL, dst, (uint8_t)uv, 0));
}

// The initializer is created in the class scope. A constructor parameter
// cannot shadow a name used in a field initializer.
static void compiler_emit_instance_fields(Compiler *self, int32_t owner, uint32_t init_reg, uint8_t receiver) {
    if (init_reg == 0xFFFFFFFFu) {
        return;
    }
    uint8_t recv = compiler_alloc_reg(self);
    uint8_t fn_reg = compiler_alloc_reg(self);
    if (receiver == 255) {
        compiler_emit(self, enc_abc(OP_THIS, recv, 0, 0));
    } else {
        compiler_emit(self, enc_abc(OP_MOV, recv, receiver, 0));
    }
    int32_t uv = compiler_capture_reg_from(self, self->sp, owner - 1, (uint8_t)init_reg);
    if (uv < 0) {
        compiler_fail(self, STR("too many class captures"));
        return;
    }
    compiler_emit(self, enc_abc(OP_GET_UPVAL, fn_reg, (uint8_t)uv, 0));
    compiler_emit(self, enc_abc(OP_CALL_METHOD, fn_reg, recv, 0));
    compiler_free_regs_to(self, recv);
}

// Implicit returns and a return of undefined both use the receiver
// bound by super(), which may differ from the preallocated object.
static void compiler_emit_return(Compiler *self, uint8_t result) {
    uint8_t receiver = compiler_fs(self)->this_reg;
    if (receiver != 255) {
        uint8_t handlers = compiler_fs(self)->handler_depth;
        if (result != 255) compiler_emit(self, enc_asbx(OP_JMP_NOT_UNDEF, result, handlers ? 3 : 2));
        // A finally block can still bind this or replace the return value.
        if (handlers) compiler_emit(self, enc_asbx(OP_LEAVE, handlers, 0));
        compiler_emit(self, enc_abc(OP_CHECK_BINDING, receiver, 0, 0));
        compiler_emit(self, enc_abc(OP_RET, receiver, 0, 0));
        if (result == 255) return;
    }
    compiler_emit(self, result == 255 ? enc_abc(OP_RET_UNDEF, 0, 0, 0) : enc_abc(OP_RET, result, 0, 0));
}

// A leading super(...) with simple arguments binds this on every path that
// reaches the rest of the constructor. Keep using the VM receiver directly.
// Nested expressions or a possible lexical read require the shared slot.
static bool compiler_starts_with_super(Compiler *self) {
    if (self->cur.kind != TK_LBRACE) return false;
    uint32_t pos = self->pos;
    int32_t line = self->line;
    Token tok = self->cur;
    bool can_end = self->prev_can_end_expr;
    bool direct = false;
    compiler_next_token(self);
    if (self->cur.kind == TK_SUPER) {
        compiler_next_token(self);
        if (self->cur.kind == TK_LPAREN) {
            for (;;) {
                compiler_next_token(self);
                int32_t k = self->cur.kind;
                if (self->has_error || k == TK_EOF || k == TK_THIS || k == TK_SUPER || k == TK_ARROW ||
                    k == TK_LPAREN || k == TK_BACKTICK) break;
                if (k == TK_RPAREN) {
                    direct = true;
                    break;
                }
            }
        }
    }
    self->pos = pos;
    self->line = line;
    self->cur = tok;
    self->prev_can_end_expr = can_end;
    return direct;
}

static CompiledFunction compiler_compile_fn_body_ext(Compiler *self, uint32_t name_atom, uint32_t sup_atom,
                                                     const ParamSpec *params, uint8_t total_params,
                                                     uint8_t arity, bool has_rest, bool is_arrow_expr,
                                                     bool is_async, bool is_gen, bool is_arrow, uint8_t dst_reg,
                                                     uint32_t ctor_init_reg, bool is_derived_ctor,
                                                     bool bind_self, bool static_method, bool static_block,
                                                     uint32_t source_start) {
    int32_t body_line = self->cur.line;
    uint16_t pflags = (uint16_t)((((is_async ? FN_FLAG_ASYNC : 0) | (has_rest ? FN_FLAG_HAS_REST : 0)) |
                                  (is_gen ? FN_FLAG_GENERATOR : 0)) |
                                 (is_arrow ? FN_FLAG_ARROW : 0));
    uint32_t pidx = module_add_proto(self->mod, name_atom, arity, pflags);
    if (self->module_count != 0 && name_atom == module_intern_cstr(self->mod, STR("@value"))) {
        self->mod->protos[pidx].name_atom = module_intern_cstr(self->mod, STR("default"));
    }
    if (!compiler_push_fn_scope(self, pidx, bind_self ? name_atom : 0xFFFFFFFFu, sup_atom, arity)) {
        return (CompiledFunction){pidx, ((uint16_t)0)};
    }
    compiler_fs(self)->is_async = is_async;
    compiler_fs(self)->is_generator = is_gen;
    compiler_fs(self)->is_arrow = is_arrow;
    compiler_fs(self)->has_rest = has_rest;
    compiler_fs(self)->ctor_init_reg = ctor_init_reg;
    compiler_fs(self)->is_derived_ctor = is_derived_ctor;
    compiler_fs(self)->static_method =
        (is_arrow && self->sp > 0)
            ? self->scopes[checked_index((uint32_t)(self->sp - 1), 64)].ptr->static_method
            : static_method;
    compiler_fs(self)->class_initializer = static_block;
    // Arrow parameters inherit [Await] from the surrounding grammar.
    // The concise body below has its own await context.
    if (is_arrow && self->sp > 0) {
        FuncScope *outer = self->scopes[checked_index((uint32_t)(self->sp - 1), 64)].ptr;
        if (outer->is_async || outer->class_initializer) {
            compiler_fs(self)->is_async = true;
        }
    }
    compiler_check_params(self, params, total_params, is_arrow_expr);
    if (bind_self) {
        compiler_check_strict_name(self, name_atom, false);
    }
    bool split_params = compiler_declare_params(self, params, total_params);
    bool self_shadowed = compiler_find_local_at_depth(self, name_atom, 0) >= 0;
    uint8_t self_r = 255;
    if (bind_self && !self_shadowed && name_atom != 0xFFFFFFFFu &&
        name_atom != module_intern_cstr(self->mod, STR(""))) {
        self_r = compiler_add_local(self, name_atom, true);
    }
    if (is_derived_ctor && (split_params || !compiler_starts_with_super(self))) {
        // The VM preallocates a receiver, but JS cannot read it until super()
        // completes. Arrows created earlier must see the eventual binding.
        uint8_t slot = compiler_add_local(self, 0xFFFFFFFFu, false);
        compiler_fs(self)->this_reg = slot;
        compiler_emit(self, enc_abc(OP_LOAD_PRIM, slot, 5, 0));
    } else if (!is_derived_ctor && ctor_init_reg != 0xFFFFFFFFu) {
        compiler_emit_instance_fields(self, self->sp, ctor_init_reg, 255);
    }
    if (split_params && !self->has_error) {
        compiler_emit_param_defaults(self, params, total_params);
    }
    compiler_fs(self)->is_async = is_async;
    if (is_arrow_expr) {
        // The enclosing function read the first token before we knew
        // whether the arrow's concise body allowed an AwaitExpression.
        if (self->cur.kind == TK_AWAIT || compiler_is_cur_kw(self, STR("await"))) {
            self->cur.kind = (is_async || compiler_in_module_code(self)) ? TK_AWAIT : TK_IDENT;
            compiler_update_can_end_expr(self, self->cur.kind);
        }
        uint8_t r = compiler_alloc_reg(self);
        compiler_compile_assign_into(self, r);
        compiler_emit(self, enc_abc(OP_RET, r, 0, 0));
    } else {
        compiler_compile_function_block(self);
    }
    // Resolve after nested functions have collected their captures. Named
    // functions with no self read need no dynamic callee at JIT entry.
    FuncScope *body = compiler_fs(self);
    if (body->this_reg != 255) compiler_emit_return(self, 255);
    if (self_r != 255 && body->self_referenced) {
        if (body->upval_count == 0 && dst_reg != 255) {
            uint32_t self_k = compiler_constant(self, val_func(pidx));
            body->callee_init =
                self_k < 65536 ? enc_abx(OP_LOADK, self_r, (uint16_t)self_k) : enc_abc(OP_CALLEE, self_r, 0, 0);
        } else {
            body->callee_init = enc_abc(OP_CALLEE, self_r, 0, 0);
        }
    }
    CompiledFunction resolved = compiler_finish_and_pop_fn_scope(self, source_start, body_line);
    uint32_t done_pidx = resolved.proto;
    uint16_t uvc = resolved.captures;
    compiler_set_function_length(self, done_pidx, params, total_params);
    if (dst_reg != 255) {
        uint32_t start = compiler_cur_code_len(self);
        if (uvc == 0) {
            uint32_t k = compiler_constant(self, val_func(done_pidx));
            compiler_emit_constant(self, OP_LOADK, dst_reg, k);
        } else {
            compiler_emit(self, enc_abx(OP_CLOSURE, dst_reg, (uint16_t)done_pidx));
        }
        if ((bind_self || is_arrow) && module_atom_len(self->mod, name_atom) == 0) {
            compiler_mark_anonymous(self, start, done_pidx);
        }
    }
    return (CompiledFunction){done_pidx, uvc};
}

static inline uint32_t compiler_peek_non_hspace_pos(const Compiler *self) {
    uint32_t p = self->pos;
    while (p < self->src_len && (self->src[p] == (uint8_t)' ' || self->src[p] == (uint8_t)'\t')) {
        p++;
    }
    return p;
}

static bool compiler_try_compile_arrow_into(Compiler *self, uint8_t dst) {
    if (self->cur.kind == TK_IDENT && !compiler_is_cur_async(self)) {
        uint32_t p = compiler_peek_non_hspace_pos(self);
        if (p < self->src_len && self->src[p] != (uint8_t)'/' &&
            !(self->src[p] == (uint8_t)'=' && p + 1u < self->src_len && self->src[p + 1u] == (uint8_t)'>')) {
            return false;
        }
    }
    uint32_t sp = self->pos;
    int32_t sl = self->line;
    Token st = {.line = 1, .before = 1};
    token_copy_from(&st, &self->cur);
    bool sce = self->prev_can_end_expr;
    bool is_async = false;
    if (compiler_is_cur_async(self)) {
        uint32_t sp2 = self->pos;
        int32_t sl2 = self->line;
        Token st2 = {.line = 1, .before = 1};
        token_copy_from(&st2, &self->cur);
        bool sce2 = self->prev_can_end_expr;
        compiler_next_token(self);
        if (self->cur.kind == TK_LPAREN || self->cur.kind == TK_IDENT) {
            is_async = true;
        } else {
            self->pos = sp2;
            self->line = sl2;
            token_copy_from(&self->cur, &st2);
            self->prev_can_end_expr = sce2;
            return false;
        }
    }
    if (self->cur.kind == TK_IDENT) {
        uint32_t pa = compiler_current_atom(self);
        compiler_next_token(self);
        if (self->cur.kind == TK_ARROW) {
            compiler_next_token(self);
            ParamSpec record = {.pat_line = 1, .def_line = 1};
            record.atom = pa;
            uint32_t anon = module_intern_cstr(self->mod, STR(""));
            compiler_compile_fn_body_ext(self, anon, compiler_fs(self)->super_atom, &record, 1, 1, false,
                                         self->cur.kind != TK_LBRACE, is_async, false, true, dst, 0xFFFFFFFFu,
                                         false, false, false, false, st.start);
            return true;
        }
        self->pos = sp;
        self->line = sl;
        token_copy_from(&self->cur, &st);
        self->prev_can_end_expr = sce;
        return false;
    }
    if (self->cur.kind == TK_LPAREN) {
        ParamSpec params[64] = {0};
        uint8_t total = 0;
        uint8_t arity = 0;
        bool has_rest = false;
        compiler_next_token(self);
        bool valid = compiler_parse_param_list(self, params, &total, &arity, &has_rest);
        if (valid && self->cur.kind == TK_RPAREN) {
            compiler_next_token(self);
            if (self->cur.kind == TK_ARROW) {
                compiler_next_token(self);
                uint32_t anon = module_intern_cstr(self->mod, STR(""));
                compiler_compile_fn_body_ext(self, anon, compiler_fs(self)->super_atom, params, total, arity,
                                             has_rest, self->cur.kind != TK_LBRACE, is_async, false, true, dst,
                                             0xFFFFFFFFu, false, false, false, false, st.start);
                return true;
            }
        }
        self->pos = sp;
        self->line = sl;
        token_copy_from(&self->cur, &st);
        self->prev_can_end_expr = sce;
    }
    return false;
}

static uint32_t compiler_numeric_property_name(Compiler *self) {
    if (self->cur.kind != TK_BIGINT) {
        char text[64] = {0};
        uint32_t n = js_number_text(text, self->cur.kind == TK_INT ? (double)self->cur.ival : self->cur.fval);
        return module_intern_atom(self->mod, (const uint8_t *)text, n);
    }
    XjsMem scratch = {0};
    BigDigits big = {0};
    if (big_parse(&big, &scratch, &self->src[self->cur.start], self->cur.len - 1, true)) {
        size_t cap = (size_t)big.len * 32 + 2;
        {
            void *text = mem_alloc(&scratch, cap);
            if (text) {
                void *saved_text = text;
                size_t saved_cap = cap;
                uint32_t len = big_format(&big, &scratch, 10, (uint8_t *)text);
                if (len != 0) {
                    uint32_t result = module_intern_atom(self->mod, (const uint8_t *)text, len);
                    mem_free_sized(&scratch, saved_text, saved_cap);
                    big_release(&big, &scratch);
                    return result;
                }
                mem_free_sized(&scratch, saved_text, saved_cap);
            }
        }
    }
    compiler_fail(self, STR("invalid BigInt property name"));
    big_release(&big, &scratch);
    return 0;
}

static void compiler_skip_class_group(Compiler *self, int32_t left, int32_t right) {
    if (self->cur.kind != left) {
        compiler_fail(self, STR("expected class member body"));
        return;
    }
    int32_t depth = 1;
    compiler_next_token(self);
    while (depth > 0 && self->cur.kind != TK_EOF && !self->has_error) {
        if (self->cur.kind == TK_BACKTICK) {
            compiler_skip_template_literal(self);
        } else if (self->cur.kind == left) {
            depth += 1;
        } else if (self->cur.kind == right) {
            depth -= 1;
        }
        compiler_next_token(self);
    }
    if (depth != 0) {
        compiler_fail(self, STR("unterminated class member"));
    }
}

static void compiler_skip_class_field_init(Compiler *self) {
    int32_t depth = 0;
    int32_t prev_line = self->cur.line;
    bool can_end = false;
    while (self->cur.kind != TK_EOF && !self->has_error) {
        int32_t k = self->cur.kind;
        if (depth == 0 && (k == TK_SEMI || k == TK_RBRACE)) {
            break;
        }
        if (depth == 0 && can_end && prev_line < self->cur.line &&
            (compiler_is_prop_name_tok(k) || k == TK_PRIV_IDENT || k == TK_STR || k == TK_INT ||
             k == TK_FLOAT || k == TK_BIGINT)) {
            break;
        }
        if (k == TK_BACKTICK) {
            compiler_skip_template_literal(self);
        } else if (k == TK_LPAREN || k == TK_LBRACE || k == TK_LBRACK) {
            depth += 1;
        } else if (k == TK_RPAREN || k == TK_RBRACE || k == TK_RBRACK) {
            if (depth == 0) {
                compiler_fail(self, STR("invalid field initializer"));
                return;
            }
            depth -= 1;
        }
        can_end = self->prev_can_end_expr || k == TK_RBRACE || k == TK_BACKTICK;
        prev_line = self->line;
        compiler_next_token(self);
    }
}

static bool compiler_class_modifier(Compiler *self, StrView name) {
    if (!compiler_is_cur_kw(self, name)) {
        return false;
    }
    uint32_t pos = self->pos;
    int32_t line = self->line;
    bool ce = self->prev_can_end_expr;
    Token tok = {.line = 1, .before = 1};
    token_copy_from(&tok, &self->cur);
    compiler_next_token(self);
    int32_t k = self->cur.kind;
    if (k != TK_LPAREN && k != TK_ASSIGN && k != TK_SEMI && k != TK_RBRACE) {
        return true;
    }
    self->pos = pos;
    self->line = line;
    self->prev_can_end_expr = ce;
    token_copy_from(&self->cur, &tok);
    return false;
}

static void compiler_scan_class_member(Compiler *self, ClassMember *item) {
    item->is_static = compiler_class_modifier(self, STR("static"));
    item->source_start = self->cur.start;
    if (item->is_static && self->cur.kind == TK_LBRACE) {
        item->kind = MEMBER_BLOCK;
        item->pos = self->cur.start;
        item->line = self->cur.line;
        item->atom = module_intern_cstr(self->mod, STR("<static block>"));
        compiler_skip_class_group(self, TK_LBRACE, TK_RBRACE);
        return;
    }
    item->is_async = compiler_class_modifier(self, STR("async"));
    if (self->cur.kind == TK_STAR) {
        item->is_gen = true;
        compiler_next_token(self);
    }
    if (!item->is_async && !item->is_gen) {
        if (compiler_class_modifier(self, STR("get"))) {
            item->kind = MEMBER_GET;
        } else if (compiler_class_modifier(self, STR("set"))) {
            item->kind = MEMBER_SET;
        }
    }
    int32_t head_line = self->cur.line;
    if (self->cur.kind == TK_LBRACK) {
        item->key_pos = self->pos;
        item->key_line = self->line;
        item->atom = module_intern_cstr(self->mod, STR("<computed>"));
        compiler_skip_class_group(self, TK_LBRACK, TK_RBRACK);
    } else if (self->cur.kind == TK_PRIV_IDENT) {
        item->is_priv = true;
        item->atom = compiler_intern_priv_atom(self, self->cur.start, self->cur.len);
        if (item->atom == module_intern_cstr(self->mod, STR("#constructor"))) {
            compiler_fail(self, STR("invalid private name"));
            return;
        }
        compiler_next_token(self);
    } else if (self->cur.kind == TK_STR) {
        item->atom = compiler_intern_escaped_str(self, self->cur.start, self->cur.len, false, false, false);
        compiler_next_token(self);
    } else if (self->cur.kind == TK_INT || self->cur.kind == TK_FLOAT || self->cur.kind == TK_BIGINT) {
        item->atom = compiler_numeric_property_name(self);
        compiler_next_token(self);
    } else if (compiler_is_prop_name_tok(self->cur.kind)) {
        item->atom = compiler_current_atom(self);
        compiler_next_token(self);
    } else {
        compiler_fail(self, STR("expected method or field name"));
        return;
    }
    if (item->is_static && item->atom == module_intern_cstr(self->mod, STR("prototype"))) {
        compiler_fail(self, STR("invalid static prototype member"));
        return;
    }
    if (self->cur.kind == TK_LPAREN) {
        if (!item->is_static && item->atom == self->atom_constructor) {
            if (item->kind != MEMBER_METHOD || item->is_async || item->is_gen) {
                compiler_fail(self, STR("invalid class constructor"));
                return;
            }
            item->kind = MEMBER_CTOR;
        }
        item->pos = self->cur.start;
        item->line = self->cur.line;
        compiler_skip_class_group(self, TK_LPAREN, TK_RPAREN);
        compiler_skip_class_group(self, TK_LBRACE, TK_RBRACE);
        return;
    }
    if (item->kind != MEMBER_METHOD || item->is_gen || item->is_async || item->atom == self->atom_constructor) {
        compiler_fail(self, STR("invalid class field"));
        return;
    }
    item->kind = MEMBER_FIELD;
    if (self->cur.kind == TK_ASSIGN) {
        item->has_init = true;
        item->pos = self->pos;
        item->line = self->line;
        compiler_next_token(self);
        compiler_skip_class_field_init(self);
    } else if (self->cur.kind != TK_SEMI && self->cur.kind != TK_RBRACE && self->cur.line == head_line) {
        compiler_fail(self, STR("missing class field separator"));
    }
    if (self->cur.kind == TK_SEMI) {
        compiler_next_token(self);
    }
}

static void compiler_declare_private(Compiler *self, ClassMember *list, uint32_t index) {
    ClassMember *item = &list[index];
    for (uint32_t i = 0; i < index; i++) {
        ClassMember *old = &list[i];
        if (!old->is_priv || old->atom != item->atom) {
            continue;
        }
        if (old->is_static != item->is_static || !((old->kind == MEMBER_GET && item->kind == MEMBER_SET) ||
                                                   (old->kind == MEMBER_SET && item->kind == MEMBER_GET))) {
            compiler_fail(self, STR("duplicate private member"));
            return;
        }
        item->key_reg = old->key_reg;
    }
    if (item->key_reg == 255) {
        item->key_reg = compiler_add_local(self, item->atom, true);
        item->first_key = true;
    }
    if (!item->is_static && item->kind != MEMBER_FIELD) {
        item->method_reg = compiler_alloc_reg(self);
    }
}

static void compiler_seek_member(Compiler *self, uint32_t pos, int32_t line) {
    self->pos = pos;
    self->line = line;
    self->prev_can_end_expr = false;
    compiler_next_token(self);
}

static CompiledFunction compiler_compile_member_fn(Compiler *self, ClassMember *item, uint32_t name,
                                                   uint32_t sup, uint32_t init_reg) {
    compiler_seek_member(self, item->pos, item->line);
    ParamSpec params[64] = {0};
    uint8_t total = 0;
    uint8_t arity = 0;
    bool rest = false;
    if (item->kind != MEMBER_BLOCK) {
        compiler_expect(self, TK_LPAREN, STR("expected method parameters"));
        if (!compiler_parse_param_list(self, params, &total, &arity, &rest)) {
            compiler_fail(self, STR("invalid method parameters"));
        }
        compiler_expect(self, TK_RPAREN, STR("expected ')' after method parameters"));
        if ((item->kind == MEMBER_GET && total != 0) || (item->kind == MEMBER_SET && (total != 1 || rest))) {
            compiler_fail(self, STR("invalid accessor arity"));
        }
    }
    if (item->key_pos == 0 && (item->kind == MEMBER_GET || item->kind == MEMBER_SET)) {
        name = compiler_accessor_name(self, name, item->kind == MEMBER_SET);
    }
    CompiledFunction resolved = compiler_compile_fn_body_ext(
        self, name, sup, params, total, arity, rest, false, item->is_async, item->is_gen, false, 255, init_reg,
        item->kind == MEMBER_CTOR && sup != 0xFFFFFFFFu, false, item->is_static, item->kind == MEMBER_BLOCK,
        item->source_start);
    uint32_t proto = resolved.proto;
    uint16_t captures = resolved.captures;
    if (item->kind != MEMBER_CTOR && !self->has_error) {
        self->mod->protos[proto].flags |= FN_FLAG_METHOD;
    }
    return (CompiledFunction){proto, captures};
}

static void compiler_emit_member_fn(Compiler *self, uint8_t dst, uint32_t proto, uint16_t captures,
                                    bool fresh) {
    if (captures != 0 || fresh) {
        compiler_emit(self, enc_abx(fresh ? OP_FRESH_CLOSURE : OP_CLOSURE, dst, (uint16_t)proto));
    } else {
        compiler_emit_constant(self, OP_LOADK, dst, compiler_constant(self, val_func(proto)));
    }
}

static void compiler_emit_private_init(Compiler *self, ClassMember *item, uint8_t recv, uint8_t val) {
    uint8_t op =
        item->kind == MEMBER_GET ? OP_PRIV_GETTER : (item->kind == MEMBER_SET ? OP_PRIV_SETTER : OP_PRIV_INIT);
    compiler_emit_private(self, op, recv, val, item->atom);
}

static void compiler_emit_class_initializers(Compiler *self, ClassMember *items, uint32_t count, uint32_t sup,
                                             bool statics) {
    compiler_fs(self)->static_method = statics;
    compiler_fs(self)->class_initializer = true;
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t recv = compiler_alloc_reg(self);
    uint8_t val = compiler_alloc_reg(self);
    uint8_t key = compiler_alloc_reg(self);
    compiler_emit(self, enc_abc(OP_THIS, recv, 0, 0));
    // The method functions are created once per class. Each instance
    // acquires them before its first field expression can run.
    if (!statics) {
        for (uint32_t i = 0; i < count; i++) {
            ClassMember *item = &items[i];
            if (item->method_reg == 255) {
                continue;
            }
            compiler_get_class_capture(self, val, item->method_reg);
            compiler_emit_private_init(self, item, recv, val);
        }
    }
    for (uint32_t i = 0; i < count && !self->has_error; i++) {
        ClassMember *item = &items[i];
        if (item->is_static != statics) {
            continue;
        }
        if (item->kind == MEMBER_BLOCK) {
            CompiledFunction resolved = compiler_compile_member_fn(self, item, item->atom, sup, 0xFFFFFFFFu);
            uint32_t proto = resolved.proto;
            uint16_t caps = resolved.captures;
            compiler_emit_member_fn(self, val, proto, caps, false);
            compiler_emit(self, enc_abc(OP_CALL_METHOD, val, recv, 0));
            continue;
        }
        if (item->kind != MEMBER_FIELD) {
            continue;
        }
        if (item->has_init) {
            compiler_seek_member(self, item->pos, item->line);
            if (item->key_pos == 0) {
                compiler_compile_named_assign(self, val, item->atom);
            } else {
                compiler_compile_assign_into(self, val);
            }
            if (self->cur.kind != TK_SEMI && self->cur.kind != TK_RBRACE && self->cur.kind != TK_EOF &&
                (i + 1 == count || self->cur.line <= item->line)) {
                compiler_fail(self, STR("invalid class field initializer"));
            }
        } else {
            compiler_emit(self, enc_abc(OP_LOAD_PRIM, val, 0, 0));
        }
        if (item->is_priv) {
            compiler_emit_private_init(self, item, recv, val);
        } else {
            if (item->key_pos != 0) {
                compiler_get_class_capture(self, key, item->key_reg);
            } else {
                compiler_emit_constant(self, OP_LOADK, key,
                                       compiler_constant(self, val_shared_str(item->atom)));
            }
            compiler_emit(self, enc_abc(OP_DEF_FIELD, recv, val, key));
        }
    }
    compiler_free_regs_to(self, mark);
}

static void compiler_compile_initializer(Compiler *self, ClassMember *items, uint32_t count, uint32_t sup,
                                         bool statics, uint8_t dst) {
    uint32_t proto = module_add_proto(self->mod, module_intern_cstr(self->mod, STR("<class fields>")), 0, 0);
    if (!compiler_push_fn_scope(self, proto, 0xFFFFFFFFu, sup, 0)) {
        return;
    }
    compiler_emit_class_initializers(self, items, count, sup, statics);
    CompiledFunction resolved = compiler_finish_and_pop_fn_scope(self, 0xFFFFFFFFu, 0);
    uint32_t done = resolved.proto;
    uint16_t caps = resolved.captures;
    compiler_emit_member_fn(self, dst, done, caps, false);
}

static void compiler_emit_public_method(Compiler *self, ClassMember *item, uint8_t cls, uint8_t method,
                                        uint8_t temp) {
    uint8_t ic = item->key_pos == 0 ? compiler_alloc_ic(self, item->atom) : 255;
    bool getter = item->kind == MEMBER_GET;
    bool setter = item->kind == MEMBER_SET;
    uint8_t op = 0;
    if (ic != 255) {
        if (item->is_static) {
            op = getter ? OP_DEF_STATIC_GET : (setter ? OP_DEF_STATIC_SET : OP_DEF_STATIC);
        } else {
            op = getter ? OP_DEF_CLASS_GET : (setter ? OP_DEF_CLASS_SET : OP_DEF_METHOD);
        }
        compiler_emit(self, enc_abc(op, cls, method, ic));
    } else {
        uint8_t key = item->key_reg;
        if (item->key_pos == 0) {
            key = temp;
            compiler_emit_constant(self, OP_LOADK, key, compiler_constant(self, val_shared_str(item->atom)));
        }
        if (item->is_static) {
            op = getter ? OP_DEF_STATIC_CGET : (setter ? OP_DEF_STATIC_CSET : OP_DEF_STATIC_COMP);
        } else {
            op = getter ? OP_DEF_CLASS_CGET : (setter ? OP_DEF_CLASS_CSET : OP_DEF_COMP_METHOD);
        }
        compiler_emit(self, enc_abc(op, cls, key, method));
    }
}

// A class whose entire body is uninitialized private instance fields
// has no lexical read or write of any field. One brand on the receiver
// is sufficient to reject initializing the same instance twice. Check
// every declared name before coalescing, including escaped duplicates.
static bool compiler_private_field_list(Compiler *self, ClassMember *first) {
    if (self->cur.kind != TK_PRIV_IDENT) {
        return false;
    }
    uint32_t start = self->cur.start;
    int32_t line = self->cur.line;
    uint32_t count = 0;
    while (self->cur.kind == TK_PRIV_IDENT && !self->has_error) {
        compiler_next_token(self);
        count += 1;
        if (self->cur.kind != TK_SEMI && self->cur.kind != TK_RBRACE && self->cur.line == self->cur.before) {
            break;
        }
        while (self->cur.kind == TK_SEMI) {
            compiler_next_token(self);
        }
    }
    bool only = self->cur.kind == TK_RBRACE && count > 1;
    compiler_seek_member(self, start, line);
    if (!only || self->has_error) {
        return false;
    }
    size_t limit = (size_t)self->mod->atoms_len + (size_t)count;
    void *raw = calloc((limit + 7) / 8, 1);
    if (raw == NULL) {
        compiler_fail(self, STR("out of memory scanning private fields"));
        return false;
    }
    void *saved_raw = raw;
    uint8_t *seen = raw;
    for (uint32_t i = 0; i < count && !self->has_error; i++) {
        uint32_t key = compiler_current_atom(self);
        if (key >= limit || compiler_match_atom(self, key, STR("#constructor"))) {
            compiler_fail(self, STR("invalid private name"));
            free(saved_raw);
            return false;
        }
        uint8_t bit = (uint8_t)(1u << (key & 7));
        if ((seen[key >> 3] & bit) != 0) {
            compiler_fail(self, STR("duplicate private member"));
            free(saved_raw);
            return false;
        }
        seen[key >> 3] |= bit;
        if (i == 0) {
            ClassMember item = {.line = 1, .key_line = 1, .key_reg = 255, .method_reg = 255};
            item.atom = key;
            item.kind = MEMBER_FIELD;
            item.is_priv = true;
            *first = item;
        }
        compiler_next_token(self);
        while (self->cur.kind == TK_SEMI) {
            compiler_next_token(self);
        }
    }
    bool result = !self->has_error;
    free(saved_raw);
    return result;
}

static void compiler_compile_class_common(Compiler *self, bool is_expr, uint8_t dst_reg) {
    uint32_t start = compiler_cur_code_len(self);
    uint32_t ctor_proto = 0;
    compiler_next_token(self);
    uint32_t cname = module_intern_cstr(self->mod, STR(""));
    bool named = self->cur.kind == TK_IDENT;
    if (named) {
        cname = compiler_current_atom(self);
        if (compiler_escaped_keyword(self, cname, true) || cname == self->atom_arguments ||
            compiler_match_atom(self, cname, STR("eval"))) {
            compiler_fail(self, STR("invalid class name"));
            return;
        }
        compiler_next_token(self);
    } else if (!is_expr) {
        compiler_fail(self, STR("expected class name"));
        return;
    }
    if (self->class_priv_depth >= 16) {
        compiler_fail(self, STR("class nesting too deep"));
        return;
    }
    FuncScope *f = compiler_fs(self);
    int32_t existing = is_expr ? -1 : compiler_find_local_at_depth(self, cname, f->scope_depth);
    bool global = !is_expr && existing < 0 && self->sp == 0 && f->scope_depth == 0 &&
                  module_find_global(self->mod, cname) >= 0;
    bool spill = !is_expr && !global && existing < 0 &&
                 (compiler_find_spill_in(self, self->sp, cname) || f->local_count >= 180);
    if (!is_expr && !global && !spill && existing < 0) {
        compiler_add_local(self, cname, false);
    }
    if (spill && !compiler_find_spill_in(self, self->sp, cname)) {
        compiler_add_spill(self, cname, false);
    }
    uint8_t mark = f->reg_top;
    f->scope_depth += 1;
    uint8_t name_reg = named ? compiler_add_local(self, cname, true) : 255;
    uint8_t cls = compiler_alloc_reg(self);
    if (self->has_error) {
        return;
    }
    if (named) {
        LocalVar *inner = &f->locals[checked_index((f->local_count - 1), 240)];
        inner->pending = true;
        inner->init_pc = compiler_emit(self, enc_abc(OP_NOP, cls, 0, 0));
    }
    uint32_t sup = 0xFFFFFFFFu;
    uint8_t super_reg = 255;
    if (self->cur.kind == TK_EXTENDS) {
        bool outer_strict = f->strict;
        f->strict = true;
        compiler_next_token(self);
        sup = module_intern_cstr(self->mod, STR("\x01super"));
        super_reg = compiler_add_local(self, sup, true);
        compiler_compile_primary_into(self, super_reg);
        compiler_compile_postfix_tail(self, super_reg, 0xFFFFFFFFu);
        f->strict = outer_strict;
    }
    compiler_expect(self, TK_LBRACE, STR("expected '{' in class body"));
    self->class_priv_depth += 1;
    void *raw = malloc(128 * sizeof(ClassMember));
    if (raw == NULL) {
        compiler_fail(self, STR("out of memory scanning class"));
        return;
    }
    void *saved_raw = raw;
    ClassMember *items = raw;
    uint32_t count = 0;
    uint32_t ctor = 0xFFFFFFFFu;
    bool instance_init = false;
    bool static_init = false;
    if (compiler_private_field_list(self, items)) {
        compiler_declare_private(self, items, 0);
        count = 1;
        instance_init = true;
    }
    while (self->cur.kind != TK_RBRACE && self->cur.kind != TK_EOF && !self->has_error) {
        if (self->cur.kind == TK_SEMI) {
            compiler_next_token(self);
            continue;
        }
        if (count >= 128) {
            compiler_fail(self, STR("too many class members"));
            free(saved_raw);
            return;
        }
        ClassMember entry = {.line = 1, .key_line = 1, .key_reg = 255, .method_reg = 255};
        compiler_scan_class_member(self, &entry);
        if (self->has_error) {
            free(saved_raw);
            return;
        }
        items[count] = entry;
        if (entry.kind == MEMBER_CTOR) {
            if (ctor != 0xFFFFFFFFu) {
                compiler_fail(self, STR("duplicate class constructor"));
                free(saved_raw);
                return;
            }
            ctor = count;
        }
        if (entry.is_priv) {
            compiler_declare_private(self, items, count);
        }
        if (entry.key_pos != 0) {
            items[count].key_reg = compiler_alloc_reg(self);
        }
        if (entry.is_static) {
            static_init = static_init || entry.kind == MEMBER_BLOCK || entry.kind == MEMBER_FIELD;
        } else {
            instance_init = instance_init || entry.is_priv || entry.kind == MEMBER_FIELD;
        }
        count += 1;
    }
    compiler_expect(self, TK_RBRACE, STR("expected '}' after class body"));
    if (self->has_error) {
        free(saved_raw);
        return;
    }
    uint32_t pos = self->pos;
    int32_t line = self->line;
    Token tok = {.line = 1, .before = 1};
    token_copy_from(&tok, &self->cur);
    bool ce = self->prev_can_end_expr;
    uint8_t ctor_reg = compiler_alloc_reg(self);
    if (ctor != 0xFFFFFFFFu) {
        uint32_t init = 0xFFFFFFFFu;
        if (instance_init) {
            uint8_t init_reg = compiler_alloc_reg(self);
            compiler_compile_initializer(self, items, count, sup, false, init_reg);
            init = (uint32_t)init_reg;
        }
        CompiledFunction resolved = compiler_compile_member_fn(self, &items[ctor], cname, sup, init);
        uint32_t proto = resolved.proto;
        uint16_t caps = resolved.captures;
        ctor_proto = proto;
        compiler_emit_member_fn(self, ctor_reg, proto, caps, false);
    } else {
        uint32_t proto = module_add_proto(self->mod, cname, 0, 0);
        ctor_proto = proto;
        if (!compiler_push_fn_scope(self, proto, 0xFFFFFFFFu, sup, 0)) {
            free(saved_raw);
            return;
        }
        if (super_reg != 255) {
            // The implicit constructor has no locals to preserve. Its
            // parent can consume the incoming register window in place.
            int32_t parent = compiler_resolve_upval(self, self->sp, sup);
            if (parent < 0) {
                compiler_fail(self, STR("missing superclass binding"));
                free(saved_raw);
                return;
            }
            compiler_emit(self, enc_abc(OP_SUPER_APPLY, 0, 255, (uint8_t)parent));
        }
        if (instance_init) {
            compiler_emit_class_initializers(self, items, count, sup, false);
        }
        CompiledFunction resolved2 = compiler_finish_and_pop_fn_scope(self, 0xFFFFFFFFu, 0);
        uint32_t done = resolved2.proto;
        uint16_t caps = resolved2.captures;
        compiler_emit_member_fn(self, ctor_reg, done, caps, false);
    }
    if (self->module_count != 0 && cname == module_intern_cstr(self->mod, STR("@value"))) {
        self->mod->protos[ctor_proto].name_atom = module_intern_cstr(self->mod, STR("default"));
    }
    compiler_emit(self, enc_abc(OP_NEW_CLASS, cls, ctor_reg, super_reg));
    // Distinct keys for every evaluation, including inside a loop. The
    // whole lexical environment is closed before its slots are reused.
    for (uint32_t i = 0; i < count; i++) {
        ClassMember *item = &items[i];
        if (item->first_key) {
            uint8_t ordinal = (uint8_t)i;
            if (item->kind == MEMBER_METHOD) {
                ordinal |= 128u;
            }
            compiler_emit(self, enc_abc(OP_PRIVATE_KEY, item->key_reg, cls, ordinal));
        }
    }
    uint8_t method = compiler_alloc_reg(self);
    uint8_t temp = compiler_alloc_reg(self);
    for (uint32_t i = 0; i < count && !self->has_error; i++) {
        ClassMember *item = &items[i];
        if (item->key_pos != 0) {
            compiler_seek_member(self, item->key_pos, item->key_line);
            compiler_compile_expr_into(self, item->key_reg);
            compiler_expect(self, TK_RBRACK, STR("expected ']' after computed class name"));
        }
        if (item->kind > MEMBER_SET) {
            continue;
        }
        CompiledFunction resolved3 = compiler_compile_member_fn(self, item, item->atom, sup, 0xFFFFFFFFu);
        uint32_t proto = resolved3.proto;
        uint16_t caps = resolved3.captures;
        uint8_t dst = item->method_reg == 255 ? method : item->method_reg;
        compiler_emit_member_fn(self, dst, proto, caps, item->is_priv || self->sp > 0);
        if (item->is_priv) {
            if (item->is_static) {
                compiler_emit_private_init(self, item, cls, dst);
            }
        } else {
            compiler_emit_public_method(self, item, cls, dst, temp);
        }
    }
    if (named) {
        compiler_emit(self, enc_abc(OP_MOV, name_reg, cls, 0));
        compiler_finish_binding(self, cname);
    }
    if (static_init && !self->has_error) {
        compiler_compile_initializer(self, items, count, sup, true, method);
        compiler_emit(self, enc_abc(OP_CALL_METHOD, method, cls, 0));
    }
    self->class_priv_depth -= 1;
    self->pos = pos;
    self->line = line;
    token_copy_from(&self->cur, &tok);
    self->prev_can_end_expr = ce;
    if (self->has_error) {
        free(saved_raw);
        return;
    }
    compiler_emit(self, enc_abc(OP_CLOSE_UPVALS, mark, 0, 0));
    compiler_pop_scope_locals(self);
    f->scope_depth -= 1;
    compiler_free_regs_to(self, mark);
    if (is_expr) {
        compiler_emit(self, enc_abc(OP_MOV, dst_reg, cls, 0));
        if (!named) {
            compiler_mark_anonymous(self, start, ctor_proto);
        }
    } else {
        if (global) {
            compiler_emit(self, enc_abx(OP_INIT_GLOBAL, cls, module_intern_global(self->mod, cname)));
        } else {
            compiler_emit_store_raw(self, cname, cls);
        }
        compiler_finish_binding(self, cname);
    }
    free(saved_raw);
}

static void compiler_compile_class_decl(Compiler *self) {
    compiler_compile_class_common(self, false, 255);
}

static void compiler_compile_expr_into(Compiler *self, uint8_t dst) {
    uint32_t start = compiler_cur_code_len(self);
    compiler_compile_assign_into(self, dst);
    while (self->cur.kind == TK_COMMA && !self->has_error) {
        // The next operand discards this result, even if this is
        // the last arm of a conditional. Keep all observable stores.
        FuncScope *f = compiler_fs(self);
        if (f->code_len > start && compiler_top_temporary(self, dst)) {
            uint32_t last = f->code_len - 1;
            uint32_t ins = f->code_buf[last];
            if (dec_op(ins) == OP_MOV && dec_a(ins) == dst) {
                f->code_buf[last] = enc_abc(OP_NOP, 0, 0, 0);
            }
        }
        compiler_next_token(self);
        start = compiler_cur_code_len(self);
        compiler_compile_assign_into(self, dst);
        compiler_fs(self)->member_end = 0;
    }
}

static bool compiler_is_assign_op(int32_t op) {
    return op == TK_ASSIGN || (op >= TK_PLUS_EQ && op <= TK_USHR_EQ) ||
           (op >= TK_BIT_AND_EQ && op <= TK_NULLISH_EQ);
}

static uint8_t compiler_assign_op_to_binop(int32_t op) {
    if (op == TK_PLUS_EQ) {
        return OP_ADD;
    }
    if (op == TK_MINUS_EQ) {
        return OP_SUB;
    }
    if (op == TK_STAR_EQ) {
        return OP_MUL;
    }
    if (op == TK_SLASH_EQ) {
        return OP_DIV;
    }
    if (op == TK_MOD_EQ) {
        return OP_MOD;
    }
    if (op == TK_POW_EQ) {
        return OP_POW;
    }
    if (op == TK_SHL_EQ) {
        return OP_SHL;
    }
    if (op == TK_SHR_EQ) {
        return OP_SHR;
    }
    if (op == TK_USHR_EQ) {
        return OP_USHR;
    }
    if (op == TK_BIT_AND_EQ) {
        return OP_BIT_AND;
    }
    if (op == TK_BIT_OR_EQ) {
        return OP_BIT_OR;
    }
    if (op == TK_BIT_XOR_EQ) {
        return OP_BIT_XOR;
    }
    return OP_ADD;
}

// A with environment is a lexical local. Nested functions capture it via
// ordinary upvalues, so a callback invoked while resolving a property
// cannot accidentally see the caller's environment.
static uint8_t compiler_with_reference(Compiler *self, uint32_t atom) {
    if (self->with_count == 0) {
        return 255;
    }
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t base = 255;
    uint8_t key = 255;
    uint32_t found[16] = {0};
    uint32_t count = 0;
    int32_t scope = self->sp;
    for (uint32_t i = self->with_count; i > 0; i--) {
        WithScope *w = &self->with_scopes[checked_index((i - 1), 16)];
        while (scope > w->owner) {
            if (compiler_find_local_in(self, scope, atom) >= 0 || compiler_find_spill_in(self, scope, atom) ||
                (atom == self->atom_arguments &&
                 !self->scopes[checked_index((uint32_t)scope, 64)].ptr->is_arrow)) {
                scope = -1;
                break;
            }
            scope -= 1;
        }
        if (scope < 0) {
            break;
        }
        FuncScope *f = self->scopes[checked_index((uint32_t)scope, 64)].ptr;
        int32_t local = compiler_find_local_in(self, scope, atom);
        if (local >= 0 && (uint32_t)local > w->index) {
            break;
        }
        bool shadowed = false;
        for (uint32_t j = w->spills; j < f->spill_count; j++) {
            if (f->spills[j].atom == atom) {
                shadowed = true;
                break;
            }
        }
        if (shadowed) {
            break;
        }
        if (base == 255) {
            base = compiler_alloc_reg(self);
            key = compiler_alloc_reg(self);
            compiler_emit_constant(self, OP_LOADK, key, compiler_constant(self, val_shared_str(atom)));
        } else {
            found[checked_index(count++, 16)] = compiler_emit(self, enc_asbx(OP_JMP_TRUE, base, 0));
        }
        uint8_t obj = f->locals[checked_index(w->index, 240)].reg;
        if (scope != self->sp) {
            int32_t uv = compiler_resolve_upval(self, self->sp, f->locals[checked_index(w->index, 240)].atom);
            if (uv < 0) {
                compiler_fail(self, STR("cannot capture with environment"));
                return 255;
            }
            compiler_emit(self, enc_abc(OP_GET_UPVAL, base, (uint8_t)uv, 0));
            obj = base;
        }
        compiler_emit(self, enc_abc(OP_WITH_BASE, base, obj, key));
    }
    for (uint32_t i = 0; i < count; i++) {
        compiler_patch_jmp(self, found[checked_index(i, 16)], compiler_cur_code_len(self));
    }
    if (base != 255) {
        compiler_free_regs_to(self, mark + 1);
    }
    return base;
}

static void compiler_with_operation(Compiler *self, uint8_t op, uint8_t value, uint8_t base, uint32_t atom) {
    uint8_t key = compiler_alloc_reg(self);
    compiler_emit_constant(self, OP_LOADK, key, compiler_constant(self, val_shared_str(atom)));
    compiler_emit(self, enc_abc(op, value, base, key));
    compiler_free_regs_to(self, key);
}

static void compiler_load_reference(Compiler *self, uint32_t atom, uint8_t dst, uint8_t base, bool safe) {
    uint32_t done = 0;
    if (base != 255) {
        uint32_t fallback = compiler_emit(self, enc_asbx(OP_JMP_FALSE, base, 0));
        compiler_with_operation(self, OP_WITH_GET, dst, base, atom);
        done = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
        compiler_patch_jmp(self, fallback, compiler_cur_code_len(self));
    }
    if (safe) {
        compiler_emit(self, enc_abx(OP_GET_GLOBAL_SAFE, dst, module_intern_global(self->mod, atom)));
    } else {
        compiler_emit_load_binding(self, atom, dst);
    }
    if (base != 255) {
        compiler_patch_jmp(self, done, compiler_cur_code_len(self));
    }
}

static void compiler_store_reference(Compiler *self, uint32_t atom, uint8_t value, uint8_t base) {
    if (base == 255) {
        compiler_emit_store_binding(self, atom, value);
        return;
    }
    uint32_t fallback = compiler_emit(self, enc_asbx(OP_JMP_FALSE, base, 0));
    compiler_with_operation(self, OP_WITH_SET, value, base, atom);
    uint32_t done = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
    compiler_patch_jmp(self, fallback, compiler_cur_code_len(self));
    compiler_emit_store_binding(self, atom, value);
    compiler_patch_jmp(self, done, compiler_cur_code_len(self));
}

static void compiler_emit_store_ident(Compiler *self, uint32_t atom, uint8_t value) {
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t base = compiler_with_reference(self, atom);
    compiler_store_reference(self, atom, value, base);
    compiler_free_regs_to(self, mark);
}

static void compiler_emit_store_binding(Compiler *self, uint32_t name_atom, uint8_t val_reg) {
    if (self->module_count != 0 && name_atom == module_intern_cstr(self->mod, STR("@meta"))) {
        compiler_fail(self, STR("import.meta is not an assignment target"));
        return;
    }
    compiler_check_strict_name(self, name_atom, false);
    uint8_t flags = compiler_binding_flags(self, name_atom, NULL);
    if ((flags & BIND_PENDING) != 0) {
        uint8_t mark = compiler_fs(self)->reg_top;
        compiler_emit_load_binding(self, name_atom, compiler_alloc_reg(self));
        compiler_free_regs_to(self, mark);
    }
    if ((flags & BIND_CONST) == BIND_CONST) {
        // Named function expressions have a non-strict immutable binding.
        // A sloppy assignment evaluates the RHS and ignores the write.
        if ((flags & BIND_FUNCTION_NAME) != 0 && !compiler_fs(self)->strict) {
            return;
        }
        compiler_emit(self, enc_abc(OP_CHECK_BINDING, val_reg, 1, 0));
        return;
    }
    compiler_emit_store_raw(self, name_atom, val_reg);
}

static void compiler_emit_store_raw(Compiler *self, uint32_t name_atom, uint8_t val_reg) {
    int32_t lidx = compiler_find_local(self, name_atom);
    if (lidx >= 0) {
        uint8_t lreg = compiler_fs(self)->locals[checked_index((uint32_t)lidx, 240)].reg;
        if (lreg != val_reg) {
            compiler_emit(self, enc_abc(OP_MOV, lreg, val_reg, 0));
        }
        return;
    }
    if (compiler_find_spill_in(self, self->sp, name_atom)) {
        compiler_emit_set_prop_atom(self, compiler_fs(self)->spill_reg, val_reg, name_atom);
        return;
    }
    int32_t uidx = compiler_resolve_upval(self, self->sp, name_atom);
    if (uidx >= 0) {
        compiler_emit(self, enc_abc(OP_SET_UPVAL, (uint8_t)uidx, val_reg, 0));
        return;
    }
    int32_t suv = compiler_resolve_spill_upval(self, self->sp, name_atom);
    if (suv >= 0) {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t sr = compiler_alloc_reg(self);
        compiler_emit(self, enc_abc(OP_GET_UPVAL, sr, (uint8_t)suv, 0));
        compiler_emit_set_prop_atom(self, sr, val_reg, name_atom);
        compiler_free_regs_to(self, mark);
        return;
    }
    uint16_t gidx = module_intern_global(self->mod, name_atom);
    compiler_emit(self, enc_abx(OP_SET_GLOBAL, val_reg, gidx));
}

// Parse the optional default before emitting a nested binding. Its
// initializer supplies the input to the whole inner pattern.
static void compiler_nested_pattern(Compiler *self, uint8_t value, bool assign, bool is_const, bool rest) {
    uint32_t pos = self->cur.start;
    int32_t line = self->cur.line;
    if (self->cur.kind == TK_LBRACK) {
        compiler_skip_class_group(self, TK_LBRACK, TK_RBRACK);
    } else {
        compiler_skip_class_group(self, TK_LBRACE, TK_RBRACE);
    }
    if (self->cur.kind == TK_ASSIGN) {
        if (rest) {
            compiler_fail(self, STR("rest cannot have an initializer"));
            return;
        }
        compiler_next_token(self);
        uint32_t skip = compiler_emit(self, enc_asbx(OP_JMP_NOT_UNDEF, value, 0));
        compiler_compile_assign_into(self, value);
        compiler_patch_jmp(self, skip, compiler_cur_code_len(self));
    }
    uint32_t after = self->pos;
    int32_t al = self->line;
    Token at = {.line = 1, .before = 1};
    token_copy_from(&at, &self->cur);
    bool ce = self->prev_can_end_expr;
    compiler_seek_member(self, pos, line);
    if (assign) {
        compiler_compile_assign_pattern(self, value);
    } else {
        compiler_compile_binding_pattern(self, value, is_const);
    }
    self->pos = after;
    self->line = al;
    token_copy_from(&self->cur, &at);
    self->prev_can_end_expr = ce;
}

static void compiler_pattern_default(Compiler *self, uint8_t value, uint32_t name, bool rest) {
    if (self->cur.kind != TK_ASSIGN) {
        return;
    }
    if (rest) {
        compiler_fail(self, STR("rest cannot have an initializer"));
        return;
    }
    compiler_next_token(self);
    uint32_t skip = compiler_emit(self, enc_asbx(OP_JMP_NOT_UNDEF, value, 0));
    if (name == 0xFFFFFFFFu) {
        compiler_compile_assign_into(self, value);
    } else {
        compiler_compile_named_assign(self, value, name);
    }
    compiler_patch_jmp(self, skip, compiler_cur_code_len(self));
}

static void compiler_array_pattern(Compiler *self, uint8_t src, bool assign, bool is_const) {
    compiler_next_token(self);
    // The iterator window and completion record survive nested patterns,
    // default initializers, suspension, and abrupt assignments.
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t iter = compiler_alloc_reg(self);
    compiler_alloc_reg(self); // next
    compiler_alloc_reg(self); // protocol
    uint8_t done = compiler_alloc_reg(self);
    compiler_alloc_reg(self); // result
    compiler_alloc_reg(self); // result.done
    uint8_t completion = compiler_alloc_reg(self);
    uint8_t mode = compiler_alloc_reg(self);
    if (self->has_error) {
        return;
    }
    compiler_emit(self, enc_abc(OP_ITER_OPEN, iter, src, 0));
    compiler_emit(self, enc_abc(OP_LOAD_PRIM, done, 2, 0));
    uint32_t cleanup = compiler_emit(self, enc_asbx(OP_FINALLY_PUSH, completion, 0));
    compiler_fs(self)->handler_depth += 1;
    if (compiler_fs(self)->handler_depth > 64) {
        compiler_fail(self, STR("too many nested handlers"));
        return;
    }
    while (self->cur.kind != TK_RBRACK && self->cur.kind != TK_EOF && !self->has_error) {
        if (self->cur.kind == TK_COMMA) {
            compiler_emit(self, enc_abc(OP_ITER_TAKE, completion, iter, 1));
            compiler_next_token(self);
            continue;
        }
        bool rest = self->cur.kind == TK_DOTDOTDOT;
        if (rest) {
            compiler_next_token(self);
        }
        uint8_t take = rest ? 2 : 0;
        if (assign) {
            uint8_t value = compiler_alloc_reg(self);
            compiler_compile_assign_target(self, value, iter, take, OP_ITER_TAKE);
            compiler_free_regs_to(self, value);
        } else if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
            uint8_t value = compiler_alloc_reg(self);
            compiler_emit(self, enc_abc(OP_ITER_TAKE, value, iter, take));
            compiler_nested_pattern(self, value, false, is_const, rest);
            compiler_free_regs_to(self, value);
        } else {
            if (self->cur.kind != TK_IDENT) {
                compiler_fail(self, STR("expected array binding"));
                return;
            }
            uint32_t atom = compiler_current_atom(self);
            compiler_next_token(self);
            uint8_t value = compiler_pattern_tmp(self, atom, is_const);
            compiler_emit(self, enc_abc(OP_ITER_TAKE, value, iter, take));
            compiler_pattern_default(self, value, atom, rest);
            compiler_init_pattern(self, atom, value);
        }
        if (rest || self->cur.kind != TK_COMMA) {
            break;
        }
        compiler_next_token(self);
    }
    compiler_expect(self, TK_RBRACK, STR("expected ']' after array pattern"));
    compiler_emit(self, enc_abc(OP_TRY_POP, 0, 0, 0));
    compiler_fs(self)->handler_depth -= 1;
    compiler_emit(self, enc_asbx(OP_LOADI, mode, 0));
    compiler_patch_jmp(self, cleanup, compiler_cur_code_len(self));
    uint32_t skip = compiler_emit(self, enc_asbx(OP_JMP_TRUE, done, 0));
    compiler_emit(self, enc_abc(OP_ITER_CLOSE, iter, mode, 0));
    compiler_patch_jmp(self, skip, compiler_cur_code_len(self));
    compiler_emit(self, enc_abc(OP_FINALLY_END, completion, 0, 0));
    compiler_free_regs_to(self, mark);
}

// Assignment references (including their computed keys) are evaluated
// before taking the next value. A nested pattern consumes the value first.
static void compiler_assign_value(Compiler *self, uint8_t val, uint8_t src, uint8_t operand, uint8_t op,
                                  uint32_t name) {
    if (src != 255) {
        compiler_emit(self, enc_abc(op, val, src, operand));
    }
    compiler_pattern_default(self, val, name, op == OP_OBJ_REST || (op == OP_ITER_TAKE && operand == 2));
}

static void compiler_compile_assign_target(Compiler *self, uint8_t val_reg, uint8_t src, uint8_t operand,
                                           uint8_t op) {
    if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
        // An object/array literal followed by a member access forms a
        // reference, evaluated before the corresponding iterator step.
        uint32_t pos = self->cur.start;
        int32_t line = self->cur.line;
        if (self->cur.kind == TK_LBRACK) {
            compiler_skip_class_group(self, TK_LBRACK, TK_RBRACK);
        } else {
            compiler_skip_class_group(self, TK_LBRACE, TK_RBRACE);
        }
        bool member = self->cur.kind == TK_DOT || self->cur.kind == TK_LBRACK;
        compiler_seek_member(self, pos, line);
        if (!member) {
            if (op == OP_OBJ_REST) {
                compiler_fail(self, STR("invalid rest assignment target"));
                return;
            }
            if (src != 255) {
                compiler_emit(self, enc_abc(op, val_reg, src, operand));
            }
            compiler_nested_pattern(self, val_reg, true, false, op == OP_ITER_TAKE && operand == 2);
            return;
        }
    }
    // Check plain identifier vs member expression `obj.prop` / `obj[k]`
    uint32_t sp = self->pos;
    int32_t sl = self->line;
    Token st = {.line = 1, .before = 1};
    token_copy_from(&st, &self->cur);
    bool sce = self->prev_can_end_expr;
    if (self->cur.kind == TK_IDENT) {
        uint32_t vatom = compiler_current_atom(self);
        compiler_next_token(self);
        if (self->cur.kind != TK_DOT && self->cur.kind != TK_LBRACK && self->cur.kind != TK_LPAREN) {
            compiler_assign_value(self, val_reg, src, operand, op, vatom);
            compiler_emit_store_ident(self, vatom, val_reg);
            return;
        }
        self->pos = sp;
        self->line = sl;
        token_copy_from(&self->cur, &st);
        self->prev_can_end_expr = sce;
    }
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t obj_r = compiler_alloc_reg(self);
    compiler_compile_primary_into(self, obj_r);
    while (self->cur.kind == TK_LPAREN && !self->has_error) {
        compiler_next_token(self);
        compiler_compile_call_args_or_spread(self, obj_r, 0xFF, false, false, obj_r, false);
    }
    while (self->cur.kind == TK_DOT || self->cur.kind == TK_LBRACK) {
        if (self->cur.kind == TK_DOT) {
            compiler_next_token(self);
            if (self->cur.kind == TK_PRIV_IDENT) {
                uint32_t patom = compiler_intern_priv_atom(self, self->cur.start, self->cur.len);
                compiler_next_token(self);
                if (self->cur.kind != TK_DOT && self->cur.kind != TK_LBRACK) {
                    compiler_assign_value(self, val_reg, src, operand, op, 0xFFFFFFFFu);
                    compiler_emit_private(self, OP_PRIV_WRITE, obj_r, val_reg, patom);
                    compiler_free_regs_to(self, mark);
                    return;
                }
                compiler_emit_private(self, OP_PRIV_READ, obj_r, obj_r, patom);
            } else if (compiler_is_prop_name_tok(self->cur.kind)) {
                uint32_t patom = compiler_current_atom(self);
                compiler_next_token(self);
                if (self->cur.kind != TK_DOT && self->cur.kind != TK_LBRACK) {
                    compiler_assign_value(self, val_reg, src, operand, op, 0xFFFFFFFFu);
                    compiler_emit_set_prop_atom(self, obj_r, val_reg, patom);
                    compiler_free_regs_to(self, mark);
                    return;
                }
                compiler_emit_get_prop_atom(self, obj_r, obj_r, patom);
            } else {
                compiler_fail(self, STR("expected property name in destructuring target"));
                return;
            }
        } else {
            compiler_next_token(self);
            uint8_t kr = compiler_alloc_reg(self);
            compiler_compile_expr_into(self, kr);
            compiler_expect(self, TK_RBRACK, STR("expected ']'"));
            if (self->cur.kind != TK_DOT && self->cur.kind != TK_LBRACK) {
                compiler_assign_value(self, val_reg, src, operand, op, 0xFFFFFFFFu);
                compiler_emit(self, enc_abc(OP_SET_ELEM, obj_r, kr, val_reg));
                compiler_free_regs_to(self, mark);
                return;
            }
            compiler_emit(self, enc_abc(OP_GET_ELEM, obj_r, obj_r, kr));
        }
    }
    compiler_free_regs_to(self, mark);
    compiler_fail(self, STR("invalid destructuring assignment target"));
}

// Allocate the exclusion list only for object patterns with rest.
static bool compiler_object_pattern_has_rest(Compiler *self) {
    uint32_t pos = self->cur.start;
    int32_t line = self->cur.line;
    compiler_next_token(self);
    while (!self->has_error && self->cur.kind != TK_RBRACE && self->cur.kind != TK_EOF) {
        if (self->cur.kind == TK_DOTDOTDOT) {
            break;
        }
        if (self->cur.kind == TK_LBRACK) {
            compiler_skip_class_group(self, TK_LBRACK, TK_RBRACK);
        } else if (self->cur.kind == TK_LBRACE) {
            compiler_skip_class_group(self, TK_LBRACE, TK_RBRACE);
        } else if (self->cur.kind == TK_LPAREN) {
            compiler_skip_class_group(self, TK_LPAREN, TK_RPAREN);
        } else {
            if (self->cur.kind == TK_BACKTICK) {
                compiler_skip_template_literal(self);
            }
            compiler_next_token(self);
        }
    }
    bool rest = self->cur.kind == TK_DOTDOTDOT;
    compiler_seek_member(self, pos, line);
    return rest;
}

static void compiler_object_pattern(Compiler *self, uint8_t src, bool assign, bool is_const) {
    compiler_emit(self, enc_abc(OP_REQUIRE_OBJECT, src, 0, 0));
    uint8_t base = compiler_fs(self)->reg_top;
    uint8_t exclude = 255;
    if (compiler_object_pattern_has_rest(self)) {
        exclude = compiler_alloc_reg(self);
        compiler_emit(self, enc_abc(OP_NEW_ARR, exclude, 4, 0));
    }
    compiler_next_token(self);
    while (self->cur.kind != TK_RBRACE && self->cur.kind != TK_EOF && !self->has_error) {
        uint8_t mark = compiler_fs(self)->reg_top;
        if (self->cur.kind == TK_DOTDOTDOT) {
            compiler_next_token(self);
            if (exclude == 255) {
                compiler_fail(self, STR("invalid rest property"));
                return;
            }
            if (assign) {
                uint8_t dest = compiler_alloc_reg(self);
                compiler_compile_assign_target(self, dest, src, exclude, OP_OBJ_REST);
            } else {
                if (self->cur.kind != TK_IDENT) {
                    compiler_fail(self, STR("expected rest binding"));
                    return;
                }
                uint32_t atom = compiler_current_atom(self);
                compiler_next_token(self);
                uint8_t dest = compiler_pattern_tmp(self, atom, is_const);
                compiler_emit(self, enc_abc(OP_OBJ_REST, dest, src, exclude));
                compiler_init_pattern(self, atom, dest);
            }
            break;
        }
        bool shorthand = compiler_binding_identifier(self, false);
        uint32_t name = 0xFFFFFFFFu;
        uint8_t key = 255;
        if (self->cur.kind == TK_LBRACK) {
            compiler_next_token(self);
            key = compiler_alloc_reg(self);
            compiler_compile_assign_into(self, key);
            compiler_expect(self, TK_RBRACK, STR("expected ']' in property name"));
            compiler_emit(self, enc_abc(OP_TO_KEY, key, key, 0));
        } else {
            if (self->cur.kind == TK_STR) {
                name = compiler_intern_escaped_str(self, self->cur.start, self->cur.len, false, false, false);
            } else if (self->cur.kind == TK_INT || self->cur.kind == TK_FLOAT || self->cur.kind == TK_BIGINT) {
                name = compiler_numeric_property_name(self);
            } else if (compiler_is_prop_name_tok(self->cur.kind)) {
                name = compiler_current_atom(self);
            } else {
                compiler_fail(self, STR("expected property name in object pattern"));
                return;
            }
            compiler_next_token(self);
            if (exclude != 255 || (assign && self->cur.kind == TK_COLON)) {
                key = compiler_alloc_reg(self);
                compiler_emit_constant(self, OP_LOADK, key, compiler_constant(self, val_shared_str(name)));
            }
        }
        if (exclude != 255) {
            compiler_emit(self, enc_abc(OP_ARR_PUSH, exclude, key, 0));
        }
        bool named = self->cur.kind == TK_COLON;
        if (named) {
            compiler_next_token(self);
        } else if (!shorthand) {
            compiler_fail(self, STR("expected ':' in object pattern"));
            return;
        }
        if (named && assign) {
            uint8_t dest = compiler_alloc_reg(self);
            compiler_compile_assign_target(self, dest, src, key, OP_GET_ELEM);
        } else {
            bool nested = named && (self->cur.kind == TK_LBRACE || self->cur.kind == TK_LBRACK);
            uint32_t target = name;
            if (named && !nested) {
                if (self->cur.kind != TK_IDENT) {
                    compiler_fail(self, STR("expected binding identifier"));
                    return;
                }
                target = compiler_current_atom(self);
                compiler_next_token(self);
            }
            uint8_t dest =
                (assign || nested) ? compiler_alloc_reg(self) : compiler_pattern_tmp(self, target, is_const);
            if (key == 255) {
                compiler_emit_get_prop_atom(self, dest, src, name);
            } else {
                compiler_emit(self, enc_abc(OP_GET_ELEM, dest, src, key));
            }
            if (nested) {
                compiler_nested_pattern(self, dest, false, is_const, false);
            } else {
                compiler_pattern_default(self, dest, target, false);
                if (assign) {
                    compiler_emit_store_ident(self, target, dest);
                } else {
                    compiler_init_pattern(self, target, dest);
                }
            }
        }
        compiler_free_regs_to(self, mark);
        if (self->cur.kind != TK_COMMA) {
            break;
        }
        compiler_next_token(self);
    }
    compiler_expect(self, TK_RBRACE, STR("expected '}' after object pattern"));
    compiler_free_regs_to(self, base);
}

static void compiler_compile_assign_pattern(Compiler *self, uint8_t src_reg) {
    if (self->cur.kind == TK_LBRACK) {
        compiler_array_pattern(self, src_reg, true, false);
    } else {
        compiler_object_pattern(self, src_reg, true, false);
    }
}

static bool compiler_try_compile_destructure_assign(Compiler *self, uint8_t dst) {
    if (self->cur.kind != TK_LBRACK && self->cur.kind != TK_LBRACE) {
        return false;
    }
    uint32_t sp = self->pos;
    int32_t sl = self->line;
    Token st = {.line = 1, .before = 1};
    token_copy_from(&st, &self->cur);
    bool sce = self->prev_can_end_expr;
    int32_t depth = 1;
    compiler_next_token(self);
    while (depth > 0 && self->cur.kind != TK_EOF) {
        if (self->cur.kind == TK_BACKTICK) {
            compiler_skip_template_literal(self);
            compiler_next_token(self);
            continue;
        }
        if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE || self->cur.kind == TK_LPAREN) {
            depth += 1;
        } else if (self->cur.kind == TK_RBRACK || self->cur.kind == TK_RBRACE || self->cur.kind == TK_RPAREN) {
            depth -= 1;
        }
        compiler_next_token(self);
    }
    if (self->cur.kind == TK_ASSIGN) {
        compiler_next_token(self);
        compiler_compile_assign_into(self, dst);
        uint32_t ap = self->pos;
        int32_t al = self->line;
        Token at = {.line = 1, .before = 1};
        token_copy_from(&at, &self->cur);
        bool ace = self->prev_can_end_expr;
        self->pos = st.start;
        self->line = st.line;
        compiler_next_token(self);
        compiler_compile_assign_pattern(self, dst);
        self->pos = ap;
        self->line = al;
        token_copy_from(&self->cur, &at);
        self->prev_can_end_expr = ace;
        return true;
    }
    self->pos = sp;
    self->line = sl;
    token_copy_from(&self->cur, &st);
    self->prev_can_end_expr = sce;
    return false;
}

// A native async iterator awaits the step record. For an adapted
// synchronous iterator, read even a completed record's value and
// await it instead. Only errors from that await close the iterator.
static void compiler_compile_iterator_step(Compiler *self, uint8_t iter, uint8_t elem, bool async_iter,
                                           bool delegate) {
    compiler_emit(self, enc_abc(OP_ITER_STEP, elem, iter, delegate ? 1 : 0));
    if (!async_iter) {
        compiler_emit(self, enc_abc(OP_ITER_READ, elem, iter, delegate ? 1 : 0));
        return;
    }
    uint32_t sync = compiler_emit(self, enc_asbx(OP_JMP_FALSE, iter + 2, 0));
    compiler_emit(self, enc_abc(OP_AWAIT, elem, elem, 0));
    compiler_emit(self, enc_abc(OP_ITER_READ, elem, iter, delegate ? 1 : 0));
    uint32_t exit = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
    compiler_patch_jmp(self, sync, compiler_cur_code_len(self));
    // The delegated read also observes value when done is true.
    if (!delegate) {
        compiler_emit(self, enc_asbx(OP_LOADI, iter + 4, 0));
    }
    compiler_emit(self, enc_abc(OP_ITER_READ, elem, iter, 1));
    uint32_t guard = compiler_emit(self, enc_asbx(OP_TRY_PUSH, elem, 0));
    compiler_emit(self, enc_abc(OP_AWAIT, elem, elem, 0));
    compiler_emit(self, enc_abc(OP_TRY_POP, 0, 0, 0));
    uint32_t end = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
    compiler_patch_jmp(self, guard, compiler_cur_code_len(self));
    uint32_t done = compiler_emit(self, enc_asbx(OP_JMP_TRUE, elem + 1, 0));
    uint32_t returning = 0;
    if (delegate) {
        // A rejected return() value must not trigger return() again.
        compiler_emit(self, enc_asbx(OP_LOADI, elem + 1, 2));
        compiler_emit(self, enc_abc(OP_EQ, elem + 1, iter + 4, elem + 1));
        returning = compiler_emit(self, enc_asbx(OP_JMP_TRUE, elem + 1, 0));
    }
    compiler_emit(self, enc_asbx(OP_LOADI, elem + 1, 1));
    compiler_emit(self, enc_abc(OP_ITER_CLOSE, iter, elem + 1, 0));
    if (delegate) {
        compiler_patch_jmp(self, returning, compiler_cur_code_len(self));
    }
    compiler_patch_jmp(self, done, compiler_cur_code_len(self));
    compiler_emit(self, enc_abc(OP_THROW, elem, 0, 0));
    compiler_patch_jmp(self, end, compiler_cur_code_len(self));
    compiler_patch_jmp(self, exit, compiler_cur_code_len(self));
}

static void compiler_compile_yield_star(Compiler *self, uint8_t dst) {
    bool async_gen = compiler_fs(self)->is_async;
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t iter = compiler_alloc_reg(self);
    compiler_alloc_reg(self); // next
    compiler_alloc_reg(self); // async protocol
    uint8_t sent = compiler_alloc_reg(self);
    uint8_t mode = compiler_alloc_reg(self);
    uint8_t value = compiler_alloc_reg(self);
    uint8_t done = compiler_alloc_reg(self);
    compiler_emit(self, enc_abc(OP_ITER_OPEN, iter, dst, async_gen ? 1 : 0));
    compiler_emit(self, enc_abc(OP_LOAD_PRIM, sent, 0, 0));
    compiler_emit(self, enc_asbx(OP_LOADI, mode, 0));
    uint32_t head = compiler_cur_code_len(self);
    compiler_compile_iterator_step(self, iter, value, async_gen, true);
    uint32_t end = compiler_emit(self, enc_asbx(OP_JMP_TRUE, done, 0));
    if (async_gen) {
        uint32_t skip = compiler_emit(self, enc_asbx(OP_JMP_FALSE, iter + 2, 0));
        compiler_emit(self, enc_abc(OP_AWAIT, value, value, 0));
        compiler_patch_jmp(self, skip, compiler_cur_code_len(self));
    }
    compiler_emit(self, enc_abc(OP_YIELD_DELEGATE, sent, value, 0));
    uint32_t back = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
    compiler_patch_jmp(self, back, head);
    compiler_patch_jmp(self, end, compiler_cur_code_len(self));
    compiler_emit(self, enc_abc(OP_MOV, dst, value, 0));
    compiler_emit(self, enc_abc(OP_DELEGATE_END, dst, mode, 0));
    compiler_free_regs_to(self, mark);
}

static void compiler_compile_iterator_close(Compiler *self, uint8_t iter, uint8_t mode, uint8_t scratch,
                                            bool async_iter) {
    compiler_emit(self, enc_abc(OP_ITER_CLOSE, iter, mode, async_iter ? 1 : 0));
    if (!async_iter) {
        return;
    }
    uint32_t skip = compiler_emit(self, enc_asbx(OP_JMP_FALSE, iter + 1, 0));
    uint32_t guard = compiler_emit(self, enc_asbx(OP_TRY_PUSH, scratch, 0));
    compiler_emit(self, enc_abc(OP_AWAIT, iter, iter, 0));
    compiler_emit(self, enc_abc(OP_TRY_POP, 0, 0, 0));
    compiler_emit(self, enc_abc(OP_ITER_CLOSE, iter, mode, 2));
    uint32_t end = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
    compiler_patch_jmp(self, guard, compiler_cur_code_len(self));
    // IteratorClose preserves an exception already thrown by the body.
    compiler_emit(self, enc_asbx(OP_LOADI, scratch + 1, 1));
    compiler_emit(self, enc_abc(OP_EQ, scratch + 1, mode, scratch + 1));
    uint32_t keep = compiler_emit(self, enc_asbx(OP_JMP_TRUE, scratch + 1, 0));
    compiler_emit(self, enc_abc(OP_THROW, scratch, 0, 0));
    compiler_patch_jmp(self, keep, compiler_cur_code_len(self));
    compiler_patch_jmp(self, skip, compiler_cur_code_len(self));
    compiler_patch_jmp(self, end, compiler_cur_code_len(self));
}

// Inference applies to the whole initializer, including parentheses.
// Record its span in the enclosing scope so nested or conditional
// expressions cannot accidentally acquire the outer binding's name.
static void compiler_mark_anonymous(Compiler *self, uint32_t start, uint32_t proto) {
    FuncScope *f = compiler_fs(self);
    f->anonymous_start = start;
    f->anonymous_end = f->code_len;
    f->anonymous_proto = proto;
}

static void compiler_compile_named_assign(Compiler *self, uint8_t dst, uint32_t name) {
    uint32_t start = compiler_cur_code_len(self);
    compiler_compile_assign_into(self, dst);
    FuncScope *f = compiler_fs(self);
    if (!self->has_error && start < f->code_len && f->anonymous_start == start &&
        f->anonymous_end == f->code_len) {
        if (self->module_count != 0 && name == module_intern_cstr(self->mod, STR("@value"))) {
            name = module_intern_cstr(self->mod, STR("default"));
        }
        self->mod->protos[f->anonymous_proto].name_atom = name;
    }
}

static uint32_t compiler_accessor_name(Compiler *self, uint32_t name, bool setter) {
    uint32_t len = module_atom_len(self->mod, name);
    void *tmp = malloc((size_t)len + 4);
    {
        void *p = tmp;
        if (p) {
            uint8_t *buf = (uint8_t *)p;
            if (setter) {
                memcpy(buf, STR("set ").ptr, 4);
            } else {
                memcpy(buf, STR("get ").ptr, 4);
            }
            memcpy(&buf[4], module_atom_ptr(self->mod, name), (size_t)len);
            uint32_t atom = module_intern_atom(self->mod, buf, len + 4);
            free(p);
            return atom;
        }
    }
    compiler_fail(self, STR("out of memory"));
    return name;
}

// Parentheses preserve a reference, but a covered identifier does not
// supply a name to an anonymous function on the right of an assignment.
// Callers restore their saved token if the lookahead is not a target.
static uint32_t compiler_reference_name(Compiler *self) {
    uint32_t depth = 0;
    while (self->cur.kind == TK_LPAREN) {
        compiler_next_token(self);
        depth += 1;
    }
    if (self->cur.kind != TK_IDENT) {
        return 0xFFFFFFFFu;
    }
    uint32_t atom = compiler_current_atom(self);
    compiler_next_token(self);
    while (depth != 0) {
        if (self->cur.kind != TK_RPAREN) {
            return 0xFFFFFFFFu;
        }
        compiler_next_token(self);
        depth -= 1;
    }
    return atom;
}

static void compiler_compile_assign_into(Compiler *self, uint8_t dst) {
    if (self->cur.kind == TK_LET && !compiler_fs(self)->strict) {
        self->cur.kind = TK_IDENT;
    }
    if (self->cur.kind == TK_YIELD) {
        if (compiler_fs(self)->in_params) {
            compiler_fail(self, STR("yield in formal parameters"));
            return;
        }
        if (!compiler_fs(self)->is_generator || !compiler_fs(self)->in_body) {
            compiler_fail(self, STR("yield outside generator body"));
            return;
        }
        int32_t line = self->cur.line;
        compiler_next_token(self);
        bool star = self->cur.kind == TK_STAR && self->cur.line == line;
        if (star) {
            compiler_next_token(self);
        }
        if ((!star && self->cur.line > line) || self->cur.kind == TK_SEMI || self->cur.kind == TK_RBRACE ||
            self->cur.kind == TK_RPAREN || self->cur.kind == TK_RBRACK || self->cur.kind == TK_COMMA ||
            self->cur.kind == TK_COLON || self->cur.kind == TK_EOF) {
            if (star) {
                compiler_fail(self, STR("yield* requires an iterable"));
                return;
            }
            compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 0, 0));
        } else {
            compiler_compile_assign_into(self, dst);
        }
        if (star) {
            compiler_compile_yield_star(self, dst);
            return;
        }
        if (compiler_fs(self)->is_async) {
            compiler_emit(self, enc_abc(OP_AWAIT, dst, dst, 0));
        }
        compiler_emit(self, enc_abc(OP_YIELD, dst, dst, 0));
        return;
    }
    if (self->cur.kind == TK_IDENT || self->cur.kind == TK_LPAREN) {
        if (compiler_try_compile_arrow_into(self, dst)) {
            return;
        }
    }
    if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
        if (compiler_try_compile_destructure_assign(self, dst)) {
            return;
        }
    }
    bool may_assign_ref = (self->cur.kind == TK_LPAREN);
    if (self->cur.kind == TK_IDENT) {
        uint32_t p = compiler_peek_non_hspace_pos(self);
        if (p >= self->src_len) {
            may_assign_ref = false;
        } else {
            uint8_t nc = self->src[p];
            if (nc == (uint8_t)'=') {
                may_assign_ref = !(p + 1u < self->src_len &&
                                   (self->src[p + 1u] == (uint8_t)'=' || self->src[p + 1u] == (uint8_t)'>'));
            } else if (nc == (uint8_t)'+' || nc == (uint8_t)'-' || nc == (uint8_t)'%' || nc == (uint8_t)'^') {
                may_assign_ref = (p + 1u < self->src_len && self->src[p + 1u] == (uint8_t)'=');
            } else if (nc == (uint8_t)'*' || nc == (uint8_t)'/' || nc == (uint8_t)'<' || nc == (uint8_t)'>' ||
                       nc == (uint8_t)'&' || nc == (uint8_t)'|' || nc == (uint8_t)'?') {
                may_assign_ref = true;
            }
        }
    }
    if (may_assign_ref) {
        uint32_t save_pos = self->pos;
        int32_t save_line = self->line;
        Token save_tok = {.line = 1, .before = 1};
        token_copy_from(&save_tok, &self->cur);
        bool save_ce = self->prev_can_end_expr;
        uint32_t name_atom = compiler_reference_name(self);
        int32_t op = self->cur.kind;
        if (name_atom != 0xFFFFFFFFu && compiler_is_assign_op(op)) {
            compiler_next_token(self);
            int32_t lidx = compiler_find_local(self, name_atom);
            uint8_t env = compiler_with_reference(self, name_atom);
            if (op == TK_ASSIGN) {
                if (save_tok.kind == TK_LPAREN) {
                    compiler_compile_assign_into(self, dst);
                } else {
                    compiler_compile_named_assign(self, dst, name_atom);
                }
                compiler_store_reference(self, name_atom, dst, env);
                if (env != 255) {
                    compiler_free_regs_to(self, env);
                }
                return;
            } else if (op == TK_AND_EQ || op == TK_OR_EQ || op == TK_NULLISH_EQ) {
                compiler_load_reference(self, name_atom, dst, env, false);
                uint8_t jop =
                    op == TK_AND_EQ ? OP_JMP_FALSE : (op == TK_OR_EQ ? OP_JMP_TRUE : OP_JMP_NOT_NULLISH);
                uint32_t jskip = compiler_emit(self, enc_asbx(jop, dst, 0));
                if (save_tok.kind == TK_LPAREN) {
                    compiler_compile_assign_into(self, dst);
                } else {
                    compiler_compile_named_assign(self, dst, name_atom);
                }
                compiler_store_reference(self, name_atom, dst, env);
                compiler_patch_jmp(self, jskip, compiler_cur_code_len(self));
                if (env != 255) {
                    compiler_free_regs_to(self, env);
                }
                return;
            } else {
                uint8_t bop = compiler_assign_op_to_binop(op);
                uint8_t mark = compiler_fs(self)->reg_top;
                if (env == 255 && lidx >= 0 && compiler_binding_flags(self, name_atom, NULL) == BIND_LET) {
                    uint8_t lreg = compiler_fs(self)->locals[checked_index((uint32_t)lidx, 240)].reg;
                    if (op == TK_PLUS_EQ && self->cur.kind == TK_INT && self->cur.ival >= -128 &&
                        self->cur.ival <= 127) {
                        uint32_t sp_i = self->pos;
                        int32_t sl_i = self->line;
                        Token st_i = {.line = 1, .before = 1};
                        token_copy_from(&st_i, &self->cur);
                        bool sce_i = self->prev_can_end_expr;
                        uint8_t imm8 = (uint8_t)(int8_t)self->cur.ival;
                        compiler_next_token(self);
                        int32_t nk = self->cur.kind;
                        if (nk == TK_SEMI || nk == TK_RPAREN || nk == TK_COMMA || nk == TK_RBRACE ||
                            nk == TK_RBRACK || nk == TK_COLON || nk == TK_EOF) {
                            compiler_emit(self, enc_abc(OP_JS_ADDI, lreg, lreg, imm8));
                            if (dst != lreg) {
                                compiler_emit(self, enc_abc(OP_MOV, dst, lreg, 0));
                            }
                            return;
                        }
                        self->pos = sp_i;
                        self->line = sl_i;
                        token_copy_from(&self->cur, &st_i);
                        self->prev_can_end_expr = sce_i;
                    }
                    // RHS evaluation may reassign the local, including
                    // through a closure. GetValue precedes that evaluation.
                    uint8_t lhs = compiler_alloc_reg(self);
                    uint32_t snapshot = compiler_emit(self, enc_abc(OP_MOV, lhs, lreg, 0));
                    uint8_t rhs = compiler_alloc_reg(self);
                    compiler_compile_assign_into(self, rhs);
                    uint32_t update = compiler_emit(self, enc_abc(bop, lreg, lhs, rhs));
                    if (update - snapshot <= 255) {
                        compiler_fs(self)->local_updates = true;
                        compiler_fs(self)->code_buf[snapshot] =
                            enc_abc(OP_MOV, lhs, lreg, (uint8_t)(update - snapshot));
                    }
                    compiler_free_regs_to(self, mark);
                    if (dst != lreg) {
                        compiler_emit(self, enc_abc(OP_MOV, dst, lreg, 0));
                    }
                } else {
                    uint8_t lhs = compiler_alloc_reg(self);
                    uint8_t rhs = compiler_alloc_reg(self);
                    compiler_load_reference(self, name_atom, lhs, env, false);
                    compiler_compile_assign_into(self, rhs);
                    compiler_emit(self, enc_abc(bop, dst, lhs, rhs));
                    compiler_store_reference(self, name_atom, dst, env);
                    compiler_free_regs_to(self, mark);
                }
                if (env != 255) {
                    compiler_free_regs_to(self, env);
                }
                return;
            }
        }
        self->pos = save_pos;
        self->line = save_line;
        token_copy_from(&self->cur, &save_tok);
        self->prev_can_end_expr = save_ce;
    }
    compiler_compile_prec_into(self, dst, 1);
}

enum {
    PREC_NONE    = 0,
    PREC_TERNARY = 1,
    PREC_OR      = 2,
    PREC_AND     = 3,
    PREC_BITOR   = 4,
    PREC_BITXOR  = 5,
    PREC_BITAND  = 6,
    PREC_EQ      = 7,
    PREC_CMP     = 8,
    PREC_SHIFT   = 9,
    PREC_ADD     = 10,
    PREC_MUL     = 11,
    PREC_POW     = 12,
};

static inline int compiler_token_prec(int32_t tk) {
    switch (tk) {
    case TK_QUEST:
        return PREC_TERNARY;
    case TK_OR:
    case TK_QUEST_QUEST:
        return PREC_OR;
    case TK_AND:
        return PREC_AND;
    case TK_BIT_OR:
        return PREC_BITOR;
    case TK_BIT_XOR:
        return PREC_BITXOR;
    case TK_BIT_AND:
        return PREC_BITAND;
    case TK_EQ:
    case TK_NE:
    case TK_LOOSE_EQ:
    case TK_LOOSE_NE:
        return PREC_EQ;
    case TK_LT:
    case TK_LE:
    case TK_GT:
    case TK_GE:
    case TK_INSTANCEOF:
    case TK_IN:
        return PREC_CMP;
    case TK_SHL:
    case TK_SHR:
    case TK_USHR:
        return PREC_SHIFT;
    case TK_PLUS:
    case TK_MINUS:
        return PREC_ADD;
    case TK_STAR:
    case TK_SLASH:
    case TK_PERCENT:
        return PREC_MUL;
    case TK_POW:
        return PREC_POW;
    default:
        return PREC_NONE;
    }
}

// A single local read can feed an immediate consumer directly. Keep
// the snapshot for any other code, even a binding check or a jump.
static uint8_t compiler_read_operand(Compiler *self, uint32_t start, uint8_t tmp) {
    FuncScope *f = compiler_fs(self);
    if (start < f->code_len && start + 1 == f->code_len) {
        uint32_t ins = f->code_buf[start];
        if (dec_op(ins) == OP_MOV && dec_a(ins) == tmp) {
            f->code_len = start;
            return dec_b(ins);
        }
    }
    return tmp;
}

static void compiler_compile_prec_into(Compiler *self, uint8_t dst, int min_prec) {
    int32_t first = self->cur.kind;
    bool check_pow_unary = true;
    if (min_prec <= PREC_CMP && first == TK_PRIV_IDENT) {
        uint32_t patom = compiler_intern_priv_atom(self, self->cur.start, self->cur.len);
        compiler_next_token(self);
        compiler_expect(self, TK_IN, STR("expected 'in' after private identifier"));
        compiler_compile_prec_into(self, dst, PREC_SHIFT);
        compiler_emit_private(self, OP_PRIV_HAS, dst, dst, patom);
        check_pow_unary = false;
        if (compiler_token_prec(self->cur.kind) >= PREC_CMP) {
            return;
        }
    } else {
        compiler_compile_unary_into(self, dst);
    }

    for (;;) {
        int32_t tk = self->cur.kind;
        int prec = compiler_token_prec(tk);
        if (prec < min_prec) {
            return;
        }
        if (prec == PREC_TERNARY) {
            compiler_next_token(self);
            uint32_t jf = compiler_emit(self, enc_asbx(OP_JMP_FALSE, dst, 0));
            compiler_compile_assign_into(self, dst);
            uint32_t jend = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
            compiler_patch_jmp(self, jf, compiler_cur_code_len(self));
            compiler_expect(self, TK_COLON, STR("expected ':' in ternary"));
            compiler_compile_assign_into(self, dst);
            compiler_fs(self)->member_end = 0;
            compiler_patch_jmp(self, jend, compiler_cur_code_len(self));
            return;
        }
        if (prec == PREC_OR) {
            compiler_next_token(self);
            uint32_t jskip = compiler_emit(self, enc_asbx(tk == TK_OR ? OP_JMP_TRUE : OP_JMP_NOT_NULLISH, dst, 0));
            compiler_compile_prec_into(self, dst, PREC_AND);
            compiler_patch_jmp(self, jskip, compiler_cur_code_len(self));
            compiler_fs(self)->member_end = 0;
            check_pow_unary = false;
            continue;
        }
        if (prec == PREC_AND) {
            compiler_next_token(self);
            uint32_t jf = compiler_emit(self, enc_asbx(OP_JMP_FALSE, dst, 0));
            compiler_compile_prec_into(self, dst, PREC_BITOR);
            compiler_patch_jmp(self, jf, compiler_cur_code_len(self));
            compiler_fs(self)->member_end = 0;
            check_pow_unary = false;
            continue;
        }
        if (prec == PREC_POW) {
            if (check_pow_unary &&
                (first == TK_VOID || first == TK_TYPEOF || first == TK_DELETE || first == TK_BIT_NOT ||
                 first == TK_NOT || first == TK_PLUS || first == TK_MINUS || first == TK_AWAIT)) {
                compiler_fail(self, STR("unparenthesized unary expression before **"));
                return;
            }
            compiler_next_token(self);
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t rhs = compiler_alloc_reg(self);
            uint32_t start = compiler_cur_code_len(self);
            compiler_compile_prec_into(self, rhs, PREC_POW);
            rhs = compiler_read_operand(self, start, rhs);
            compiler_emit(self, enc_abc(OP_POW, dst, dst, rhs));
            compiler_free_regs_to(self, mark);
            check_pow_unary = false;
            continue;
        }
        if (prec == PREC_ADD) {
            compiler_next_token(self);
            if (self->cur.kind == TK_INT) {
                int64_t iv = tk == TK_PLUS ? self->cur.ival : -self->cur.ival;
                if (iv >= -128 && iv <= 127) {
                    uint32_t sp = self->pos;
                    int32_t sl = self->line;
                    Token st = {.line = 1, .before = 1};
                    token_copy_from(&st, &self->cur);
                    bool sce = self->prev_can_end_expr;
                    compiler_next_token(self);
                    if (self->cur.kind != TK_STAR && self->cur.kind != TK_SLASH && self->cur.kind != TK_PERCENT &&
                        self->cur.kind != TK_POW) {
                        compiler_emit(self,
                                      enc_abc(tk == TK_PLUS ? OP_JS_ADDI : OP_SUBI, dst, dst, (uint8_t)(int8_t)iv));
                        check_pow_unary = false;
                        continue;
                    }
                    self->pos = sp;
                    self->line = sl;
                    token_copy_from(&self->cur, &st);
                    self->prev_can_end_expr = sce;
                }
            }
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t rhs = compiler_alloc_reg(self);
            uint32_t start = compiler_cur_code_len(self);
            compiler_compile_prec_into(self, rhs, PREC_MUL);
            rhs = compiler_read_operand(self, start, rhs);
            compiler_emit(self, enc_abc(tk == TK_PLUS ? OP_ADD : OP_SUB, dst, dst, rhs));
            compiler_free_regs_to(self, mark);
            check_pow_unary = false;
            continue;
        }

        compiler_next_token(self);
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t rhs = compiler_alloc_reg(self);
        uint32_t start = compiler_cur_code_len(self);
        compiler_compile_prec_into(self, rhs, prec + 1);
        rhs = compiler_read_operand(self, start, rhs);

        if (tk == TK_GT) {
            compiler_emit(self, enc_abc(OP_LT, dst, rhs, dst));
        } else if (tk == TK_GE) {
            compiler_emit(self, enc_abc(OP_LE, dst, rhs, dst));
        } else {
            uint8_t op = OP_ADD;
            switch (tk) {
            case TK_BIT_OR:     op = OP_BIT_OR; break;
            case TK_BIT_XOR:    op = OP_BIT_XOR; break;
            case TK_BIT_AND:    op = OP_BIT_AND; break;
            case TK_EQ:         op = OP_EQ; break;
            case TK_NE:         op = OP_NE; break;
            case TK_LOOSE_EQ:   op = OP_LOOSE_EQ; break;
            case TK_LOOSE_NE:   op = OP_LOOSE_NE; break;
            case TK_LT:         op = OP_LT; break;
            case TK_LE:         op = OP_LE; break;
            case TK_IN:         op = OP_IN; break;
            case TK_INSTANCEOF: op = OP_INSTANCEOF; break;
            case TK_SHL:        op = OP_SHL; break;
            case TK_SHR:        op = OP_SHR; break;
            case TK_USHR:       op = OP_USHR; break;
            case TK_STAR:       op = OP_MUL; break;
            case TK_SLASH:      op = OP_DIV; break;
            default:            op = OP_MOD; break;
            }
            compiler_emit(self, enc_abc(op, dst, dst, rhs));
        }
        compiler_free_regs_to(self, mark);
        check_pow_unary = false;
    }
}

static void compiler_compile_call_args_or_spread(Compiler *self, uint8_t call_base, uint8_t recv_reg,
                                                 bool is_method, bool is_construct, uint8_t dst,
                                                 bool is_super) {
    // Peek whether any argument uses `...spread`
    uint32_t sp = self->pos;
    int32_t sl = self->line;
    Token st = {.line = 1, .before = 1};
    token_copy_from(&st, &self->cur);
    bool sce = self->prev_can_end_expr;
    bool has_spread = false;
    int32_t depth = 0;
    while (self->cur.kind != TK_EOF) {
        if (self->cur.kind == TK_BACKTICK) {
            compiler_skip_template_literal(self);
            compiler_next_token(self);
            continue;
        }
        if (self->cur.kind == TK_LPAREN || self->cur.kind == TK_LBRACE || self->cur.kind == TK_LBRACK) {
            depth += 1;
        } else if (self->cur.kind == TK_RPAREN || self->cur.kind == TK_RBRACE || self->cur.kind == TK_RBRACK) {
            if (depth == 0) {
                break;
            }
            depth -= 1;
        } else if (depth == 0 && self->cur.kind == TK_DOTDOTDOT) {
            has_spread = true;
            break;
        }
        compiler_next_token(self);
    }
    self->pos = sp;
    self->line = sl;
    token_copy_from(&self->cur, &st);
    self->prev_can_end_expr = sce;
    if (has_spread) {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t arr_r = compiler_alloc_reg(self);
        compiler_emit(self, enc_abc(OP_NEW_ARR, arr_r, 4, 0));
        uint8_t vreg = compiler_alloc_reg(self);
        while (self->cur.kind != TK_RPAREN && self->cur.kind != TK_EOF && !self->has_error) {
            bool is_sp = false;
            if (self->cur.kind == TK_DOTDOTDOT) {
                is_sp = true;
                compiler_next_token(self);
            }
            compiler_compile_assign_into(self, vreg);
            if (is_sp) {
                compiler_emit(self, enc_abc(OP_ARR_SPREAD, arr_r, vreg, 0));
            } else {
                compiler_emit(self, enc_abc(OP_ARR_PUSH, arr_r, vreg, 0));
            }
            if (self->cur.kind == TK_COMMA) {
                compiler_next_token(self);
            } else {
                break;
            }
        }
        compiler_expect(self, TK_RPAREN, STR("expected ')' after call arguments"));
        if (is_super) {
            compiler_emit(self, enc_abc(OP_SUPER_APPLY, call_base, arr_r, recv_reg));
        } else if (is_construct) {
            compiler_emit(self, enc_abc(OP_CONSTRUCT_SPREAD, call_base, arr_r, 0));
        } else {
            compiler_emit(self, enc_abc(OP_CALL_SPREAD, call_base, arr_r, is_method ? recv_reg : 0xFF));
        }
        if (dst != call_base) {
            compiler_emit(self, enc_abc(OP_MOV, dst, call_base, 0));
        }
        compiler_free_regs_to(self, mark);
        return;
    }
    uint8_t argc = 0;
    while (self->cur.kind != TK_RPAREN && self->cur.kind != TK_EOF && !self->has_error) {
        uint8_t ar = compiler_alloc_reg(self);
        compiler_compile_assign_into(self, ar);
        argc += 1;
        if (self->cur.kind == TK_COMMA) {
            compiler_next_token(self);
        } else {
            break;
        }
    }
    compiler_expect(self, TK_RPAREN, STR("expected ')' after call arguments"));
    if (is_super) {
        compiler_emit(self, enc_abc(OP_SUPER_CALL, call_base, argc, recv_reg));
    } else if (is_construct) {
        compiler_emit(self, enc_abc(OP_CONSTRUCT, call_base, argc, 0));
    } else if (is_method) {
        compiler_emit(self, enc_abc(OP_CALL_METHOD, call_base, recv_reg, argc));
    } else {
        compiler_emit(self, enc_abc(OP_CALL, call_base, argc, 0));
    }
    if (dst != call_base) {
        compiler_emit(self, enc_abc(OP_MOV, dst, call_base, 0));
    }
}

static void compiler_emit_update_ident(Compiler *self, uint32_t atom, uint8_t dst, int8_t delta, bool prefix) {
    int32_t lidx = compiler_find_local(self, atom);
    uint8_t env = compiler_with_reference(self, atom);
    if (env == 255 && lidx >= 0 && compiler_binding_flags(self, atom, NULL) == BIND_LET) {
        uint8_t reg = compiler_fs(self)->locals[checked_index((uint32_t)lidx, 240)].reg;
        // Postfix keeps the converted old value in a temporary. The
        // original binding must stay visible during ToNumeric callbacks.
        if (!prefix && dst != reg) {
            compiler_emit(self, enc_abc(OP_MOV, dst, reg, 0));
        }
        compiler_emit(self, enc_abc(OP_ADDI, reg, prefix ? reg : dst, (uint8_t)delta));
        if (prefix && dst != reg) {
            compiler_emit(self, enc_abc(OP_MOV, dst, reg, 0));
        }
    } else {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t tmp = prefix ? dst : compiler_alloc_reg(self);
        compiler_load_reference(self, atom, dst, env, false);
        compiler_emit(self, enc_abc(OP_ADDI, tmp, dst, (uint8_t)delta));
        compiler_store_reference(self, atom, tmp, env);
        compiler_free_regs_to(self, env == 255 ? mark : env);
    }
}

static int32_t compiler_capture_context(Compiler *self, int32_t scope, uint8_t op) {
    if (scope <= 0) {
        return -1;
    }
    FuncScope *f = self->scopes[checked_index((uint32_t)scope, 64)].ptr;
    if (!self->scopes[checked_index((uint32_t)(scope - 1), 64)].ptr->is_arrow) {
        return scope_add_upval(f, CAPTURE_CONTEXT, op);
    }
    int32_t uv = compiler_capture_context(self, scope - 1, op);
    if (uv < 0) {
        return -1;
    }
    return scope_add_upval(f, 0, (uint8_t)uv);
}

// Bind only after the parent returns. A repeated super() still executes the
// parent, then throws before the derived fields can run for a second time.
static void compiler_bind_receiver(Compiler *self, int32_t owner, uint8_t value) {
    FuncScope *ctor = self->scopes[checked_index((uint32_t)owner, 64)].ptr;
    uint8_t slot = ctor->this_reg;
    bool duplicate = ctor->emitted_super;
    ctor->emitted_super = true;
    if (slot == 255 && !duplicate) return;

    uint8_t mark = compiler_fs(self)->reg_top;
    int32_t uv = -1;
    if (slot != 255 && self->sp != owner) {
        uv = compiler_capture_reg_from(self, self->sp, owner, slot);
        if (uv < 0) {
            compiler_fail(self, STR("too many class captures"));
            return;
        }
        slot = compiler_alloc_reg(self);
        compiler_emit(self, enc_abc(OP_GET_UPVAL, slot, (uint8_t)uv, 0));
    }
    uint8_t unbound = compiler_alloc_reg(self);
    compiler_emit(self, enc_abc(OP_LOAD_PRIM, unbound, 5, 0));
    if (slot != 255) {
        uint8_t fresh = compiler_alloc_reg(self);
        compiler_emit(self, enc_abc(OP_EQ, fresh, slot, unbound));
        compiler_emit(self, enc_asbx(OP_JMP_TRUE, fresh, 1));
    }
    compiler_emit(self, enc_abc(OP_CHECK_BINDING, unbound, 0, 0));
    if (uv >= 0) {
        compiler_emit(self, enc_abc(OP_SET_UPVAL, (uint8_t)uv, value, 0));
    } else if (slot != 255) {
        compiler_emit(self, enc_abc(OP_MOV, slot, value, 0));
    }
    compiler_free_regs_to(self, mark);
}

static int32_t compiler_arguments_owner(Compiler *self);

static void compiler_emit_context(Compiler *self, uint8_t op, uint8_t reg) {
    if (op == OP_THIS) {
        int32_t owner = compiler_arguments_owner(self);
        FuncScope *ctor = self->scopes[checked_index((uint32_t)owner, 64)].ptr;
        if (ctor->this_reg != 255) {
            if (self->sp == owner) {
                compiler_emit(self, enc_abc(OP_MOV, reg, ctor->this_reg, 0));
            } else {
                int32_t uv = compiler_capture_reg_from(self, self->sp, owner, ctor->this_reg);
                if (uv < 0) {
                    compiler_fail(self, STR("too many class captures"));
                    return;
                }
                compiler_emit(self, enc_abc(OP_GET_UPVAL, reg, (uint8_t)uv, 0));
            }
            compiler_emit(self, enc_abc(OP_CHECK_BINDING, reg, 0, 0));
            return;
        }
    }
    if (!compiler_fs(self)->is_arrow) {
        compiler_emit(self, enc_abc(op, reg, 0, 0));
        return;
    }
    int32_t uv = compiler_capture_context(self, self->sp, op);
    if (uv < 0) {
        compiler_fail(self, STR("cannot capture function context"));
        return;
    }
    compiler_emit(self, enc_abc(OP_GET_UPVAL, reg, (uint8_t)uv, 0));
}

static int32_t compiler_arguments_owner(Compiler *self) {
    int32_t owner = self->sp;
    while (owner > 0 && self->scopes[checked_index((uint32_t)owner, 64)].ptr->is_arrow) {
        owner -= 1;
    }
    return owner;
}

static void compiler_note_await(Compiler *self) {
    if (compiler_fs(self)->in_params) {
        compiler_fail(self, STR("await in formal parameters"));
        return;
    }
    if (compiler_fs(self)->module_slot != 0) {
        ModuleScope *info = &self->modules[compiler_fs(self)->module_slot - 1];
        if (self->cur.start >= info->body_pos) {
            info->top_await = true;
        }
    } else if (compiler_in_module_code(self) && !compiler_fs(self)->is_async) {
        compiler_fail(self, STR("await outside an async function"));
    }
}

static void compiler_compile_unary_into(Compiler *self, uint8_t dst) {
    if (self->cur.kind == TK_LET && !compiler_fs(self)->strict) {
        self->cur.kind = TK_IDENT;
    }
    if (self->cur.kind == TK_AWAIT) {
        if (compiler_fs(self)->class_initializer) {
            compiler_fail(self, STR("await in class initializer"));
            return;
        }
        compiler_note_await(self);
        compiler_next_token(self);
        compiler_compile_unary_into(self, dst);
        compiler_emit(self, enc_abc(OP_AWAIT, dst, dst, 0));
        return;
    }
    if (self->cur.kind == TK_VOID) {
        compiler_next_token(self);
        uint32_t start = compiler_cur_code_len(self);
        compiler_compile_unary_into(self, dst);
        if (compiler_cur_code_len(self) == start + 1 &&
            dec_op(compiler_fs(self)->code_buf[start]) == OP_LOADI) {
            compiler_fs(self)->code_len = start;
        }
        compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 0, 0));
        return;
    }
    if (self->cur.kind == TK_DELETE) {
        compiler_next_token(self);
        if (self->cur.kind == TK_IDENT || self->cur.kind == TK_LPAREN) {
            uint32_t pos = self->pos;
            int32_t line = self->line;
            Token tok = {.line = 1, .before = 1};
            token_copy_from(&tok, &self->cur);
            bool ce = self->prev_can_end_expr;
            uint32_t name = compiler_reference_name(self);
            int32_t k = self->cur.kind;
            if (name != 0xFFFFFFFFu && k != TK_DOT && k != TK_LBRACK && k != TK_LPAREN && k != TK_QUEST_DOT &&
                k != TK_BACKTICK && k != TK_PLUSPLUS && k != TK_MINUSMINUS) {
                if (compiler_fs(self)->strict) {
                    compiler_fail(self, STR("cannot delete an identifier in strict mode"));
                    return;
                }
                uint8_t env = compiler_with_reference(self, name);
                uint32_t done = 0;
                if (env != 255) {
                    uint32_t fallback = compiler_emit(self, enc_asbx(OP_JMP_FALSE, env, 0));
                    compiler_with_operation(self, OP_DEL_ELEM, dst, env, name);
                    done = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
                    compiler_patch_jmp(self, fallback, compiler_cur_code_len(self));
                    compiler_free_regs_to(self, env);
                }
                if (compiler_binding_flags(self, name, NULL) != 0 ||
                    compiler_find_hoisted_fn(self, name) >= 0 ||
                    (name == self->atom_arguments && compiler_arguments_owner(self) > 0)) {
                    compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 2, 0));
                } else {
                    compiler_emit(self, enc_abx(OP_DEL_GLOBAL, dst, module_intern_global(self->mod, name)));
                }
                if (env != 255) {
                    compiler_patch_jmp(self, done, compiler_cur_code_len(self));
                }
                return;
            }
            self->pos = pos;
            self->line = line;
            token_copy_from(&self->cur, &tok);
            self->prev_can_end_expr = ce;
        }
        // Compile the normal chain once, including calls and optional
        // branches. Replace the final read so no getter runs for delete.
        FuncScope *f = compiler_fs(self);
        bool outer = f->deleting;
        uint8_t prior = f->delete_target;
        f->delete_target = dst;
        f->deleting = true;
        uint32_t start = f->code_len;
        compiler_compile_unary_into(self, dst);
        f->deleting = outer;
        f->delete_target = prior;
        if (self->has_error) {
            return;
        }
        if (f->member_end == f->code_len && f->code_len > start) {
            f->member_end = 0;
            uint32_t ins = f->code_buf[f->code_len - 1];
            uint8_t op = dec_op(ins);
            if (op == OP_PRIV_READ) {
                compiler_fail(self, STR("cannot delete private member"));
                return;
            }
            if (op == OP_SUPER_METHOD || op == OP_SUPER_READ || op == OP_SUPER_STATIC || op == OP_SUPER_GET_ELEM) {
                f->code_buf[f->code_len - 1] = enc_abc(OP_CHECK_BINDING, dst, 2, 0);
                return;
            }
            if (op == OP_GET_PROP || op == OP_GET_ELEM) {
                f->code_buf[f->code_len - 1] =
                    enc_abc(op == OP_GET_PROP ? OP_DEL_PROP : OP_DEL_ELEM, dst, dec_b(ins), dec_c(ins));
                if (f->optional_end == f->code_len) {
                    compiler_emit(self, enc_asbx(OP_JMP_NOT_NULLISH, dst, 1));
                    compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 3, 0));
                }
                return;
            }
        }
        compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 3, 0));
        return;
    }
    if (self->cur.kind == TK_TYPEOF) {
        compiler_next_token(self);
        if (self->cur.kind == TK_IDENT) {
            uint32_t sp = self->pos;
            int32_t sl = self->line;
            Token st = {.line = 1, .before = 1};
            token_copy_from(&st, &self->cur);
            bool sce = self->prev_can_end_expr;
            uint32_t atom = compiler_current_atom(self);
            compiler_next_token(self);
            if (self->cur.kind != TK_DOT && self->cur.kind != TK_QUEST_DOT && self->cur.kind != TK_LBRACK &&
                self->cur.kind != TK_LPAREN) {
                if (compiler_binding_flags(self, atom, NULL) == 0 && compiler_find_hoisted_fn(self, atom) < 0 &&
                    (self->is_eval_mode ||
                     (atom != ATOM_ERROR && atom != ATOM_TYPEERROR && atom != ATOM_RANGEERROR &&
                      atom != self->atom_print && atom != self->atom_native_inc &&
                      atom != self->atom_queueMicrotask)) &&
                    (atom != self->atom_arguments ||
                     self->scopes[checked_index((uint32_t)compiler_arguments_owner(self), 64)].ptr->proto_idx ==
                         self->mod->entry_proto ||
                     self->scopes[checked_index((uint32_t)compiler_arguments_owner(self), 64)]
                             .ptr->module_slot != 0)) {
                    compiler_emit_load_var(self, atom, dst, true);
                    compiler_emit(self, enc_abc(OP_TYPEOF, dst, dst, 0));
                    return;
                }
            }
            self->pos = sp;
            self->line = sl;
            token_copy_from(&self->cur, &st);
            self->prev_can_end_expr = sce;
        }
        compiler_compile_unary_into(self, dst);
        compiler_emit(self, enc_abc(OP_TYPEOF, dst, dst, 0));
        return;
    }
    if (self->cur.kind == TK_NEW) {
        compiler_next_token(self);
        // `new.target`
        if (self->cur.kind == TK_IMPORT) {
            compiler_fail(self, STR("import is not a constructor"));
            return;
        }
        if (self->cur.kind == TK_DOT) {
            compiler_next_token(self);
            if (!compiler_is_cur_kw(self, STR("target"))) {
                compiler_fail(self, STR("expected 'target' after 'new.'"));
                return;
            }
            compiler_next_token(self);
            if (self->scopes[checked_index((uint32_t)compiler_arguments_owner(self), 64)].ptr->module_slot !=
                0) {
                compiler_fail(self, STR("new.target at module top level"));
                return;
            }
            compiler_emit_context(self, OP_NEW_TARGET, dst);
            compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
            return;
        }
        if (self->cur.kind == TK_IDENT) {
            uint32_t atom = compiler_current_atom(self);
            uint32_t sp_n = self->pos;
            int32_t sl_n = self->line;
            Token st_n = {.line = 1, .before = 1};
            token_copy_from(&st_n, &self->cur);
            bool sce_n = self->prev_can_end_expr;
            compiler_next_token(self);
            bool followed_by_paren = self->cur.kind == TK_LPAREN;
            self->pos = sp_n;
            self->line = sl_n;
            token_copy_from(&self->cur, &st_n);
            self->prev_can_end_expr = sce_n;
            if (!self->is_eval_mode && followed_by_paren && compiler_find_local(self, atom) < 0 &&
                compiler_resolve_upval(self, self->sp, atom) < 0) {
                if (atom == self->atom_Promise) {
                    compiler_next_token(self);
                    compiler_expect(self, TK_LPAREN, STR("expected '(' after new Promise"));
                    uint8_t mark = compiler_fs(self)->reg_top;
                    uint8_t exec_reg = compiler_alloc_reg(self);
                    if (self->cur.kind == TK_RPAREN) {
                        compiler_emit(self, enc_abc(OP_LOAD_PRIM, exec_reg, 0, 0));
                    } else {
                        compiler_compile_assign_into(self, exec_reg);
                    }
                    compiler_expect(self, TK_RPAREN, STR("expected ')' after new Promise(executor)"));
                    compiler_emit(self, enc_abc(OP_NEW_PROMISE, dst, exec_reg, 0));
                    compiler_free_regs_to(self, mark);
                    compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                    return;
                }
                if ((atom == self->atom_Map || atom == self->atom_Set) && !self->inherited_object_properties) {
                    uint8_t mop = atom == self->atom_Map ? OP_NEW_MAP : OP_NEW_SET;
                    compiler_next_token(self);
                    compiler_expect(self, TK_LPAREN, STR("expected '(' after new Map/Set"));
                    if (self->cur.kind == TK_RPAREN) {
                        compiler_next_token(self);
                        compiler_emit(self, enc_abc(mop, dst, 0, 0));
                    } else {
                        uint8_t mark = compiler_fs(self)->reg_top;
                        uint8_t ireg = compiler_alloc_reg(self);
                        compiler_compile_assign_into(self, ireg);
                        compiler_expect(self, TK_RPAREN, STR("expected ')' after new Map/Set(init)"));
                        compiler_emit(self, enc_abc(mop, dst, ireg, 1));
                        compiler_free_regs_to(self, mark);
                    }
                    compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                    return;
                }
                // The CLI has no host constructors. Keep eval and
                // shadowed names on the ordinary constructor path.
                uint8_t tkind = 255;
                if (atom == self->atom_Uint8Array) {
                    tkind = TYPED_UINT8;
                } else if (atom == self->atom_Int32Array) {
                    tkind = TYPED_INT32;
                } else if (atom == self->atom_Uint32Array) {
                    tkind = TYPED_UINT32;
                } else if (atom == self->atom_Float32Array) {
                    tkind = TYPED_FLOAT32;
                } else if (atom == self->atom_Float64Array) {
                    tkind = TYPED_FLOAT64;
                }
                if (atom == self->atom_Array || tkind != 255) {
                    // Check if single argument (no comma) so `new Uint8Array(buf, off, len)` uses generic OP_CONSTRUCT!
                    uint32_t sp_t = self->pos;
                    int32_t sl_t = self->line;
                    Token st_t = {.line = 1, .before = 1};
                    token_copy_from(&st_t, &self->cur);
                    bool sce_t = self->prev_can_end_expr;
                    compiler_next_token(self); // eat name and '('
                    compiler_next_token(self);
                    int32_t dp = 0;
                    bool multi = false;
                    bool empty = self->cur.kind == TK_RPAREN;
                    while (self->cur.kind != TK_EOF) {
                        if (self->cur.kind == TK_LPAREN || self->cur.kind == TK_LBRACK ||
                            self->cur.kind == TK_LBRACE) {
                            dp += 1;
                        } else if (self->cur.kind == TK_RPAREN || self->cur.kind == TK_RBRACK ||
                                   self->cur.kind == TK_RBRACE) {
                            if (dp == 0) {
                                break;
                            }
                            dp -= 1;
                        } else if (dp == 0 && (self->cur.kind == TK_COMMA || self->cur.kind == TK_DOTDOTDOT)) {
                            multi = true;
                            break;
                        }
                        compiler_next_token(self);
                    }
                    self->pos = sp_t;
                    self->line = sl_t;
                    token_copy_from(&self->cur, &st_t);
                    self->prev_can_end_expr = sce_t;
                    if (empty && atom == self->atom_Array) {
                        compiler_next_token(self);
                        compiler_next_token(self);
                        compiler_next_token(self);
                        compiler_emit(self, enc_abc(OP_NEW_ARR, dst, 0, 0));
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    }
                    if (!multi && !empty) {
                        compiler_next_token(self);
                        compiler_expect(self, TK_LPAREN, STR("expected '(' after array constructor"));
                        uint8_t mark = compiler_fs(self)->reg_top;
                        uint8_t lreg = compiler_alloc_reg(self);
                        compiler_compile_assign_into(self, lreg);
                        compiler_expect(self, TK_RPAREN, STR("expected ')' after array argument"));
                        if (atom == self->atom_Array) {
                            compiler_emit(self, enc_abc(OP_NEW_ARR_LEN, dst, lreg, 0));
                        } else {
                            compiler_emit(self, enc_abc(OP_NEW_TYPED, dst, tkind, lreg));
                        }
                        compiler_free_regs_to(self, mark);
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    }
                }
            }
        }
        // Generic `new ClassExpr(args...)` (supports `new a.b[c](...args)` and nested `new new Foo()`)
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t call_base = compiler_alloc_reg(self);
        if (self->cur.kind == TK_NEW) {
            compiler_compile_unary_into(self, call_base);
        } else {
            compiler_compile_primary_into(self, call_base);
        }
        while (self->cur.kind == TK_DOT || self->cur.kind == TK_LBRACK || self->cur.kind == TK_BACKTICK) {
            if (self->cur.kind == TK_BACKTICK) {
                compiler_compile_tagged_template(self, call_base, 0xFFFFFFFFu, false);
                if (self->has_error) {
                    return;
                }
                continue;
            }
            if (self->cur.kind == TK_DOT) {
                compiler_next_token(self);
                if (self->cur.kind == TK_PRIV_IDENT) {
                    uint32_t patom = compiler_intern_priv_atom(self, self->cur.start, self->cur.len);
                    compiler_next_token(self);
                    compiler_emit_private(self, OP_PRIV_READ, call_base, call_base, patom);
                } else if (compiler_is_prop_name_tok(self->cur.kind)) {
                    uint32_t patom = compiler_current_atom(self);
                    compiler_next_token(self);
                    if (self->cur.kind == TK_BACKTICK) {
                        compiler_compile_tagged_template(self, call_base, patom, true);
                    } else {
                        compiler_emit_get_prop_atom(self, call_base, call_base, patom);
                    }
                } else {
                    compiler_fail(self, STR("expected property name after '.'"));
                    return;
                }
            } else {
                compiler_next_token(self);
                uint8_t kr = compiler_alloc_reg(self);
                compiler_compile_expr_into(self, kr);
                compiler_expect(self, TK_RBRACK, STR("expected ']'"));
                compiler_emit(self, enc_abc(OP_GET_ELEM, call_base, call_base, kr));
                compiler_free_regs_to(self, call_base + 1);
            }
        }
        if (self->cur.kind == TK_LPAREN) {
            compiler_next_token(self);
            compiler_compile_call_args_or_spread(self, call_base, 0xFF, false, true, dst, false);
        } else {
            compiler_emit(self, enc_abc(OP_CONSTRUCT, call_base, 0, 0));
            compiler_emit(self, enc_abc(OP_MOV, dst, call_base, 0));
        }
        compiler_free_regs_to(self, mark);
        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
        return;
    }
    if (self->cur.kind == TK_MINUS) {
        compiler_next_token(self);
        if (self->cur.kind == TK_INT) {
            int64_t nv = -self->cur.ival;
            compiler_next_token(self);
            if (nv == 0) {
                uint32_t k = compiler_constant(self, val_f64(-0.0));
                compiler_emit_constant(self, OP_LOADK, dst, k);
            } else {
                compiler_emit_load_int(self, dst, nv);
            }
            return;
        }
        if (self->cur.kind == TK_FLOAT) {
            double nf = -self->cur.fval;
            compiler_next_token(self);
            uint32_t k = compiler_constant(self, val_f64(nf));
            compiler_emit_constant(self, OP_LOADK, dst, k);
            return;
        }
        compiler_compile_unary_into(self, dst);
        compiler_emit(self, enc_abc(OP_NEG, dst, dst, 0));
        return;
    }
    if (self->cur.kind == TK_NOT) {
        compiler_next_token(self);
        uint32_t start = compiler_cur_code_len(self);
        compiler_compile_unary_into(self, dst);
        if (compiler_cur_code_len(self) == start + 1 &&
            dec_op(compiler_fs(self)->code_buf[start]) == OP_LOADI) {
            uint8_t p = dec_sbx(compiler_fs(self)->code_buf[start]) == 0 ? 3 : 2;
            compiler_fs(self)->code_buf[start] = enc_abc(OP_LOAD_PRIM, dst, p, 0);
            return;
        }
        compiler_emit(self, enc_abc(OP_NOT, dst, dst, 0));
        return;
    }
    if (self->cur.kind == TK_BIT_NOT) {
        compiler_next_token(self);
        compiler_compile_unary_into(self, dst);
        compiler_emit(self, enc_abc(OP_BIT_NOT, dst, dst, 0));
        return;
    }
    if (self->cur.kind == TK_PLUS) {
        compiler_next_token(self);
        compiler_compile_unary_into(self, dst);
        compiler_emit(self, enc_abc(OP_TO_NUM, dst, dst, 0));
        return;
    }
    if (self->cur.kind == TK_PLUSPLUS || self->cur.kind == TK_MINUSMINUS) {
        int8_t delta = self->cur.kind == TK_PLUSPLUS ? 1 : -1;
        compiler_next_token(self);
        // Fast path for plain identifier `++i`, plus full member support `++state.index`, `++a[i]`, `++this.#n`
        if (self->cur.kind == TK_IDENT || self->cur.kind == TK_LPAREN) {
            uint32_t sp = self->pos;
            int32_t sl = self->line;
            Token st = {.line = 1, .before = 1};
            token_copy_from(&st, &self->cur);
            bool sce = self->prev_can_end_expr;
            uint32_t atom = compiler_reference_name(self);
            if (atom != 0xFFFFFFFFu && self->cur.kind != TK_DOT && self->cur.kind != TK_LBRACK &&
                self->cur.kind != TK_LPAREN) {
                compiler_emit_update_ident(self, atom, dst, delta, true);
                return;
            }
            self->pos = sp;
            self->line = sl;
            token_copy_from(&self->cur, &st);
            self->prev_can_end_expr = sce;
        }
        // Member prefix ++/--: `++obj.prop`, `++this.#x`, `++arr[idx]`
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t obj_r = compiler_alloc_reg(self);
        compiler_compile_primary_into(self, obj_r);
        while (self->cur.kind == TK_DOT || self->cur.kind == TK_LBRACK) {
            if (self->cur.kind == TK_DOT) {
                compiler_next_token(self);
                if (self->cur.kind == TK_PRIV_IDENT) {
                    uint32_t patom = compiler_intern_priv_atom(self, self->cur.start, self->cur.len);
                    compiler_next_token(self);
                    if (self->cur.kind != TK_DOT && self->cur.kind != TK_LBRACK) {
                        compiler_emit_private(self, OP_PRIV_READ, dst, obj_r, patom);
                        compiler_emit(self, enc_abc(OP_ADDI, dst, dst, (uint8_t)delta));
                        compiler_emit_private(self, OP_PRIV_WRITE, obj_r, dst, patom);
                        compiler_free_regs_to(self, mark);
                        return;
                    }
                    compiler_emit_private(self, OP_PRIV_READ, obj_r, obj_r, patom);
                } else if (compiler_is_prop_name_tok(self->cur.kind)) {
                    uint32_t patom = compiler_current_atom(self);
                    compiler_next_token(self);
                    if (self->cur.kind != TK_DOT && self->cur.kind != TK_LBRACK) {
                        compiler_emit_get_prop_atom(self, dst, obj_r, patom);
                        compiler_emit(self, enc_abc(OP_ADDI, dst, dst, (uint8_t)delta));
                        compiler_emit_set_prop_atom(self, obj_r, dst, patom);
                        compiler_free_regs_to(self, mark);
                        return;
                    }
                    compiler_emit_get_prop_atom(self, obj_r, obj_r, patom);
                } else {
                    compiler_fail(self, STR("expected property name after '.'"));
                    return;
                }
            } else {
                compiler_next_token(self);
                uint8_t kr = compiler_alloc_reg(self);
                compiler_compile_expr_into(self, kr);
                compiler_expect(self, TK_RBRACK, STR("expected ']'"));
                if (self->cur.kind != TK_DOT && self->cur.kind != TK_LBRACK) {
                    compiler_emit(self, enc_abc(OP_GET_ELEM, dst, obj_r, kr));
                    compiler_emit(self, enc_abc(OP_ADDI, dst, dst, (uint8_t)delta));
                    compiler_emit(self, enc_abc(OP_SET_ELEM, obj_r, kr, dst));
                    compiler_free_regs_to(self, mark);
                    return;
                }
                compiler_emit(self, enc_abc(OP_GET_ELEM, obj_r, obj_r, kr));
            }
        }
        compiler_free_regs_to(self, mark);
        compiler_fail(self, STR("invalid target for prefix ++/--"));
        return;
    }
    compiler_compile_postfix_into(self, dst);
}

// Keep small scripts allocation-free. Large literals otherwise require
// a linear scan per entry, quadratic in the size of the constant pool.
static uint32_t compiler_constant_slot(Compiler *self, uint32_t *slots, uint32_t cap, JsVal value) {
    uint32_t hash = (uint32_t)(value ^ value >> 32) * 2654435761u;
    uint32_t slot = (hash ^ hash >> 16) & (cap - 1);
    while (slots[slot] != 0 && self->mod->consts[slots[slot] - 1] != value) {
        slot = (slot + 1) & (cap - 1);
    }
    return slot;
}

static uint32_t compiler_constant(Compiler *self, JsVal value) {
    uint32_t n = self->mod->consts_len;
    if (n - self->first_constant < 64) {
        return module_add_const(self->mod, value);
    }
    if (n >= self->const_capacity / 2) {
        if (n >= 0x20000000u) {
            compiler_fail(self, STR("too many constants"));
            return 0;
        }
        uint32_t cap = 256;
        while (cap / 2 <= n) {
            cap *= 2;
        }
        void *mem = calloc((size_t)cap, sizeof(uint32_t));
        if (mem == NULL) {
            compiler_fail(self, STR("out of memory indexing constants"));
            return 0;
        }
        uint32_t *slots = (uint32_t *)mem;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t at = compiler_constant_slot(self, slots, cap, self->mod->consts[i]);
            if (slots[at] == 0) {
                slots[at] = i + 1;
            }
        }
        {
            uint32_t *old = self->const_slots;
            if (old) {
                free(old);
            }
        }
        self->const_slots = slots;
        self->const_capacity = cap;
    }
    uint32_t at = compiler_constant_slot(self, self->const_slots, self->const_capacity, value);
    if (self->const_slots[at] != 0) {
        return self->const_slots[at] - 1;
    }
    self->const_slots[at] = n + 1;
    return module_append_const(self->mod, value);
}

static void compiler_emit_constant(Compiler *self, uint8_t op, uint8_t dst, uint32_t index) {
    if (index >= 65536) {
        compiler_emit(self, enc_abx(OP_CONST_HIGH, 0, (uint16_t)(index >> 16)));
    }
    compiler_emit(self, enc_abx(op, dst, (uint16_t)index));
}

static void compiler_emit_load_int(Compiler *self, uint8_t dst, int64_t v) {
    if (v >= -32768 && v <= 32767) {
        compiler_emit(self, enc_asbx(OP_LOADI, dst, (int32_t)v));
    } else if (v >= -2147483648 && v <= 2147483647) {
        uint32_t k = compiler_constant(self, val_i32((int32_t)v));
        compiler_emit_constant(self, OP_LOADK, dst, k);
    } else {
        uint32_t k = compiler_constant(self, val_f64((double)v));
        compiler_emit_constant(self, OP_LOADK, dst, k);
    }
}

// A call overwrites everything above its base. Reuse only the last
// temporary, never a binding that a getter or argument can change.
static bool compiler_top_temporary(Compiler *self, uint8_t dst) {
    FuncScope *f = compiler_fs(self);
    return dst + 1 == f->reg_top && !f->in_params && dst != f->spill_reg && dst != f->eval_result &&
           (f->local_count == 0 || dst > f->locals[checked_index((f->local_count - 1), 240)].reg);
}

static uint8_t compiler_call_operand(Compiler *self, uint8_t dst) {
    if (compiler_top_temporary(self, dst)) {
        return dst;
    }
    uint8_t saved = compiler_alloc_reg(self);
    compiler_emit(self, enc_abc(OP_MOV, saved, dst, 0));
    return saved;
}

static void compiler_emit_native_call(Compiler *self, uint32_t native_id, uint8_t dst) {
    compiler_expect(self, TK_LPAREN, STR("expected '('"));
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t call_base = compiler_top_temporary(self, dst) ? dst : compiler_alloc_reg(self);
    uint32_t fk = compiler_constant(self, val_native_func(native_id));
    compiler_emit_constant(self, OP_LOADK, call_base, fk);
    compiler_compile_call_args_or_spread(self, call_base, 0xFF, false, false, dst, false);
    compiler_free_regs_to(self, mark);
}

static void compiler_emit_direct_call(Compiler *self, uint32_t pidx, uint8_t dst) {
    // Check for spread args: if present, use generic call with val_func(pidx)
    uint32_t sp = self->pos;
    int32_t sl = self->line;
    Token st = {.line = 1, .before = 1};
    token_copy_from(&st, &self->cur);
    bool sce = self->prev_can_end_expr;
    compiler_next_token(self);
    bool has_sp = false;
    int32_t dp = 0;
    while (self->cur.kind != TK_EOF) {
        if (self->cur.kind == TK_BACKTICK) {
            compiler_skip_template_literal(self);
            compiler_next_token(self);
            continue;
        }
        if (self->cur.kind == TK_LPAREN || self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
            dp += 1;
        } else if (self->cur.kind == TK_RPAREN || self->cur.kind == TK_RBRACK || self->cur.kind == TK_RBRACE) {
            if (dp == 0) {
                break;
            }
            dp -= 1;
        } else if (dp == 0 && self->cur.kind == TK_DOTDOTDOT) {
            has_sp = true;
            break;
        }
        compiler_next_token(self);
    }
    self->pos = sp;
    self->line = sl;
    token_copy_from(&self->cur, &st);
    self->prev_can_end_expr = sce;
    compiler_next_token(self); // eat '('
    uint8_t mark = compiler_fs(self)->reg_top;
    if (has_sp) {
        uint8_t call_base = compiler_alloc_reg(self);
        uint32_t fk = compiler_constant(self, val_func(pidx));
        compiler_emit_constant(self, OP_LOADK, call_base, fk);
        compiler_compile_call_args_or_spread(self, call_base, 0xFF, false, false, dst, false);
        compiler_free_regs_to(self, mark);
        return;
    }
    uint8_t call_base = dst;
    bool temp_base = dst + 1 != compiler_fs(self)->reg_top;
    if (temp_base) {
        call_base = compiler_alloc_reg(self);
    }
    uint8_t argc = 0;
    while (self->cur.kind != TK_RPAREN && self->cur.kind != TK_EOF) {
        uint8_t arg_reg = compiler_alloc_reg(self);
        compiler_compile_assign_into(self, arg_reg);
        argc += 1;
        if (self->cur.kind == TK_COMMA) {
            compiler_next_token(self);
        } else {
            break;
        }
    }
    compiler_expect(self, TK_RPAREN, STR("expected ')' after arguments"));
    compiler_emit(self, enc_abc(OP_CALL_DIRECT, call_base, (uint8_t)pidx, argc));
    if (temp_base && call_base != dst) {
        compiler_emit(self, enc_abc(OP_MOV, dst, call_base, 0));
    }
    compiler_free_regs_to(self, mark);
}

static void compiler_compile_postfix_into(Compiler *self, uint8_t dst) {
    if (self->cur.kind == TK_LPAREN) {
        uint32_t pos = self->pos;
        int32_t line = self->line;
        Token tok = {.line = 1, .before = 1};
        token_copy_from(&tok, &self->cur);
        bool ce = self->prev_can_end_expr;
        uint32_t atom = compiler_reference_name(self);
        if (atom != 0xFFFFFFFFu && (self->cur.kind == TK_PLUSPLUS || self->cur.kind == TK_MINUSMINUS) &&
            self->cur.before == self->cur.line) {
            int8_t delta = self->cur.kind == TK_PLUSPLUS ? 1 : -1;
            compiler_next_token(self);
            compiler_emit_update_ident(self, atom, dst, delta, false);
            return;
        }
        self->pos = pos;
        self->line = line;
        token_copy_from(&self->cur, &tok);
        self->prev_can_end_expr = ce;
    }
    // Handle `super(args...)`, `super.method(args...)`, and `super[expr]`
    if (self->cur.kind == TK_SUPER) {
        compiler_next_token(self);
        uint32_t sup_atom = compiler_fs(self)->super_atom;
        if (sup_atom == 0xFFFFFFFFu) {
            compiler_fail(self, STR("'super' used outside subclass"));
            return;
        }
        if (self->cur.kind == TK_LPAREN) {
            int32_t owner = compiler_arguments_owner(self);
            FuncScope *ctor = self->scopes[checked_index((uint32_t)owner, 64)].ptr;
            if (!ctor->is_derived_ctor) {
                compiler_fail(self, STR("super() outside derived constructor"));
                return;
            }
            compiler_next_token(self);
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t sup_reg = compiler_alloc_reg(self);
            compiler_emit_load_var(self, sup_atom, sup_reg, false);
            uint8_t call_base = compiler_alloc_reg(self);
            if (owner != self->sp && compiler_capture_context(self, self->sp, OP_NEW_TARGET) < 0) {
                compiler_fail(self, STR("cannot capture new.target"));
                return;
            }
            compiler_compile_call_args_or_spread(self, call_base, sup_reg, false, false, dst, true);
            compiler_free_regs_to(self, mark);
            compiler_bind_receiver(self, owner, dst);
            compiler_emit_instance_fields(self, owner, ctor->ctor_init_reg, ctor->this_reg == 255 ? 255 : dst);
            compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
            return;
        }
        if (self->cur.kind == TK_DOT || self->cur.kind == TK_LBRACK) {
            bool computed = self->cur.kind == TK_LBRACK;
            compiler_next_token(self);
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t sup_reg = compiler_alloc_reg(self);
            compiler_emit_load_var(self, sup_atom, sup_reg, false);
            uint8_t key = 255;
            uint8_t ic = 255;
            if (computed) {
                key = compiler_alloc_reg(self);
                compiler_compile_expr_into(self, key);
                compiler_expect(self, TK_RBRACK, STR("expected ']' after super[expr]"));
            } else {
                if (!compiler_is_prop_name_tok(self->cur.kind)) {
                    compiler_fail(self, STR("expected property after super."));
                    return;
                }
                uint32_t atom = compiler_current_atom(self);
                compiler_next_token(self);
                if (!compiler_fs(self)->static_method && !compiler_fs(self)->is_arrow &&
                    compiler_fs(self)->this_reg == 255) {
                    ic = compiler_alloc_ic(self, atom);
                }
                if (ic == 255) {
                    key = compiler_alloc_reg(self);
                    compiler_emit_constant(self, OP_LOADK, key, compiler_constant(self, val_shared_str(atom)));
                }
            }
            bool call = self->cur.kind == TK_LPAREN;
            uint8_t recv = call ? compiler_alloc_reg(self) : dst;
            if (call || ic == 255) {
                compiler_emit_context(self, OP_THIS, recv);
            }
            uint8_t value = call ? compiler_alloc_reg(self) : dst;
            if (ic != 255) {
                compiler_emit(self, enc_abc(OP_SUPER_METHOD, value, sup_reg, ic));
            } else {
                if (value != recv) {
                    compiler_emit(self, enc_abc(OP_MOV, value, recv, 0));
                }
                compiler_emit(self, enc_abc(compiler_fs(self)->static_method ? OP_SUPER_STATIC : OP_SUPER_READ,
                                            value, sup_reg, key));
            }
            if (call) {
                compiler_next_token(self);
                compiler_compile_call_args_or_spread(self, value, recv, true, false, dst, false);
            } else {
                compiler_fs(self)->member_end = compiler_cur_code_len(self);
            }
            compiler_free_regs_to(self, mark);
            compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
            return;
        }
        compiler_fail(self, STR("expected '(', '.', or '[' after super"));
        return;
    }
    if (self->cur.kind == TK_IDENT) {
        uint32_t atom = compiler_current_atom(self);
        uint32_t sp = self->pos;
        int32_t sl = self->line;
        Token st = {.line = 1, .before = 1};
        token_copy_from(&st, &self->cur);
        bool sce = self->prev_can_end_expr;
        compiler_next_token(self);
        if (compiler_in_module_code(self) && compiler_match_atom(self, atom, STR("@json"))) {
            compiler_emit_native_call(self, NATIVE_JSON_PARSE, dst);
            compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
            return;
        }
        if (self->cur.kind == TK_LPAREN) {
            if (compiler_fs(self)->strict && module_atom_len(self->mod, atom) == 4 &&
                memcmp(module_atom_ptr(self->mod, atom), "eval", 4) == 0) {
                compiler_next_token(self);
                uint8_t mark = compiler_fs(self)->reg_top;
                uint8_t recv = compiler_with_reference(self, atom);
                uint8_t call_base = compiler_alloc_reg(self);
                compiler_load_reference(self, atom, call_base, recv, false);
                compiler_emit(self, enc_abc(OP_STRICT_EVAL, call_base, 0, 0));
                compiler_compile_call_args_or_spread(self, call_base, recv, recv != 255, false, dst, false);
                compiler_free_regs_to(self, mark);
                compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                return;
            }
            if (self->with_count != 0) {
                uint8_t mark = compiler_fs(self)->reg_top;
                uint8_t recv = compiler_with_reference(self, atom);
                if (recv != 255) {
                    compiler_next_token(self);
                    uint8_t call_base = compiler_alloc_reg(self);
                    compiler_load_reference(self, atom, call_base, recv, false);
                    compiler_compile_call_args_or_spread(self, call_base, recv, true, false, dst, false);
                    compiler_free_regs_to(self, mark);
                    compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                    return;
                }
            }
            if (atom == self->atom_bin_count) {
                compiler_next_token(self);
                compiler_expect(self, TK_RPAREN, STR("expected ')'"));
                compiler_emit(self, enc_abc(OP_BIN_COUNT, dst, 0, 0));
                return;
            }
            if (atom == self->atom_bin_field) {
                compiler_next_token(self);
                uint8_t mark = compiler_fs(self)->reg_top;
                uint8_t idx_reg = compiler_alloc_reg(self);
                compiler_compile_assign_into(self, idx_reg);
                compiler_expect(self, TK_COMMA, STR("expected ','"));
                uint8_t col = 0;
                if (self->cur.kind == TK_INT) {
                    col = (uint8_t)self->cur.ival;
                    compiler_next_token(self);
                } else {
                    compiler_fail(self, STR("__bin_field col must be integer literal"));
                }
                compiler_expect(self, TK_RPAREN, STR("expected ')'"));
                compiler_emit(self, enc_abc(OP_BIN_FIELD, dst, idx_reg, col));
                compiler_free_regs_to(self, mark);
                return;
            }
            if (atom == self->atom_native_inc) {
                compiler_emit_native_call(self, NATIVE_BRIDGE_INC, dst);
                compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                return;
            }
            FuncScope *cf = compiler_fs(self);
            int32_t pidx = compiler_find_hoisted_fn(self, atom);
            bool persistent = self->is_eval_mode && pidx >= 0;
            if (!persistent && atom == cf->self_atom && compiler_find_local(self, atom) < 0 &&
                cf->proto_idx < 256 && cf->upval_count == 0) {
                compiler_emit_direct_call(self, cf->proto_idx, dst);
                compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                return;
            }
            if (!persistent && pidx >= 0 && pidx < 256 && compiler_find_local(self, atom) < 0 &&
                compiler_resolve_upval(self, self->sp, atom) < 0 &&
                !compiler_find_spill_in(self, self->sp, atom) &&
                compiler_resolve_spill_upval(self, self->sp, atom) < 0) {
                compiler_emit_direct_call(self, (uint32_t)pidx, dst);
                compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                return;
            }
        }
        if (self->with_count == 0 && !self->is_eval_mode && self->cur.kind == TK_DOT &&
            compiler_find_local(self, atom) < 0 && compiler_resolve_upval(self, self->sp, atom) < 0) {
            if (atom == self->atom_Math) {
                compiler_next_token(self);
                if (self->cur.kind == TK_IDENT) {
                    uint32_t m_atom = compiler_current_atom(self);
                    uint32_t spm = self->pos;
                    int32_t slm = self->line;
                    Token stm = {.line = 1, .before = 1};
                    token_copy_from(&stm, &self->cur);
                    bool scem = self->prev_can_end_expr;
                    compiler_next_token(self);
                    bool is_call = self->cur.kind == TK_LPAREN;
                    self->pos = spm;
                    self->line = slm;
                    token_copy_from(&self->cur, &stm);
                    self->prev_can_end_expr = scem;
                    if (is_call && (m_atom == self->atom_sqrt || m_atom == self->atom_round ||
                                    m_atom == self->atom_floor || m_atom == self->atom_abs)) {
                        uint8_t mop = OP_SQRT;
                        if (m_atom == self->atom_round) {
                            mop = OP_ROUND;
                        } else if (m_atom == self->atom_floor) {
                            mop = OP_FLOOR;
                        } else if (m_atom == self->atom_abs) {
                            mop = OP_ABS;
                        }
                        compiler_next_token(self);
                        compiler_expect(self, TK_LPAREN, STR("expected '('"));
                        compiler_compile_assign_into(self, dst);
                        compiler_expect(self, TK_RPAREN, STR("expected ')'"));
                        compiler_emit(self, enc_abc(mop, dst, dst, 0));
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    }
                    if (is_call && (m_atom == self->atom_min || m_atom == self->atom_max)) {
                        compiler_next_token(self);
                        compiler_emit_native_call(
                            self, m_atom == self->atom_min ? NATIVE_MATH_MIN : NATIVE_MATH_MAX, dst);
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    }
                }
            } else if (atom == self->atom_JSON) {
                compiler_next_token(self);
                if (self->cur.kind == TK_IDENT) {
                    uint32_t m_atom = compiler_current_atom(self);
                    uint32_t spm = self->pos;
                    int32_t slm = self->line;
                    Token stm = {.line = 1, .before = 1};
                    token_copy_from(&stm, &self->cur);
                    bool scem = self->prev_can_end_expr;
                    compiler_next_token(self);
                    bool is_call = self->cur.kind == TK_LPAREN;
                    self->pos = spm;
                    self->line = slm;
                    token_copy_from(&self->cur, &stm);
                    self->prev_can_end_expr = scem;
                    if (is_call && (m_atom == self->atom_stringify || m_atom == self->atom_parse)) {
                        compiler_next_token(self);
                        compiler_emit_native_call(
                            self, m_atom == self->atom_stringify ? NATIVE_JSON_STRINGIFY : NATIVE_JSON_PARSE,
                            dst);
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    }
                }
            } else if (atom == self->atom_Object) {
                compiler_next_token(self);
                if (self->cur.kind == TK_IDENT) {
                    uint32_t m_atom = compiler_current_atom(self);
                    uint32_t spm = self->pos;
                    int32_t slm = self->line;
                    Token stm = {.line = 1, .before = 1};
                    token_copy_from(&stm, &self->cur);
                    bool scem = self->prev_can_end_expr;
                    compiler_next_token(self);
                    bool is_call = self->cur.kind == TK_LPAREN;
                    self->pos = spm;
                    self->line = slm;
                    token_copy_from(&self->cur, &stm);
                    self->prev_can_end_expr = scem;
                    if (is_call && (m_atom == self->atom_keys || m_atom == self->atom_freeze)) {
                        compiler_next_token(self);
                        compiler_emit_native_call(
                            self, m_atom == self->atom_keys ? NATIVE_OBJ_KEYS : NATIVE_OBJ_FREEZE, dst);
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    }
                }
            } else if (atom == self->atom_Array) {
                compiler_next_token(self);
                if (self->cur.kind == TK_IDENT) {
                    uint32_t m_atom = compiler_current_atom(self);
                    uint32_t spm = self->pos;
                    int32_t slm = self->line;
                    Token stm = {.line = 1, .before = 1};
                    token_copy_from(&stm, &self->cur);
                    bool scem = self->prev_can_end_expr;
                    compiler_next_token(self);
                    bool is_call = self->cur.kind == TK_LPAREN;
                    self->pos = spm;
                    self->line = slm;
                    token_copy_from(&self->cur, &stm);
                    self->prev_can_end_expr = scem;
                    if (is_call && m_atom == self->atom_isArray) {
                        compiler_next_token(self);
                        compiler_expect(self, TK_LPAREN, STR("expected '('"));
                        compiler_compile_assign_into(self, dst);
                        compiler_expect(self, TK_RPAREN, STR("expected ')'"));
                        compiler_emit(self, enc_abc(OP_IS_ARRAY, dst, dst, 0));
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    }
                }
            } else if (atom == self->atom_Promise) {
                compiler_next_token(self);
                if (self->cur.kind == TK_IDENT) {
                    uint32_t m_atom = compiler_current_atom(self);
                    uint32_t spm = self->pos;
                    int32_t slm = self->line;
                    Token stm = {.line = 1, .before = 1};
                    token_copy_from(&stm, &self->cur);
                    bool scem = self->prev_can_end_expr;
                    compiler_next_token(self);
                    bool is_call = self->cur.kind == TK_LPAREN;
                    self->pos = spm;
                    self->line = slm;
                    token_copy_from(&self->cur, &stm);
                    self->prev_can_end_expr = scem;
                    if (is_call && m_atom == self->atom_resolve) {
                        compiler_next_token(self);
                        compiler_emit_native_call(self, NATIVE_PROMISE_RESOLVE, dst);
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    } else if (is_call && m_atom == self->atom_reject) {
                        compiler_next_token(self);
                        compiler_emit_native_call(self, NATIVE_PROMISE_REJECT, dst);
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    } else if (is_call && m_atom == self->atom_all) {
                        compiler_next_token(self);
                        compiler_emit_native_call(self, NATIVE_PROMISE_ALL, dst);
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    } else if (is_call && m_atom == self->atom_race) {
                        compiler_next_token(self);
                        compiler_emit_native_call(self, NATIVE_PROMISE_RACE, dst);
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    }
                }
            } else if (atom == self->atom_console) {
                compiler_next_token(self);
                if (self->cur.kind == TK_IDENT) {
                    uint32_t m_atom = compiler_current_atom(self);
                    uint32_t spm = self->pos;
                    int32_t slm = self->line;
                    Token stm = {.line = 1, .before = 1};
                    token_copy_from(&stm, &self->cur);
                    bool scem = self->prev_can_end_expr;
                    compiler_next_token(self);
                    bool is_call = self->cur.kind == TK_LPAREN;
                    self->pos = spm;
                    self->line = slm;
                    token_copy_from(&self->cur, &stm);
                    self->prev_can_end_expr = scem;
                    if (is_call && m_atom == self->atom_log) {
                        compiler_next_token(self);
                        compiler_emit_native_call(self, NATIVE_PRINT, dst);
                        compiler_compile_postfix_tail(self, dst, 0xFFFFFFFFu);
                        return;
                    }
                }
            }
        }
        if ((self->cur.kind == TK_PLUSPLUS || self->cur.kind == TK_MINUSMINUS) &&
            self->cur.before == self->cur.line) {
            int8_t delta = self->cur.kind == TK_PLUSPLUS ? 1 : -1;
            compiler_next_token(self);
            compiler_emit_update_ident(self, atom, dst, delta, false);
            return;
        }
        self->pos = sp;
        self->line = sl;
        token_copy_from(&self->cur, &st);
        self->prev_can_end_expr = sce;
    }
    uint32_t start = compiler_cur_code_len(self);
    compiler_compile_primary_into(self, dst);
    compiler_compile_postfix_tail(self, dst, start);
}

static void compiler_compile_postfix_tail(Compiler *self, uint8_t dst, uint32_t start) {
    uint32_t opt_jumps[16] = {0};
    uint32_t opt_cnt = 0;
    while (!self->has_error) {
        bool is_opt = false;
        if (self->cur.kind == TK_QUEST_DOT) {
            is_opt = true;
            compiler_next_token(self);
            uint32_t j_ok = compiler_emit(self, enc_asbx(OP_JMP_NOT_NULLISH, dst, 0));
            compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 0, 0));
            if (opt_cnt < 16) {
                opt_jumps[checked_index(opt_cnt, 16)] = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
                opt_cnt += 1;
            }
            compiler_patch_jmp(self, j_ok, compiler_cur_code_len(self));
        }
        if (self->cur.kind == TK_DOT ||
            (is_opt && self->cur.kind != TK_LBRACK && self->cur.kind != TK_LPAREN)) {
            if (!is_opt) {
                compiler_next_token(self);
            }
            // Private field access: `obj.#priv`
            if (self->cur.kind == TK_PRIV_IDENT) {
                uint32_t patom = compiler_intern_priv_atom(self, self->cur.start, self->cur.len);
                compiler_next_token(self);
                if (self->cur.kind == TK_LPAREN) {
                    compiler_next_token(self);
                    uint8_t mark = compiler_fs(self)->reg_top;
                    uint8_t recv_reg = compiler_call_operand(self, dst);
                    uint8_t call_base = compiler_alloc_reg(self);
                    compiler_emit_private(self, OP_PRIV_READ, call_base, recv_reg, patom);
                    compiler_compile_call_args_or_spread(self, call_base, recv_reg, true, false, dst, false);
                    compiler_free_regs_to(self, mark);
                    continue;
                }
                if ((self->cur.kind == TK_PLUSPLUS || self->cur.kind == TK_MINUSMINUS) &&
                    self->cur.before == self->cur.line) {
                    int8_t delta = self->cur.kind == TK_PLUSPLUS ? 1 : -1;
                    compiler_next_token(self);
                    uint8_t mark = compiler_fs(self)->reg_top;
                    uint8_t cur_v = compiler_alloc_reg(self);
                    uint8_t nxt_v = compiler_alloc_reg(self);
                    compiler_emit_private(self, OP_PRIV_READ, cur_v, dst, patom);
                    compiler_emit(self, enc_abc(OP_ADDI, nxt_v, cur_v, (uint8_t)delta));
                    compiler_emit_private(self, OP_PRIV_WRITE, dst, nxt_v, patom);
                    compiler_emit(self, enc_abc(OP_MOV, dst, cur_v, 0));
                    compiler_free_regs_to(self, mark);
                    return;
                }
                int32_t aop = self->cur.kind;
                if (compiler_is_assign_op(aop) && compiler_fs(self)->delete_target != dst) {
                    compiler_next_token(self);
                    uint8_t mark = compiler_fs(self)->reg_top;
                    if (aop == TK_ASSIGN) {
                        uint8_t vreg = compiler_alloc_reg(self);
                        compiler_compile_assign_into(self, vreg);
                        compiler_emit_private(self, OP_PRIV_WRITE, dst, vreg, patom);
                        compiler_emit(self, enc_abc(OP_MOV, dst, vreg, 0));
                    } else if (aop == TK_AND_EQ || aop == TK_OR_EQ || aop == TK_NULLISH_EQ) {
                        uint8_t cur_v = compiler_alloc_reg(self);
                        compiler_emit_private(self, OP_PRIV_READ, cur_v, dst, patom);
                        uint8_t jop = aop == TK_AND_EQ ? OP_JMP_FALSE
                                                       : (aop == TK_OR_EQ ? OP_JMP_TRUE : OP_JMP_NOT_NULLISH);
                        uint32_t jskip = compiler_emit(self, enc_asbx(jop, cur_v, 0));
                        compiler_compile_assign_into(self, cur_v);
                        compiler_emit_private(self, OP_PRIV_WRITE, dst, cur_v, patom);
                        compiler_patch_jmp(self, jskip, compiler_cur_code_len(self));
                        compiler_emit(self, enc_abc(OP_MOV, dst, cur_v, 0));
                    } else {
                        uint8_t cur_v = compiler_alloc_reg(self);
                        uint8_t rhs_v = compiler_alloc_reg(self);
                        compiler_emit_private(self, OP_PRIV_READ, cur_v, dst, patom);
                        compiler_compile_assign_into(self, rhs_v);
                        compiler_emit(self, enc_abc(compiler_assign_op_to_binop(aop), cur_v, cur_v, rhs_v));
                        compiler_emit_private(self, OP_PRIV_WRITE, dst, cur_v, patom);
                        compiler_emit(self, enc_abc(OP_MOV, dst, cur_v, 0));
                    }
                    compiler_free_regs_to(self, mark);
                    return;
                }
                compiler_emit_private(self, OP_PRIV_READ, dst, dst, patom);
                compiler_fs(self)->member_end = compiler_cur_code_len(self);
                continue;
            }
            if (!compiler_is_prop_name_tok(self->cur.kind)) {
                compiler_fail(self, STR("expected property name after '.'"));
                return;
            }
            uint32_t prop_atom = compiler_current_atom(self);
            compiler_next_token(self);
            if (!compiler_fs(self)->deleting &&
                (prop_atom == self->atom_length || prop_atom == self->atom_byteLength ||
                 prop_atom == self->atom_size) &&
                self->cur.kind != TK_LPAREN && self->cur.kind != TK_BACKTICK &&
                !compiler_is_assign_op(self->cur.kind) && self->cur.kind != TK_PLUSPLUS &&
                self->cur.kind != TK_MINUSMINUS) {
                uint8_t mode = 0;
                if (prop_atom == self->atom_byteLength) {
                    mode = 1;
                } else if (prop_atom == self->atom_size) {
                    mode = 2;
                }
                uint8_t recv =
                    compiler_top_temporary(self, dst) ? compiler_read_operand(self, start, dst) : dst;
                compiler_emit(self, enc_abc(OP_LEN, dst, recv, mode));
                continue;
            }
            // Method call with `this` binding OR fast builtin method!
            if (self->cur.kind == TK_LPAREN) {
                uint8_t bm = compiler_lookup_builtin_method(self, prop_atom);
                // Check if spread is present (if so, bypass BM fast path and use generic OP_CALL_SPREAD)
                bool has_sp = false;
                if (bm != 255) {
                    uint32_t spm = self->pos;
                    int32_t slm = self->line;
                    Token stm = {.line = 1, .before = 1};
                    token_copy_from(&stm, &self->cur);
                    bool scem = self->prev_can_end_expr;
                    compiler_next_token(self);
                    int32_t dp = 0;
                    while (self->cur.kind != TK_EOF) {
                        if (self->cur.kind == TK_BACKTICK) {
                            compiler_skip_template_literal(self);
                            compiler_next_token(self);
                            continue;
                        }
                        if (self->cur.kind == TK_LPAREN || self->cur.kind == TK_LBRACK ||
                            self->cur.kind == TK_LBRACE) {
                            dp += 1;
                        } else if (self->cur.kind == TK_RPAREN || self->cur.kind == TK_RBRACK ||
                                   self->cur.kind == TK_RBRACE) {
                            if (dp == 0) {
                                break;
                            }
                            dp -= 1;
                        } else if (dp == 0 && self->cur.kind == TK_DOTDOTDOT) {
                            has_sp = true;
                            break;
                        }
                        compiler_next_token(self);
                    }
                    self->pos = spm;
                    self->line = slm;
                    token_copy_from(&self->cur, &stm);
                    self->prev_can_end_expr = scem;
                }
                compiler_next_token(self);
                uint8_t mark = compiler_fs(self)->reg_top;
                if (bm != 255 && !has_sp) {
                    uint8_t call_base = compiler_call_operand(self, dst);
                    uint8_t argc = 0;
                    while (self->cur.kind != TK_RPAREN && self->cur.kind != TK_EOF) {
                        uint8_t ar = compiler_alloc_reg(self);
                        compiler_compile_assign_into(self, ar);
                        argc += 1;
                        if (self->cur.kind == TK_COMMA) {
                            compiler_next_token(self);
                        } else {
                            break;
                        }
                    }
                    compiler_expect(self, TK_RPAREN, STR("expected ')' after method args"));
                    compiler_emit(self, enc_abc(OP_CALL_BUILTIN, call_base, bm, argc));
                    if (dst != call_base) {
                        compiler_emit(self, enc_abc(OP_MOV, dst, call_base, 0));
                    }
                } else {
                    uint8_t recv_reg = compiler_call_operand(self, dst);
                    uint8_t call_base = compiler_alloc_reg(self);
                    compiler_emit_get_prop_atom(self, call_base, recv_reg, prop_atom);
                    compiler_compile_call_args_or_spread(self, call_base, recv_reg, true, false, dst, false);
                }
                compiler_free_regs_to(self, mark);
                continue;
            }
            // Postfix property ++/--: `this.count++`
            if ((self->cur.kind == TK_PLUSPLUS || self->cur.kind == TK_MINUSMINUS) &&
                self->cur.before == self->cur.line) {
                int8_t delta = self->cur.kind == TK_PLUSPLUS ? 1 : -1;
                compiler_next_token(self);
                uint8_t mark = compiler_fs(self)->reg_top;
                uint8_t cur_v = compiler_alloc_reg(self);
                uint8_t nxt_v = compiler_alloc_reg(self);
                compiler_emit_get_prop_atom(self, cur_v, dst, prop_atom);
                compiler_emit(self, enc_abc(OP_ADDI, nxt_v, cur_v, (uint8_t)delta));
                compiler_emit_set_prop_atom(self, dst, nxt_v, prop_atom);
                compiler_emit(self, enc_abc(OP_MOV, dst, cur_v, 0));
                compiler_free_regs_to(self, mark);
                return;
            }
            int32_t aop = self->cur.kind;
            if (compiler_is_assign_op(aop) && compiler_fs(self)->delete_target != dst) {
                compiler_next_token(self);
                uint8_t mark = compiler_fs(self)->reg_top;
                if (aop == TK_ASSIGN) {
                    uint8_t vreg = compiler_alloc_reg(self);
                    compiler_compile_assign_into(self, vreg);
                    compiler_emit_set_prop_atom(self, dst, vreg, prop_atom);
                    compiler_emit(self, enc_abc(OP_MOV, dst, vreg, 0));
                } else if (aop == TK_AND_EQ || aop == TK_OR_EQ || aop == TK_NULLISH_EQ) {
                    uint8_t cur_v = compiler_alloc_reg(self);
                    compiler_emit_get_prop_atom(self, cur_v, dst, prop_atom);
                    uint8_t jop =
                        aop == TK_AND_EQ ? OP_JMP_FALSE : (aop == TK_OR_EQ ? OP_JMP_TRUE : OP_JMP_NOT_NULLISH);
                    uint32_t jskip = compiler_emit(self, enc_asbx(jop, cur_v, 0));
                    compiler_compile_assign_into(self, cur_v);
                    compiler_emit_set_prop_atom(self, dst, cur_v, prop_atom);
                    compiler_patch_jmp(self, jskip, compiler_cur_code_len(self));
                    compiler_emit(self, enc_abc(OP_MOV, dst, cur_v, 0));
                } else {
                    uint8_t cur_v = compiler_alloc_reg(self);
                    uint8_t rhs_v = compiler_alloc_reg(self);
                    compiler_emit_get_prop_atom(self, cur_v, dst, prop_atom);
                    compiler_compile_assign_into(self, rhs_v);
                    compiler_emit(self, enc_abc(compiler_assign_op_to_binop(aop), cur_v, cur_v, rhs_v));
                    compiler_emit_set_prop_atom(self, dst, cur_v, prop_atom);
                    compiler_emit(self, enc_abc(OP_MOV, dst, cur_v, 0));
                }
                compiler_free_regs_to(self, mark);
                return;
            }
            if (self->cur.kind == TK_BACKTICK) {
                compiler_compile_tagged_template(self, dst, prop_atom, true);
                continue;
            }
            uint8_t recv = compiler_top_temporary(self, dst) ? compiler_read_operand(self, start, dst) : dst;
            compiler_emit_get_prop_atom(self, dst, recv, prop_atom);
            compiler_fs(self)->member_end = compiler_cur_code_len(self);
            continue;
        }
        if (self->cur.kind == TK_LBRACK) {
            compiler_next_token(self);
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t idx_reg = compiler_alloc_reg(self);
            compiler_compile_expr_into(self, idx_reg);
            compiler_expect(self, TK_RBRACK, STR("expected ']'"));
            // Computed method call `obj[key](args...)` preserves `this = obj`!
            if (self->cur.kind == TK_LPAREN) {
                compiler_next_token(self);
                uint8_t recv_reg = compiler_alloc_reg(self);
                compiler_emit(self, enc_abc(OP_MOV, recv_reg, dst, 0));
                uint8_t call_base = compiler_alloc_reg(self);
                compiler_emit(self, enc_abc(OP_GET_ELEM, call_base, recv_reg, idx_reg));
                compiler_compile_call_args_or_spread(self, call_base, recv_reg, true, false, dst, false);
                compiler_free_regs_to(self, mark);
                continue;
            }
            if ((self->cur.kind == TK_PLUSPLUS || self->cur.kind == TK_MINUSMINUS) &&
                self->cur.before == self->cur.line) {
                int8_t delta = self->cur.kind == TK_PLUSPLUS ? 1 : -1;
                compiler_next_token(self);
                uint8_t cur_v = compiler_alloc_reg(self);
                uint8_t nxt_v = compiler_alloc_reg(self);
                compiler_emit(self, enc_abc(OP_GET_ELEM, cur_v, dst, idx_reg));
                compiler_emit(self, enc_abc(OP_ADDI, nxt_v, cur_v, (uint8_t)delta));
                compiler_emit(self, enc_abc(OP_SET_ELEM, dst, idx_reg, nxt_v));
                compiler_emit(self, enc_abc(OP_MOV, dst, cur_v, 0));
                compiler_free_regs_to(self, mark);
                return;
            }
            int32_t aop = self->cur.kind;
            if (compiler_is_assign_op(aop) && compiler_fs(self)->delete_target != dst) {
                compiler_next_token(self);
                if (aop == TK_ASSIGN) {
                    uint8_t vreg = compiler_alloc_reg(self);
                    compiler_compile_assign_into(self, vreg);
                    compiler_emit(self, enc_abc(OP_SET_ELEM, dst, idx_reg, vreg));
                    compiler_emit(self, enc_abc(OP_MOV, dst, vreg, 0));
                } else if (aop == TK_AND_EQ || aop == TK_OR_EQ || aop == TK_NULLISH_EQ) {
                    uint8_t cur_v = compiler_alloc_reg(self);
                    compiler_emit(self, enc_abc(OP_GET_ELEM, cur_v, dst, idx_reg));
                    uint8_t jop =
                        aop == TK_AND_EQ ? OP_JMP_FALSE : (aop == TK_OR_EQ ? OP_JMP_TRUE : OP_JMP_NOT_NULLISH);
                    uint32_t jskip = compiler_emit(self, enc_asbx(jop, cur_v, 0));
                    compiler_compile_assign_into(self, cur_v);
                    compiler_emit(self, enc_abc(OP_SET_ELEM, dst, idx_reg, cur_v));
                    compiler_patch_jmp(self, jskip, compiler_cur_code_len(self));
                    compiler_emit(self, enc_abc(OP_MOV, dst, cur_v, 0));
                } else {
                    uint8_t cur_v = compiler_alloc_reg(self);
                    uint8_t rhs_v = compiler_alloc_reg(self);
                    compiler_emit(self, enc_abc(OP_GET_ELEM, cur_v, dst, idx_reg));
                    compiler_compile_assign_into(self, rhs_v);
                    compiler_emit(self, enc_abc(compiler_assign_op_to_binop(aop), cur_v, cur_v, rhs_v));
                    compiler_emit(self, enc_abc(OP_SET_ELEM, dst, idx_reg, cur_v));
                    compiler_emit(self, enc_abc(OP_MOV, dst, cur_v, 0));
                }
                compiler_free_regs_to(self, mark);
                return;
            }
            compiler_emit(self, enc_abc(OP_GET_ELEM, dst, dst, idx_reg));
            compiler_fs(self)->member_end = compiler_cur_code_len(self);
            compiler_free_regs_to(self, mark);
            continue;
        }
        if (self->cur.kind == TK_LPAREN) {
            compiler_next_token(self);
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t call_base = compiler_call_operand(self, dst);
            compiler_compile_call_args_or_spread(self, call_base, 0xFF, false, false, dst, false);
            compiler_free_regs_to(self, mark);
            continue;
        }
        if (self->cur.kind == TK_BACKTICK) {
            compiler_compile_tagged_template(self, dst, 0xFFFFFFFFu, false);
            continue;
        }
        break;
    }
    if (opt_cnt != 0) {
        compiler_fs(self)->optional_end = compiler_cur_code_len(self);
    }
    for (uint32_t oi = 0; oi < opt_cnt; oi++) {
        compiler_patch_jmp(self, opt_jumps[checked_index(oi, 16)], compiler_cur_code_len(self));
    }
}

static void compiler_compile_tagged_template(Compiler *self, uint8_t dst, uint32_t method_atom,
                                             bool is_method) {
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t recv_reg = 0;
    if (is_method) {
        recv_reg = compiler_alloc_reg(self);
        compiler_emit(self, enc_abc(OP_MOV, recv_reg, dst, 0));
    }
    uint8_t call_base = compiler_alloc_reg(self);
    if (is_method) {
        compiler_emit_get_prop_atom(self, call_base, recv_reg, method_atom);
    } else {
        compiler_emit(self, enc_abc(OP_MOV, call_base, dst, 0));
    }
    uint8_t strs_reg = compiler_alloc_reg(self);
    uint32_t prefix = compiler_emit(self, enc_abc(OP_NOP, 0, 0, 0));
    uint32_t site = compiler_emit(self, enc_abx(OP_TEMPLATE, strs_reg, 0));
    // Reserve contiguous argument registers, even for nested tags.
    // Delay appending the strings until all substitutions are compiled.
    uint64_t parts[496] = {0};
    uint32_t n = 0;
    bool closed = false;
    while (self->pos < self->src_len && !self->has_error) {
        uint32_t chunk_start = self->pos;
        while (self->pos < self->src_len) {
            uint8_t ch = self->src[self->pos];
            if (ch == (uint8_t)'`') {
                break;
            }
            if (ch == (uint8_t)'$' && self->pos + 1 < self->src_len &&
                self->src[self->pos + 1] == (uint8_t)'{') {
                break;
            }
            if (ch == (uint8_t)'\\' && self->pos + 1 < self->src_len) {
                self->pos += 2;
            } else {
                if (ch == (uint8_t)'\n') {
                    self->line += 1;
                }
                self->pos += 1;
            }
        }
        uint32_t chunk_len = self->pos - chunk_start;
        uint32_t cooked_atom = compiler_intern_escaped_str(self, chunk_start, chunk_len, true, true, false);
        uint32_t raw_atom = compiler_intern_escaped_str(self, chunk_start, chunk_len, true, true, true);
        if (n >= 248) {
            compiler_fail(self, STR("too many template substitutions"));
            return;
        }
        parts[checked_index((2 * n), 496)] =
            cooked_atom == 0xFFFFFFFFu ? JS_UNDEFINED : val_shared_str(cooked_atom);
        parts[checked_index((2 * n + 1), 496)] = val_shared_str(raw_atom);
        n += 1;
        if (self->pos >= self->src_len) {
            compiler_fail(self, STR("unterminated tagged template"));
            break;
        }
        if (self->src[self->pos] == (uint8_t)'`') {
            self->pos += 1;
            closed = true;
            break;
        }
        self->prev_can_end_expr = false;
        self->pos += 2; // eat '${'
        compiler_next_token(self);
        uint8_t er = compiler_alloc_reg(self);
        compiler_compile_expr_into(self, er);
        compiler_free_regs_to(self, er + 1);
        if (self->cur.kind != TK_RBRACE) {
            compiler_fail(self, STR("expected '}' in tagged template"));
            break;
        }
    }
    if (!closed) {
        compiler_fail(self, STR("unterminated tagged template"));
        return;
    }
    uint32_t k = module_append_const(self->mod, val_u32(n));
    for (uint32_t i = 0; i < 2 * n; i++) {
        module_append_const(self->mod, parts[checked_index(i, 496)]);
    }
    if (k >= 65536) {
        compiler_fs(self)->code_buf[prefix] = enc_abx(OP_CONST_HIGH, 0, (uint16_t)(k >> 16));
    }
    compiler_fs(self)->code_buf[site] = enc_abx(OP_TEMPLATE, strs_reg, (uint16_t)k);
    if (is_method) {
        compiler_emit(self, enc_abc(OP_CALL_METHOD, call_base, recv_reg, (uint8_t)n));
    } else {
        compiler_emit(self, enc_abc(OP_CALL, call_base, (uint8_t)n, 0));
    }
    compiler_emit(self, enc_abc(OP_MOV, dst, call_base, 0));
    compiler_free_regs_to(self, mark);
    self->prev_can_end_expr = true;
    compiler_next_token(self);
}

static void compiler_compile_template_into(Compiler *self, uint8_t dst) {
    // Entry: `self.cur.kind == TK_BACKTICK` and `self.pos` points right after opening '`'
    bool has_part = false;
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t tmp = compiler_alloc_reg(self);
    while (self->pos < self->src_len && !self->has_error) {
        uint32_t chunk_start = self->pos;
        while (self->pos < self->src_len) {
            uint8_t ch = self->src[self->pos];
            if (ch == (uint8_t)'`') {
                break;
            }
            if (ch == (uint8_t)'$' && self->pos + 1 < self->src_len &&
                self->src[self->pos + 1] == (uint8_t)'{') {
                break;
            }
            if (ch == (uint8_t)'\\' && self->pos + 1 < self->src_len) {
                self->pos += 2;
            } else {
                if (ch == (uint8_t)'\n') {
                    self->line += 1;
                }
                self->pos += 1;
            }
        }
        uint32_t chunk_len = self->pos - chunk_start;
        if (chunk_len > 0) {
            uint32_t atom = compiler_intern_escaped_str(self, chunk_start, chunk_len, true, false, false);
            uint32_t k = compiler_constant(self, val_shared_str(atom));
            if (!has_part) {
                compiler_emit_constant(self, OP_LOADK, dst, k);
                has_part = true;
            } else {
                compiler_emit_constant(self, OP_LOADK, tmp, k);
                compiler_emit(self, enc_abc(OP_ADD, dst, dst, tmp));
            }
        }
        if (self->pos < self->src_len && self->src[self->pos] == (uint8_t)'`') {
            self->pos += 1;
            break;
        }
        if (self->pos + 1 < self->src_len && self->src[self->pos] == (uint8_t)'$' &&
            self->src[self->pos + 1] == (uint8_t)'{') {
            self->pos += 2;
            self->prev_can_end_expr = false;
            compiler_next_token(self);
            if (!has_part) {
                compiler_compile_expr_into(self, dst);
                compiler_emit(self, enc_abc(OP_TO_STR, dst, dst, 0));
                has_part = true;
            } else {
                compiler_compile_expr_into(self, tmp);
                compiler_emit(self, enc_abc(OP_TO_STR, tmp, tmp, 0));
                compiler_emit(self, enc_abc(OP_ADD, dst, dst, tmp));
            }
            if (self->cur.kind != TK_RBRACE) {
                compiler_fail(self, STR("expected '}' in template literal"));
                break;
            }
            continue;
        }
        compiler_fail(self, STR("unterminated template literal"));
        break;
    }
    if (!has_part) {
        uint32_t empty_a = module_intern_cstr(self->mod, STR(""));
        uint32_t k = compiler_constant(self, val_shared_str(empty_a));
        compiler_emit_constant(self, OP_LOADK, dst, k);
    }
    compiler_free_regs_to(self, mark);
    self->prev_can_end_expr = true;
    compiler_next_token(self);
}

static void compiler_emit_load_var(Compiler *self, uint32_t atom, uint8_t dst, bool safe) {
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t base = compiler_with_reference(self, atom);
    compiler_load_reference(self, atom, dst, base, safe);
    compiler_free_regs_to(self, mark);
}

static void compiler_emit_load_binding(Compiler *self, uint32_t atom, uint8_t dst) {
    compiler_emit_load_raw(self, atom, dst);
    uint32_t slot = 0;
    if ((compiler_binding_flags(self, atom, &slot) & BIND_PENDING) != 0) {
        compiler_emit(self, enc_abc(OP_CHECK_BINDING, dst, 0, 0));
    }
    if (slot == 0) {
        return;
    }
    // Import locals capture the namespace table. Resolve the actual value
    // at every read, including a read in a nested function or shorthand.
    ModuleScope *info = &self->modules[slot - 1];
    for (uint32_t i = 0; i < info->count; i++) {
        ModuleBinding *link = &info->bindings[i];
        if (!link->imported || link->name != atom) {
            continue;
        }
        uint8_t index = compiler_alloc_reg(self);
        compiler_emit_load_int(self, index, (int64_t)link->dep);
        compiler_emit(self, enc_abc(OP_GET_ELEM, dst, dst, index));
        compiler_free_regs_to(self, index);
        if (link->source != 0xFFFFFFFFu) {
            compiler_emit_get_prop_atom(self, dst, dst, link->source);
        }
        return;
    }
}

static void compiler_emit_load_raw(Compiler *self, uint32_t atom, uint8_t dst) {
    if (atom == self->atom_arguments) {
        int32_t owner = compiler_arguments_owner(self);
        if (self->scopes[checked_index((uint32_t)owner, 64)].ptr->class_initializer) {
            compiler_fail(self, STR("arguments in class initializer"));
            return;
        }
        if (self->scopes[checked_index((uint32_t)owner, 64)].ptr->module_slot != 0) {
            compiler_emit(self, enc_abx(OP_GET_GLOBAL, dst, module_intern_global(self->mod, atom)));
            return;
        }
        bool explicit = false;
        for (int32_t scope = self->sp; scope >= owner; scope--) {
            if (compiler_find_local_in(self, scope, atom) >= 0 || compiler_find_spill_in(self, scope, atom)) {
                explicit = true;
                break;
            }
        }
        if (!explicit &&
            (self->scopes[checked_index((uint32_t)owner, 64)].ptr->proto_idx != self->mod->entry_proto ||
             (self->is_eval_mode && module_find_global(self->mod, atom) < 0))) {
            self->scopes[checked_index((uint32_t)owner, 64)].ptr->has_args = true;
            compiler_emit_context(self, OP_ARGUMENTS, dst);
            return;
        }
    }
    if (!self->is_eval_mode && compiler_binding_flags(self, atom, NULL) == 0 &&
        compiler_find_hoisted_fn(self, atom) < 0) {
        if (atom == ATOM_ERROR) {
            uint32_t k = compiler_constant(self, val_class(CLASS_ID_ERROR));
            compiler_emit_constant(self, OP_LOADK, dst, k);
            return;
        }
        if (atom == ATOM_TYPEERROR) {
            uint32_t k = compiler_constant(self, val_class(CLASS_ID_TYPEERROR));
            compiler_emit_constant(self, OP_LOADK, dst, k);
            return;
        }
        if (atom == ATOM_RANGEERROR) {
            uint32_t k = compiler_constant(self, val_class(CLASS_ID_RANGEERROR));
            compiler_emit_constant(self, OP_LOADK, dst, k);
            return;
        }
        if (atom == self->atom_print) {
            uint32_t k = compiler_constant(self, val_native_func(NATIVE_PRINT));
            compiler_emit_constant(self, OP_LOADK, dst, k);
            return;
        }
        if (atom == self->atom_native_inc) {
            uint32_t k = compiler_constant(self, val_native_func(NATIVE_BRIDGE_INC));
            compiler_emit_constant(self, OP_LOADK, dst, k);
            return;
        }
        if (atom == self->atom_queueMicrotask) {
            uint32_t k = compiler_constant(self, val_native_func(NATIVE_QUEUE_MICROTASK));
            compiler_emit_constant(self, OP_LOADK, dst, k);
            return;
        }
    }
    int32_t lidx = compiler_find_local(self, atom);
    if (lidx >= 0) {
        uint8_t lreg = compiler_fs(self)->locals[checked_index((uint32_t)lidx, 240)].reg;
        if (dst != lreg) {
            compiler_emit(self, enc_abc(OP_MOV, dst, lreg, 0));
        }
        return;
    }
    if (compiler_find_spill_in(self, self->sp, atom)) {
        compiler_emit_get_prop_atom(self, dst, compiler_fs(self)->spill_reg, atom);
        return;
    }
    int32_t uidx = compiler_resolve_upval(self, self->sp, atom);
    if (uidx >= 0) {
        compiler_emit(self, enc_abc(OP_GET_UPVAL, dst, (uint8_t)uidx, 0));
        return;
    }
    int32_t suv = compiler_resolve_spill_upval(self, self->sp, atom);
    if (suv >= 0) {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t sr = compiler_alloc_reg(self);
        compiler_emit(self, enc_abc(OP_GET_UPVAL, sr, (uint8_t)suv, 0));
        compiler_emit_get_prop_atom(self, dst, sr, atom);
        compiler_free_regs_to(self, mark);
        return;
    }
    int32_t pidx = compiler_find_hoisted_fn(self, atom);
    if (!self->is_eval_mode && pidx >= 0) {
        uint32_t k = compiler_constant(self, val_func((uint32_t)pidx));
        compiler_emit_constant(self, OP_LOADK, dst, k);
        return;
    }
    uint16_t gidx = module_intern_global(self->mod, atom);
    compiler_emit(self, enc_abx(OP_GET_GLOBAL, dst, gidx));
}

// ImportCall accepts one specifier and one optional options value.
// Unlike an ordinary call, it cannot consume a spread argument.
static void compiler_compile_import_call(Compiler *self, uint8_t dst) {
    compiler_next_token(self);
    uint8_t phase = 0;
    if (self->cur.kind == TK_DOT) {
        compiler_next_token(self);
        if (compiler_is_cur_kw(self, STR("source"))) {
            phase = 1;
        } else if (compiler_is_cur_kw(self, STR("defer"))) {
            phase = 2;
        } else {
            compiler_fail(self, STR("invalid import expression outside module"));
            return;
        }
        compiler_next_token(self);
    }
    if (self->cur.kind != TK_LPAREN) {
        compiler_fail(self, STR("expected '(' after import"));
        return;
    }
    compiler_next_token(self);
    if (self->cur.kind == TK_RPAREN || self->cur.kind == TK_DOTDOTDOT) {
        compiler_fail(self, STR("expected a module specifier expression"));
        return;
    }
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t base = compiler_alloc_reg(self);
    uint32_t dynamic = module_intern_cstr(self->mod, STR("@dynamic"));
    bool linked =
        self->module_count != 0 || (self->is_eval_mode && module_find_global(self->mod, dynamic) >= 0);
    if (linked) {
        compiler_emit_load_binding(self, dynamic, base);
    } else {
        // A script evaluated through the embedding API has no file base.
        uint32_t atom = module_intern_cstr(self->mod, STR("__dynamic_import"));
        compiler_emit(self, enc_abx(OP_GET_GLOBAL_SAFE, base, module_intern_global(self->mod, atom)));
    }
    uint8_t arg = compiler_alloc_reg(self);
    compiler_compile_assign_into(self, arg);
    uint8_t argc = 1;
    if (self->cur.kind == TK_COMMA) {
        compiler_next_token(self);
        if (self->cur.kind != TK_RPAREN) {
            if (self->cur.kind == TK_DOTDOTDOT) {
                compiler_fail(self, STR("invalid import options"));
                return;
            }
            arg = compiler_alloc_reg(self);
            compiler_compile_assign_into(self, arg);
            argc = 2;
            if (self->cur.kind == TK_COMMA) {
                compiler_next_token(self);
            }
        }
    }
    compiler_expect(self, TK_RPAREN, STR("expected ')' after import arguments"));
    if (self->has_error) {
        return;
    }
    if (linked || phase != 0) {
        if (argc == 1) {
            arg = compiler_alloc_reg(self);
            compiler_emit(self, enc_abc(OP_LOAD_PRIM, arg, 0, 0));
        }
        arg = compiler_alloc_reg(self);
        compiler_emit_load_int(self, arg, (int64_t)phase);
        argc = 3;
        if (linked) {
            uint32_t mid = 0;
            for (int32_t i = self->sp; i >= 0; i--) {
                uint32_t slot = self->scopes[checked_index((uint32_t)i, 64)].ptr->module_slot;
                if (slot != 0) {
                    mid = slot - 1;
                    break;
                }
            }
            arg = compiler_alloc_reg(self);
            compiler_emit_load_int(self, arg, (int64_t)mid);
            argc = 4;
        }
    }
    compiler_emit(self, enc_abc(OP_CALL, base, argc, 0));
    if (dst != base) {
        compiler_emit(self, enc_abc(OP_MOV, dst, base, 0));
    }
    compiler_free_regs_to(self, mark);
}

// The prototype setter in an object initializer ignores primitives.
// Call the intrinsic directly even if the user replaced Object or its
// prototype accessor. This uses the existing bytecode instruction set.
static void compiler_literal_prototype(Compiler *self, uint8_t obj, uint8_t value) {
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t base = compiler_alloc_reg(self);
    uint8_t first = compiler_alloc_reg(self);
    uint8_t second = compiler_alloc_reg(self);
    compiler_emit(self, enc_abc(OP_TYPEOF, base, value, 0));
    compiler_emit_constant(
        self, OP_LOADK, first,
        compiler_constant(self, val_shared_str(module_intern_cstr(self->mod, STR("object")))));
    compiler_emit(self, enc_abc(OP_EQ, second, base, first));
    uint32_t apply = compiler_emit(self, enc_asbx(OP_JMP_TRUE, second, 0));
    compiler_emit_constant(
        self, OP_LOADK, first,
        compiler_constant(self, val_shared_str(module_intern_cstr(self->mod, STR("function")))));
    compiler_emit(self, enc_abc(OP_EQ, second, base, first));
    uint32_t skip = compiler_emit(self, enc_asbx(OP_JMP_FALSE, second, 0));
    compiler_patch_jmp(self, apply, compiler_cur_code_len(self));
    compiler_emit_constant(self, OP_LOADK, base, compiler_constant(self, val_native_func(NATIVE_SET_PROTO)));
    compiler_emit(self, enc_abc(OP_MOV, first, obj, 0));
    compiler_emit(self, enc_abc(OP_MOV, second, value, 0));
    compiler_emit(self, enc_abc(OP_CALL, base, 2, 0));
    compiler_patch_jmp(self, skip, compiler_cur_code_len(self));
    compiler_free_regs_to(self, mark);
}

static void compiler_literal_data(Compiler *self, uint8_t obj, uint8_t value, uint32_t atom,
                                  bool explicit_proto) {
    if (!self->inherited_object_properties && !explicit_proto &&
        !compiler_match_atom(self, atom, STR("__proto__"))) {
        compiler_emit_set_prop_atom(self, obj, value, atom);
        return;
    }
    uint8_t key = compiler_alloc_reg(self);
    compiler_emit_constant(self, OP_LOADK, key, compiler_constant(self, val_shared_str(atom)));
    compiler_emit(self, enc_abc(OP_DEF_FIELD, obj, value, key));
}

static void compiler_compile_primary_into(Compiler *self, uint8_t dst) {
    {
        if (self->cur.kind == TK_REGEX || self->cur.kind == TK_SLASH || self->cur.kind == TK_SLASH_EQ) {
            // Regex literal `/pattern/flags` in primary expression position!
            uint32_t ps = 0;
            uint32_t pl = 0;
            uint32_t fs = 0;
            uint32_t fl = 0;
            if (!compiler_scan_regex_at(self, self->cur.start, &ps, &pl, &fs, &fl)) {
                compiler_fail(self, STR("unterminated regexp literal"));
                return;
            }
            // libregexp requires a NUL after the pattern, even when
            // given its length. The atom already owns that terminator.
            uint32_t pat_atom = module_intern_atom(self->mod, &self->src[ps], pl);
            int32_t flags = xjs_rx_flags(&self->src[fs], fl);
            void *driver = self->regexp_driver;
            if (driver == NULL) {
                driver = xjs_rx_default();
            }
            if (xjs_rx_validate(driver, module_atom_ptr(self->mod, pat_atom), pl, flags) == 0) {
                compiler_fail(self, STR("invalid regular expression"));
                return;
            }
            uint32_t flg_atom = module_intern_atom(self->mod, &self->src[fs], fl);
            self->prev_can_end_expr = true;
            compiler_next_token(self);
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t pr = compiler_alloc_reg(self);
            uint8_t fr = compiler_alloc_reg(self);
            uint32_t pk = compiler_constant(self, val_shared_str(pat_atom));
            uint32_t fk = compiler_constant(self, val_shared_str(flg_atom));
            compiler_emit_constant(self, OP_LOADK, pr, pk);
            compiler_emit_constant(self, OP_LOADK, fr, fk);
            compiler_emit(self, enc_abc(OP_NEW_REGEX, dst, pr, fr));
            compiler_free_regs_to(self, mark);
        } else if (self->cur.kind == TK_INT) {
            int64_t iv = self->cur.ival;
            compiler_next_token(self);
            compiler_emit_load_int(self, dst, iv);
        } else if (self->cur.kind == TK_BIGINT) {
            uint32_t atom = module_intern_atom(self->mod, &self->src[self->cur.start], self->cur.len - 1);
            compiler_next_token(self);
            uint32_t k = compiler_constant(self, val_shared_str(atom));
            compiler_emit_constant(self, OP_LOAD_BIGINT, dst, k);
        } else if (self->cur.kind == TK_FLOAT) {
            double fv = self->cur.fval;
            compiler_next_token(self);
            uint32_t k = compiler_constant(self, val_f64(fv));
            compiler_emit_constant(self, OP_LOADK, dst, k);
        } else if (self->cur.kind == TK_STR) {
            uint32_t atom =
                compiler_intern_escaped_str(self, self->cur.start, self->cur.len, false, false, false);
            compiler_next_token(self);
            uint32_t k = compiler_constant(self, val_shared_str(atom));
            compiler_emit_constant(self, OP_LOADK, dst, k);
        } else if (self->cur.kind == TK_BACKTICK) {
            compiler_compile_template_into(self, dst);
        } else if (self->cur.kind == TK_TRUE) {
            compiler_next_token(self);
            compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 3, 0));
        } else if (self->cur.kind == TK_FALSE) {
            compiler_next_token(self);
            compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 2, 0));
        } else if (self->cur.kind == TK_NULL) {
            compiler_next_token(self);
            compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 1, 0));
        } else if (self->cur.kind == TK_UNDEFINED) {
            compiler_next_token(self);
            compiler_emit(self, enc_abc(OP_LOAD_PRIM, dst, 0, 0));
        } else if (self->cur.kind == TK_THIS) {
            compiler_next_token(self);
            compiler_emit_context(self, OP_THIS, dst);
        } else if (self->cur.kind == TK_CLASS) {
            compiler_compile_class_common(self, true, dst);
        } else if (self->cur.kind == TK_IMPORT) {
            compiler_compile_import_call(self, dst);
        } else if (self->cur.kind == TK_IDENT) {
            if (compiler_is_cur_async(self)) {
                uint32_t sp2 = self->pos;
                int32_t sl2 = self->line;
                Token st2 = {.line = 1, .before = 1};
                token_copy_from(&st2, &self->cur);
                bool sce2 = self->prev_can_end_expr;
                compiler_next_token(self);
                if (self->cur.kind == TK_FUNC) {
                    compiler_next_token(self);
                    bool is_gen = false;
                    if (self->cur.kind == TK_STAR) {
                        is_gen = true;
                        compiler_next_token(self);
                    }
                    uint32_t fname = module_intern_cstr(self->mod, STR(""));
                    if (compiler_is_cur_kw(self, STR("await"))) {
                        compiler_fail(self, STR("invalid async function name"));
                        return;
                    }
                    if (self->cur.kind == TK_IDENT) {
                        fname = compiler_current_atom(self);
                        compiler_next_token(self);
                    }
                    compiler_expect(self, TK_LPAREN, STR("expected '(' in async function expression"));
                    ParamSpec params[64] = {0};
                    uint8_t total = 0;
                    uint8_t arity = 0;
                    bool has_rest = false;
                    compiler_parse_param_list(self, params, &total, &arity, &has_rest);
                    compiler_expect(self, TK_RPAREN, STR("expected ')' after params"));
                    compiler_compile_fn_body_ext(self, fname, 0xFFFFFFFFu, params, total, arity, has_rest,
                                                 false, true, is_gen, false, dst, 0xFFFFFFFFu, false, true,
                                                 false, false, st2.start);
                    return;
                }
                self->pos = sp2;
                self->line = sl2;
                token_copy_from(&self->cur, &st2);
                self->prev_can_end_expr = sce2;
            }
            uint32_t atom = compiler_current_atom(self);
            bool contextual = compiler_is_cur_kw(self, STR("yield"));
            int32_t prev_line = self->cur.line;
            compiler_next_token(self);
            if (contextual && self->cur.line == prev_line &&
                (self->cur.kind == TK_IDENT || self->cur.kind == TK_INT || self->cur.kind == TK_FLOAT ||
                 self->cur.kind == TK_STR || self->cur.kind == TK_BIGINT || self->cur.kind == TK_TRUE ||
                 self->cur.kind == TK_FALSE || self->cur.kind == TK_NULL || self->cur.kind == TK_THIS)) {
                compiler_fail(self, STR("yield outside generator body"));
                return;
            }
            compiler_emit_load_var(self, atom, dst, false);
        } else if (self->cur.kind == TK_FUNC) {
            uint32_t fn_start = self->cur.start;
            compiler_next_token(self);
            bool is_gen = false;
            if (self->cur.kind == TK_STAR) {
                is_gen = true;
                compiler_next_token(self);
            }
            uint32_t fname = module_intern_cstr(self->mod, STR(""));
            if (self->cur.kind == TK_IDENT) {
                fname = compiler_current_atom(self);
                compiler_next_token(self);
            }
            compiler_expect(self, TK_LPAREN, STR("expected '(' in function expression"));
            ParamSpec params[64] = {0};
            uint8_t total = 0;
            uint8_t arity = 0;
            bool has_rest = false;
            compiler_parse_param_list(self, params, &total, &arity, &has_rest);
            compiler_expect(self, TK_RPAREN, STR("expected ')' after params"));
            compiler_compile_fn_body_ext(self, fname, 0xFFFFFFFFu, params, total, arity, has_rest, false, false,
                                         is_gen, false, dst, 0xFFFFFFFFu, false, true, false, false, fn_start);
        } else if (self->cur.kind == TK_LPAREN) {
            compiler_next_token(self);
            uint8_t prior = compiler_fs(self)->delete_target;
            compiler_fs(self)->delete_target = 255;
            compiler_compile_expr_into(self, dst);
            compiler_fs(self)->delete_target = prior;
            compiler_expect(self, TK_RPAREN, STR("expected ')'"));
        } else if (self->cur.kind == TK_LBRACE) {
            uint32_t slot = compiler_fs(self)->module_slot;
            bool ns = slot != 0 && self->modules[slot - 1].namespace_pos == self->cur.start;
            bool proto_seen = false;
            bool obj_spread = false;
            uint32_t obj_fields = 0;
            compiler_next_token(self);
            uint32_t obj_alloc = compiler_emit(self, enc_abc(OP_NEW_OBJ, dst, ns ? 1 : 0, 0));
            uint8_t mark = compiler_fs(self)->reg_top;
            while (self->cur.kind != TK_RBRACE && self->cur.kind != TK_EOF && !self->has_error) {
                if (self->cur.kind == TK_DOTDOTDOT) {
                    obj_spread = true;
                    compiler_next_token(self);
                    uint8_t sreg = compiler_alloc_reg(self);
                    compiler_compile_assign_into(self, sreg);
                    compiler_emit(self, enc_abc(OP_OBJ_SPREAD, dst, sreg, 0));
                    compiler_free_regs_to(self, mark);
                    if (self->cur.kind == TK_COMMA) {
                        compiler_next_token(self);
                    } else {
                        break;
                    }
                    continue;
                }
                uint32_t method_start = self->cur.start;
                bool m_async = false;
                bool m_gen = false;
                uint8_t acc_kind = 0; // 0=prop/method, 1=get, 2=set
                if (compiler_is_cur_async(self)) {
                    uint32_t sp2 = self->pos;
                    int32_t sl2 = self->line;
                    Token st2 = {.line = 1, .before = 1};
                    token_copy_from(&st2, &self->cur);
                    bool sce2 = self->prev_can_end_expr;
                    compiler_next_token(self);
                    if (self->cur.kind != TK_COLON && self->cur.kind != TK_COMMA &&
                        self->cur.kind != TK_RBRACE && self->cur.kind != TK_LPAREN) {
                        m_async = true;
                    } else {
                        self->pos = sp2;
                        self->line = sl2;
                        token_copy_from(&self->cur, &st2);
                        self->prev_can_end_expr = sce2;
                    }
                }
                if (self->cur.kind == TK_STAR) {
                    m_gen = true;
                    compiler_next_token(self);
                }
                if (!m_async && !m_gen &&
                    (compiler_is_cur_kw(self, STR("get")) || compiler_is_cur_kw(self, STR("set")))) {
                    bool is_g = compiler_is_cur_kw(self, STR("get"));
                    uint32_t sp2 = self->pos;
                    int32_t sl2 = self->line;
                    Token st2 = {.line = 1, .before = 1};
                    token_copy_from(&st2, &self->cur);
                    bool sce2 = self->prev_can_end_expr;
                    compiler_next_token(self);
                    if (self->cur.kind != TK_COLON && self->cur.kind != TK_COMMA &&
                        self->cur.kind != TK_RBRACE && self->cur.kind != TK_LPAREN) {
                        acc_kind = is_g ? 1 : 2;
                    } else {
                        self->pos = sp2;
                        self->line = sl2;
                        token_copy_from(&self->cur, &st2);
                        self->prev_can_end_expr = sce2;
                    }
                }
                bool is_comp = false;
                uint8_t kreg = 0;
                bool is_ident_key = false;
                uint32_t katom = 0;
                if (self->cur.kind == TK_LBRACK) {
                    is_comp = true;
                    compiler_next_token(self);
                    kreg = compiler_alloc_reg(self);
                    compiler_compile_expr_into(self, kreg);
                    compiler_expect(self, TK_RBRACK, STR("expected ']' in computed property key"));
                    compiler_emit(self, enc_abc(OP_TO_KEY, kreg, kreg, 0));
                } else if (self->cur.kind == TK_STR) {
                    katom =
                        compiler_intern_escaped_str(self, self->cur.start, self->cur.len, false, false, false);
                    compiler_next_token(self);
                } else if (self->cur.kind == TK_INT || self->cur.kind == TK_FLOAT ||
                           self->cur.kind == TK_BIGINT) {
                    katom = compiler_numeric_property_name(self);
                    compiler_next_token(self);
                } else if (compiler_is_prop_name_tok(self->cur.kind)) {
                    katom = compiler_current_atom(self);
                    is_ident_key = compiler_binding_identifier(self, true) &&
                                   !compiler_escaped_keyword(self, katom, false);
                    compiler_next_token(self);
                } else {
                    compiler_fail(self, STR("expected property key in object literal"));
                    return;
                }
                uint8_t vreg = compiler_alloc_reg(self);
                if (self->cur.kind == TK_LPAREN) {
                    // Method shorthand / getter / setter in object literal!
                    compiler_next_token(self);
                    ParamSpec params[64] = {0};
                    uint8_t total = 0;
                    uint8_t arity = 0;
                    bool has_rest = false;
                    compiler_parse_param_list(self, params, &total, &arity, &has_rest);
                    compiler_expect(self, TK_RPAREN, STR("expected ')' after method params"));
                    uint32_t mname = is_comp ? module_intern_cstr(self->mod, STR("<method>")) : katom;
                    if (!is_comp && acc_kind != 0) {
                        mname = compiler_accessor_name(self, mname, acc_kind == 2);
                    }
                    CompiledFunction resolved = compiler_compile_fn_body_ext(
                        self, mname, compiler_fs(self)->super_atom, params, total, arity, has_rest, false,
                        m_async, m_gen, false, vreg, 0xFFFFFFFFu, false, false, false, false, method_start);
                    uint32_t proto = resolved.proto;
                    if (!self->has_error) {
                        self->mod->protos[proto].flags |= FN_FLAG_METHOD;
                    }
                    if (is_comp) {
                        obj_fields += 1;
                        if (acc_kind == 1) {
                            compiler_emit(self, enc_abc(OP_DEF_COMP_GET, dst, kreg, vreg));
                        } else if (acc_kind == 2) {
                            compiler_emit(self, enc_abc(OP_DEF_COMP_SET, dst, kreg, vreg));
                        } else {
                            compiler_emit(self, enc_abc(OP_DEF_FIELD, dst, vreg, kreg));
                        }
                    } else if (acc_kind == 1) {
                        obj_fields += 1;
                        uint8_t ic = compiler_alloc_ic(self, katom);
                        if (ic < 255) {
                            compiler_emit(self, enc_abc(OP_DEF_GETTER, dst, vreg, ic));
                        } else {
                            uint32_t kk = compiler_constant(self, val_shared_str(katom));
                            compiler_emit_constant(self, OP_LOADK, kreg, kk);
                            compiler_emit(self, enc_abc(OP_DEF_COMP_GET, dst, kreg, vreg));
                        }
                    } else if (acc_kind == 2) {
                        obj_fields += 1;
                        uint8_t ic = compiler_alloc_ic(self, katom);
                        if (ic < 255) {
                            compiler_emit(self, enc_abc(OP_DEF_SETTER, dst, vreg, ic));
                        } else {
                            uint32_t kk = compiler_constant(self, val_shared_str(katom));
                            compiler_emit_constant(self, OP_LOADK, kreg, kk);
                            compiler_emit(self, enc_abc(OP_DEF_COMP_SET, dst, kreg, vreg));
                        }
                    } else {
                        obj_fields += 1;
                        compiler_literal_data(self, dst, vreg, katom, proto_seen);
                    }
                } else if (self->cur.kind == TK_COLON) {
                    compiler_next_token(self);
                    if (is_comp || compiler_match_atom(self, katom, STR("__proto__"))) {
                        compiler_compile_assign_into(self, vreg);
                    } else {
                        compiler_compile_named_assign(self, vreg, katom);
                    }
                    if (is_comp) {
                        obj_fields += 1;
                        compiler_emit(self, enc_abc(OP_DEF_FIELD, dst, vreg, kreg));
                    } else if (compiler_match_atom(self, katom, STR("__proto__"))) {
                        if (proto_seen) {
                            compiler_fail(self, STR("duplicate prototype setter"));
                            return;
                        }
                        proto_seen = true;
                        compiler_literal_prototype(self, dst, vreg);
                    } else {
                        obj_fields += 1;
                        compiler_literal_data(self, dst, vreg, katom, proto_seen);
                    }
                } else if (is_ident_key && !is_comp) {
                    obj_fields += 1;
                    compiler_emit_load_var(self, katom, vreg, false);
                    compiler_literal_data(self, dst, vreg, katom, proto_seen);
                } else {
                    compiler_fail(self, STR("expected ':' or '(' in object literal"));
                    return;
                }
                compiler_free_regs_to(self, mark);
                if (self->cur.kind == TK_COMMA) {
                    compiler_next_token(self);
                } else {
                    break;
                }
            }
            compiler_expect(self, TK_RBRACE, STR("expected '}'"));
            if (!ns && !obj_spread && obj_fields > OBJ_INLINE_SLOTS && !compiler_fs(self)->oom &&
                obj_alloc < compiler_fs(self)->code_len) {
                uint8_t fhint = obj_fields > 255u ? 255u : (uint8_t)obj_fields;
                compiler_fs(self)->code_buf[obj_alloc] = enc_abc(OP_NEW_OBJ, dst, 0, fhint);
            }
        } else if (self->cur.kind == TK_LBRACK) {
            compiler_next_token(self);
            uint32_t alloc = compiler_emit(self, enc_abc(OP_NEW_ARR, dst, 0, 0));
            uint32_t elements = 0;
            bool spread = false;
            uint8_t mark = compiler_fs(self)->reg_top;
            while (self->cur.kind != TK_RBRACK && self->cur.kind != TK_EOF && !self->has_error) {
                elements += 1;
                if (self->cur.kind == TK_COMMA) {
                    compiler_emit(self, enc_abc(OP_ARR_HOLE, dst, 0, 0));
                    compiler_next_token(self);
                    continue;
                }
                bool is_sp = false;
                if (self->cur.kind == TK_DOTDOTDOT) {
                    is_sp = true;
                    compiler_next_token(self);
                }
                uint8_t vreg = compiler_alloc_reg(self);
                compiler_compile_assign_into(self, vreg);
                if (is_sp) {
                    spread = true;
                    compiler_emit(self, enc_abc(OP_ARR_SPREAD, dst, vreg, 0));
                } else {
                    compiler_emit(self, enc_abc(OP_ARR_PUSH, dst, vreg, 0));
                }
                compiler_free_regs_to(self, mark);
                if (self->cur.kind == TK_COMMA) {
                    compiler_next_token(self);
                } else {
                    break;
                }
            }
            compiler_expect(self, TK_RBRACK, STR("expected ']'"));
            // Allocate small literal arrays once at their actual size.
            // Use geometric growth for spreads and large literals.
            uint8_t cap = spread ? 4 : (elements > 255 ? 128 : (uint8_t)elements);
            if (!compiler_fs(self)->oom && alloc < compiler_fs(self)->code_len) {
                compiler_fs(self)->code_buf[alloc] = enc_abc(OP_NEW_ARR, dst, cap, 0);
            }
        } else {
            compiler_fail(self, STR("unexpected token in expression"));
        }
    }
}

static void compiler_compile_function_block(Compiler *self) {
    compiler_fs(self)->in_body = true;
    if (compiler_fs(self)->is_generator) {
        compiler_emit(self, enc_abc(OP_GEN_START, 0, 0, 0));
    }
    for (uint32_t i = 0; i < self->module_count; i++) {
        if (self->modules[i].brace_pos == self->cur.start) {
            compiler_fs(self)->module_slot = i + 1;
            self->modules[i].proto = compiler_fs(self)->proto_idx;
            break;
        }
    }
    compiler_prescan_bindings(self, false, true);
    if (compiler_fs(self)->module_slot != 0) {
        ModuleScope *info = &self->modules[compiler_fs(self)->module_slot - 1];
        for (uint32_t i = 0; i < info->count; i++) {
            ModuleBinding *e = &info->bindings[i];
            if (e->imported || e->dep != 0xFFFFFFFFu) {
                continue;
            }
            if (compiler_find_local_in(self, self->sp, e->source) < 0 &&
                !compiler_find_spill_in(self, self->sp, e->source)) {
                compiler_fail(self, STR("exported binding is not declared in this module"));
                return;
            }
        }
    }
    compiler_compile_scanned_block(self);
}

static void compiler_compile_block(Compiler *self) {
    compiler_prescan_bindings(self, false, false);
    compiler_compile_scanned_block(self);
}

static bool compiler_binding_identifier(Compiler *self, bool allow_let) {
    if (self->cur.kind == TK_LET) {
        return allow_let && !compiler_fs(self)->strict;
    }
    if (self->cur.kind == TK_AWAIT) {
        return !compiler_fs(self)->is_async && !compiler_fs(self)->class_initializer &&
               !compiler_in_module_code(self);
    }
    return self->cur.kind == TK_IDENT;
}

// Read the contextual declaration without consuming an identifier named
// using, including across a line terminator or in an ordinary call.
static uint8_t compiler_using_kind(Compiler *self, bool loop) {
    if (self->cur.kind != TK_AWAIT && !compiler_is_cur_kw(self, STR("using"))) {
        return 0;
    }
    uint32_t pos = self->pos;
    int32_t line = self->line;
    Token tok = {.line = 1, .before = 1};
    token_copy_from(&tok, &self->cur);
    bool ce = self->prev_can_end_expr;
    uint8_t kind = 0;
    if (tok.kind == TK_AWAIT) {
        compiler_next_token(self);
    }
    if (compiler_is_cur_kw(self, STR("using")) && self->cur.line == tok.line) {
        compiler_next_token(self);
        if (self->cur.line == tok.line && compiler_binding_identifier(self, false)) {
            kind = tok.kind == TK_AWAIT ? 2 : 1;
            // for (using of expr) iterates into an existing identifier,
            // while for (using of = expr; ...) declares a resource.
            if (loop && kind == 1 && compiler_is_cur_kw(self, STR("of"))) {
                compiler_next_token(self);
                if (self->cur.kind != TK_ASSIGN) {
                    kind = 0;
                }
            }
        }
    }
    self->pos = pos;
    self->line = line;
    token_copy_from(&self->cur, &tok);
    self->prev_can_end_expr = ce;
    return kind;
}

static void compiler_using_head(Compiler *self, uint8_t kind) {
    if (kind == 2) {
        if (!compiler_fs(self)->is_async && compiler_fs(self)->module_slot == 0) {
            compiler_fail(self, STR("await using outside async function"));
            return;
        }
        compiler_note_await(self);
        compiler_next_token(self);
    }
    compiler_next_token(self);
}

static uint8_t compiler_using_slots(Compiler *self) {
    uint8_t resource = compiler_add_local(self, 0xFFFFFFFFu, true);
    compiler_add_local(self, 0xFFFFFFFFu, true); // cached dispose method
    compiler_add_local(self, 0xFFFFFFFFu, true); // async method vs sync fallback
    compiler_add_local(self, 0xFFFFFFFFu, true); // completion value
    compiler_add_local(self, 0xFFFFFFFFu, true); // completion kind
    return resource;
}

static void compiler_begin_using(Compiler *self, uint8_t resource, uint8_t src, uint8_t kind) {
    if (self->has_error) {
        return;
    }
    if (compiler_fs(self)->handler_depth >= 64) {
        compiler_fail(self, STR("too many nested handlers"));
        return;
    }
    compiler_emit(self, enc_abc(OP_USING, resource, src, kind));
    uint32_t pc = compiler_emit(self, enc_asbx(OP_FINALLY_PUSH, resource + 3, 0));
    compiler_fs(self)->resource_handlers[checked_index(compiler_fs(self)->handler_depth, 64)] = pc;
    compiler_fs(self)->handler_depth += 1;
}

static void compiler_using_declaration(Compiler *self, uint8_t kind, bool loop) {
    compiler_using_head(self, kind);
    if (loop) {
        compiler_prescan_loop_bindings(self, BIND_CONST);
    }
    while (!self->has_error) {
        if (!compiler_binding_identifier(self, false)) {
            compiler_fail(self, STR("expected a resource binding"));
            return;
        }
        uint32_t name = compiler_current_atom(self);
        compiler_next_token(self);
        compiler_expect(self, TK_ASSIGN, STR("missing resource initializer"));
        uint8_t resource = compiler_using_slots(self);
        compiler_compile_named_assign(self, resource, name);
        compiler_begin_using(self, resource, resource, kind);
        compiler_emit_store_raw(self, name, resource);
        compiler_finish_binding(self, name);
        if (self->cur.kind != TK_COMMA) {
            break;
        }
        compiler_next_token(self);
    }
    if (!loop) {
        compiler_finish_statement(self);
    }
}

// Nested finally handlers unwind resources in reverse declaration order
// on normal exit, return, throw, break, continue and generator close.
static void compiler_end_resources(Compiler *self, uint8_t outer) {
    while (compiler_fs(self)->handler_depth > outer && !self->has_error) {
        compiler_fs(self)->handler_depth -= 1;
        uint32_t pc = compiler_fs(self)->resource_handlers[checked_index(compiler_fs(self)->handler_depth, 64)];
        uint32_t init = compiler_fs(self)->code_buf[pc - 1];
        uint8_t resource = dec_a(init);
        uint8_t result = compiler_alloc_reg(self);
        compiler_emit(self, enc_abc(OP_TRY_POP, 0, 0, 0));
        compiler_emit(self, enc_asbx(OP_LOADI, resource + 4, 0));
        compiler_patch_jmp(self, pc, compiler_cur_code_len(self));
        uint32_t catch_pc = compiler_emit(self, enc_asbx(OP_TRY_PUSH, result, 0));
        compiler_emit(self, enc_abc(OP_DISPOSE, result, resource, 0));
        if (dec_c(init) == 2) {
            compiler_emit(self, enc_abc(OP_AWAIT, result, result, 0));
        }
        compiler_emit(self, enc_abc(OP_TRY_POP, 0, 0, 0));
        uint32_t skip = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
        compiler_patch_jmp(self, catch_pc, compiler_cur_code_len(self));
        compiler_emit(self, enc_abc(OP_SUPPRESS, resource + 3, result, 0));
        compiler_patch_jmp(self, skip, compiler_cur_code_len(self));
        compiler_emit(self, enc_abc(OP_FINALLY_END, resource + 3, 0, 0));
        compiler_free_regs_to(self, result);
    }
}

static void compiler_compile_scanned_block(Compiler *self) {
    compiler_expect(self, TK_LBRACE, STR("expected '{'"));
    compiler_fs(self)->scope_depth += 1;
    uint8_t outer = compiler_fs(self)->handler_depth;
    while (self->cur.kind != TK_RBRACE && self->cur.kind != TK_EOF && !self->has_error) {
        uint8_t resource = compiler_using_kind(self, false);
        if (resource != 0) {
            compiler_using_declaration(self, resource, false);
        } else {
            compiler_compile_stmt(self, STMT_LIST);
        }
    }
    compiler_expect(self, TK_RBRACE, STR("expected '}'"));
    compiler_end_resources(self, outer);
    compiler_pop_scope_locals(self);
    compiler_fs(self)->scope_depth -= 1;
}

static void compiler_push_loop_ext(Compiler *self, uint32_t cont_target, bool is_switch) {
    FuncScope *f = compiler_fs(self);
    uint32_t d = f->loop_depth;
    if (d >= 16) {
        compiler_fail(self, STR("loop nesting too deep"));
        return;
    }
    f->loops[checked_index(d, 16)].depth = f->scope_depth;
    f->loops[checked_index(d, 16)].handler_depth = f->handler_depth;
    f->loops[checked_index(d, 16)].iterator = false;
    f->loops[checked_index(d, 16)].continue_target = cont_target;
    f->loops[checked_index(d, 16)].label_atom = self->pending_label;
    f->loops[checked_index(d, 16)].is_switch = is_switch;
    f->loops[checked_index(d, 16)].patch_count = 0;
    self->pending_label = 0xFFFFFFFFu;
    f->loop_depth += 1;
}

static void compiler_push_loop(Compiler *self, uint32_t cont_target) {
    compiler_push_loop_ext(self, cont_target, false);
}

static void compiler_record_jump(Compiler *self, uint32_t loop_idx, bool is_break) {
    LoopCtx *lc = &compiler_fs(self)->loops[checked_index(loop_idx, 16)];
    if (lc->patch_count == lc->patch_cap) {
        uint32_t cap = lc->patch_cap == 0 ? 4 : lc->patch_cap * 2;
        void *mem = realloc((void *)lc->patches, (size_t)cap * sizeof(LoopPatch));
        if (mem == NULL) {
            compiler_fail(self, STR("out of memory recording jump"));
            return;
        }
        lc->patches = (LoopPatch *)mem;
        lc->patch_cap = cap;
    }
    LoopPatch *patch = &lc->patches[lc->patch_count];
    uint8_t leave = compiler_fs(self)->handler_depth - lc->handler_depth;
    if (is_break && lc->iterator) {
        leave += 1;
    }
    uint8_t first = compiler_first_scope_capture(self, lc->depth + 1);
    if (first != 255) {
        // A finally block can still mutate the captured local. Resume
        // at CLOSE after unwinding, then jump to the actual loop target.
        if (leave != 0) {
            compiler_emit(self, enc_asbx(OP_LEAVE, leave, 0));
            leave = 0;
        }
        compiler_emit(self, enc_abc(OP_CLOSE_UPVALS, first, 0, 0));
    }
    patch->ins_idx = compiler_emit(self, enc_asbx(leave != 0 ? OP_LEAVE : OP_JMP, leave, 0));
    patch->is_break = is_break;
    lc->patch_count += 1;
}

static void compiler_pop_loop(Compiler *self, uint32_t break_target, uint32_t continue_target) {
    FuncScope *f = compiler_fs(self);
    f->loop_depth -= 1;
    LoopCtx *lc = &f->loops[checked_index(f->loop_depth, 16)];
    for (uint32_t i = 0; i < lc->patch_count; i++) {
        LoopPatch *lp = &lc->patches[i];
        compiler_patch_jmp(self, lp->ins_idx, lp->is_break ? break_target : continue_target);
    }
}

static int32_t compiler_find_loop_for_jump(Compiler *self, bool is_break, uint32_t label_atom) {
    FuncScope *f = compiler_fs(self);
    int32_t i = (int32_t)f->loop_depth - 1;
    while (i >= 0) {
        LoopCtx *lc = &f->loops[checked_index((uint32_t)i, 16)];
        if (label_atom != 0xFFFFFFFFu) {
            if (lc->label_atom == label_atom && (is_break || !lc->is_switch)) {
                return i;
            }
        } else if (is_break || !lc->is_switch) {
            return i;
        }
        i -= 1;
    }
    return -1;
}

static void compiler_compile_try_stmt(Compiler *self) {
    compiler_next_token(self); // eat 'try'
                               // A catch handles exceptions from the try body only. Its enclosing
                               // finally must also run on abrupt completion from the catch itself.
    uint32_t pos0 = self->pos;
    int32_t line0 = self->line;
    Token tok = {.line = 1, .before = 1};
    token_copy_from(&tok, &self->cur);
    bool ce0 = self->prev_can_end_expr;
    compiler_skip_class_group(self, TK_LBRACE, TK_RBRACE);
    bool has_catch = self->cur.kind == TK_CATCH;
    if (has_catch) {
        compiler_next_token(self);
        if (self->cur.kind == TK_LPAREN) {
            compiler_skip_class_group(self, TK_LPAREN, TK_RPAREN);
        }
        compiler_skip_class_group(self, TK_LBRACE, TK_RBRACE);
    }
    bool cleanup = self->cur.kind == TK_FINALLY;
    self->pos = pos0;
    self->line = line0;
    token_copy_from(&self->cur, &tok);
    self->prev_can_end_expr = ce0;
    if (!has_catch && !cleanup) {
        compiler_fail(self, STR("try requires catch or finally"));
        return;
    }
    compiler_fs(self)->scope_depth += 1;
    uint8_t err_reg = compiler_add_local(self, 0xFFFFFFFFu, false);
    uint32_t final_ins = 0;
    uint32_t try_ins = 0;
    if (cleanup) {
        compiler_add_local(self, 0xFFFFFFFFu, false);
        final_ins = compiler_emit(self, enc_asbx(OP_FINALLY_PUSH, err_reg, 0));
        compiler_fs(self)->handler_depth += 1;
    }
    if (has_catch) {
        try_ins = compiler_emit(self, enc_asbx(OP_TRY_PUSH, err_reg, 0));
        compiler_fs(self)->handler_depth += 1;
    }
    if (compiler_fs(self)->handler_depth > 64) {
        compiler_fail(self, STR("too many nested handlers"));
        return;
    }
    compiler_compile_block(self);
    if (has_catch) {
        compiler_emit(self, enc_abc(OP_TRY_POP, 0, 0, 0));
        compiler_fs(self)->handler_depth -= 1;
        uint32_t jmp_over_catch = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
        compiler_patch_jmp(self, try_ins, compiler_cur_code_len(self));
        compiler_clear_completion(self);
        compiler_next_token(self);
        compiler_fs(self)->scope_depth += 1;
        if (self->cur.kind == TK_LPAREN) {
            compiler_next_token(self);
            if (self->cur.kind == TK_LBRACE || self->cur.kind == TK_LBRACK) {
                uint32_t pat_pos = self->cur.start;
                int32_t pat_line = self->cur.line;
                compiler_prescan_pattern_idents(self, BIND_LET);
                compiler_seek_member(self, pat_pos, pat_line);
                compiler_compile_binding_pattern(self, err_reg, false);
            } else if (self->cur.kind == TK_IDENT) {
                uint32_t eatom = compiler_current_atom(self);
                compiler_next_token(self);
                uint8_t lreg = compiler_add_local(self, eatom, false);
                if (lreg != err_reg) {
                    compiler_emit(self, enc_abc(OP_MOV, lreg, err_reg, 0));
                }
            } else {
                compiler_fail(self, STR("expected catch identifier"));
                return;
            }
            compiler_expect(self, TK_RPAREN, STR("expected ')' after catch var"));
        }
        compiler_compile_block(self);
        compiler_pop_scope_locals(self);
        compiler_fs(self)->scope_depth -= 1;
        compiler_patch_jmp(self, jmp_over_catch, compiler_cur_code_len(self));
    }
    if (cleanup) {
        compiler_expect(self, TK_FINALLY, STR("expected finally"));
        compiler_emit(self, enc_abc(OP_TRY_POP, 0, 0, 0));
        compiler_fs(self)->handler_depth -= 1;
        compiler_emit(self, enc_asbx(OP_LOADI, err_reg + 1, 0));
        compiler_patch_jmp(self, final_ins, compiler_cur_code_len(self));
        uint8_t saved = compiler_fs(self)->eval_result;
        if (saved != 255) {
            compiler_fs(self)->eval_result = compiler_add_local(self, 0xFFFFFFFFu, false);
            compiler_clear_completion(self);
        }
        compiler_compile_block(self);
        compiler_fs(self)->eval_result = saved;
        compiler_emit(self, enc_abc(OP_FINALLY_END, err_reg, 0, 0));
    }
    compiler_pop_scope_locals(self);
    compiler_fs(self)->scope_depth -= 1;
}

static void compiler_compile_switch_stmt(Compiler *self) {
    uint32_t my_label = self->pending_label;
    self->pending_label = 0xFFFFFFFFu;
    compiler_next_token(self); // eat 'switch'
    compiler_expect(self, TK_LPAREN, STR("expected '(' after switch"));
    uint8_t mark = compiler_fs(self)->reg_top;
    uint8_t disc_reg = compiler_alloc_reg(self);
    compiler_compile_expr_into(self, disc_reg);
    compiler_expect(self, TK_RPAREN, STR("expected ')' after switch expr"));
    compiler_prescan_bindings(self, false, false);
    // A later case may run without executing an earlier declaration.
    for (uint32_t i = 0; i < compiler_fs(self)->local_count; i++) {
        LocalVar *v = &compiler_fs(self)->locals[checked_index(i, 240)];
        if (v->depth == compiler_fs(self)->scope_depth + 1 && v->lexical) {
            v->conditional = true;
        }
    }
    compiler_expect(self, TK_LBRACE, STR("expected '{' in switch"));
    // A failed test goes to the next test, skipping the default body.
    // Falling through from a matching clause skips the next comparison.
    // Only after all tests miss do we jump back to the default clause.
    uint32_t miss = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
    uint32_t fallback = 0xFFFFFFFFu;
    bool in_clause = false;
    uint8_t test_top = compiler_fs(self)->reg_top;
    self->pending_label = my_label;
    compiler_push_loop_ext(self, 0, true);
    compiler_fs(self)->scope_depth += 1;
    while (self->cur.kind != TK_RBRACE && self->cur.kind != TK_EOF && !self->has_error) {
        if (self->cur.kind == TK_CASE) {
            uint32_t fall = in_clause ? compiler_emit(self, enc_asbx(OP_JMP, 0, 0)) : 0xFFFFFFFFu;
            compiler_patch_jmp(self, miss, compiler_cur_code_len(self));
            compiler_next_token(self);
            // A nested block may have released temporary registers down
            // to the last local. The discriminant is still live here.
            if (compiler_fs(self)->reg_top < test_top) {
                compiler_fs(self)->reg_top = test_top;
            }
            uint8_t tmark = compiler_fs(self)->reg_top;
            uint8_t cv = compiler_alloc_reg(self);
            compiler_compile_expr_into(self, cv);
            compiler_expect(self, TK_COLON, STR("expected ':' after case expression"));
            compiler_emit(self, enc_abc(OP_EQ, cv, disc_reg, cv));
            miss = compiler_emit(self, enc_asbx(OP_JMP_FALSE, cv, 0));
            compiler_free_regs_to(self, tmark);
            if (in_clause) {
                compiler_patch_jmp(self, fall, compiler_cur_code_len(self));
            }
            in_clause = true;
        } else if (self->cur.kind == TK_DEFAULT) {
            if (fallback != 0xFFFFFFFFu) {
                compiler_fail(self, STR("duplicate default clause"));
                break;
            }
            compiler_next_token(self);
            compiler_expect(self, TK_COLON, STR("expected ':' after default"));
            fallback = compiler_cur_code_len(self);
            in_clause = true;
        } else if (in_clause) {
            compiler_compile_stmt(self, STMT_LIST);
        } else {
            compiler_fail(self, STR("expected case or default in switch"));
        }
    }
    compiler_expect(self, TK_RBRACE, STR("expected '}' after switch"));
    uint32_t end_pc = compiler_cur_code_len(self);
    compiler_patch_jmp(self, miss, fallback == 0xFFFFFFFFu ? end_pc : fallback);
    compiler_pop_scope_locals(self);
    compiler_fs(self)->scope_depth -= 1;
    compiler_pop_loop(self, end_pc, 0);
    compiler_free_regs_to(self, mark);
}

// Bind a destructuring pattern (`[a, b=1, ...rest]` or `{ x, y: yy = 2, ...rest }`, nested!) from `src_reg`
// Destructure into a temporary. A default initializer must still see
// its own binding in the TDZ, and a global must have only one location.
static uint8_t compiler_pattern_tmp(Compiler *self, uint32_t atom, bool is_const) {
    compiler_check_strict_name(self, atom, false);
    if (compiler_find_local_at_depth(self, atom, compiler_fs(self)->scope_depth) < 0 &&
        !compiler_find_spill_in(self, self->sp, atom) &&
        !(self->sp == 0 && compiler_fs(self)->scope_depth == 0 && module_find_global(self->mod, atom) >= 0)) {
        compiler_predeclare_binding(self, atom, is_const ? BIND_CONST : BIND_LET);
    }
    return compiler_alloc_reg(self);
}

static void compiler_init_pattern(Compiler *self, uint32_t atom, uint8_t tmp) {
    if (self->sp == 0 && compiler_fs(self)->scope_depth == 0 && compiler_find_local(self, atom) < 0 &&
        module_find_global(self->mod, atom) >= 0) {
        compiler_emit(self, enc_abx(OP_INIT_GLOBAL, tmp, module_intern_global(self->mod, atom)));
    } else {
        compiler_emit_store_raw(self, atom, tmp);
        compiler_finish_binding(self, atom);
    }
    compiler_free_regs_to(self, tmp);
}

static void compiler_compile_binding_pattern(Compiler *self, uint8_t src_reg, bool is_const) {
    if (self->cur.kind == TK_LBRACK) {
        compiler_array_pattern(self, src_reg, false, is_const);
        return;
    }
    if (self->cur.kind == TK_LBRACE) {
        compiler_object_pattern(self, src_reg, false, is_const);
        return;
    }
    if (!compiler_binding_identifier(self, false)) {
        compiler_fail(self, STR("expected identifier in binding"));
        return;
    }
    uint32_t vatom = compiler_current_atom(self);
    compiler_next_token(self);
    uint8_t tmp = compiler_pattern_tmp(self, vatom, is_const);
    compiler_emit(self, enc_abc(OP_MOV, tmp, src_reg, 0));
    compiler_init_pattern(self, vatom, tmp);
}

static void compiler_prescan_loop_bindings(Compiler *self, uint8_t kind) {
    uint32_t p = self->pos;
    int32_t line = self->line;
    Token token = {.line = 1, .before = 1};
    token_copy_from(&token, &self->cur);
    bool ce = self->prev_can_end_expr;
    while (!self->has_error) {
        compiler_prescan_pattern_idents(self, kind);
        if (self->cur.kind == TK_ASSIGN) {
            compiler_next_token(self);
            compiler_skip_decl_init_expr(self);
        }
        if (self->cur.kind != TK_COMMA) {
            break;
        }
        compiler_next_token(self);
    }
    self->pos = p;
    self->line = line;
    token_copy_from(&self->cur, &token);
    self->prev_can_end_expr = ce;
}

static void compiler_compile_for_stmt(Compiler *self) {
    uint32_t my_label = self->pending_label;
    self->pending_label = 0xFFFFFFFFu;
    compiler_next_token(self);
    bool is_for_await = false;
    if (self->cur.kind == TK_AWAIT) {
        compiler_note_await(self);
        is_for_await = true;
        compiler_next_token(self);
    }
    compiler_expect(self, TK_LPAREN, STR("expected '(' after for"));
    compiler_fs(self)->scope_depth += 1;
    uint8_t using_mode = compiler_using_kind(self, true);
    {
        uint32_t sp0 = self->pos;
        int32_t sl0 = self->line;
        Token st0 = {.line = 1, .before = 1};
        token_copy_from(&st0, &self->cur);
        bool sce0 = self->prev_can_end_expr;
        bool has_decl = self->cur.kind == TK_LET || self->cur.kind == TK_CONST || self->cur.kind == TK_VAR ||
                        using_mode != 0;
        bool is_c = self->cur.kind == TK_CONST || using_mode != 0;
        if (using_mode != 0) {
            compiler_using_head(self, using_mode);
        } else if (has_decl) {
            compiler_next_token(self);
        }
        uint32_t pat_pos = self->cur.start;
        int32_t pat_line = self->cur.line;
        bool is_for_of = false;
        bool is_for_in = false;
        if (compiler_binding_identifier(self, false)) {
            compiler_next_token(self);
            if (!has_decl) {
                while (self->cur.kind == TK_DOT || self->cur.kind == TK_LBRACK) {
                    if (self->cur.kind == TK_DOT) {
                        compiler_next_token(self);
                        if (compiler_is_prop_name_tok(self->cur.kind)) {
                            compiler_next_token(self);
                        }
                    } else {
                        int32_t bd = 1;
                        compiler_next_token(self);
                        while (bd > 0 && self->cur.kind != TK_EOF) {
                            if (self->cur.kind == TK_LBRACK) {
                                bd += 1;
                            } else if (self->cur.kind == TK_RBRACK) {
                                bd -= 1;
                            }
                            compiler_next_token(self);
                        }
                    }
                }
            }
            if (compiler_is_cur_kw(self, STR("of"))) {
                is_for_of = true;
            } else if (self->cur.kind == TK_IN) {
                is_for_in = true;
            }
        } else if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
            int32_t depth = 1;
            compiler_next_token(self);
            while (depth > 0 && self->cur.kind != TK_EOF) {
                if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
                    depth += 1;
                } else if (self->cur.kind == TK_RBRACK || self->cur.kind == TK_RBRACE) {
                    depth -= 1;
                }
                compiler_next_token(self);
            }
            if (compiler_is_cur_kw(self, STR("of"))) {
                is_for_of = true;
            } else if (self->cur.kind == TK_IN) {
                is_for_in = true;
            }
        }
        if (using_mode != 0 && is_for_in) {
            compiler_fail(self, STR("invalid resource binding in for-in"));
            return;
        }
        if (is_for_of || is_for_in) {
            uint8_t arr_reg = compiler_add_local(self, 0xFFFFFFFFu, true);
            bool lexical = has_decl && st0.kind != TK_VAR;
            if (lexical) {
                // The iterable sees a distinct, uninitialized loop binding.
                compiler_fs(self)->scope_depth += 1;
                self->pos = pat_pos;
                self->line = pat_line;
                compiler_next_token(self);
                compiler_prescan_pattern_idents(self, is_c ? BIND_CONST : BIND_LET);
            }
            compiler_next_token(self); // eat 'of' or 'in'
            uint32_t before_rhs = self->mod->protos_len;
            compiler_compile_expr_into(self, arr_reg);
            if (lexical) {
                if (before_rhs != self->mod->protos_len) {
                    compiler_emit(self, enc_abc(OP_CLOSE_UPVALS, arr_reg + 1, 0, 0));
                }
                compiler_pop_scope_locals(self);
                compiler_fs(self)->scope_depth -= 1;
            }
            compiler_expect(self, TK_RPAREN, STR("expected ')' after for-of/in iterable"));
            uint32_t body_pos = self->pos;
            int32_t body_line = self->line;
            Token body_tok = {.line = 1, .before = 1};
            token_copy_from(&body_tok, &self->cur);
            bool body_ce = self->prev_can_end_expr;
            if (is_for_await && is_for_in) {
                compiler_fail(self, STR("for await requires of"));
                return;
            }
            if (is_for_in) {
                compiler_emit(self, enc_abc(OP_FOR_IN_KEYS, arr_reg, arr_reg, 0));
            }
            compiler_add_local(self, 0xFFFFFFFFu, false); // next or integer cursor
            compiler_add_local(self, 0xFFFFFFFFu, false); // async protocol
            uint8_t completion = compiler_add_local(self, 0xFFFFFFFFu, false);
            uint8_t mode = compiler_add_local(self, 0xFFFFFFFFu, false);
            uint8_t elem_r = compiler_add_local(self, 0xFFFFFFFFu, false);
            uint8_t done_r = compiler_add_local(self, 0xFFFFFFFFu, false);
            compiler_emit(self, enc_abc(OP_ITER_OPEN, arr_reg, arr_reg, is_for_await ? 1 : 0));
            uint32_t head = compiler_cur_code_len(self);
            compiler_compile_iterator_step(self, arr_reg, elem_r, is_for_await, false);
            uint32_t exit_jmp = compiler_emit(self, enc_asbx(OP_JMP_TRUE, done_r, 0));
            uint32_t cleanup = compiler_emit(self, enc_asbx(OP_FINALLY_PUSH, completion, 0));
            compiler_fs(self)->handler_depth += 1;
            if (compiler_fs(self)->handler_depth > 64) {
                compiler_fail(self, STR("too many nested handlers"));
                return;
            }
            compiler_fs(self)->scope_depth += 1;
            self->pos = pat_pos;
            self->line = pat_line;
            compiler_next_token(self);
            if (lexical) {
                compiler_prescan_pattern_idents(self, is_c ? BIND_CONST : BIND_LET);
                compiler_seek_member(self, pat_pos, pat_line);
                compiler_compile_binding_pattern(self, elem_r, is_c);
            } else if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
                compiler_compile_assign_pattern(self, elem_r);
            } else if (self->cur.kind == TK_IDENT) {
                compiler_compile_assign_target(self, elem_r, 255, 0, OP_ITER_TAKE);
            }
            self->pos = body_pos;
            self->line = body_line;
            token_copy_from(&self->cur, &body_tok);
            self->prev_can_end_expr = body_ce;
            self->pending_label = my_label;
            compiler_push_loop(self, 0);
            compiler_fs(self)->loops[checked_index((compiler_fs(self)->loop_depth - 1), 16)].iterator = true;
            uint8_t outer = compiler_fs(self)->handler_depth;
            if (using_mode != 0) {
                compiler_begin_using(self, compiler_using_slots(self), elem_r, using_mode);
            }
            compiler_compile_stmt(self, STMT_SINGLE);
            compiler_end_resources(self, outer);
            compiler_pop_scope_locals(self);
            compiler_fs(self)->scope_depth -= 1;
            uint32_t cont_target = compiler_cur_code_len(self);
            compiler_emit(self, enc_abc(OP_CLOSE_UPVALS, elem_r, 0, 0));
            compiler_emit(self, enc_abc(OP_TRY_POP, 0, 0, 0));
            compiler_fs(self)->handler_depth -= 1;
            uint32_t back = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
            compiler_patch_jmp(self, back, head);
            compiler_patch_jmp(self, cleanup, compiler_cur_code_len(self));
            compiler_compile_iterator_close(self, arr_reg, mode, elem_r, is_for_await);
            compiler_emit(self, enc_abc(OP_FINALLY_END, completion, 0, 0));
            uint32_t break_target = compiler_cur_code_len(self);
            compiler_patch_jmp(self, exit_jmp, break_target);
            compiler_pop_loop(self, break_target, cont_target);
            compiler_pop_scope_locals(self);
            compiler_fs(self)->scope_depth -= 1;
            return;
        }
        self->pos = sp0;
        self->line = sl0;
        token_copy_from(&self->cur, &st0);
        self->prev_can_end_expr = sce0;
    }
    bool is_fused_candidate = false;
    bool is_let_for = false;
    uint8_t for_first_reg = compiler_fs(self)->reg_top;
    uint32_t protos_before = self->mod->protos_len;
    uint8_t idx_reg = 0;
    uint32_t idx_atom = 0;
    uint8_t before_init = compiler_fs(self)->handler_depth;
    if (using_mode != 0) {
        compiler_using_declaration(self, using_mode, true);
    } else if (self->cur.kind == TK_LET || self->cur.kind == TK_VAR || self->cur.kind == TK_CONST) {
        bool is_c = self->cur.kind == TK_CONST;
        is_let_for = self->cur.kind == TK_LET || self->cur.kind == TK_CONST;
        compiler_next_token(self);
        if (is_let_for) {
            compiler_prescan_loop_bindings(self, is_c ? BIND_CONST : BIND_LET);
        }
        uint32_t decl_cnt = 0;
        while (!self->has_error) {
            if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
                uint32_t pat_pos = self->cur.start;
                int32_t pat_line = self->cur.line;
                int32_t depth = 1;
                compiler_next_token(self);
                while (depth > 0 && self->cur.kind != TK_EOF) {
                    if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
                        depth += 1;
                    } else if (self->cur.kind == TK_RBRACK || self->cur.kind == TK_RBRACE) {
                        depth -= 1;
                    }
                    compiler_next_token(self);
                }
                compiler_expect(self, TK_ASSIGN, STR("expected '=' in for destructuring"));
                uint8_t src_r = compiler_add_local(self, 0xFFFFFFFFu, true);
                compiler_compile_assign_into(self, src_r);
                uint32_t ap = self->pos;
                int32_t al = self->line;
                Token at = {.line = 1, .before = 1};
                token_copy_from(&at, &self->cur);
                bool ace = self->prev_can_end_expr;
                self->pos = pat_pos;
                self->line = pat_line;
                compiler_next_token(self);
                if (is_let_for) {
                    compiler_compile_binding_pattern(self, src_r, is_c);
                } else {
                    compiler_compile_assign_pattern(self, src_r);
                }
                self->pos = ap;
                self->line = al;
                token_copy_from(&self->cur, &at);
                self->prev_can_end_expr = ace;
                is_fused_candidate = false;
            } else {
                if (self->cur.kind != TK_IDENT) {
                    compiler_fail(self, STR("expected loop variable name"));
                    return;
                }
                uint32_t va = compiler_current_atom(self);
                compiler_next_token(self);
                bool init = self->cur.kind == TK_ASSIGN;
                if (!init && is_c) {
                    compiler_fail(self, STR("const requires an initializer"));
                    return;
                }
                int32_t existing = compiler_find_local(self, va);
                if (init || is_let_for) {
                    uint8_t mark = compiler_fs(self)->reg_top;
                    uint8_t tr = compiler_alloc_reg(self);
                    uint32_t start = compiler_cur_code_len(self);
                    if (init) {
                        compiler_next_token(self);
                        compiler_compile_named_assign(self, tr, va);
                    } else {
                        compiler_emit(self, enc_abc(OP_LOAD_PRIM, tr, 0, 0));
                    }
                    compiler_init_local(self, va, existing, tr, start);
                    compiler_free_regs_to(self, mark);
                }
                if (is_let_for) {
                    compiler_finish_binding(self, va);
                }
                is_fused_candidate = decl_cnt == 0 && !is_c && is_let_for && existing >= 0;
                if (is_fused_candidate) {
                    idx_atom = va;
                    idx_reg = compiler_fs(self)->locals[checked_index((uint32_t)existing, 240)].reg;
                }
            }
            decl_cnt += 1;
            if (self->cur.kind == TK_COMMA) {
                compiler_next_token(self);
                continue;
            }
            break;
        }
    } else if (self->cur.kind != TK_SEMI) {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t tmp = compiler_alloc_reg(self);
        compiler_compile_expr_into(self, tmp);
        compiler_free_regs_to(self, mark);
    }
    compiler_expect(self, TK_SEMI, STR("expected ';' after for init"));
    if (is_fused_candidate && self->cur.kind == TK_IDENT) {
        uint32_t sp = self->pos;
        int32_t sl = self->line;
        Token st = {.line = 1, .before = 1};
        token_copy_from(&st, &self->cur);
        bool sce = self->prev_can_end_expr;
        uint32_t cond_atom = compiler_current_atom(self);
        compiler_next_token(self);
        if (cond_atom == idx_atom && self->cur.kind == TK_LT) {
            compiler_next_token(self);
            bool limit_safe = false;
            bool limit_is_int = false;
            bool refresh_limit = false;
            int64_t limit_ival = 0;
            uint8_t limit_src_reg = 0;
            if (self->cur.kind == TK_INT) {
                limit_safe = true;
                limit_is_int = true;
                limit_ival = self->cur.ival;
                compiler_next_token(self);
            } else if (self->cur.kind == TK_IDENT) {
                uint32_t latom = compiler_current_atom(self);
                int32_t lidx = compiler_find_local(self, latom);
                if (lidx >= 0 && latom != idx_atom &&
                    !compiler_fs(self)->locals[checked_index((uint32_t)lidx, 240)].pending) {
                    // Parameters and writable locals can change inside the
                    // body, including via a captured variable or continue.
                    refresh_limit = !compiler_fs(self)->locals[checked_index((uint32_t)lidx, 240)].is_const;
                    limit_safe = true;
                    limit_src_reg = compiler_fs(self)->locals[checked_index((uint32_t)lidx, 240)].reg;
                    compiler_next_token(self);
                }
            }
            if (limit_safe && self->cur.kind == TK_SEMI) {
                compiler_next_token(self);
                bool step_is_inc1 = false;
                if (self->cur.kind == TK_IDENT) {
                    uint32_t satom = compiler_current_atom(self);
                    compiler_next_token(self);
                    if (satom == idx_atom) {
                        if (self->cur.kind == TK_PLUSPLUS) {
                            compiler_next_token(self);
                            step_is_inc1 = true;
                        }
                    }
                } else if (self->cur.kind == TK_PLUSPLUS) {
                    compiler_next_token(self);
                    if (self->cur.kind == TK_IDENT) {
                        uint32_t satom = compiler_current_atom(self);
                        compiler_next_token(self);
                        if (satom == idx_atom) {
                            step_is_inc1 = true;
                        }
                    }
                }
                if (step_is_inc1 && self->cur.kind == TK_RPAREN && compiler_fs(self)->reg_top == idx_reg + 1) {
                    compiler_next_token(self);
                    uint8_t lim_reg = compiler_add_local(self, 0xFFFFFFFFu, true);
                    if (limit_is_int) {
                        compiler_emit_load_int(self, lim_reg, limit_ival);
                    } else {
                        compiler_emit(self, enc_abc(OP_MOV, lim_reg, limit_src_reg, 0));
                    }
                    uint8_t mark = compiler_fs(self)->reg_top;
                    uint8_t cond_r = compiler_alloc_reg(self);
                    compiler_emit(self, enc_abc(OP_LT, cond_r, idx_reg, lim_reg));
                    uint32_t exit_jmp = compiler_emit(self, enc_asbx(OP_JMP_FALSE, cond_r, 0));
                    compiler_free_regs_to(self, mark);
                    uint32_t body_start = compiler_cur_code_len(self);
                    self->pending_label = my_label;
                    compiler_push_loop(self, 0);
                    compiler_compile_stmt(self, STMT_SINGLE);
                    uint32_t cont_target = compiler_cur_code_len(self);
                    if (refresh_limit) {
                        compiler_emit(self, enc_abc(OP_MOV, lim_reg, limit_src_reg, 0));
                    }
                    int32_t back_off = (int32_t)body_start - ((int32_t)compiler_cur_code_len(self) + 1);
                    compiler_emit(self, enc_asbx(OP_FOR_LT_INC, idx_reg, back_off));
                    uint32_t break_target = compiler_cur_code_len(self);
                    compiler_patch_jmp(self, exit_jmp, break_target);
                    compiler_pop_loop(self, break_target, cont_target);
                    compiler_pop_scope_locals(self);
                    compiler_fs(self)->scope_depth -= 1;
                    return;
                }
            }
        }
        self->pos = sp;
        self->line = sl;
        token_copy_from(&self->cur, &st);
        self->prev_can_end_expr = sce;
    }
    uint32_t cond_start = compiler_cur_code_len(self);
    uint32_t exit_jmp = 0xFFFFFFFFu;
    if (self->cur.kind != TK_SEMI) {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t cr = compiler_alloc_reg(self);
        uint32_t start = compiler_cur_code_len(self);
        compiler_compile_expr_into(self, cr);
        cr = compiler_read_operand(self, start, cr);
        exit_jmp = compiler_emit(self, enc_asbx(OP_JMP_FALSE, cr, 0));
        compiler_free_regs_to(self, mark);
    }
    compiler_expect(self, TK_SEMI, STR("expected ';' after for condition"));
    uint32_t before_jmp = compiler_cur_code_len(self);
    uint32_t protos_at_step = self->mod->protos_len;
    uint32_t jmp_to_body = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
    uint32_t step_start = compiler_cur_code_len(self);
    if (is_let_for) {
        compiler_emit(self, enc_abc(OP_CLOSE_UPVALS, for_first_reg, 0, 0));
    }
    uint32_t step_expr_start = compiler_cur_code_len(self);
    if (self->cur.kind != TK_RPAREN) {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t sr = compiler_alloc_reg(self);
        compiler_compile_expr_into(self, sr);
        compiler_free_regs_to(self, mark);
    }
    compiler_expect(self, TK_RPAREN, STR("expected ')' after for step"));
    uint32_t step_expr_len = compiler_cur_code_len(self) - step_expr_start;
    bool can_rotate = !self->has_error && self->mod->protos_len == protos_at_step && step_expr_len <= 32 &&
                      compiler_fs(self)->handler_depth == before_init;
    for (uint32_t k = 0; can_rotate && k < step_expr_len; k++) {
        if (compiler_branch_op(dec_op(compiler_fs(self)->code_buf[step_expr_start + k]))) {
            can_rotate = false;
        }
    }
    if (can_rotate) {
        uint32_t saved_step[32];
        for (uint32_t k = 0; k < step_expr_len; k++) {
            saved_step[k] = compiler_fs(self)->code_buf[step_expr_start + k];
        }
        compiler_fs(self)->code_len = before_jmp;
        compiler_fs(self)->member_end = 0;
        compiler_fs(self)->optional_end = 0;
        compiler_fs(self)->anonymous_end = 0;
        self->pending_label = my_label;
        compiler_push_loop(self, 0);
        compiler_compile_stmt(self, STMT_SINGLE);
        uint32_t rotated_step_start = compiler_cur_code_len(self);
        if (is_let_for && self->mod->protos_len != protos_before) {
            compiler_emit(self, enc_abc(OP_CLOSE_UPVALS, for_first_reg, 0, 0));
        }
        for (uint32_t k = 0; k < step_expr_len; k++) {
            compiler_emit(self, saved_step[k]);
        }
        int32_t to_cond_rot = (int32_t)cond_start - ((int32_t)compiler_cur_code_len(self) + 1);
        compiler_emit(self, enc_asbx(OP_JMP, 0, to_cond_rot));
        uint32_t break_target_rot = compiler_cur_code_len(self);
        if (exit_jmp != 0xFFFFFFFFu) {
            compiler_patch_jmp(self, exit_jmp, break_target_rot);
        }
        compiler_pop_loop(self, break_target_rot, rotated_step_start);
        compiler_end_resources(self, before_init);
        compiler_pop_scope_locals(self);
        compiler_fs(self)->scope_depth -= 1;
        return;
    }
    int32_t to_cond = (int32_t)cond_start - ((int32_t)compiler_cur_code_len(self) + 1);
    compiler_emit(self, enc_asbx(OP_JMP, 0, to_cond));
    compiler_patch_jmp(self, jmp_to_body, compiler_cur_code_len(self));
    self->pending_label = my_label;
    compiler_push_loop(self, step_start);
    compiler_compile_stmt(self, STMT_SINGLE);
    // If this loop contains no nested function, it cannot capture a
    // per-iteration binding. Keep branch offsets intact for enclosing
    // compiled loops and skip the empty instruction in the interpreter.
    if (is_let_for && self->mod->protos_len == protos_before) {
        compiler_fs(self)->code_buf[step_start] = enc_abc(OP_NOP, 0, 0, 0);
        step_start += 1;
    }
    int32_t to_step = (int32_t)step_start - ((int32_t)compiler_cur_code_len(self) + 1);
    compiler_emit(self, enc_asbx(OP_JMP, 0, to_step));
    uint32_t break_target = compiler_cur_code_len(self);
    if (exit_jmp != 0xFFFFFFFFu) {
        compiler_patch_jmp(self, exit_jmp, break_target);
    }
    compiler_pop_loop(self, break_target, step_start);
    compiler_end_resources(self, before_init);
    compiler_pop_scope_locals(self);
    compiler_fs(self)->scope_depth -= 1;
}

static void compiler_compile_nested_fn_decl(Compiler *self, bool is_async) {
    uint32_t fn_start = self->cur.start;
    compiler_next_token(self);
    bool is_gen = false;
    if (self->cur.kind == TK_STAR) {
        is_gen = true;
        compiler_next_token(self);
    }
    if (self->cur.kind != TK_IDENT) {
        compiler_fail(self, STR("expected function name"));
        return;
    }
    uint32_t fname = compiler_current_atom(self);
    compiler_next_token(self);
    compiler_expect(self, TK_LPAREN, STR("expected '(' after function name"));
    ParamSpec params[64] = {0};
    uint8_t total = 0;
    uint8_t arity = 0;
    bool has_rest = false;
    compiler_parse_param_list(self, params, &total, &arity, &has_rest);
    compiler_expect(self, TK_RPAREN, STR("expected ')' after params"));
    compiler_check_strict_name(self, fname, compiler_strict_directive(self, true));
    // Declarations refer to the enclosing mutable binding. Only a
    // named function expression has a separate immutable self name.
    compiler_finish_binding(self, fname);
    int32_t ex_fn = compiler_find_local_at_depth(self, fname, compiler_fs(self)->scope_depth);
    if (ex_fn < 0 && compiler_fs(self)->scope_depth == 1) {
        ex_fn = compiler_find_local(self, fname);
    }
    if (ex_fn >= 0) {
        uint8_t lreg = compiler_fs(self)->locals[checked_index((uint32_t)ex_fn, 240)].reg;
        compiler_compile_fn_body_ext(self, fname, 0xFFFFFFFFu, params, total, arity, has_rest, false, is_async,
                                     is_gen, false, lreg, 0xFFFFFFFFu, false, false, false, false, fn_start);
    } else if (compiler_find_spill_in(self, self->sp, fname) || compiler_fs(self)->local_count >= 180) {
        if (!compiler_find_spill_in(self, self->sp, fname)) {
            compiler_add_spill(self, fname, false);
        }
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t tr = compiler_alloc_reg(self);
        compiler_compile_fn_body_ext(self, fname, 0xFFFFFFFFu, params, total, arity, has_rest, false, is_async,
                                     is_gen, false, tr, 0xFFFFFFFFu, false, false, false, false, fn_start);
        compiler_emit_store_raw(self, fname, tr);
        compiler_free_regs_to(self, mark);
    } else {
        uint8_t lreg = compiler_add_local(self, fname, false);
        compiler_compile_fn_body_ext(self, fname, 0xFFFFFFFFu, params, total, arity, has_rest, false, is_async,
                                     is_gen, false, lreg, 0xFFFFFFFFu, false, false, false, false, fn_start);
    }
}

static bool compiler_try_label(Compiler *self, bool restricted) {
    if (self->cur.kind != TK_IDENT) {
        return false;
    }
    uint32_t pos = self->pos;
    int32_t line = self->line;
    bool can_end = self->prev_can_end_expr;
    Token name = {.line = 1, .before = 1};
    token_copy_from(&name, &self->cur);
    compiler_next_token(self);
    if (self->cur.kind != TK_COLON) {
        self->pos = pos;
        self->line = line;
        self->prev_can_end_expr = can_end;
        token_copy_from(&self->cur, &name);
        return false;
    }
    compiler_next_token(self);
    self->pending_label = compiler_intern_escaped_str(self, name.start, name.len, false, false, false);
    for (uint32_t i = 0; i < compiler_fs(self)->loop_depth; i++) {
        if (compiler_fs(self)->loops[checked_index(i, 16)].label_atom == self->pending_label) {
            compiler_fail(self, STR("duplicate statement label"));
            return true;
        }
    }
    bool loop = self->cur.kind == TK_FOR || self->cur.kind == TK_WHILE || self->cur.kind == TK_DO ||
                self->cur.kind == TK_SWITCH;
    if (!loop) {
        compiler_push_loop_ext(self, 0, true);
    }
    compiler_compile_stmt(self, restricted ? STMT_SINGLE : STMT_LABEL);
    if (!loop) {
        compiler_pop_loop(self, compiler_cur_code_len(self), 0);
    }
    return true;
}

static void compiler_finish_statement(Compiler *self) {
    if (self->cur.kind == TK_SEMI) {
        compiler_next_token(self);
        return;
    }
    if (self->cur.kind != TK_RBRACE && self->cur.kind != TK_EOF && self->cur.before == self->cur.line) {
        compiler_fail(self, STR("missing statement separator"));
    }
}

static void compiler_clear_completion(Compiler *self) {
    if (compiler_fs(self)->eval_result != 255) {
        compiler_emit(self, enc_abc(OP_LOAD_PRIM, compiler_fs(self)->eval_result, 0, 0));
    }
}

static void compiler_compile_stmt(Compiler *self, uint8_t context) {
    bool single = context != STMT_LIST;
    bool allow_function = context == STMT_BRANCH || context == STMT_LABEL;
    // An unbraced body takes Statement, not StatementListItem. Annex B
    // permits ordinary functions in sloppy if branches and labels.
    if (single && (self->cur.kind == TK_CLASS || self->cur.kind == TK_CONST ||
                   (self->cur.kind == TK_LET && compiler_fs(self)->strict))) {
        compiler_fail(self, STR("declaration requires a block"));
        return;
    }
    if (single && self->cur.kind == TK_FUNC) {
        if (!allow_function || compiler_fs(self)->strict) {
            compiler_fail(self, STR("function declaration requires a block"));
            return;
        }
        uint32_t pos = self->pos;
        int32_t line = self->line;
        Token tok = {.line = 1, .before = 1};
        token_copy_from(&tok, &self->cur);
        bool ce = self->prev_can_end_expr;
        compiler_next_token(self);
        if (self->cur.kind == TK_STAR) {
            compiler_fail(self, STR("generator declaration requires a block"));
            return;
        }
        self->pos = pos;
        self->line = line;
        token_copy_from(&self->cur, &tok);
        self->prev_can_end_expr = ce;
    }
    if (self->cur.kind == TK_LET && !compiler_fs(self)->strict) {
        uint32_t pos = self->pos;
        int32_t line = self->line;
        Token tok = {.line = 1, .before = 1};
        token_copy_from(&tok, &self->cur);
        bool ce = self->prev_can_end_expr;
        compiler_next_token(self);
        if (single && self->cur.kind == TK_LBRACK) {
            compiler_fail(self, STR("let pattern requires a block"));
            return;
        }
        bool decl = !single &&
                    (compiler_binding_identifier(self, true) || self->cur.kind == TK_LBRACK ||
                     self->cur.kind == TK_LBRACE || self->cur.kind == TK_YIELD || self->cur.kind == TK_AWAIT);
        self->pos = pos;
        self->line = line;
        token_copy_from(&self->cur, &tok);
        self->prev_can_end_expr = ce;
        if (!decl) {
            self->cur.kind = TK_IDENT;
        }
    }
    // A block or a declaration can complete with an empty value. Control
    // statements instead start a new completion, initially undefined.
    if (self->cur.kind == TK_IF || self->cur.kind == TK_WHILE || self->cur.kind == TK_FOR ||
        self->cur.kind == TK_DO || self->cur.kind == TK_SWITCH || self->cur.kind == TK_WITH ||
        self->cur.kind == TK_TRY) {
        compiler_clear_completion(self);
    }
    {
        if (self->cur.kind == TK_LBRACE) {
            compiler_compile_block(self);
        } else if (self->cur.kind == TK_SEMI) {
            compiler_next_token(self);
        } else if (self->cur.kind == TK_DEBUGGER) {
            compiler_next_token(self);
            if (self->cur.kind == TK_SEMI) {
                compiler_next_token(self);
            }
        } else if (self->cur.kind == TK_CLASS) {
            compiler_compile_class_decl(self);
        } else if (self->cur.kind == TK_TRY) {
            compiler_compile_try_stmt(self);
        } else if (self->cur.kind == TK_SWITCH) {
            compiler_compile_switch_stmt(self);
        } else if (self->cur.kind == TK_WITH) {
            if (compiler_fs(self)->strict) {
                compiler_fail(self, STR("with is forbidden in strict mode"));
                return;
            }
            compiler_next_token(self);
            compiler_expect(self, TK_LPAREN, STR("expected '(' after with"));
            uint8_t mark = compiler_fs(self)->reg_top;
            if (self->with_count >= 16) {
                compiler_fail(self, STR("too many nested with statements"));
                return;
            }
            compiler_fs(self)->scope_depth += 1;
            uint32_t index = compiler_fs(self)->local_count;
            uint8_t wr = compiler_add_local(self, 0xFFFFFF00u + self->with_count, true);
            compiler_compile_expr_into(self, wr);
            compiler_expect(self, TK_RPAREN, STR("expected ')' after with"));
            compiler_emit(self, enc_abc(OP_TO_OBJECT, wr, 0, 0));
            WithScope *w = &self->with_scopes[checked_index(self->with_count++, 16)];
            w->owner = self->sp;
            w->index = index;
            w->spills = compiler_fs(self)->spill_count;
            compiler_compile_stmt(self, STMT_SINGLE);
            self->with_count -= 1;
            compiler_emit(self, enc_abc(OP_CLOSE_UPVALS, wr, 0, 0));
            compiler_pop_scope_locals(self);
            compiler_fs(self)->scope_depth -= 1;
            compiler_free_regs_to(self, mark);
        } else if (self->cur.kind == TK_DO) {
            uint32_t do_label = self->pending_label;
            self->pending_label = 0xFFFFFFFFu;
            compiler_next_token(self);
            uint32_t body_start = compiler_cur_code_len(self);
            self->pending_label = do_label;
            compiler_push_loop(self, 0);
            compiler_compile_stmt(self, STMT_SINGLE);
            uint32_t cond_pc = compiler_cur_code_len(self);
            compiler_expect(self, TK_WHILE, STR("expected 'while' after do body"));
            compiler_expect(self, TK_LPAREN, STR("expected '(' after while"));
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t cr = compiler_alloc_reg(self);
            compiler_compile_expr_into(self, cr);
            compiler_expect(self, TK_RPAREN, STR("expected ')' after do-while condition"));
            if (self->cur.kind == TK_SEMI) {
                compiler_next_token(self);
            }
            int32_t back = (int32_t)body_start - ((int32_t)compiler_cur_code_len(self) + 1);
            compiler_emit(self, enc_asbx(OP_JMP_TRUE, cr, back));
            compiler_free_regs_to(self, mark);
            compiler_pop_loop(self, compiler_cur_code_len(self), cond_pc);
        } else if (self->cur.kind == TK_THROW) {
            int32_t throw_line = self->cur.line;
            compiler_next_token(self);
            if (self->cur.line != self->cur.before) {
                compiler_fail(self, STR("line terminator after throw"));
                return;
            }
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t er = compiler_alloc_reg(self);
            compiler_compile_expr_into(self, er);
            compiler_finish_statement(self);
            int32_t saved_line = self->cur.line;
            self->cur.line = throw_line;
            compiler_emit(self, enc_abc(OP_THROW, er, 0, 0));
            self->cur.line = saved_line;
            compiler_free_regs_to(self, mark);
        } else if (self->cur.kind == TK_LET || self->cur.kind == TK_CONST || self->cur.kind == TK_VAR) {
            bool is_c = self->cur.kind == TK_CONST;
            bool is_v = self->cur.kind == TK_VAR;
            compiler_next_token(self);
            while (!self->has_error) {
                if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
                    uint32_t pat_pos = self->cur.start;
                    int32_t pat_line = self->cur.line;
                    int32_t depth = 1;
                    compiler_next_token(self);
                    while (depth > 0 && self->cur.kind != TK_EOF) {
                        if (self->cur.kind == TK_LBRACK || self->cur.kind == TK_LBRACE) {
                            depth += 1;
                        } else if (self->cur.kind == TK_RBRACK || self->cur.kind == TK_RBRACE) {
                            depth -= 1;
                        }
                        compiler_next_token(self);
                    }
                    compiler_expect(self, TK_ASSIGN, STR("expected '=' in destructuring declaration"));
                    uint8_t dmark = compiler_fs(self)->reg_top;
                    uint8_t src_r = compiler_alloc_reg(self);
                    compiler_compile_assign_into(self, src_r);
                    uint32_t after_pos = self->pos;
                    int32_t after_line = self->line;
                    Token after_tok = {.line = 1, .before = 1};
                    token_copy_from(&after_tok, &self->cur);
                    bool after_ce = self->prev_can_end_expr;
                    self->pos = pat_pos;
                    self->line = pat_line;
                    compiler_next_token(self);
                    if (is_v) {
                        compiler_compile_assign_pattern(self, src_r);
                    } else {
                        compiler_compile_binding_pattern(self, src_r, is_c);
                    }
                    self->pos = after_pos;
                    self->line = after_line;
                    token_copy_from(&self->cur, &after_tok);
                    self->prev_can_end_expr = after_ce;
                    compiler_free_regs_to(self, dmark);
                } else {
                    if (!compiler_binding_identifier(self, is_v)) {
                        compiler_fail(self, STR("expected variable identifier"));
                        return;
                    }
                    uint32_t atom = compiler_current_atom(self);
                    compiler_next_token(self);
                    bool has_init = self->cur.kind == TK_ASSIGN;
                    if (is_c && !has_init) {
                        compiler_fail(self, STR("const requires an initializer"));
                        return;
                    }
                    int32_t ex = is_v
                                     ? compiler_find_local(self, atom)
                                     : compiler_find_local_at_depth(self, atom, compiler_fs(self)->scope_depth);
                    // Default and destructured parameters use TDZ slots at
                    // depth zero. A var in the body may redeclare them.
                    if (is_v && ex >= 0 &&
                        compiler_fs(self)->locals[checked_index((uint32_t)ex, 240)].lexical &&
                        compiler_fs(self)->locals[checked_index((uint32_t)ex, 240)].depth != 0) {
                        compiler_fail(self, STR("var redeclares lexical binding"));
                        return;
                    }
                    // A top-level var stays in the script environment even inside a block.
                    bool global = self->sp == 0 && (is_v || compiler_fs(self)->scope_depth == 0) && ex < 0 &&
                                  (self->is_eval_mode || module_find_global(self->mod, atom) >= 0);
                    bool spill =
                        ex < 0 && !global &&
                        (compiler_find_spill_in(self, self->sp, atom) || compiler_fs(self)->local_count >= 180);
                    if (!global && !spill && ex < 0) {
                        compiler_add_local(self, atom, is_c);
                        ex = compiler_find_local(self, atom);
                    }
                    if (spill && !compiler_find_spill_in(self, self->sp, atom)) {
                        compiler_add_spill(self, atom, is_c);
                    }
                    if (has_init || !is_v) {
                        uint8_t mark = compiler_fs(self)->reg_top;
                        uint8_t env = is_v ? compiler_with_reference(self, atom) : 255;
                        uint8_t tr = compiler_alloc_reg(self);
                        uint32_t start = compiler_cur_code_len(self);
                        if (has_init) {
                            compiler_next_token(self);
                            compiler_compile_named_assign(self, tr, atom);
                        } else {
                            compiler_emit(self, enc_abc(OP_LOAD_PRIM, tr, 0, 0));
                        }
                        if (env != 255) {
                            compiler_store_reference(self, atom, tr, env);
                        } else if (global) {
                            uint16_t gidx = module_intern_global(self->mod, atom);
                            compiler_emit(self, enc_abx(is_v ? OP_SET_GLOBAL : OP_INIT_GLOBAL, tr, gidx));
                        } else {
                            compiler_init_local(self, atom, ex, tr, start);
                            compiler_finish_binding(self, atom);
                        }
                        compiler_free_regs_to(self, mark);
                    }
                }
                if (self->cur.kind == TK_COMMA) {
                    compiler_next_token(self);
                    continue;
                }
                break;
            }
            compiler_finish_statement(self);
        } else if (self->cur.kind == TK_IF) {
            compiler_next_token(self);
            compiler_expect(self, TK_LPAREN, STR("expected '(' after if"));
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t cr = compiler_alloc_reg(self);
            uint32_t first = compiler_cur_code_len(self);
            compiler_compile_expr_into(self, cr);
            cr = compiler_read_operand(self, first, cr);
            compiler_expect(self, TK_RPAREN, STR("expected ')' after if condition"));
            uint32_t jf = compiler_emit(self, enc_asbx(OP_JMP_FALSE, cr, 0));
            compiler_free_regs_to(self, mark);
            compiler_compile_stmt(self, STMT_BRANCH);
            if (self->cur.kind == TK_ELSE) {
                compiler_next_token(self);
                uint32_t jend = compiler_emit(self, enc_asbx(OP_JMP, 0, 0));
                compiler_patch_jmp(self, jf, compiler_cur_code_len(self));
                compiler_compile_stmt(self, STMT_BRANCH);
                compiler_patch_jmp(self, jend, compiler_cur_code_len(self));
            } else {
                compiler_patch_jmp(self, jf, compiler_cur_code_len(self));
            }
        } else if (self->cur.kind == TK_WHILE) {
            uint32_t wh_label = self->pending_label;
            self->pending_label = 0xFFFFFFFFu;
            compiler_next_token(self);
            uint32_t loop_start = compiler_cur_code_len(self);
            compiler_expect(self, TK_LPAREN, STR("expected '(' after while"));
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t cr = compiler_alloc_reg(self);
            uint32_t first = compiler_cur_code_len(self);
            compiler_compile_expr_into(self, cr);
            cr = compiler_read_operand(self, first, cr);
            compiler_expect(self, TK_RPAREN, STR("expected ')' after while condition"));
            uint32_t exit_jmp = compiler_emit(self, enc_asbx(OP_JMP_FALSE, cr, 0));
            compiler_free_regs_to(self, mark);
            self->pending_label = wh_label;
            compiler_push_loop(self, loop_start);
            compiler_compile_stmt(self, STMT_SINGLE);
            int32_t back = (int32_t)loop_start - ((int32_t)compiler_cur_code_len(self) + 1);
            compiler_emit(self, enc_asbx(OP_JMP, 0, back));
            uint32_t end_pc = compiler_cur_code_len(self);
            compiler_patch_jmp(self, exit_jmp, end_pc);
            compiler_pop_loop(self, end_pc, loop_start);
        } else if (self->cur.kind == TK_FOR) {
            compiler_compile_for_stmt(self);
        } else if (self->cur.kind == TK_BREAK) {
            int32_t brk_line = self->cur.line;
            compiler_next_token(self);
            uint32_t lbl = 0xFFFFFFFFu;
            if (self->cur.kind == TK_IDENT && self->cur.line == brk_line) {
                lbl = compiler_current_atom(self);
                compiler_next_token(self);
            }
            if (self->cur.kind == TK_SEMI) {
                compiler_next_token(self);
            }
            int32_t li = compiler_find_loop_for_jump(self, true, lbl);
            if (li < 0) {
                compiler_fail(self, STR("break outside loop/switch"));
                return;
            }
            compiler_record_jump(self, (uint32_t)li, true);
        } else if (self->cur.kind == TK_CONTINUE) {
            int32_t cont_line = self->cur.line;
            compiler_next_token(self);
            uint32_t lbl = 0xFFFFFFFFu;
            if (self->cur.kind == TK_IDENT && self->cur.line == cont_line) {
                lbl = compiler_current_atom(self);
                compiler_next_token(self);
            }
            if (self->cur.kind == TK_SEMI) {
                compiler_next_token(self);
            }
            int32_t li = compiler_find_loop_for_jump(self, false, lbl);
            if (li < 0) {
                compiler_fail(self, STR("continue outside loop"));
                return;
            }
            compiler_record_jump(self, (uint32_t)li, false);
        } else if (self->cur.kind == TK_RETURN) {
            int32_t ret_line = self->cur.line;
            if (compiler_fs(self)->class_initializer) {
                compiler_fail(self, STR("return in class static block"));
                return;
            }
            if (compiler_fs(self)->module_slot != 0) {
                compiler_fail(self, STR("return at module top level"));
                return;
            }
            compiler_next_token(self);
            if (self->cur.kind == TK_SEMI || self->cur.kind == TK_RBRACE || self->cur.kind == TK_EOF ||
                self->cur.line > ret_line) {
                if (self->cur.kind == TK_SEMI) {
                    compiler_next_token(self);
                }
                compiler_emit_return(self, 255);
            } else {
                uint8_t mark = compiler_fs(self)->reg_top;
                uint8_t rr = compiler_alloc_reg(self);
                compiler_compile_expr_into(self, rr);
                compiler_finish_statement(self);
                if (compiler_fs(self)->is_async && compiler_fs(self)->is_generator) {
                    compiler_emit(self, enc_abc(OP_AWAIT, rr, rr, 0));
                }
                compiler_emit_return(self, rr);
                compiler_free_regs_to(self, mark);
            }
        } else if (self->cur.kind == TK_FUNC) {
            if (self->sp == 0 && compiler_fs(self)->scope_depth == 0) {
                compiler_skip_function_decl(self, false);
            } else if (!compiler_try_jump_hoisted_nested_fn(self, self->cur.start)) {
                compiler_compile_nested_fn_decl(self, false);
            }
        } else if (self->cur.kind == TK_EXPORT) {
            compiler_fail(self, STR("unexpected export declaration in script"));
        } else {
            if (compiler_try_label(self, context == STMT_BRANCH || context == STMT_SINGLE)) {
                return;
            }
            if (compiler_is_cur_async(self)) {
                uint32_t sp2 = self->pos;
                int32_t sl2 = self->line;
                Token st2 = {.line = 1, .before = 1};
                token_copy_from(&st2, &self->cur);
                bool sce2 = self->prev_can_end_expr;
                compiler_next_token(self);
                if (self->cur.kind == TK_FUNC && self->cur.line == st2.line) {
                    if (single) {
                        compiler_fail(self, STR("async declaration requires a block"));
                        return;
                    }
                    if (self->sp == 0 && compiler_fs(self)->scope_depth == 0) {
                        compiler_skip_function_decl(self, false);
                    } else if (!compiler_try_jump_hoisted_nested_fn(self, self->cur.start)) {
                        compiler_compile_nested_fn_decl(self, true);
                    }
                    return;
                }
                self->pos = sp2;
                self->line = sl2;
                token_copy_from(&self->cur, &st2);
                self->prev_can_end_expr = sce2;
            }
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t tmp = compiler_alloc_reg(self);
            uint32_t start = compiler_cur_code_len(self);
            compiler_compile_expr_into(self, tmp);
            FuncScope *f = compiler_fs(self);
            if (f->eval_result != 255) {
                compiler_emit(self, enc_abc(OP_MOV, f->eval_result, tmp, 0));
            } else if (!self->has_error && f->code_len > start) {
                uint32_t last = f->code_len - 1;
                uint32_t ins = f->code_buf[last];
                if (dec_op(ins) == OP_MOV && dec_a(ins) == tmp) {
                    f->code_buf[last] = enc_abc(OP_NOP, 0, 0, 0);
                }
            }
            compiler_free_regs_to(self, mark);
            compiler_finish_statement(self);
        }
    }
}

static void compiler_skip_function_decl(Compiler *self, bool scanning) {
    bool prev_skip = self->skip_num_parse;
    self->skip_num_parse = true;
    compiler_next_token(self);
    if (self->cur.kind == TK_STAR) {
        compiler_next_token(self);
    }
    if (self->cur.kind == TK_IDENT) {
        compiler_next_token(self);
    } else if (!scanning) {
        self->skip_num_parse = prev_skip;
        compiler_fail(self, STR("expected function name"));
        return;
    }
    if (self->cur.kind == TK_LPAREN) {
        int32_t pd = 1;
        compiler_next_token(self);
        while (pd > 0 && self->cur.kind != TK_EOF) {
            if (self->cur.kind == TK_LPAREN) {
                pd += 1;
            } else if (self->cur.kind == TK_RPAREN) {
                pd -= 1;
            }
            compiler_next_token(self);
        }
    }
    if (self->cur.kind == TK_LBRACE) {
        int32_t depth = 1;
        compiler_next_token(self);
        while (depth > 0 && self->cur.kind != TK_EOF) {
            if (self->cur.kind == TK_BACKTICK) {
                compiler_skip_template_literal(self);
                compiler_next_token(self);
                continue;
            }
            if (self->cur.kind == TK_LBRACE) {
                depth += 1;
            } else if (self->cur.kind == TK_RBRACE) {
                depth -= 1;
            }
            compiler_next_token(self);
        }
    }
    self->skip_num_parse = prev_skip;
}

XJS_LOCAL void compiler_skip_template_literal(Compiler *self) {
    while (self->pos < self->src_len) {
        uint8_t ch = self->src[self->pos];
        if (ch == (uint8_t)'`') {
            self->pos += 1;
            return;
        }
        if (ch == (uint8_t)'\\' && self->pos + 1 < self->src_len) {
            self->pos += 2;
            continue;
        }
        if (ch == (uint8_t)'$' && self->pos + 1 < self->src_len && self->src[self->pos + 1] == (uint8_t)'{') {
            self->pos += 2;
            int32_t d = 1;
            compiler_next_token(self);
            while (d > 0 && self->cur.kind != TK_EOF) {
                if (self->cur.kind == TK_BACKTICK) {
                    compiler_skip_template_literal(self);
                    compiler_next_token(self);
                    continue;
                }
                if (self->cur.kind == TK_LBRACE) {
                    d += 1;
                } else if (self->cur.kind == TK_RBRACE) {
                    d -= 1;
                    if (d == 0) {
                        break;
                    }
                }
                compiler_next_token(self);
            }
            continue;
        }
        if (ch == (uint8_t)'\n') {
            self->line += 1;
        }
        self->pos += 1;
    }
}

static void compiler_hoist_functions(Compiler *self) {
    bool prev_skip = self->skip_num_parse;
    self->skip_num_parse = true;
    self->pos = 0;
    self->line = 1;
    self->prev_can_end_expr = false;
    compiler_next_token(self);
    int32_t brace_depth = 0;
    int32_t paren_depth = 0;
    int32_t brack_depth = 0;
    int32_t prev_kind = TK_SEMI;
    uint32_t conditional_depth = 0;
    while (self->cur.kind != TK_EOF && !self->has_error) {
        if (self->cur.kind == TK_BACKTICK) {
            compiler_skip_template_literal(self);
            prev_kind = TK_STR;
            compiler_next_token(self);
            continue;
        }
        if ((brace_depth | paren_depth | brack_depth) != 0) {
            int32_t k = self->cur.kind;
            if (k == TK_LBRACE) {
                brace_depth += 1;
            } else if (k == TK_RBRACE && brace_depth > 0) {
                brace_depth -= 1;
            } else if (k == TK_LPAREN) {
                paren_depth += 1;
            } else if (k == TK_RPAREN && paren_depth > 0) {
                paren_depth -= 1;
            } else if (k == TK_LBRACK) {
                brack_depth += 1;
            } else if (k == TK_RBRACK && brack_depth > 0) {
                brack_depth -= 1;
            }
            prev_kind = k;
            compiler_next_token(self);
            continue;
        }
        bool can_decl = prev_kind != TK_ASSIGN && prev_kind != TK_COMMA && prev_kind != TK_COLON &&
                        prev_kind != TK_RETURN && prev_kind != TK_QUEST && prev_kind != TK_OR &&
                        prev_kind != TK_AND && prev_kind != TK_QUEST_QUEST && prev_kind != TK_NOT &&
                        prev_kind != TK_PLUS && prev_kind != TK_MINUS && prev_kind != TK_VOID &&
                        prev_kind != TK_TYPEOF && prev_kind != TK_NEW;
        bool at_top = can_decl;
        uint32_t fn_start = self->cur.start;
        bool is_async_hoist = false;
        if (compiler_is_cur_async(self)) {
            uint32_t sp2 = self->pos;
            int32_t sl2 = self->line;
            Token st2 = {.line = 1, .before = 1};
            token_copy_from(&st2, &self->cur);
            bool sce2 = self->prev_can_end_expr;
            compiler_next_token(self);
            if (self->cur.kind == TK_FUNC && self->cur.line == st2.line) {
                // Skip an async expression as a unit. Its function name
                // does not introduce a second, synchronous declaration.
                if (!at_top) {
                    compiler_skip_function_decl(self, true);
                    prev_kind = TK_RBRACE;
                    continue;
                }
                is_async_hoist = true;
            } else {
                self->pos = sp2;
                self->line = sl2;
                token_copy_from(&self->cur, &st2);
                self->prev_can_end_expr = sce2;
            }
        }
        if (at_top && self->cur.kind == TK_FUNC) {
            uint32_t fn_sp = self->pos;
            int32_t fn_sl = self->line;
            Token fn_st = {.line = 1, .before = 1};
            token_copy_from(&fn_st, &self->cur);
            bool fn_sce = self->prev_can_end_expr;
            compiler_next_token(self);
            bool is_gen = false;
            if (self->cur.kind == TK_STAR) {
                is_gen = true;
                compiler_next_token(self);
            }
            if (self->cur.kind != TK_IDENT) {
                // Anonymous function expression (not a declaration) — restore and skip
                self->pos = fn_sp;
                self->line = fn_sl;
                token_copy_from(&self->cur, &fn_st);
                self->prev_can_end_expr = fn_sce;
                prev_kind = self->cur.kind;
                compiler_next_token(self);
                continue;
            }
            uint32_t fname = compiler_current_atom(self);
            compiler_next_token(self);
            compiler_expect(self, TK_LPAREN, STR("expected '('"));
            uint32_t hidx = self->hoisted_count;
            if (hidx >= self->hoisted_cap) {
                uint32_t ncap = self->hoisted_cap == 0 ? 64 : self->hoisted_cap * 2;
                void *np = realloc((void *)self->hoisted, (size_t)ncap * sizeof(HoistedFn));
                if (np == NULL) {
                    self->skip_num_parse = prev_skip;
                    compiler_fail(self, STR("out of memory"));
                    return;
                }
                self->hoisted = (HoistedFn *)np;
                self->hoisted_cap = ncap;
            }
            self->hoisted[hidx].source_start = fn_start;
            self->hoisted[hidx].atom = fname;
            self->hoisted[hidx].is_async = is_async_hoist;
            self->hoisted[hidx].is_generator = is_gen;
            uint8_t total = 0;
            uint8_t arity = 0;
            bool has_rest = false;
            compiler_parse_param_list(self, &self->hoisted[hidx].params[0], &total, &arity, &has_rest);
            self->hoisted[hidx].total_params = total;
            self->hoisted[hidx].arity = arity;
            self->hoisted[hidx].has_rest = has_rest;
            compiler_expect(self, TK_RPAREN, STR("expected ')'"));
            if (self->cur.kind != TK_LBRACE) {
                self->skip_num_parse = prev_skip;
                compiler_fail(self, STR("expected '{'"));
                return;
            }
            self->hoisted[hidx].body_pos = self->cur.start;
            self->hoisted[hidx].body_line = self->cur.line;
            uint16_t pflags =
                (uint16_t)(((is_async_hoist ? FN_FLAG_ASYNC : 0) | (has_rest ? FN_FLAG_HAS_REST : 0)) |
                           (is_gen ? FN_FLAG_GENERATOR : 0));
            self->hoisted[hidx].proto_idx = module_add_proto(self->mod, fname, arity, pflags);
            self->hoisted_count += 1;
            int32_t d = 1;
            compiler_next_token(self);
            while (d > 0 && self->cur.kind != TK_EOF) {
                if (self->cur.kind == TK_BACKTICK) {
                    compiler_skip_template_literal(self);
                    compiler_next_token(self);
                    continue;
                }
                if (self->cur.kind == TK_LBRACE) {
                    d += 1;
                } else if (self->cur.kind == TK_RBRACE) {
                    d -= 1;
                }
                compiler_next_token(self);
            }
            continue;
        }
        if (self->cur.kind == TK_LBRACE) {
            brace_depth += 1;
        } else if (self->cur.kind == TK_RBRACE && brace_depth > 0) {
            brace_depth -= 1;
        } else if (self->cur.kind == TK_LPAREN) {
            paren_depth += 1;
        } else if (self->cur.kind == TK_RPAREN && paren_depth > 0) {
            paren_depth -= 1;
        } else if (self->cur.kind == TK_LBRACK) {
            brack_depth += 1;
        } else if (self->cur.kind == TK_RBRACK && brack_depth > 0) {
            brack_depth -= 1;
        }
        prev_kind = compiler_preceding_token(self, brace_depth == 0 && paren_depth == 0 && brack_depth == 0,
                                             &conditional_depth);
        compiler_next_token(self);
    }
    self->skip_num_parse = prev_skip;
}

XJS_LOCAL bool compiler_compile(Compiler *self, SharedModule *m, const uint8_t *src, uint32_t len) {
    self->src = src;
    self->src_len = len;
    self->mod = m;
    self->first_constant = m->consts_len;
    self->source_atom = 0xFFFFFFFFu;
    self->has_error = false;
    self->error_pos = 0;
    self->hoisted_count = 0;
    self->sp = -1;
    self->with_count = 0;
    self->class_priv_depth = 0;
    self->pending_label = 0xFFFFFFFFu;
    self->prev_can_end_expr = false;
    self->skip_num_parse = false;
    self->err_msg[0] = '\0';
    self->atom_length = module_intern_cstr(m, STR("length"));
    self->atom_byteLength = module_intern_cstr(m, STR("byteLength"));
    self->atom_push = module_intern_cstr(m, STR("push"));
    self->atom_Array = module_intern_cstr(m, STR("Array"));
    self->atom_isArray = module_intern_cstr(m, STR("isArray"));
    self->atom_Uint8Array = module_intern_cstr(m, STR("Uint8Array"));
    self->atom_Int32Array = module_intern_cstr(m, STR("Int32Array"));
    self->atom_Uint32Array = module_intern_cstr(m, STR("Uint32Array"));
    self->atom_Float32Array = module_intern_cstr(m, STR("Float32Array"));
    self->atom_Float64Array = module_intern_cstr(m, STR("Float64Array"));
    self->atom_Object = module_intern_cstr(m, STR("Object"));
    // Standalone bundles start without an Object.prototype. Hosts that
    // install Object must bypass inherited setters in every initializer.
    self->inherited_object_properties = module_find_global(m, self->atom_Object) >= 0;
    self->atom_keys = module_intern_cstr(m, STR("keys"));
    self->atom_freeze = module_intern_cstr(m, STR("freeze"));
    self->atom_Math = module_intern_cstr(m, STR("Math"));
    self->atom_sqrt = module_intern_cstr(m, STR("sqrt"));
    self->atom_round = module_intern_cstr(m, STR("round"));
    self->atom_floor = module_intern_cstr(m, STR("floor"));
    self->atom_abs = module_intern_cstr(m, STR("abs"));
    self->atom_min = module_intern_cstr(m, STR("min"));
    self->atom_max = module_intern_cstr(m, STR("max"));
    self->atom_JSON = module_intern_cstr(m, STR("JSON"));
    self->atom_stringify = module_intern_cstr(m, STR("stringify"));
    self->atom_parse = module_intern_cstr(m, STR("parse"));
    self->atom_print = module_intern_cstr(m, STR("print"));
    self->atom_console = module_intern_cstr(m, STR("console"));
    self->atom_log = module_intern_cstr(m, STR("log"));
    self->atom_native_inc = module_intern_cstr(m, STR("__native_inc"));
    self->atom_bin_count = module_intern_cstr(m, STR("__bin_count"));
    self->atom_bin_field = module_intern_cstr(m, STR("__bin_field"));
    self->atom_constructor = module_intern_cstr(m, STR("constructor"));
    self->atom_includes = module_intern_cstr(m, STR("includes"));
    self->atom_indexOf = module_intern_cstr(m, STR("indexOf"));
    self->atom_slice = module_intern_cstr(m, STR("slice"));
    self->atom_startsWith = module_intern_cstr(m, STR("startsWith"));
    self->atom_endsWith = module_intern_cstr(m, STR("endsWith"));
    self->atom_charCodeAt = module_intern_cstr(m, STR("charCodeAt"));
    self->atom_split = module_intern_cstr(m, STR("split"));
    self->atom_join = module_intern_cstr(m, STR("join"));
    self->atom_pop = module_intern_cstr(m, STR("pop"));
    self->atom_fill = module_intern_cstr(m, STR("fill"));
    self->atom_map = module_intern_cstr(m, STR("map"));
    self->atom_filter = module_intern_cstr(m, STR("filter"));
    self->atom_forEach = module_intern_cstr(m, STR("forEach"));
    self->atom_reduce = module_intern_cstr(m, STR("reduce"));
    self->atom_then = module_intern_cstr(m, STR("then"));
    self->atom_catch = module_intern_cstr(m, STR("catch"));
    self->atom_finally = module_intern_cstr(m, STR("finally"));
    self->atom_get = module_intern_cstr(m, STR("get"));
    self->atom_set = module_intern_cstr(m, STR("set"));
    self->atom_has = module_intern_cstr(m, STR("has"));
    self->atom_delete = module_intern_cstr(m, STR("delete"));
    self->atom_clear = module_intern_cstr(m, STR("clear"));
    self->atom_add = module_intern_cstr(m, STR("add"));
    self->atom_size = module_intern_cstr(m, STR("size"));
    self->atom_Promise = module_intern_cstr(m, STR("Promise"));
    self->atom_resolve = module_intern_cstr(m, STR("resolve"));
    self->atom_reject = module_intern_cstr(m, STR("reject"));
    self->atom_all = module_intern_cstr(m, STR("all"));
    self->atom_race = module_intern_cstr(m, STR("race"));
    self->atom_queueMicrotask = module_intern_cstr(m, STR("queueMicrotask"));
    self->atom_Map = module_intern_cstr(m, STR("Map"));
    self->atom_Set = module_intern_cstr(m, STR("Set"));
    self->atom_arguments = module_intern_cstr(m, STR("arguments"));
    uint32_t entry_atom = module_intern_cstr(m, STR("<main>"));
    uint32_t entry_proto = module_add_proto(m, entry_atom, 0, 0);
    m->entry_proto = entry_proto;
    self->pos = 0;
    self->line = 1;
    compiler_next_token(self);
    self->script_strict = self->inherited_strict || compiler_strict_directive(self, false);
    if (!self->script_strict && self->script_start < len) {
        self->pos = self->script_start;
        self->prev_can_end_expr = false;
        compiler_next_token(self);
        self->script_strict = compiler_strict_directive(self, false);
        self->pos = 0;
        self->line = 1;
        self->prev_can_end_expr = false;
        compiler_next_token(self);
    }
    compiler_hoist_functions(self);
    if (self->has_error) {
        compiler_free_compile_state(self);
        return false;
    }
    for (uint32_t i = 0; i < self->hoisted_count; i++) {
        HoistedFn *hf = &self->hoisted[i];
        if (!compiler_push_fn_scope(self, hf->proto_idx, hf->atom, 0xFFFFFFFFu, hf->arity)) {
            compiler_free_compile_state(self);
            return false;
        }
        compiler_fs(self)->is_async = hf->is_async;
        compiler_fs(self)->is_generator = hf->is_generator;
        compiler_fs(self)->has_rest = hf->has_rest;
        self->pos = hf->body_pos;
        self->line = hf->body_line;
        compiler_next_token(self);
        compiler_check_params(self, &hf->params[0], hf->total_params, false);
        // A top-level declaration name uses the script's [Await]
        // context even when its body is async.
        if (!compiler_match_atom(self, hf->atom, STR("await"))) {
            compiler_check_strict_name(self, hf->atom, false);
        }
        if (compiler_declare_params(self, &hf->params[0], hf->total_params) && !self->has_error) {
            compiler_emit_param_defaults(self, &hf->params[0], hf->total_params);
        }
        compiler_compile_function_block(self);
        if (self->has_error) {
            compiler_free_compile_state(self);
            return false;
        }
        compiler_finish_and_pop_fn_scope(self, hf->source_start, hf->body_line);
        compiler_set_function_length(self, hf->proto_idx, &hf->params[0], hf->total_params);
    }
    if (!compiler_push_fn_scope(self, entry_proto, entry_atom, 0xFFFFFFFFu, 0)) {
        compiler_free_compile_state(self);
        return false;
    }
    self->pos = 0;
    self->line = 1;
    self->prev_can_end_expr = false;
    compiler_next_token(self);
    // Check every global function before a preceding var can create a
    // property observable after failed declaration instantiation.
    if (self->is_eval_mode) {
        for (uint32_t i = 0; i < self->hoisted_count; i++) {
            uint16_t slot = module_intern_global(self->mod, self->hoisted[i].atom);
            compiler_emit(self, enc_abx(OP_DECLARE_GLOBAL, BIND_CHECK_FN, slot));
        }
    }
    compiler_prescan_bindings(self, true, true);
    // In a persistent host each script gets a new entry frame. Publish its
    // function declarations before the first statement, in source order.
    // Later scripts and existing functions must read the current binding.
    if (self->is_eval_mode && self->hoisted_count != 0 && !self->has_error) {
        uint8_t mark = compiler_fs(self)->reg_top;
        uint8_t reg = compiler_alloc_reg(self);
        for (uint32_t i = 0; i < self->hoisted_count && !self->has_error; i++) {
            HoistedFn *hf = &self->hoisted[i];
            uint16_t slot = module_intern_global(self->mod, hf->atom);
            uint32_t k = compiler_constant(self, val_func(hf->proto_idx));
            compiler_emit(self, enc_abx(OP_DECLARE_GLOBAL, self->eval_code ? BIND_EVAL_VAR : BIND_VAR, slot));
            compiler_emit_constant(self, OP_LOADK, reg, k);
            compiler_emit(self, enc_abx(OP_SET_GLOBAL, reg, slot));
        }
        compiler_free_regs_to(self, mark);
    }
    uint8_t last_expr_reg = 255;
    if (self->is_eval_mode) {
        last_expr_reg = compiler_add_local(self, 0xFFFFFFFFu, false);
        compiler_fs(self)->eval_result = last_expr_reg;
        compiler_clear_completion(self);
    }
    while (self->cur.kind != TK_EOF && !self->has_error) {
        if (self->is_eval_mode) {
            compiler_compile_stmt(self, STMT_LIST);
            continue;
        }
        if (self->cur.kind == TK_FUNC) {
            compiler_skip_function_decl(self, false);
            continue;
        }
        if (compiler_is_cur_async(self)) {
            uint32_t sp2 = self->pos;
            int32_t sl2 = self->line;
            Token st2 = {.line = 1, .before = 1};
            token_copy_from(&st2, &self->cur);
            bool sce2 = self->prev_can_end_expr;
            compiler_next_token(self);
            if (self->cur.kind == TK_FUNC && self->cur.line == st2.line) {
                compiler_skip_function_decl(self, false);
                continue;
            }
            self->pos = sp2;
            self->line = sl2;
            token_copy_from(&self->cur, &st2);
            self->prev_can_end_expr = sce2;
        }
        if (compiler_try_label(self, false)) {
            last_expr_reg = 255;
            continue;
        }
        if (self->cur.kind == TK_LET || self->cur.kind == TK_CONST || self->cur.kind == TK_VAR ||
            self->cur.kind == TK_CLASS || self->cur.kind == TK_TRY || self->cur.kind == TK_THROW ||
            self->cur.kind == TK_IF || self->cur.kind == TK_WHILE || self->cur.kind == TK_FOR ||
            self->cur.kind == TK_DO || self->cur.kind == TK_SWITCH || self->cur.kind == TK_WITH ||
            self->cur.kind == TK_DEBUGGER || self->cur.kind == TK_IMPORT || self->cur.kind == TK_EXPORT ||
            self->cur.kind == TK_LBRACE || self->cur.kind == TK_RETURN || self->cur.kind == TK_SEMI) {
            last_expr_reg = 255;
            compiler_compile_stmt(self, STMT_LIST);
        } else {
            uint8_t mark = compiler_fs(self)->reg_top;
            uint8_t r = compiler_alloc_reg(self);
            compiler_compile_expr_into(self, r);
            compiler_finish_statement(self);
            last_expr_reg = r;
            if (self->cur.kind != TK_EOF) {
                compiler_free_regs_to(self, mark);
            }
        }
    }
    if (self->has_error) {
        compiler_free_compile_state(self);
        return false;
    }
    if (last_expr_reg != 255) {
        compiler_emit(self, enc_abc(OP_RET, last_expr_reg, 0, 0));
    }
    compiler_finish_and_pop_fn_scope(self, 0xFFFFFFFFu, 1);
    if (m->oom) {
        self->oom = true;
        self->has_error = true;
    }
    bool result = !self->has_error;
    compiler_free_compile_state(self);
    return result;
}

// Incremental compilation onto an existing SharedModule (for persistent C host `xjs_eval`)
XJS_LOCAL bool compiler_compile_eval(Compiler *self, SharedModule *m, const uint8_t *src, uint32_t len) {
    self->is_eval_mode = true;
    bool prev_oom = m->oom;
    m->oom = false;
    uint32_t entry = m->entry_proto;
    uint32_t protos = m->protos_len;
    uint32_t code = m->code_len;
    uint32_t consts = m->consts_len;
    uint32_t upvals = m->upvals_len;
    uint32_t ics = m->ic_total;
    uint32_t globals = m->globals_len;
    if (compiler_compile(self, m, src, len)) {
        return true;
    }
    if (m->oom) {
        self->oom = true;
    }
    m->oom = prev_oom;
    // Failed incremental parses must not consume executable slots.
    // Atoms remain interned because running code can refer to them.
    m->entry_proto = entry;
    m->protos_len = protos;
    m->code_len = code;
    m->consts_len = consts;
    m->upvals_len = upvals;
    m->ic_total = ics;
    m->globals_len = globals;
    return false;
}
#endif
