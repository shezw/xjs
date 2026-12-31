/*
 * XJS Engine
 * src/xjs_rx_standalone.inc    2026-12-31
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
 * Self-contained pure-C11 ES RegExp compiler and iterative backtracking bytecode VM
 * for standalone XJS builds (`!defined(XJS_WITH_REGEXP)`), with zero dependency on
 * QuickJS `libregexp` / `libunicode` and exact size-tracked VM allocator accounting.
 */

enum {
    XJS_C11_RX_FLAG_G = 1,
    XJS_C11_RX_FLAG_I = 2,
    XJS_C11_RX_FLAG_M = 4,
    XJS_C11_RX_FLAG_S = 8,
    XJS_C11_RX_FLAG_U = 16,
    XJS_C11_RX_FLAG_Y = 32,
    XJS_C11_RX_FLAG_D = 64,
    XJS_C11_RX_FLAG_V = 128,
};

enum {
    RX_OP_MATCH = 0,
    RX_OP_LOOK_OK,
    RX_OP_JMP,
    RX_OP_SPLIT,
    RX_OP_CHAR,
    RX_OP_ANY,
    RX_OP_BUILTIN,
    RX_OP_CLASS,
    RX_OP_BOL,
    RX_OP_EOL,
    RX_OP_BOUND,
    RX_OP_SAVE,
    RX_OP_BACKREF,
    RX_OP_LOOP_INIT,
    RX_OP_LOOP_ENTER,
    RX_OP_LOOP_STEP,
    RX_OP_LOOK,
};

typedef struct {
    uint8_t  op;
    uint8_t  a8;
    uint8_t  b8;
    uint8_t  c8;
    uint32_t u0;
    uint32_t u1;
} RxInsn;

typedef struct {
    uint8_t  kind; /* 0 = [lo..hi] range, or 'd','D','w','W','s','S' */
    uint32_t lo;
    uint32_t hi;
} RxClassItem;

typedef struct {
    uint32_t min_rep;
    uint32_t max_rep;
    uint32_t enter_pc;
    uint32_t exit_pc;
    uint16_t clear_lo;
    uint16_t clear_hi;
    uint8_t  greedy;
} RxLoopMeta;

typedef struct {
    size_t      alloc_bytes;
    int         flags;
    uint32_t    insn_count;
    uint32_t    class_item_count;
    uint32_t    loop_count;
    uint32_t    group_count; /* includes group 0 */
    uint32_t    names_bytes;
    uint32_t    insn_off;
    uint32_t    class_off;
    uint32_t    loop_off;
    uint32_t    names_off;
} RxProgHdr;

static inline uint32_t rx_fold_cp(uint32_t cp, bool icase) {
    if (!icase) return cp;
    if (cp >= 'A' && cp <= 'Z') return cp + 32u;
    if (cp >= 0xC0u && cp <= 0xDEu && cp != 0xD7u) return cp + 32u;
    return cp;
}

static inline bool rx_is_line_term(uint32_t cp) {
    return cp == '\n' || cp == '\r' || cp == 0x2028u || cp == 0x2029u;
}

static inline bool rx_is_digit(uint32_t cp) {
    return cp >= '0' && cp <= '9';
}

static inline bool rx_is_word(uint32_t cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
           (cp >= '0' && cp <= '9') || cp == '_';
}

static inline bool rx_is_space(uint32_t cp) {
    return cp == ' ' || (cp >= '\t' && cp <= '\r') || cp == 0x00A0u ||
           cp == 0xFEFFu || cp == 0x2028u || cp == 0x2029u ||
           (cp >= 0x2000u && cp <= 0x200Au) || cp == 0x202Fu ||
           cp == 0x205Fu || cp == 0x3000u;
}

static inline bool rx_match_builtin(uint8_t kind, uint32_t cp) {
    switch (kind) {
    case 'd': return rx_is_digit(cp);
    case 'D': return !rx_is_digit(cp);
    case 'w': return rx_is_word(cp);
    case 'W': return !rx_is_word(cp);
    case 's': return rx_is_space(cp);
    case 'S': return !rx_is_space(cp);
    default:  return false;
    }
}

static uint32_t rx_utf8_next(const uint8_t *p, size_t len, size_t *io_pos) {
    size_t i = *io_pos;
    if (i >= len) return 0;
    uint8_t c = p[i++];
    if (c < 0x80u) { *io_pos = i; return c; }
    uint32_t cp = 0xFFFDu;
    if ((c & 0xE0u) == 0xC0u && i < len) {
        cp = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(p[i++] & 0x3Fu);
    } else if ((c & 0xF0u) == 0xE0u && i + 1u < len) {
        cp = ((uint32_t)(c & 0x0Fu) << 12) |
             ((uint32_t)(p[i] & 0x3Fu) << 6) |
             (uint32_t)(p[i + 1u] & 0x3Fu);
        i += 2u;
    } else if ((c & 0xF8u) == 0xF0u && i + 2u < len) {
        cp = ((uint32_t)(c & 0x07u) << 18) |
             ((uint32_t)(p[i] & 0x3Fu) << 12) |
             ((uint32_t)(p[i + 1u] & 0x3Fu) << 6) |
             (uint32_t)(p[i + 2u] & 0x3Fu);
        i += 3u;
    }
    *io_pos = i;
    return cp;
}

static int rx_hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a') + 10;
    if (c >= 'A' && c <= 'F') return (int)(c - 'A') + 10;
    return -1;
}

/* ─── AST & Bytecode Compiler ────────────────────────────────────────────── */

enum {
    RX_AST_EMPTY = 0,
    RX_AST_SEQ,
    RX_AST_ALT,
    RX_AST_CHAR,
    RX_AST_ANY,
    RX_AST_BUILTIN,
    RX_AST_CLASS,
    RX_AST_BOL,
    RX_AST_EOL,
    RX_AST_BOUND,
    RX_AST_GROUP,
    RX_AST_QUANT,
    RX_AST_BACKREF,
    RX_AST_LOOK,
};

typedef struct RxAst {
    uint8_t  kind;
    uint8_t  a8;
    uint8_t  b8;
    uint32_t u0;
    uint32_t u1;
    uint16_t cap_lo;
    uint16_t cap_hi;
    uint32_t left;
    uint32_t right;
} RxAst;

typedef struct {
    const uint8_t *src;
    size_t         len;
    size_t         pos;
    int            flags;
    uint32_t       depth;
    bool           err;

    XjsReCode     *code;

    RxAst         *nodes;
    uint32_t       node_len;
    uint32_t       node_cap;

    RxClassItem   *citems;
    uint32_t       citem_len;
    uint32_t       citem_cap;

    RxInsn        *insns;
    uint32_t       insn_len;
    uint32_t       insn_cap;

    RxLoopMeta    *loops;
    uint32_t       loop_len;
    uint32_t       loop_cap;

    uint32_t       group_count; /* starts at 1 for group 0 */
    bool           has_named_groups;
    char          *group_names[128];
    uint32_t       group_name_lens[128];
} RxCompiler;

static void *rx_mem_resize(const XjsReCode *code, void *ptr, size_t old_sz, size_t new_sz) {
    if (code && code->resize) return code->resize(code->mem, ptr, old_sz, new_sz);
    if (new_sz == 0) { free(ptr); return NULL; }
    return realloc(ptr, new_sz);
}

static void *rx_comp_grow(RxCompiler *c, void *ptr, uint32_t *cap, size_t elem_sz, uint32_t min_need) {
    if (*cap >= min_need) return ptr;
    uint32_t ncap = *cap ? (*cap * 2u) : 32u;
    while (ncap < min_need) ncap *= 2u;
    void *np = rx_mem_resize(c->code, ptr, (size_t)(*cap) * elem_sz, (size_t)ncap * elem_sz);
    if (!np) { c->err = true; return ptr; }
    *cap = ncap;
    return np;
}

static uint32_t rx_ast_new(RxCompiler *c, uint8_t kind) {
    if (c->err) return 0;
    if (c->node_len == c->node_cap) {
        c->nodes = (RxAst *)rx_comp_grow(c, c->nodes, &c->node_cap, sizeof(RxAst), c->node_len + 1u);
        if (c->err) return 0;
    }
    uint32_t idx = c->node_len++;
    memset(&c->nodes[idx], 0, sizeof(RxAst));
    c->nodes[idx].kind = kind;
    c->nodes[idx].cap_lo = (uint16_t)c->group_count;
    c->nodes[idx].cap_hi = (uint16_t)c->group_count;
    c->nodes[idx].left = UINT32_MAX;
    c->nodes[idx].right = UINT32_MAX;
    return idx;
}

static void rx_citem_push(RxCompiler *c, uint8_t kind, uint32_t lo, uint32_t hi) {
    if (c->err) return;
    if (c->citem_len == c->citem_cap) {
        c->citems = (RxClassItem *)rx_comp_grow(c, c->citems, &c->citem_cap, sizeof(RxClassItem), c->citem_len + 1u);
        if (c->err) return;
    }
    c->citems[c->citem_len++] = (RxClassItem){ .kind = kind, .lo = lo, .hi = hi };
}

static uint32_t rx_emit(RxCompiler *c, uint8_t op, uint8_t a8, uint8_t b8, uint8_t c8, uint32_t u0, uint32_t u1) {
    if (c->err) return 0;
    if (c->insn_len == c->insn_cap) {
        c->insns = (RxInsn *)rx_comp_grow(c, c->insns, &c->insn_cap, sizeof(RxInsn), c->insn_len + 1u);
        if (c->err) return 0;
    }
    uint32_t pc = c->insn_len++;
    c->insns[pc] = (RxInsn){ .op = op, .a8 = a8, .b8 = b8, .c8 = c8, .u0 = u0, .u1 = u1 };
    return pc;
}

/* Parse escape sequence after consuming '\'. Returns >=0 for single char,
 * -2 for builtin class (*out_builtin set to 'd','D','w','W','s','S'), -1 on syntax error. */
static int32_t rx_parse_escape(RxCompiler *c, bool in_class, uint8_t *out_builtin, uint32_t *out_backref) {
    if (out_builtin) *out_builtin = 0;
    if (out_backref) *out_backref = 0;
    if (c->pos >= c->len) { c->err = true; return -1; }
    size_t save_pos = c->pos;
    uint32_t ch = rx_utf8_next(c->src, c->len, &c->pos);
    switch (ch) {
    case 'd': case 'D': case 'w': case 'W': case 's': case 'S':
        if (out_builtin) *out_builtin = (uint8_t)ch;
        return -2;
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    case 'f': return '\f';
    case 'v': return '\v';
    case 'b':
        if (in_class) return 0x08;
        c->err = true;
        return -1;
    case '0':
        if (c->pos < c->len && c->src[c->pos] >= '0' && c->src[c->pos] <= '9') {
            if (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) { c->err = true; return -1; }
        }
        return 0;
    case 'c': {
        if (c->pos < c->len) {
            uint8_t cc = c->src[c->pos];
            if ((cc >= 'a' && cc <= 'z') || (cc >= 'A' && cc <= 'Z')) {
                c->pos++;
                return (int32_t)(cc & 0x1Fu);
            }
        }
        if (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) { c->err = true; return -1; }
        c->pos = save_pos;
        return '\\';
    }
    case 'x': {
        if (c->pos + 1u < c->len) {
            int h0 = rx_hex_val(c->src[c->pos]);
            int h1 = rx_hex_val(c->src[c->pos + 1u]);
            if (h0 >= 0 && h1 >= 0) {
                c->pos += 2u;
                return (h0 << 4) | h1;
            }
        }
        if (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) { c->err = true; return -1; }
        return 'x';
    }
    case 'u': {
        if (c->pos < c->len && c->src[c->pos] == '{' && (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V))) {
            c->pos++;
            uint32_t v = 0;
            uint32_t digits = 0;
            while (c->pos < c->len && c->src[c->pos] != '}') {
                int hv = rx_hex_val(c->src[c->pos++]);
                if (hv < 0) { c->err = true; return -1; }
                v = (v << 4) | (uint32_t)hv;
                if (v > 0x10FFFFu) { c->err = true; return -1; }
                digits++;
            }
            if (!digits || c->pos >= c->len || c->src[c->pos] != '}') { c->err = true; return -1; }
            c->pos++;
            return (int32_t)v;
        }
        if (c->pos + 3u < c->len) {
            int h0 = rx_hex_val(c->src[c->pos]);
            int h1 = rx_hex_val(c->src[c->pos + 1u]);
            int h2 = rx_hex_val(c->src[c->pos + 2u]);
            int h3 = rx_hex_val(c->src[c->pos + 3u]);
            if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
                c->pos += 4u;
                uint32_t u = (uint32_t)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                if ((c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) &&
                    u >= 0xD800u && u <= 0xDBFFu &&
                    c->pos + 5u < c->len && c->src[c->pos] == '\\' && c->src[c->pos + 1u] == 'u') {
                    int l0 = rx_hex_val(c->src[c->pos + 2u]);
                    int l1 = rx_hex_val(c->src[c->pos + 3u]);
                    int l2 = rx_hex_val(c->src[c->pos + 4u]);
                    int l3 = rx_hex_val(c->src[c->pos + 5u]);
                    if (l0 >= 0 && l1 >= 0 && l2 >= 0 && l3 >= 0) {
                        uint32_t lo = (uint32_t)((l0 << 12) | (l1 << 8) | (l2 << 4) | l3);
                        if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                            c->pos += 6u;
                            return (int32_t)(0x10000u + (((u - 0xD800u) << 10) | (lo - 0xDC00u)));
                        }
                    }
                }
                return (int32_t)u;
            }
        }
        if (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) { c->err = true; return -1; }
        return 'u';
    }
    default:
        if (!in_class && ch >= '1' && ch <= '9') {
            uint32_t g = ch - '0';
            while (c->pos < c->len && c->src[c->pos] >= '0' && c->src[c->pos] <= '9') {
                g = g * 10u + (uint32_t)(c->src[c->pos++] - '0');
            }
            if (out_backref) *out_backref = g;
            return -3;
        }
        return (int32_t)ch;
    }
}

static uint32_t rx_parse_class(RxCompiler *c) {
    bool icase = (c->flags & XJS_C11_RX_FLAG_I) != 0;
    bool neg = false;
    if (c->pos < c->len && c->src[c->pos] == '^') {
        neg = true;
        c->pos++;
    }
    uint32_t start_idx = c->citem_len;
    bool have_prev = false;
    uint32_t prev_cp = 0;

    while (c->pos < c->len) {
        if (c->src[c->pos] == ']') {
            c->pos++;
            if (have_prev) {
                uint32_t f = rx_fold_cp(prev_cp, icase);
                rx_citem_push(c, 0, f, f);
            }
            uint32_t n = rx_ast_new(c, RX_AST_CLASS);
            if (!c->err) {
                c->nodes[n].a8 = neg ? 1u : 0u;
                c->nodes[n].u0 = start_idx;
                c->nodes[n].u1 = c->citem_len - start_idx;
            }
            return n;
        }
        if (have_prev && c->src[c->pos] == '-' && c->pos + 1u < c->len && c->src[c->pos + 1u] != ']') {
            c->pos++; /* consume '-' */
            uint8_t bkind = 0;
            int32_t hi_v = 0;
            if (c->src[c->pos] == '\\') {
                c->pos++;
                hi_v = rx_parse_escape(c, true, &bkind, NULL);
            } else {
                hi_v = (int32_t)rx_utf8_next(c->src, c->len, &c->pos);
            }
            if (c->err) return 0;
            if (hi_v == -2) {
                if (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) { c->err = true; return 0; }
                uint32_t f = rx_fold_cp(prev_cp, icase);
                rx_citem_push(c, 0, f, f);
                rx_citem_push(c, 0, '-', '-');
                rx_citem_push(c, bkind, 0, 0);
            } else {
                uint32_t hi_cp = (uint32_t)hi_v;
                if (prev_cp > hi_cp) { c->err = true; return 0; }
                if (icase) {
                    /* Expand case-folded segments cleanly for ASCII letters */
                    for (uint32_t ch = prev_cp; ch <= hi_cp; ch++) {
                        uint32_t f = rx_fold_cp(ch, true);
                        if (c->citem_len > start_idx &&
                            c->citems[c->citem_len - 1u].kind == 0 &&
                            c->citems[c->citem_len - 1u].hi + 1u == f) {
                            c->citems[c->citem_len - 1u].hi = f;
                        } else {
                            rx_citem_push(c, 0, f, f);
                        }
                        if (ch == hi_cp) break;
                    }
                } else {
                    rx_citem_push(c, 0, prev_cp, hi_cp);
                }
            }
            have_prev = false;
            continue;
        }
        if (have_prev) {
            uint32_t f = rx_fold_cp(prev_cp, icase);
            rx_citem_push(c, 0, f, f);
            have_prev = false;
        }
        if (c->src[c->pos] == '\\') {
            c->pos++;
            uint8_t bkind = 0;
            int32_t v = rx_parse_escape(c, true, &bkind, NULL);
            if (c->err) return 0;
            if (v == -2) {
                rx_citem_push(c, bkind, 0, 0);
            } else {
                prev_cp = (uint32_t)v;
                have_prev = true;
            }
        } else {
            prev_cp = rx_utf8_next(c->src, c->len, &c->pos);
            have_prev = true;
        }
    }
    c->err = true;
    return 0;
}

static uint32_t rx_parse_disjunction(RxCompiler *c);

static bool rx_try_parse_quant_bounds(RxCompiler *c, uint32_t *out_min, uint32_t *out_max) {
    size_t p = c->pos;
    if (p >= c->len || c->src[p] < '0' || c->src[p] > '9') return false;
    uint32_t lo = 0;
    while (p < c->len && c->src[p] >= '0' && c->src[p] <= '9') {
        uint32_t d = (uint32_t)(c->src[p++] - '0');
        lo = lo > 100000u ? 1000000u : lo * 10u + d;
    }
    uint32_t hi = lo;
    if (p < c->len && c->src[p] == ',') {
        p++;
        if (p < c->len && c->src[p] == '}') {
            hi = UINT32_MAX;
        } else if (p < c->len && c->src[p] >= '0' && c->src[p] <= '9') {
            hi = 0;
            while (p < c->len && c->src[p] >= '0' && c->src[p] <= '9') {
                uint32_t d = (uint32_t)(c->src[p++] - '0');
                hi = hi > 100000u ? 1000000u : hi * 10u + d;
            }
        } else {
            return false;
        }
    }
    if (p >= c->len || c->src[p] != '}') return false;
    if (hi < lo) { c->err = true; return false; }
    c->pos = p + 1u;
    *out_min = lo;
    *out_max = hi;
    return true;
}

static uint32_t rx_make_char_node(RxCompiler *c, uint32_t cp) {
    bool icase = (c->flags & XJS_C11_RX_FLAG_I) != 0;
    bool unicode = (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) != 0;
    if (!unicode && cp >= 0x10000u) {
        uint32_t s = cp - 0x10000u;
        uint32_t hi = 0xD800u + (s >> 10);
        uint32_t lo = 0xDC00u + (s & 0x3FFu);
        uint32_t a = rx_ast_new(c, RX_AST_CHAR);
        uint32_t b = rx_ast_new(c, RX_AST_CHAR);
        uint32_t seq = rx_ast_new(c, RX_AST_SEQ);
        if (!c->err) {
            c->nodes[a].u0 = hi;
            c->nodes[b].u0 = lo;
            c->nodes[seq].left = a;
            c->nodes[seq].right = b;
        }
        return seq;
    }
    uint32_t n = rx_ast_new(c, RX_AST_CHAR);
    if (!c->err) c->nodes[n].u0 = rx_fold_cp(cp, icase);
    return n;
}

static uint32_t rx_parse_term(RxCompiler *c) {
    uint8_t ch = c->src[c->pos];
    uint32_t atom = UINT32_MAX;
    bool quantifiable = true;

    if (ch == '^') {
        c->pos++;
        atom = rx_ast_new(c, RX_AST_BOL);
        quantifiable = false;
    } else if (ch == '$') {
        c->pos++;
        atom = rx_ast_new(c, RX_AST_EOL);
        quantifiable = false;
    } else if (ch == '.') {
        c->pos++;
        atom = rx_ast_new(c, RX_AST_ANY);
    } else if (ch == '[') {
        c->pos++;
        atom = rx_parse_class(c);
    } else if (ch == '(') {
        if (++c->depth > 64u) { c->err = true; return 0; }
        c->pos++;
        uint16_t cap_before = (uint16_t)c->group_count;
        if (c->pos < c->len && c->src[c->pos] == '?') {
            c->pos++;
            if (c->pos >= c->len) { c->err = true; return 0; }
            uint8_t m = c->src[c->pos];
            if (m == ':') {
                c->pos++;
                atom = rx_parse_disjunction(c);
                if (!c->err) {
                    c->nodes[atom].cap_lo = cap_before;
                    c->nodes[atom].cap_hi = (uint16_t)c->group_count;
                }
            } else if (m == '=' || m == '!') {
                c->pos++;
                uint32_t sub = rx_parse_disjunction(c);
                atom = rx_ast_new(c, RX_AST_LOOK);
                if (!c->err) {
                    c->nodes[atom].a8 = 0; /* ahead */
                    c->nodes[atom].b8 = (m == '=') ? 1u : 0u;
                    c->nodes[atom].left = sub;
                    c->nodes[atom].cap_lo = cap_before;
                    c->nodes[atom].cap_hi = (uint16_t)c->group_count;
                }
                quantifiable = !(c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V));
            } else if (m == '<' && c->pos + 1u < c->len &&
                       (c->src[c->pos + 1u] == '=' || c->src[c->pos + 1u] == '!')) {
                uint8_t dir = c->src[c->pos + 1u];
                c->pos += 2u;
                uint32_t sub = rx_parse_disjunction(c);
                atom = rx_ast_new(c, RX_AST_LOOK);
                if (!c->err) {
                    c->nodes[atom].a8 = 1u; /* behind */
                    c->nodes[atom].b8 = (dir == '=') ? 1u : 0u;
                    c->nodes[atom].left = sub;
                    c->nodes[atom].cap_lo = cap_before;
                    c->nodes[atom].cap_hi = (uint16_t)c->group_count;
                }
                quantifiable = false;
            } else if (m == '<') {
                c->pos++;
                size_t nstart = c->pos;
                while (c->pos < c->len && c->src[c->pos] != '>') c->pos++;
                if (c->pos >= c->len || c->pos == nstart) { c->err = true; return 0; }
                size_t nlen = c->pos - nstart;
                c->pos++; /* consume '>' */
                uint32_t gid = c->group_count++;
                if (gid < 128u) {
                    char *nbuf = (char *)rx_mem_resize(c->code, NULL, 0, nlen + 1u);
                    if (!nbuf) { c->err = true; return 0; }
                    memcpy(nbuf, c->src + nstart, nlen);
                    nbuf[nlen] = '\0';
                    c->group_names[gid] = nbuf;
                    c->group_name_lens[gid] = (uint32_t)nlen;
                    c->has_named_groups = true;
                }
                uint32_t inner = rx_parse_disjunction(c);
                atom = rx_ast_new(c, RX_AST_GROUP);
                if (!c->err) {
                    c->nodes[atom].u0 = gid;
                    c->nodes[atom].left = inner;
                    c->nodes[atom].cap_lo = cap_before;
                    c->nodes[atom].cap_hi = (uint16_t)c->group_count;
                }
            } else {
                c->err = true;
                return 0;
            }
        } else {
            uint32_t gid = c->group_count++;
            uint32_t inner = rx_parse_disjunction(c);
            atom = rx_ast_new(c, RX_AST_GROUP);
            if (!c->err) {
                c->nodes[atom].u0 = gid;
                c->nodes[atom].left = inner;
                c->nodes[atom].cap_lo = cap_before;
                c->nodes[atom].cap_hi = (uint16_t)c->group_count;
            }
        }
        if (c->pos >= c->len || c->src[c->pos] != ')') { c->err = true; return 0; }
        c->pos++;
        c->depth--;
    } else if (ch == '\\') {
        c->pos++;
        if (c->pos < c->len && (c->src[c->pos] == 'b' || c->src[c->pos] == 'B')) {
            uint8_t bch = c->src[c->pos++];
            atom = rx_ast_new(c, RX_AST_BOUND);
            if (!c->err) c->nodes[atom].a8 = (bch == 'b') ? 1u : 0u;
            quantifiable = false;
        } else {
            uint8_t bkind = 0;
            uint32_t bref = 0;
            int32_t v = rx_parse_escape(c, false, &bkind, &bref);
            if (c->err) return 0;
            if (v == -2) {
                atom = rx_ast_new(c, RX_AST_BUILTIN);
                if (!c->err) c->nodes[atom].a8 = bkind;
            } else if (v == -3) {
                atom = rx_ast_new(c, RX_AST_BACKREF);
                if (!c->err) c->nodes[atom].u0 = bref;
            } else {
                atom = rx_make_char_node(c, (uint32_t)v);
            }
        }
    } else if (ch == '*' || ch == '+' || ch == '?') {
        c->err = true;
        return 0;
    } else if (ch == '{') {
        size_t save = c->pos;
        c->pos++;
        uint32_t dmin = 0, dmax = 0;
        if (rx_try_parse_quant_bounds(c, &dmin, &dmax) || (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V))) {
            c->err = true;
            return 0;
        }
        c->pos = save + 1u;
        atom = rx_make_char_node(c, '{');
    } else if (ch == ']') {
        if (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) { c->err = true; return 0; }
        c->pos++;
        atom = rx_make_char_node(c, ']');
    } else {
        uint32_t cp = rx_utf8_next(c->src, c->len, &c->pos);
        atom = rx_make_char_node(c, cp);
    }

    if (c->err || c->pos >= c->len) return atom;

    /* Optional quantifier */
    uint8_t q = c->src[c->pos];
    uint32_t qmin = 0, qmax = 0;
    bool has_q = false;
    if (q == '*') { c->pos++; qmin = 0; qmax = UINT32_MAX; has_q = true; }
    else if (q == '+') { c->pos++; qmin = 1u; qmax = UINT32_MAX; has_q = true; }
    else if (q == '?') { c->pos++; qmin = 0; qmax = 1u; has_q = true; }
    else if (q == '{') {
        size_t save = c->pos;
        c->pos++;
        if (rx_try_parse_quant_bounds(c, &qmin, &qmax)) {
            has_q = true;
        } else if (c->err) {
            return 0;
        } else {
            c->pos = save;
        }
    }

    if (has_q) {
        if (!quantifiable) { c->err = true; return 0; }
        bool greedy = true;
        if (c->pos < c->len && c->src[c->pos] == '?') {
            greedy = false;
            c->pos++;
        }
        /* Reject double quantifier like a** */
        if (c->pos < c->len && (c->src[c->pos] == '*' || c->src[c->pos] == '+' || c->src[c->pos] == '?')) {
            c->err = true;
            return 0;
        }
        uint16_t clo = c->nodes[atom].cap_lo;
        uint16_t chi = c->nodes[atom].cap_hi;
        uint32_t qnode = rx_ast_new(c, RX_AST_QUANT);
        if (!c->err) {
            c->nodes[qnode].a8 = greedy ? 1u : 0u;
            c->nodes[qnode].u0 = qmin;
            c->nodes[qnode].u1 = qmax;
            c->nodes[qnode].left = atom;
            c->nodes[qnode].cap_lo = clo;
            c->nodes[qnode].cap_hi = chi;
        }
        return qnode;
    }
    return atom;
}

static uint32_t rx_parse_alternative(RxCompiler *c) {
    uint16_t cap_lo = (uint16_t)c->group_count;
    uint32_t cur = UINT32_MAX;
    while (!c->err && c->pos < c->len && c->src[c->pos] != '|' && c->src[c->pos] != ')') {
        uint32_t t = rx_parse_term(c);
        if (c->err) return 0;
        if (cur == UINT32_MAX) {
            cur = t;
        } else {
            uint32_t seq = rx_ast_new(c, RX_AST_SEQ);
            if (c->err) return 0;
            c->nodes[seq].left = cur;
            c->nodes[seq].right = t;
            c->nodes[seq].cap_lo = cap_lo;
            c->nodes[seq].cap_hi = (uint16_t)c->group_count;
            cur = seq;
        }
    }
    if (cur == UINT32_MAX) cur = rx_ast_new(c, RX_AST_EMPTY);
    return cur;
}

static uint32_t rx_parse_disjunction(RxCompiler *c) {
    uint16_t cap_lo = (uint16_t)c->group_count;
    uint32_t cur = rx_parse_alternative(c);
    while (!c->err && c->pos < c->len && c->src[c->pos] == '|') {
        c->pos++;
        uint32_t rhs = rx_parse_alternative(c);
        if (c->err) return 0;
        uint32_t alt = rx_ast_new(c, RX_AST_ALT);
        if (c->err) return 0;
        c->nodes[alt].left = cur;
        c->nodes[alt].right = rhs;
        c->nodes[alt].cap_lo = cap_lo;
        c->nodes[alt].cap_hi = (uint16_t)c->group_count;
        cur = alt;
    }
    return cur;
}

static void rx_compile_ast(RxCompiler *c, uint32_t idx) {
    if (c->err || idx == UINT32_MAX) return;
    RxAst n = c->nodes[idx];
    switch (n.kind) {
    case RX_AST_EMPTY:
        break;
    case RX_AST_SEQ:
        rx_compile_ast(c, n.left);
        rx_compile_ast(c, n.right);
        break;
    case RX_AST_ALT: {
        uint32_t sp = rx_emit(c, RX_OP_SPLIT, 0, 0, 0, 0, 0);
        if (c->err) return;
        c->insns[sp].u0 = c->insn_len;
        rx_compile_ast(c, n.left);
        uint32_t jp = rx_emit(c, RX_OP_JMP, 0, 0, 0, 0, 0);
        if (c->err) return;
        c->insns[sp].u1 = c->insn_len;
        rx_compile_ast(c, n.right);
        if (!c->err) c->insns[jp].u0 = c->insn_len;
        break;
    }
    case RX_AST_CHAR:
        rx_emit(c, RX_OP_CHAR, 0, 0, 0, n.u0, 0);
        break;
    case RX_AST_ANY:
        rx_emit(c, RX_OP_ANY, (c->flags & XJS_C11_RX_FLAG_S) ? 1u : 0u, 0, 0, 0, 0);
        break;
    case RX_AST_BUILTIN:
        rx_emit(c, RX_OP_BUILTIN, n.a8, 0, 0, 0, 0);
        break;
    case RX_AST_CLASS:
        rx_emit(c, RX_OP_CLASS, n.a8, 0, 0, n.u0, n.u1);
        break;
    case RX_AST_BOL:
        rx_emit(c, RX_OP_BOL, (c->flags & XJS_C11_RX_FLAG_M) ? 1u : 0u, 0, 0, 0, 0);
        break;
    case RX_AST_EOL:
        rx_emit(c, RX_OP_EOL, (c->flags & XJS_C11_RX_FLAG_M) ? 1u : 0u, 0, 0, 0, 0);
        break;
    case RX_AST_BOUND:
        rx_emit(c, RX_OP_BOUND, n.a8, 0, 0, 0, 0);
        break;
    case RX_AST_GROUP:
        rx_emit(c, RX_OP_SAVE, 0, 0, 0, n.u0 * 2u, 0);
        rx_compile_ast(c, n.left);
        rx_emit(c, RX_OP_SAVE, 0, 0, 0, n.u0 * 2u + 1u, 0);
        break;
    case RX_AST_BACKREF:
        if (n.u0 >= c->group_count) {
            if (c->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) { c->err = true; return; }
        } else {
            rx_emit(c, RX_OP_BACKREF, 0, 0, 0, n.u0, 0);
        }
        break;
    case RX_AST_QUANT: {
        if (n.u1 == 0) break; /* E{0} matches empty string */
        if (c->loop_len == c->loop_cap) {
            c->loops = (RxLoopMeta *)rx_comp_grow(c, c->loops, &c->loop_cap, sizeof(RxLoopMeta), c->loop_len + 1u);
            if (c->err) return;
        }
        uint32_t lid = c->loop_len++;
        uint32_t init_pc = rx_emit(c, RX_OP_LOOP_INIT, 0, 0, 0, lid, 0);
        uint32_t enter_pc = rx_emit(c, RX_OP_LOOP_ENTER, 0, 0, 0, lid, 0);
        rx_compile_ast(c, n.left);
        uint32_t jmp_pc = rx_emit(c, RX_OP_JMP, 0, 0, 0, 0, 0);
        uint32_t step_pc = rx_emit(c, RX_OP_LOOP_STEP, 0, 0, 0, lid, 0);
        uint32_t exit_pc = c->insn_len;
        if (!c->err) {
            c->insns[init_pc].u1 = step_pc;
            c->insns[jmp_pc].u0 = step_pc;
            c->loops[lid] = (RxLoopMeta){
                .min_rep = n.u0,
                .max_rep = n.u1,
                .enter_pc = enter_pc,
                .exit_pc = exit_pc,
                .clear_lo = (uint16_t)(n.cap_lo * 2u),
                .clear_hi = (uint16_t)(n.cap_hi * 2u),
                .greedy = n.a8,
            };
        }
        break;
    }
    case RX_AST_LOOK: {
        uint32_t lk_pc = rx_emit(c, RX_OP_LOOK, n.a8, n.b8, 0, 0, 0);
        uint32_t sub_pc = c->insn_len;
        rx_compile_ast(c, n.left);
        rx_emit(c, RX_OP_LOOK_OK, 0, 0, 0, 0, 0);
        if (!c->err) {
            c->insns[lk_pc].u0 = sub_pc;
            c->insns[lk_pc].u1 = c->insn_len;
        }
        break;
    }
    default:
        break;
    }
}

static size_t rx_align8(size_t x) { return (x + 7u) & ~(size_t)7u; }

static int xjs_c11_rx_compile(XjsReCode *out, const uint8_t *p, size_t n, int flags) {
    RxCompiler c;
    memset(&c, 0, sizeof(c));
    c.src = p;
    c.len = n;
    c.flags = flags;
    c.code = out;
    c.group_count = 1u;

    uint32_t root = rx_parse_disjunction(&c);
    if (c.pos != c.len || c.group_count > 512u) c.err = true;

    if (!c.err) {
        rx_emit(&c, RX_OP_SAVE, 0, 0, 0, 0, 0);
        rx_compile_ast(&c, root);
        rx_emit(&c, RX_OP_SAVE, 0, 0, 0, 1u, 0);
        rx_emit(&c, RX_OP_MATCH, 0, 0, 0, 0, 0);
    }

    size_t names_bytes = 0;
    if (!c.err && c.has_named_groups) {
        for (uint32_t g = 1u; g < c.group_count; g++) {
            names_bytes += (g < 128u ? (size_t)c.group_name_lens[g] : 0u) + 1u;
        }
    }

    int ok = 0;
    if (!c.err) {
        size_t off_insn  = rx_align8(sizeof(RxProgHdr));
        size_t off_class = rx_align8(off_insn  + (size_t)c.insn_len * sizeof(RxInsn));
        size_t off_loop  = rx_align8(off_class + (size_t)c.citem_len * sizeof(RxClassItem));
        size_t off_names = rx_align8(off_loop  + (size_t)c.loop_len * sizeof(RxLoopMeta));
        size_t total     = rx_align8(off_names + names_bytes);

        uint8_t *blob = (uint8_t *)rx_mem_resize(out, NULL, 0, total);
        if (blob) {
            memset(blob, 0, total);
            RxProgHdr *hdr = (RxProgHdr *)blob;
            hdr->alloc_bytes      = total;
            hdr->flags            = flags;
            hdr->insn_count       = c.insn_len;
            hdr->class_item_count = c.citem_len;
            hdr->loop_count       = c.loop_len;
            hdr->group_count      = c.group_count;
            hdr->names_bytes      = (uint32_t)names_bytes;
            hdr->insn_off         = (uint32_t)off_insn;
            hdr->class_off        = (uint32_t)off_class;
            hdr->loop_off         = (uint32_t)off_loop;
            hdr->names_off        = (uint32_t)off_names;

            if (c.insn_len)  memcpy(blob + off_insn,  c.insns,  (size_t)c.insn_len * sizeof(RxInsn));
            if (c.citem_len) memcpy(blob + off_class, c.citems, (size_t)c.citem_len * sizeof(RxClassItem));
            if (c.loop_len)  memcpy(blob + off_loop,  c.loops,  (size_t)c.loop_len * sizeof(RxLoopMeta));
            if (names_bytes) {
                char *dst = (char *)(blob + off_names);
                for (uint32_t g = 1u; g < c.group_count; g++) {
                    uint32_t nl = (g < 128u && c.group_names[g]) ? c.group_name_lens[g] : 0u;
                    if (nl) memcpy(dst, c.group_names[g], nl);
                    dst[nl] = '\0';
                    dst += nl + 1u;
                }
            }

            out->program   = blob;
            out->count     = (int)c.group_count;
            out->slots     = (int)(c.group_count * 2u);
            out->names     = names_bytes ? (const char *)(blob + off_names) : NULL;
            out->name_skip = 1;
            ok = 1;
        }
    }

    for (uint32_t g = 1u; g < 128u; g++) {
        if (c.group_names[g]) {
            rx_mem_resize(out, c.group_names[g], (size_t)c.group_name_lens[g] + 1u, 0);
        }
    }
    if (c.nodes)  rx_mem_resize(out, c.nodes,  (size_t)c.node_cap * sizeof(RxAst), 0);
    if (c.citems) rx_mem_resize(out, c.citems, (size_t)c.citem_cap * sizeof(RxClassItem), 0);
    if (c.insns)  rx_mem_resize(out, c.insns,  (size_t)c.insn_cap * sizeof(RxInsn), 0);
    if (c.loops)  rx_mem_resize(out, c.loops,  (size_t)c.loop_cap * sizeof(RxLoopMeta), 0);
    return ok;
}

static void xjs_c11_rx_release(XjsReCode *code) {
    if (!code || !code->program) return;
    RxProgHdr *hdr = (RxProgHdr *)code->program;
    rx_mem_resize(code, hdr, hdr->alloc_bytes, 0);
    code->program = NULL;
}

/* ─── Iterative Zero-Recursion Backtracking VM with O(1) Undo Trail ──────── */

enum {
    RX_UNDO_CAP = 0,
    RX_UNDO_LOOP_CNT = 1,
    RX_UNDO_LOOP_POS = 2,
};

typedef struct {
    uint8_t  tag;
    uint16_t idx;
    intptr_t old_val;
} RxUndo;

typedef struct {
    uint32_t pc;
    int32_t  pos;
    uint32_t undo_top;
} RxChoice;

typedef struct {
    uint8_t  is_behind;
    uint8_t  is_pos;
    uint32_t sub_pc;
    uint32_t cont_pc;
    int32_t  anchor_pos;
    int32_t  cand_k;
    uint32_t base_choice;
    uint32_t base_undo;
} RxLookCtx;

typedef struct {
    const XjsReCode   *code;
    const RxProgHdr   *hdr;
    const RxInsn      *insns;
    const RxClassItem *citems;
    const RxLoopMeta  *loops;
    const uint8_t     *data;
    int32_t            len;
    int                wide;
    bool               icase;
    bool               unicode;

    uint8_t          **caps;
    uint32_t          *loop_cnt;
    int32_t           *loop_pos;

    RxChoice          *choices;
    uint32_t           choice_len;
    uint32_t           choice_cap;
    bool               choices_heap;

    RxUndo            *undos;
    uint32_t           undo_len;
    uint32_t           undo_cap;
    bool               undos_heap;
    bool               oom;
} RxExec;

static inline uint32_t rx_unit_at(const uint8_t *data, int wide, int32_t idx) {
    return wide ? (uint32_t)((const uint16_t *)data)[idx] : (uint32_t)data[idx];
}

static inline int32_t rx_read_cp(const RxExec *e, int32_t pos, int32_t *out_next) {
    if (pos >= e->len) return -1;
    uint32_t u0 = rx_unit_at(e->data, e->wide, pos);
    if (e->unicode && e->wide && u0 >= 0xD800u && u0 <= 0xDBFFu && pos + 1 < e->len) {
        uint32_t u1 = rx_unit_at(e->data, e->wide, pos + 1);
        if (u1 >= 0xDC00u && u1 <= 0xDFFFu) {
            *out_next = pos + 2;
            return (int32_t)(0x10000u + (((u0 - 0xD800u) << 10) | (u1 - 0xDC00u)));
        }
    }
    *out_next = pos + 1;
    return (int32_t)u0;
}

static bool rx_push_undo(RxExec *e, uint8_t tag, uint16_t idx, intptr_t old_val) {
    if (e->undo_len == e->undo_cap) {
        uint32_t ncap = e->undo_cap ? e->undo_cap * 2u : 64u;
        RxUndo *nu = e->undos_heap
                         ? (RxUndo *)rx_mem_resize(e->code, e->undos, (size_t)e->undo_cap * sizeof(RxUndo),
                                                   (size_t)ncap * sizeof(RxUndo))
                         : (RxUndo *)rx_mem_resize(e->code, NULL, 0, (size_t)ncap * sizeof(RxUndo));
        if (!nu) { e->oom = true; return false; }
        if (!e->undos_heap && e->undo_len > 0) {
            memcpy(nu, e->undos, (size_t)e->undo_len * sizeof(RxUndo));
        }
        e->undos = nu;
        e->undo_cap = ncap;
        e->undos_heap = true;
    }
    e->undos[e->undo_len++] = (RxUndo){ .tag = tag, .idx = idx, .old_val = old_val };
    return true;
}

static void rx_unwind_undo(RxExec *e, uint32_t target) {
    while (e->undo_len > target) {
        RxUndo u = e->undos[--e->undo_len];
        if (u.tag == RX_UNDO_CAP) e->caps[u.idx] = (uint8_t *)u.old_val;
        else if (u.tag == RX_UNDO_LOOP_CNT) e->loop_cnt[u.idx] = (uint32_t)u.old_val;
        else e->loop_pos[u.idx] = (int32_t)u.old_val;
    }
}

static bool rx_push_choice(RxExec *e, uint32_t pc, int32_t pos) {
    if (e->choice_len == e->choice_cap) {
        uint32_t ncap = e->choice_cap ? e->choice_cap * 2u : 32u;
        RxChoice *nc = e->choices_heap
                           ? (RxChoice *)rx_mem_resize(e->code, e->choices,
                                                       (size_t)e->choice_cap * sizeof(RxChoice),
                                                       (size_t)ncap * sizeof(RxChoice))
                           : (RxChoice *)rx_mem_resize(e->code, NULL, 0, (size_t)ncap * sizeof(RxChoice));
        if (!nc) { e->oom = true; return false; }
        if (!e->choices_heap && e->choice_len > 0) {
            memcpy(nc, e->choices, (size_t)e->choice_len * sizeof(RxChoice));
        }
        e->choices = nc;
        e->choice_cap = ncap;
        e->choices_heap = true;
    }
    e->choices[e->choice_len++] = (RxChoice){ .pc = pc, .pos = pos, .undo_top = e->undo_len };
    return true;
}

static int rx_exec_at(RxExec *e, int32_t start_pos, uint32_t *io_steps) {
    uint32_t slots = (uint32_t)e->code->slots;
    for (uint32_t i = 0; i < slots; i++) e->caps[i] = NULL;
    e->choice_len = 0;
    e->undo_len = 0;

    RxLookCtx look_stack[16];
    uint32_t look_depth = 0;

    uint32_t pc = 0;
    int32_t pos = start_pos;

    for (;;) {
        if (++(*io_steps) > 2000000u) return -2;
        const RxInsn *in = &e->insns[pc];

        switch (in->op) {
        case RX_OP_MATCH:
            return 1;

        case RX_OP_LOOK_OK: {
            if (look_depth == 0) return 1;
            RxLookCtx *lk = &look_stack[look_depth - 1u];
            if (lk->is_behind && pos != lk->anchor_pos) goto backtrack;
            /* Subpattern matched! */
            look_depth--;
            e->choice_len = lk->base_choice;
            if (lk->is_pos) {
                pos = lk->anchor_pos;
                pc = lk->cont_pc;
                continue;
            } else {
                rx_unwind_undo(e, lk->base_undo);
                goto backtrack;
            }
        }

        case RX_OP_JMP:
            pc = in->u0;
            continue;

        case RX_OP_SPLIT:
            if (!rx_push_choice(e, in->u1, pos)) return -1;
            pc = in->u0;
            continue;

        case RX_OP_CHAR: {
            int32_t next = 0;
            int32_t cp = rx_read_cp(e, pos, &next);
            if (cp < 0 || rx_fold_cp((uint32_t)cp, e->icase) != in->u0) goto backtrack;
            pos = next;
            pc++;
            continue;
        }

        case RX_OP_ANY: {
            int32_t next = 0;
            int32_t cp = rx_read_cp(e, pos, &next);
            if (cp < 0 || (!in->a8 && rx_is_line_term((uint32_t)cp))) goto backtrack;
            pos = next;
            pc++;
            continue;
        }

        case RX_OP_BUILTIN: {
            int32_t next = 0;
            int32_t cp = rx_read_cp(e, pos, &next);
            if (cp < 0 || !rx_match_builtin(in->a8, (uint32_t)cp)) goto backtrack;
            pos = next;
            pc++;
            continue;
        }

        case RX_OP_CLASS: {
            int32_t next = 0;
            int32_t cp_raw = rx_read_cp(e, pos, &next);
            if (cp_raw < 0) goto backtrack;
            uint32_t cp_f = rx_fold_cp((uint32_t)cp_raw, e->icase);
            bool hit = false;
            const RxClassItem *items = e->citems + in->u0;
            for (uint32_t i = 0; i < in->u1; i++) {
                if (items[i].kind == 0) {
                    if (cp_f >= items[i].lo && cp_f <= items[i].hi) { hit = true; break; }
                } else if (rx_match_builtin(items[i].kind, (uint32_t)cp_raw)) {
                    hit = true;
                    break;
                }
            }
            if (in->a8 ? hit : !hit) goto backtrack;
            pos = next;
            pc++;
            continue;
        }

        case RX_OP_BOL:
            if (pos != 0 && !(in->a8 && pos > 0 && rx_is_line_term(rx_unit_at(e->data, e->wide, pos - 1)))) {
                goto backtrack;
            }
            pc++;
            continue;

        case RX_OP_EOL:
            if (pos != e->len && !(in->a8 && pos < e->len && rx_is_line_term(rx_unit_at(e->data, e->wide, pos)))) {
                goto backtrack;
            }
            pc++;
            continue;

        case RX_OP_BOUND: {
            bool pw = (pos > 0) && rx_is_word(rx_unit_at(e->data, e->wide, pos - 1));
            bool cw = (pos < e->len) && rx_is_word(rx_unit_at(e->data, e->wide, pos));
            bool is_b = (pw != cw);
            if (is_b != (in->a8 != 0)) goto backtrack;
            pc++;
            continue;
        }

        case RX_OP_SAVE: {
            uint16_t slot = (uint16_t)in->u0;
            uint8_t *nptr = (uint8_t *)(e->data + ((size_t)pos << e->wide));
            if (e->caps[slot] != nptr) {
                if (!rx_push_undo(e, RX_UNDO_CAP, slot, (intptr_t)e->caps[slot])) return -1;
                e->caps[slot] = nptr;
            }
            pc++;
            continue;
        }

        case RX_OP_BACKREF: {
            uint32_t g = in->u0;
            const uint8_t *sp = e->caps[g * 2u];
            const uint8_t *ep = e->caps[g * 2u + 1u];
            if (!sp || !ep) { pc++; continue; }
            int32_t s_idx = (int32_t)((size_t)(sp - e->data) >> e->wide);
            int32_t e_idx = (int32_t)((size_t)(ep - e->data) >> e->wide);
            int32_t blen = e_idx - s_idx;
            if (pos + blen > e->len) goto backtrack;
            for (int32_t k = 0; k < blen; k++) {
                uint32_t a = rx_fold_cp(rx_unit_at(e->data, e->wide, s_idx + k), e->icase);
                uint32_t b = rx_fold_cp(rx_unit_at(e->data, e->wide, pos + k), e->icase);
                if (a != b) goto backtrack;
            }
            pos += blen;
            pc++;
            continue;
        }

        case RX_OP_LOOP_INIT: {
            uint16_t lid = (uint16_t)in->u0;
            if (!rx_push_undo(e, RX_UNDO_LOOP_CNT, lid, (intptr_t)e->loop_cnt[lid])) return -1;
            if (!rx_push_undo(e, RX_UNDO_LOOP_POS, lid, (intptr_t)e->loop_pos[lid])) return -1;
            e->loop_cnt[lid] = 0;
            e->loop_pos[lid] = -1;
            pc = in->u1;
            continue;
        }

        case RX_OP_LOOP_ENTER: {
            uint16_t lid = (uint16_t)in->u0;
            const RxLoopMeta *lm = &e->loops[lid];
            if (!rx_push_undo(e, RX_UNDO_LOOP_CNT, lid, (intptr_t)e->loop_cnt[lid])) return -1;
            if (!rx_push_undo(e, RX_UNDO_LOOP_POS, lid, (intptr_t)e->loop_pos[lid])) return -1;
            e->loop_cnt[lid]++;
            e->loop_pos[lid] = pos;
            for (uint16_t s = lm->clear_lo; s < lm->clear_hi; s++) {
                if (e->caps[s] != NULL) {
                    if (!rx_push_undo(e, RX_UNDO_CAP, s, (intptr_t)e->caps[s])) return -1;
                    e->caps[s] = NULL;
                }
            }
            pc++;
            continue;
        }

        case RX_OP_LOOP_STEP: {
            uint16_t lid = (uint16_t)in->u0;
            const RxLoopMeta *lm = &e->loops[lid];
            uint32_t cnt = e->loop_cnt[lid];
            int32_t lpos = e->loop_pos[lid];
            if (cnt < lm->min_rep) {
                pc = lm->enter_pc;
            } else if (cnt >= lm->max_rep || (cnt > lm->min_rep && lpos == pos)) {
                pc = lm->exit_pc;
            } else if (lm->greedy) {
                if (!rx_push_choice(e, lm->exit_pc, pos)) return -1;
                pc = lm->enter_pc;
            } else {
                if (!rx_push_choice(e, lm->enter_pc, pos)) return -1;
                pc = lm->exit_pc;
            }
            continue;
        }

        case RX_OP_LOOK: {
            if (look_depth >= 16u) return -2;
            look_stack[look_depth++] = (RxLookCtx){
                .is_behind   = in->a8,
                .is_pos      = in->b8,
                .sub_pc      = in->u0,
                .cont_pc     = in->u1,
                .anchor_pos  = pos,
                .cand_k      = pos,
                .base_choice = e->choice_len,
                .base_undo   = e->undo_len,
            };
            pc = in->u0;
            continue;
        }

        default:
            goto backtrack;
        }

    backtrack:
        if (look_depth > 0) {
            RxLookCtx *lk = &look_stack[look_depth - 1u];
            if (e->choice_len > lk->base_choice) {
                RxChoice ch = e->choices[--e->choice_len];
                rx_unwind_undo(e, ch.undo_top);
                pc = ch.pc;
                pos = ch.pos;
                continue;
            }
            rx_unwind_undo(e, lk->base_undo);
            if (lk->is_behind && lk->cand_k > 0) {
                lk->cand_k--;
                pos = lk->cand_k;
                pc = lk->sub_pc;
                continue;
            }
            /* Subpattern completely failed */
            uint8_t was_pos = lk->is_pos;
            int32_t anchor = lk->anchor_pos;
            uint32_t cont = lk->cont_pc;
            look_depth--;
            if (!was_pos) {
                pos = anchor;
                pc = cont;
                continue;
            }
            goto backtrack;
        }

        if (e->choice_len == 0) return 0;
        {
            RxChoice ch = e->choices[--e->choice_len];
            rx_unwind_undo(e, ch.undo_top);
            pc = ch.pc;
            pos = ch.pos;
        }
    }
}

static int xjs_c11_rx_run(const XjsReCode *code, uint8_t **caps, const uint8_t *data,
                          int pos, int len, int wide) {
    if (!code || !code->program || pos < 0 || pos > len) return 0;
    const RxProgHdr *hdr = (const RxProgHdr *)code->program;
    const uint8_t *base = code->program;

    uint32_t inline_cnt[16];
    int32_t  inline_pos[16];
    uint32_t *lcnt = inline_cnt;
    int32_t  *lpos = inline_pos;
    size_t lcnt_bytes = 0, lpos_bytes = 0;

    if (hdr->loop_count > 16u) {
        lcnt_bytes = (size_t)hdr->loop_count * sizeof(uint32_t);
        lpos_bytes = (size_t)hdr->loop_count * sizeof(int32_t);
        lcnt = (uint32_t *)rx_mem_resize(code, NULL, 0, lcnt_bytes);
        lpos = (int32_t *)rx_mem_resize(code, NULL, 0, lpos_bytes);
        if (!lcnt || !lpos) {
            if (lcnt) rx_mem_resize(code, lcnt, lcnt_bytes, 0);
            if (lpos) rx_mem_resize(code, lpos, lpos_bytes, 0);
            return -1;
        }
    }
    if (hdr->loop_count) {
        memset(lcnt, 0, (size_t)hdr->loop_count * sizeof(uint32_t));
        memset(lpos, 0, (size_t)hdr->loop_count * sizeof(int32_t));
    }

    RxChoice inline_choices[16];
    RxUndo   inline_undos[32];

    RxExec e = {
        .code         = code,
        .hdr          = hdr,
        .insns        = (const RxInsn *)(base + hdr->insn_off),
        .citems       = (const RxClassItem *)(base + hdr->class_off),
        .loops        = (const RxLoopMeta *)(base + hdr->loop_off),
        .data         = data,
        .len          = (int32_t)len,
        .wide         = wide,
        .icase        = (hdr->flags & XJS_C11_RX_FLAG_I) != 0,
        .unicode      = (hdr->flags & (XJS_C11_RX_FLAG_U | XJS_C11_RX_FLAG_V)) != 0,
        .caps         = caps,
        .loop_cnt     = lcnt,
        .loop_pos     = lpos,
        .choices      = inline_choices,
        .choice_len   = 0,
        .choice_cap   = 16u,
        .choices_heap = false,
        .undos        = inline_undos,
        .undo_len     = 0,
        .undo_cap     = 32u,
        .undos_heap   = false,
        .oom          = false,
    };

    bool sticky = (hdr->flags & XJS_C11_RX_FLAG_Y) != 0;
    uint32_t steps = 0;
    int rc = 0;
    int32_t cur = (int32_t)pos;
    for (;;) {
        rc = rx_exec_at(&e, cur, &steps);
        if (rc != 0 || sticky || cur >= (int32_t)len) break;
        if (e.unicode && wide) {
            uint32_t u0 = rx_unit_at(data, wide, cur);
            if (u0 >= 0xD800u && u0 <= 0xDBFFu && cur + 1 < (int32_t)len) {
                uint32_t u1 = rx_unit_at(data, wide, cur + 1);
                if (u1 >= 0xDC00u && u1 <= 0xDFFFu) { cur += 2; continue; }
            }
        }
        cur++;
    }

    if (e.choices_heap) rx_mem_resize(code, e.choices, (size_t)e.choice_cap * sizeof(RxChoice), 0);
    if (e.undos_heap)   rx_mem_resize(code, e.undos,   (size_t)e.undo_cap * sizeof(RxUndo), 0);
    if (lcnt_bytes) rx_mem_resize(code, lcnt, lcnt_bytes, 0);
    if (lpos_bytes) rx_mem_resize(code, lpos, lpos_bytes, 0);
    return rc;
}

static int xjs_c11_rx_identifier(uint32_t cp, int first) {
    if (cp < 0x80u) {
        if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp == '$' || cp == '_') return 1;
        return (!first && cp >= '0' && cp <= '9') ? 1 : 0;
    }
    return cp != 0xFFFDu && (!first || (cp != 0x200Cu && cp != 0x200Du));
}

static inline void *xjs_c11_rx_driver(void) {
    static const XjsReDriver s_driver = {
        xjs_c11_rx_compile,
        xjs_c11_rx_run,
        xjs_c11_rx_release,
        xjs_c11_rx_identifier,
    };
    return (void *)&s_driver;
}
