/*
 * XJS Engine
 * src/core/compiler.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_COMPILER_H
#define XJS_CORE_COMPILER_H

enum TokenKind {
    // ─── Token Kinds ──────────────────────────────────────────────────────────────
    TK_EOF = 0,
    TK_INT = 1,
    TK_FLOAT = 2,
    TK_STR = 3,
    TK_IDENT = 4,
    TK_PRIV_IDENT = 5,
    TK_BIGINT = 6,
    TK_REGEX = 7,
    TK_LET = 10,
    TK_CONST = 11,
    TK_VAR = 12,
    TK_FUNC = 13,
    TK_RETURN = 14,
    TK_IF = 15,
    TK_ELSE = 16,
    TK_WHILE = 17,
    TK_FOR = 18,
    TK_BREAK = 19,
    TK_CONTINUE = 20,
    TK_TRUE = 21,
    TK_FALSE = 22,
    TK_NULL = 23,
    TK_UNDEFINED = 24,
    TK_TYPEOF = 25,
    TK_NEW = 26,
    TK_CLASS = 27,
    TK_EXTENDS = 28,
    TK_THIS = 29,
    TK_SUPER = 90,
    TK_INSTANCEOF = 91,
    TK_TRY = 92,
    TK_CATCH = 93,
    TK_FINALLY = 94,
    TK_THROW = 95,
    TK_AWAIT = 96,
    TK_BACKTICK = 97,
    TK_QUEST_QUEST = 98,
    TK_QUEST_DOT = 99,
    TK_DOTDOTDOT = 100,
    TK_IN = 101,
    TK_DELETE = 102,
    TK_VOID = 103,
    TK_SWITCH = 104,
    TK_CASE = 105,
    TK_DEFAULT = 106,
    TK_DO = 107,
    TK_YIELD = 108,
    TK_WITH = 109,
    TK_DEBUGGER = 110,
    TK_IMPORT = 111,
    TK_EXPORT = 112,
    TK_LPAREN = 30,
    TK_RPAREN = 31,
    TK_LBRACE = 32,
    TK_RBRACE = 33,
    TK_LBRACK = 34,
    TK_RBRACK = 35,
    TK_COMMA = 36,
    TK_SEMI = 37,
    TK_COLON = 38,
    TK_DOT = 39,
    TK_QUEST = 40,
    TK_ARROW = 41,
    TK_PLUS = 50,
    TK_MINUS = 51,
    TK_STAR = 52,
    TK_SLASH = 53,
    TK_PERCENT = 54,
    TK_PLUSPLUS = 55,
    TK_MINUSMINUS = 56,
    TK_POW = 57,
    TK_ASSIGN = 60,
    TK_PLUS_EQ = 61,
    TK_MINUS_EQ = 62,
    TK_STAR_EQ = 63,
    TK_SLASH_EQ = 64,
    TK_MOD_EQ = 65,
    TK_POW_EQ = 66,
    TK_SHL_EQ = 67,
    TK_SHR_EQ = 68,
    TK_USHR_EQ = 69,
    TK_BIT_AND_EQ = 113,
    TK_BIT_OR_EQ = 114,
    TK_BIT_XOR_EQ = 115,
    TK_AND_EQ = 116,
    TK_OR_EQ = 117,
    TK_NULLISH_EQ = 118,
    TK_ESCAPED_WORD = 119, // IdentifierName only
    TK_EQ = 70,
    TK_NE = 71,
    TK_LT = 72,
    TK_LE = 73,
    TK_GT = 74,
    TK_GE = 75,
    TK_LOOSE_EQ = 76,
    TK_LOOSE_NE = 77,
    TK_AND = 80,
    TK_OR = 81,
    TK_NOT = 82,
    TK_BIT_AND = 83,
    TK_BIT_OR = 84,
    TK_BIT_XOR = 85,
    TK_BIT_NOT = 86,
    TK_SHL = 87,
    TK_SHR = 88,
    TK_USHR = 89,
};

enum {
    STMT_LIST = 0,
    STMT_SINGLE = 1,
    STMT_BRANCH = 2,
    STMT_LABEL = 3,
    BIND_FUNCTION_NAME = 8,
    MEMBER_METHOD = 0,
    MEMBER_GET = 1,
    MEMBER_SET = 2,
    MEMBER_FIELD = 3,
    MEMBER_BLOCK = 4,
    MEMBER_CTOR = 5,
};

struct Token {
    int32_t kind;
    uint32_t start;
    uint32_t len;
    int32_t line;
    uint32_t leading; // end of the previous token
    int32_t before;   // line of the previous token, before whitespace and comments
    int64_t ival;
    double fval;
};

struct NestedFn {
    uint32_t start;
    int32_t line;
    uint32_t end_pos;
    int32_t end_line;
    Token end_tok;
    bool end_ce;
    bool has_end;
    bool is_async;
};

// Link-time metadata only. The bundle uses normal local/upvalue cells, array
// indexing and getters, so no module tables are needed by the bytecode runtime.
struct ModuleBinding {
    uint32_t name;   // Import alias or public export name
    uint32_t source; // Local or remote atom, absent for namespace
    uint32_t dep;    // No dependency for a local export
    bool imported;
    bool via_star;
    bool ambiguous;
    uint32_t search_id;
};

struct ModuleScope {
    ModuleBinding *bindings;
    uint32_t count;
    uint32_t brace_pos;
    uint32_t namespace_pos;
    uint32_t body_pos;
    uint32_t proto;
    bool top_await;
    uint32_t capacity;
};

struct LocalVar {
    uint32_t atom;
    uint8_t reg;
    int32_t depth;
    bool is_const;
    bool lexical;
    bool pending;
    bool conditional;
    bool captured;
    uint32_t init_pc;
};

struct SpillVar {
    uint32_t atom;
    int32_t depth;
    bool is_const;
    bool lexical;
    bool pending;
};

struct LoopPatch {
    uint32_t ins_idx;
    bool is_break;
};

struct LoopCtx {
    uint8_t handler_depth;
    bool iterator;
    int32_t depth;
    uint32_t continue_target;
    uint32_t label_atom;
    bool is_switch;
    LoopPatch *patches;
    uint32_t patch_cap;
    uint32_t patch_count;
};

// Scan the member heads before compiling any bodies. This resolves forward
// private references and shadowing in a nested class without runtime lookup.
struct ClassMember {
    uint32_t source_start;
    uint32_t atom;
    uint32_t pos;
    int32_t line;
    uint32_t key_pos;
    int32_t key_line;
    uint8_t kind;
    uint8_t key_reg;
    uint8_t method_reg;
    bool is_static;
    bool is_priv;
    bool is_async;
    bool is_gen;
    bool has_init;
    bool first_key;
};

struct FuncScope {
    uint32_t proto_idx;
    uint32_t self_atom;
    bool self_referenced;
    bool strict;
    uint32_t super_atom; // hidden local name for `super` in subclass methods
    uint8_t arity;
    bool is_async;
    bool is_generator;
    bool is_arrow;
    bool has_rest;
    bool has_args;
    bool local_updates;
    bool is_derived_ctor;
    uint8_t this_reg; // 255 if the first statement binds the receiver unconditionally
    bool emitted_super;
    bool static_method;
    bool class_initializer;
    bool in_params;
    uint32_t module_slot; // 1-based for module bodies, zero in nested functions
    uint32_t ctor_init_reg;
    uint32_t *code_buf;
    uint32_t code_len;
    uint32_t code_cap;
    uint32_t *ic_buf;
    uint16_t ic_count;
    uint16_t ic_cap;
    UpvalDesc upvals[256];
    uint16_t upval_count;
    uint8_t reg_top;
    uint8_t max_regs;
    uint8_t local_limit; // includes bindings from scopes already left
    uint64_t captured_regs[4];
    int32_t scope_depth;
    LocalVar locals[240];
    uint32_t local_count;
    SpillVar *spills;
    uint32_t spill_count;
    uint32_t spill_cap;
    uint8_t spill_reg;
    uint8_t eval_result;
    uint32_t callee_init;
    NestedFn *nested_fns;
    uint32_t hoisted_fn_count;
    uint32_t hoisted_fn_cap;
    LoopCtx loops[16];
    uint32_t loop_depth;
    uint8_t handler_depth;
    bool in_body;
    uint32_t resource_handlers[64];
    uint32_t anonymous_start;
    uint32_t anonymous_end;
    uint32_t anonymous_proto;
    // Only a final member read is a deletable reference. Parentheses
    // preserve it, while a comma, conditional or logical operator does not.
    uint32_t member_end;
    uint32_t optional_end;
    bool deleting;
    uint8_t delete_target;
    bool oom;
    uint32_t *line_pcs;
    uint32_t *line_nums;
    uint32_t line_count;
    uint32_t line_cap;
};

struct ParamSpec {
    uint32_t atom;
    bool has_default;
    bool is_rest;
    bool is_pattern;
    uint32_t pat_pos;
    int32_t pat_line;
    uint32_t def_pos;
    int32_t def_line;
};

struct HoistedFn {
    uint32_t source_start;
    uint32_t atom;
    uint32_t proto_idx;
    uint32_t body_pos;
    int32_t body_line;
    uint8_t arity;
    uint8_t total_params;
    bool is_async;
    bool is_generator;
    bool has_rest;
    ParamSpec params[64];
};

// Nested parsing retains pointers to enclosing scopes. Each depth owns a
// stable scratch buffer, reused across siblings until compile() returns.
struct ScopeSlot {
    FuncScope *ptr;
};

struct WithScope {
    int32_t owner;
    uint32_t index;
    uint32_t spills;
};

struct Compiler {
    // Optional host debug info. The ordinary CLI and C compiler leave it off.
    bool debug_lines;
    bool debug_source;
    bool oom;
    uint32_t base_line;
    uint32_t file_atom;
    uint32_t source_atom;
    WithScope with_scopes[16];
    uint32_t with_count;
    const uint8_t *src;
    uint32_t src_len;
    uint32_t pos;
    int32_t line;
    Token cur;
    SharedModule *mod;
    ModuleScope *modules;
    uint32_t module_count;
    // A script with dynamic imports follows the bundled module factory.
    // Directives, await and top-level bindings still follow the Script goal.
    uint32_t script_start;
    ModuleScope *export_names; // Collector for export declaration patterns
    ScopeSlot scopes[64];
    uint32_t scopes_len;
    int32_t sp;
    HoistedFn *hoisted;
    uint32_t hoisted_count;
    uint32_t hoisted_cap;
    uint32_t *const_slots;
    uint32_t const_capacity;
    uint32_t first_constant;
    uint32_t class_priv_depth;
    uint32_t pending_label;
    bool prev_can_end_expr;
    bool skip_num_parse;
    bool is_eval_mode; // persistent host script
    bool eval_code;    // JavaScript eval, not the embedding API
    void *regexp_driver;
    bool script_strict;
    bool inherited_strict;
    bool has_error;
    uint32_t error_pos;
    char err_msg[256];
    // Pre-interned atoms
    uint32_t atom_length;
    uint32_t atom_byteLength;
    uint32_t atom_push;
    uint32_t atom_Array;
    uint32_t atom_isArray;
    uint32_t atom_Uint8Array;
    uint32_t atom_Int32Array;
    uint32_t atom_Uint32Array;
    uint32_t atom_Float32Array;
    uint32_t atom_Float64Array;
    uint32_t atom_Object;
    bool inherited_object_properties;
    uint32_t atom_keys;
    uint32_t atom_freeze;
    uint32_t atom_Math;
    uint32_t atom_sqrt;
    uint32_t atom_round;
    uint32_t atom_floor;
    uint32_t atom_abs;
    uint32_t atom_min;
    uint32_t atom_max;
    uint32_t atom_JSON;
    uint32_t atom_stringify;
    uint32_t atom_parse;
    uint32_t atom_print;
    uint32_t atom_console;
    uint32_t atom_log;
    uint32_t atom_native_inc;
    uint32_t atom_bin_count;
    uint32_t atom_bin_field;
    uint32_t atom_constructor;
    // Builtin method atoms
    uint32_t atom_includes;
    uint32_t atom_indexOf;
    uint32_t atom_slice;
    uint32_t atom_startsWith;
    uint32_t atom_endsWith;
    uint32_t atom_charCodeAt;
    uint32_t atom_split;
    uint32_t atom_join;
    uint32_t atom_pop;
    uint32_t atom_fill;
    uint32_t atom_map;
    uint32_t atom_filter;
    uint32_t atom_forEach;
    uint32_t atom_reduce;
    uint32_t atom_then;
    uint32_t atom_catch;
    uint32_t atom_finally;
    uint32_t atom_get;
    uint32_t atom_set;
    uint32_t atom_has;
    uint32_t atom_delete;
    uint32_t atom_clear;
    uint32_t atom_add;
    uint32_t atom_size;
    // Promise / Async / Collection builtin atoms
    uint32_t atom_Promise;
    uint32_t atom_resolve;
    uint32_t atom_reject;
    uint32_t atom_all;
    uint32_t atom_race;
    uint32_t atom_queueMicrotask;
    uint32_t atom_Map;
    uint32_t atom_Set;
    uint32_t atom_arguments;
    uint32_t arguments_seen;
};

XJS_LOCAL void token_copy_from(Token *self, Token *src);
XJS_LOCAL void module_scope_set_defaults(ModuleScope *self);
XJS_LOCAL int32_t module_scope_find(ModuleScope *self, uint32_t name, bool imported);
XJS_LOCAL bool module_scope_append(ModuleScope *self, ModuleBinding *binding);
XJS_LOCAL void compiler_set_defaults(Compiler *self);
XJS_LOCAL bool compiler_is_cur_async(Compiler *self);
XJS_LOCAL bool compiler_is_cur_kw(Compiler *self, StrView kw);
XJS_LOCAL bool compiler_is_prop_name_tok(int32_t k);
XJS_LOCAL bool compiler_match_kw(Compiler *self, uint32_t start, uint32_t len, StrView kw);
XJS_LOCAL uint32_t compiler_current_atom(Compiler *self);
XJS_LOCAL bool compiler_match_atom(Compiler *self, uint32_t atom, StrView word);
XJS_LOCAL void compiler_next_token(Compiler *self);
XJS_LOCAL uint32_t compiler_intern_escaped_str(Compiler *self, uint32_t start, uint32_t len, bool template_text,
                                               bool tagged, bool raw);
XJS_LOCAL void compiler_prescan_pattern_idents(Compiler *self, uint8_t kind);
XJS_LOCAL void compiler_skip_decl_init_expr(Compiler *self);
XJS_LOCAL void compiler_skip_template_literal(Compiler *self);
XJS_LOCAL bool compiler_compile(Compiler *self, SharedModule *m, const uint8_t *src, uint32_t len);
XJS_LOCAL bool compiler_compile_eval(Compiler *self, SharedModule *m, const uint8_t *src, uint32_t len);

#endif
