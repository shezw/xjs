/*
 * XJS Engine
 * src/core/bytecode.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_BYTECODE_H
#define XJS_CORE_BYTECODE_H

enum {
    // Dispatch status distinct from -1 (cold) and positive bailout PCs.
    JIT_SKIP_SITE = (-2),
    CAPTURE_CONTEXT = 2, // index identifies this, arguments or new.target
    BIND_VAR = 1,
    BIND_LET = 2,
    BIND_CONST = 3,
    BIND_PENDING = 4,
    BIND_EVAL_VAR = 8,  // configurable global created by JavaScript eval
    BIND_CHECK_FN = 16, // preflight declarations before creating global properties
    BIND_READONLY = 32, // nonwritable global in a standalone isolate
    // Builtin receiver method IDs (for OP_CALL_BUILTIN — works on String, Array, TypedArray)
    BM_INCLUDES = 0,
    BM_INDEX_OF = 1,
    BM_SLICE = 2,
    BM_STARTS_WITH = 3,
    BM_ENDS_WITH = 4,
    BM_CHAR_CODE = 5,
    BM_SPLIT = 6,
    BM_JOIN = 7,
    BM_POP = 8,
    BM_FILL = 9,
    BM_MAP = 10,
    BM_FILTER = 11,
    BM_FOREACH = 12,
    BM_REDUCE = 13,
    BM_THEN = 14,
    BM_CATCH = 15,
    BM_FINALLY = 16,
    BM_GET = 17,
    BM_SET = 18,
    BM_HAS = 19,
    BM_DELETE = 20,
    BM_CLEAR = 21,
    BM_ADD = 22,
    BM_PUSH = 23,
    SBX_BIAS = 32768,
    FN_FLAG_ASYNC = 1,
    FN_FLAG_HAS_REST = 2,
    FN_FLAG_GENERATOR = 4,
    FN_FLAG_ARROW = 8,
    FN_FLAG_HAS_ARGS = 16,
    FN_FLAG_STRICT = 32,
    FN_FLAG_MODULE = 64, // The entry returns module evaluation, not a script value.
                         // Only the low seven bits affect frame layout and dispatch. Retain the
                         // arity consumed by rest packing, and encode an earlier first default as
                         // index + 1. Zero is the original XJB encoding (length == arity).
    FN_FLAG_METHOD = 128,
    FN_METADATA = 0xFF80,
};

enum Opcode {
    // ─── Opcode Table ─────────────────────────────────────────────────────────────
    OP_NOP = 0,
    OP_MOV = 1,                // R[A] = R[B]
    OP_LOADK = 2,              // R[A] = consts[Bx]
    OP_LOADI = 3,              // R[A] = val_i32(sBx)
    OP_LOAD_PRIM = 4,          // R[A] = prim(B): 0=undef,1=null,2=false,3=true
    OP_ADD = 5,                // R[A] = R[B] + R[C]
    OP_SUB = 6,                // R[A] = R[B] - R[C]
    OP_MUL = 7,                // R[A] = R[B] * R[C]
    OP_DIV = 8,                // R[A] = R[B] / R[C]
    OP_MOD = 9,                // R[A] = R[B] % R[C]
    OP_ADDI = 10,              // ++/--. B holds the old ToNumeric value when A != B.
    OP_NEG = 11,               // R[A] = -R[B]
    OP_NOT = 12,               // R[A] = !truthy(R[B])
    OP_BIT_AND = 13,           // R[A] = R[B] & R[C]
    OP_BIT_OR = 14,            // R[A] = R[B] | R[C]
    OP_BIT_XOR = 15,           // R[A] = R[B] ^ R[C]
    OP_SHL = 16,               // R[A] = R[B] << R[C]
    OP_SHR = 17,               // R[A] = R[B] >> R[C]
    OP_LT = 18,                // R[A] = R[B] <  R[C]
    OP_LE = 19,                // R[A] = R[B] <= R[C]
    OP_EQ = 20,                // R[A] = R[B] == R[C]
    OP_NE = 21,                // R[A] = R[B] != R[C]
    OP_JMP = 22,               // pc += sBx
    OP_JMP_FALSE = 23,         // if !truthy(R[A]) pc += sBx
    OP_JMP_TRUE = 24,          // if truthy(R[A])  pc += sBx
    OP_FOR_LT_INC = 25,        // R[A] += 1; if R[A] < R[A+1] pc += sBx
    OP_NEW_OBJ = 26,           // R[A] = new Object(), B=1 for a module namespace
    OP_GET_PROP = 27,          // R[A] = R[B].prop[ic=C] (Own + Prototype Monomorphic IC!)
    OP_SET_PROP = 28,          // R[A].prop[ic=C] = R[B] (Monomorphic IC!)
    OP_NEW_ARR = 29,           // R[A] = new Array(cap=B)
    OP_NEW_ARR_LEN = 30,       // R[A] = new Array(len=R[B])
    OP_GET_ELEM = 31,          // R[A] = R[B][R[C]]; object key temp C retains its primitive
    OP_SET_ELEM = 32,          // R[A][R[B]] = R[C] (Array / TypedArray)
    OP_ARR_PUSH = 33,          // R[A].push(R[B])
    OP_LEN = 34,               // R[A] = len(R[B]) (Array / TypedArray / String)
    OP_GET_GLOBAL = 35,        // R[A] = globals[Bx]
    OP_SET_GLOBAL = 36,        // globals[Bx] = R[A]
    OP_CALL = 37,              // R[A] = call R[A](R[A+1]..R[A+B]), argc=B
    OP_CALL_DIRECT = 38,       // R[A] = call proto[B](R[A+1]..R[A+C]), argc=C
    OP_CALL_METHOD = 39,       // R[A] = call R[A] with this=R[B], args=R[A+1..A+C]
    OP_RET = 40,               // return R[A]
    OP_RET_UNDEF = 41,         // return undefined
                               // Closures & Upvalues
    OP_CLOSURE = 42,           // R[A] = new Closure(proto=Bx)
    OP_GET_UPVAL = 43,         // R[A] = cur_closure->upvals[B]
    OP_SET_UPVAL = 44,         // cur_closure->upvals[A] = R[B]
                               // Classes, Prototypes, `this`, `new`, `super`, `instanceof`
    OP_THIS = 45,              // R[A] = cur_this
    OP_NEW_CLASS = 46,         // R[A] = create Class(ctor_proto=B, super=R[C] or 0xFF if none)
    OP_DEF_METHOD = 47,        // class R[A].prototype[atom_ic=C] = R[B]
    OP_CONSTRUCT = 48,         // R[A] = new R[A](R[A+1]..R[A+B])
    OP_SUPER_CALL = 49,        // call super constructor on cur_this, args=R[A+1..A+B], class_reg=R[C]
    OP_SUPER_METHOD = 50,      // R[A] = lookup super proto[ic=C] for class in cur_this
    OP_INSTANCEOF = 51,        // R[A] = (R[B] instanceof R[C])
                               // Exceptions: try / catch / throw
    OP_TRY_PUSH = 52,          // push handler (err_reg=A, catch_pc = pc + sBx)
    OP_TRY_POP = 53,           // pop top handler
    OP_THROW = 54,             // throw R[A]
                               // TypedArrays & Builtin Methods
    OP_NEW_TYPED = 55,         // R[A] = new TypedArray(kind=B, len=R[C])
    OP_CALL_BUILTIN = 56,      // R[A] = builtin_method(recv=R[A], method_id=B, argc=C, args=R[A+1..A+C])
                               // Modern JS Core & Math Fast Opcodes
    OP_TYPEOF = 57,            // R[A] = typeof R[B]
    OP_IS_ARRAY = 58,          // R[A] = Array.isArray(R[B])
    OP_SQRT = 59,              // R[A] = Math.sqrt(R[B])
    OP_ROUND = 60,             // R[A] = Math.round(R[B])
    OP_FLOOR = 61,             // R[A] = Math.floor(R[B])
    OP_ABS = 62,               // R[A] = Math.abs(R[B])
                               // Native Zero-Copy TransferBin
    OP_BIN_COUNT = 63,         // R[A] = TransferBin.count
    OP_BIN_FIELD = 64,         // R[A] = TransferBin[R[B]].field[C]
                               // Async / Promise (Phase 3A)
    OP_AWAIT = 65,             // R[A] = await R[B] (suspends async frame & resumes via microtask)
    OP_NEW_PROMISE = 66,       // R[A] = new Promise(executor=R[B])
                               // Modern ES Core: Nullish, Spread, Destructuring, For-Of, Map/Set (Phase 4A)
    OP_JMP_NOT_NULLISH = 67,   // if R[A] != null && R[A] != undefined: pc += sBx
    OP_JMP_NOT_UNDEF = 68,     // if R[A] != undefined: pc += sBx
    OP_ARR_SPREAD = 69,        // append iterable R[B] into array R[A]
    OP_OBJ_SPREAD = 70,        // copy own properties of object R[B] onto object R[A]
    OP_ARR_SLICE_FROM = 71,    // R[A] = slice of array R[B] starting at index C
    OP_ITER_TO_ARR = 72,       // R[A] = array view/materialization of iterable R[B]
    OP_NEW_MAP = 73,           // R[A] = new Map(init=R[B] if C!=0)
    OP_NEW_SET = 74,           // R[A] = new Set(init=R[B] if C!=0)
    OP_TO_STR = 75,            // R[A] = toString(R[B])
                               // ES2022+ Full Web Language Opcodes (Phase 5)
    OP_USHR = 76,              // R[A] = (u32)R[B] >>> R[C]
    OP_BIT_NOT = 77,           // R[A] = ~R[B]
    OP_POW = 78,               // R[A] = R[B] ** R[C]
    OP_TO_NUM = 79,            // R[A] = +R[B]
    OP_LOOSE_EQ = 80,          // R[A] = (R[B] == R[C])
    OP_LOOSE_NE = 81,          // R[A] = (R[B] != R[C])
    OP_IN = 82,                // R[A] = (R[B] in R[C])
    OP_DEL_PROP = 83,          // R[A] = delete R[B].prop[ic=C]
    OP_DEL_ELEM = 84,          // R[A] = delete R[B][R[C]]
    OP_NEW_TARGET = 85,        // R[A] = new.target
    OP_NEW_REGEX = 86,         // R[A] = new RegExp(pat=R[B], flags=R[C])
    OP_DEF_STATIC = 87,        // class R[A][ic=C] = R[B]
    OP_DEF_GETTER = 88,        // obj R[A].defineGetter(ic=C, fn=R[B])
    OP_DEF_SETTER = 89,        // obj R[A].defineSetter(ic=C, fn=R[B])
    OP_DEF_STATIC_GET = 90,    // class R[A].defineStaticGetter(ic=C, fn=R[B])
    OP_DEF_STATIC_SET = 91,    // class R[A].defineStaticSetter(ic=C, fn=R[B])
    OP_DEF_COMP_METHOD = 92,   // class R[A].prototype[R[B]] = R[C]
    OP_DEF_COMP_GET = 93,      // obj R[A].defineGetter(key=R[B], fn=R[C])
    OP_DEF_COMP_SET = 94,      // obj R[A].defineSetter(key=R[B], fn=R[C])
    OP_GET_PRIV = 95,          // R[A] = R[B].#priv[ic=C]
    OP_SET_PRIV = 96,          // R[A].#priv[ic=C] = R[B]
    OP_INIT_PRIV = 97,         // R[A].#priv[ic=C] = R[B] (init in ctor)
    OP_HAS_PRIV = 98,          // R[A] = (#priv[ic=C] in R[B])
    OP_ARGUMENTS = 99,         // R[A] = arguments array-like object
    OP_CALL_SPREAD = 100,      // R[A] = call R[A](...R[B]) with this=R[C] (or undef if C==0xFF)
    OP_CONSTRUCT_SPREAD = 101, // R[A] = new R[A](...R[B])
    OP_FOR_IN_KEYS = 102,      // R[A] = enumerable own+proto keys array of R[B]
    OP_YIELD = 103,            // R[A] = yield R[B] (C=1 for yield*)
    OP_GET_GLOBAL_SAFE = 104,  // R[A] = globals[Bx] (no ReferenceError)
    OP_CLASS_PROTO = 105,      // R[A] = class R[B].prototype
    OP_DEF_STATIC_COMP = 106,  // class R[A][R[B]] = R[C]
    OP_WITH_PUSH = 107,        // push with-scope obj R[A]
    OP_WITH_POP = 108,         // pop with-scope
    OP_TRY_FIN_PUSH = 109,     // try-finally helper
    OP_RETHROW = 110,          // if R[A] truthy: throw R[B]
    OP_DEF_CLASS_GET = 111,    // class R[A].prototype.defineGetter(ic=C, fn=R[B])
    OP_DEF_CLASS_SET = 112,    // class R[A].prototype.defineSetter(ic=C, fn=R[B])
    OP_DEF_CLASS_CGET = 113,   // class R[A].prototype.defineGetter(key=R[B], fn=R[C])
    OP_DEF_CLASS_CSET = 114,   // class R[A].prototype.defineSetter(key=R[B], fn=R[C])
    OP_DEF_STATIC_CGET = 115,  // class R[A].defineStaticGetter(key=R[B], fn=R[C])
    OP_DEF_STATIC_CSET = 116,  // class R[A].defineStaticSetter(key=R[B], fn=R[C])
    OP_SUPER_GET_ELEM = 117,   // R[A] = super_proto[R[B]] for class R[C]
    OP_SET_CLASS_FIELD = 118,  // define instance field on this
    OP_GET_PROP_WIDE = 119,    // R[A] = R[B][const_str(C)] fallback when IC >= 250
    OP_SET_PROP_WIDE = 120,    // R[A][const_str(C)] = R[B] fallback when IC >= 250
    OP_CLOSE_UPVALS = 121,     // close open upvalues >= base + A
    OP_CALLEE = 122,           // R[A] = current executing function/closure
    OP_JS_ADDI = 123,          // JS + or += with an integer literal, including string concatenation
    OP_CHECK_BINDING = 124,    // B=0: check R[A] for TDZ, B=1: reject const write
    OP_DECLARE_GLOBAL = 125,   // reserve global Bx with binding kind A
    OP_INIT_GLOBAL = 126,      // initialize lexical global Bx from R[A]
    OP_LOAD_BIGINT = 127,      // parse literal stored as shared string constant Bx
    OP_SUBI = 128,             // subtract Number literal, C holds the negated immediate
    OP_ARR_HOLE = 129,         // append an elision to R[A]
                               // XJB6 private names are runtime keys captured by the field initializer
                               // and methods of one class evaluation. XJB5 used IC atoms for these ops.
    OP_PRIVATE_KEY = 130,      // R[A] = key for class R[B], ordinal C
    OP_PRIV_READ = 131,        // R[A] = R[B].#key(R[C])
    OP_PRIV_WRITE = 132,       // R[A].#key(R[C]) = R[B]
    OP_PRIV_INIT = 133,
    OP_PRIV_HAS = 134,
    OP_PRIV_GETTER = 135,
    OP_PRIV_SETTER = 136,
    OP_DEF_FIELD = 137,     // define R[A][R[C]] as own data property R[B]
    OP_FRESH_CLOSURE = 138, // preserve identity even without captures
    OP_SUPER_READ = 139,    // R[A] is the receiver, R[B] the base class and R[C] the property
    OP_SUPER_STATIC = 140,
    OP_SUPER_APPLY = 141,    // B=array, C=parent register, or B=255 forward all, C=parent capture
                             // XJB7 keeps the file layout and adds resumable generator and cleanup paths.
    OP_GEN_START = 142,      // suspend after parameter binding, before the body
    OP_FINALLY_PUSH = 143,   // A=completion value, A+1=kind, sBx=cleanup
    OP_FINALLY_END = 144,    // resume a pending return, throw or jump
    OP_LEAVE = 145,          // unwind A handlers before jumping by sBx
    OP_ITER_OPEN = 146,      // A=iterator, A+1=next, B=iterable, C=async
    OP_ITER_STEP = 147,      // A=result, B=iterator, C=delegated
    OP_ITER_READ = 148,      // A=value, A+1=done, B=result, C=delegated
    OP_ITER_CLOSE = 149,     // A=iterator, B=completion kind, C=async
    OP_YIELD_DELEGATE = 150, // A=sent, A+1=resume kind, B=yielded
    OP_DELEGATE_END = 151,   // A=completion, B=resume kind
                             // XJB8 adds pattern and disposal operations without changing FnProto.
    OP_ITER_TAKE = 152,      // A=target, B=iterator, C=0 value, 1 elision, 2 rest
    OP_REQUIRE_OBJECT = 153, // RequireObjectCoercible(R[A])
    OP_TO_KEY = 154,         // R[A] = ToPropertyKey(R[B])
    OP_OBJ_REST = 155,       // R[A] = CopyDataProperties({}, R[B], R[C])
    OP_USING = 156,          // A..A+2 hold value, method and dynamic async mode
    OP_DISPOSE = 157,        // A=result of disposing resource at B
    OP_SUPPRESS = 158,       // combine error B with pending completion at A
                             // XJB9 resolves with bindings lexically, including those captured by closures.
    OP_TO_OBJECT = 159,      // ToObject(R[A])
    OP_WITH_BASE = 160,      // A=object B if it binds key C, otherwise undefined
    OP_WITH_GET = 161,       // A=GetBindingValue(B, C)
    OP_WITH_SET = 162,       // SetMutableBinding(B, C, A)
    OP_STRICT_EVAL = 163,    // Select strict direct eval when A is the intrinsic
                             // XJBA stores one constant block per tagged template site.
    OP_TEMPLATE = 164,       // R[A] = GetTemplateObject(Bx)
    OP_CONST_HIGH = 165,     // upper 16 bits of following constant operand
                             // XJBB checks declarative bindings before deleting a global property.
    OP_DEL_GLOBAL = 166,     // R[A] = delete name[Bx]
};

#define PRIVATE_METHOD_BIT 0x10000000u
// Builtin native function IDs
#define NATIVE_PRINT           0u
#define NATIVE_MATH_SQRT       1u
#define NATIVE_JSON_STRINGIFY  2u
#define NATIVE_JSON_PARSE      3u
#define NATIVE_BRIDGE_INC      4u
#define NATIVE_MATH_MIN        5u
#define NATIVE_MATH_MAX        6u
#define NATIVE_OBJ_KEYS        7u
#define NATIVE_OBJ_FREEZE      8u
#define NATIVE_SET_PROTO       255u
#define NATIVE_PROMISE_RESOLVE 9u
#define NATIVE_PROMISE_REJECT  10u
#define NATIVE_PROMISE_ALL     11u
#define NATIVE_PROMISE_RACE    12u
#define NATIVE_QUEUE_MICROTASK 13u
#define NATIVE_MAP_GET         14u
#define NATIVE_MAP_SET         15u
#define NATIVE_MAP_ADD         16u
#define NATIVE_MAP_HAS         17u
#define NATIVE_MAP_DELETE      18u
#define NATIVE_MAP_CLEAR       19u
// Builtin error class IDs (pre-installed in every Isolate at class IDs 0, 1, 2)
#define CLASS_ID_ERROR      0u
#define CLASS_ID_TYPEERROR  1u
#define CLASS_ID_RANGEERROR 2u
// Fixed pre-interned SharedModule atom IDs (0..10)
#define ATOM_TY_UNDEFINED 0u
#define ATOM_TY_BOOLEAN   1u
#define ATOM_TY_NUMBER    2u
#define ATOM_TY_STRING    3u
#define ATOM_TY_OBJECT    4u
#define ATOM_TY_FUNCTION  5u
#define ATOM_NAME         6u
#define ATOM_MESSAGE      7u
#define ATOM_ERROR        8u
#define ATOM_TYPEERROR    9u
#define ATOM_RANGEERROR   10u
#define XJB_MAGIC         0x33424A58u // "XJB3" LE
#define XJB4_MAGIC        0x34424A58u // XJB3 layout with OP_JS_ADDI
#define XJB5_MAGIC        0x35424A58u // same layout, checked bindings, strict functions, BigInt literals
#define XJB6_MAGIC        0x36424A58u // same layout, runtime private names and module bindings
#define XJB7_MAGIC        0x37424A58u // generator suspension and iterator cleanup
#define XJB8_MAGIC        0x38424A58u // destructuring and explicit resource management
#define XJB9_MAGIC        0x39424A58u // object environment records
#define XJBA_MAGIC        0x41424A58u // cached template sites and wide constant indexes
#define XJBB_MAGIC        0x42424A58u // global identifier deletion

struct AtomEntry {
    uint32_t off;
    uint32_t len;
    uint32_t hash;
};

struct UpvalDesc {
    uint8_t is_local;
    uint8_t index;
    uint16_t pad;
};

struct FnProto {
    uint32_t name_atom;
    uint8_t arity;
    uint8_t max_regs;
    uint16_t ic_count;
    uint32_t ic_base;
    uint32_t code_off;
    uint32_t code_len;
    uint32_t upval_base;
    uint16_t upval_count;
    uint16_t flags;
};

// An imported script keeps instruction PCs and constant indices local to
// the image. Only the tables that refer into an isolate are relocated.
// This descriptor is never serialized. All XJB records have fixed widths.
struct XjbImage {
    XjbImage *next;
    const uint8_t *bytes;
    size_t size;
    void *storage;
    uint32_t version;
    const uint32_t *code;
    uint32_t code_len;
    const JsVal *constants;
    uint32_t constants_len;
    uint32_t proto_base;
    uint32_t entry;
    uint32_t template_top;
    uint32_t *atoms;
    uint32_t atoms_len;
    uint16_t *globals;
};

#define PROTO_META_MUTED  1u
#define PROTO_META_STDLIB 2u

struct SharedModule {
    uint32_t *code;
    uint32_t code_len;
    uint32_t code_cap;
    JsVal *consts;
    uint32_t consts_len;
    uint32_t consts_cap;
    uint8_t *str_pool;
    uint32_t str_len;
    uint32_t str_cap;
    AtomEntry *atoms;
    uint32_t atoms_len;
    uint32_t atoms_cap;
    FnProto *protos;
    uint32_t protos_len;
    uint32_t protos_cap;
    UpvalDesc *upvals;
    uint32_t upvals_len;
    uint32_t upvals_cap;
    uint32_t *ic_atoms;
    uint32_t ic_total;
    uint32_t ic_cap;
    uint32_t *global_atoms;
    uint32_t globals_len;
    uint32_t globals_cap;
    uint32_t *atom_ht;
    uint32_t atom_ht_cap;
    uint32_t entry_proto;
    // Older compilers installed private static methods as ordinary properties.
    bool legacy_private_keys;
    bool legacy_generators;
    bool oom;
    // Keep FnProto independent of pointer size for on-disk compatibility.
    // The side table exists only when the host links bytecode into a VM.
    XjbImage *images;
    XjbImage **proto_images;
    uint32_t proto_images_len;
    uint32_t proto_images_cap;
    uint32_t *proto_files;
    uint32_t proto_files_cap;
    uint8_t *proto_muted;
    uint32_t proto_muted_cap;
    uint16_t *proto_base_cols;
    uint32_t proto_base_cols_cap;
    uint32_t image_constants;
    const char **rom_ptrs;
    uint32_t rom_ptrs_cap;
};

XJS_LOCAL uint32_t enc_abc(uint8_t op, uint8_t a, uint8_t b, uint8_t c);
XJS_LOCAL uint32_t enc_abx(uint8_t op, uint8_t a, uint16_t bx);
XJS_LOCAL uint32_t enc_asbx(uint8_t op, uint8_t a, int32_t sbx);
XJS_LOCAL uint8_t dec_op(uint32_t ins);
XJS_LOCAL uint8_t dec_a(uint32_t ins);
XJS_LOCAL uint8_t dec_b(uint32_t ins);
XJS_LOCAL uint8_t dec_c(uint32_t ins);
XJS_LOCAL uint16_t dec_bx(uint32_t ins);
XJS_LOCAL int32_t dec_sbx(uint32_t ins);
XJS_LOCAL uint32_t fnv1a_32(const uint8_t *data, uint32_t len);
XJS_LOCAL JsVal image_constant(const XjbImage *self, uint32_t k);
XJS_LOCAL void image_release(XjbImage *self);
XJS_LOCAL XjbImage *module_image_at(const SharedModule *self, uint32_t index);
XJS_LOCAL const uint32_t *module_code_for(const SharedModule *self, uint32_t index);
XJS_LOCAL void module_init(SharedModule *self);
XJS_LOCAL void module_destroy(SharedModule *self);
XJS_LOCAL void module_atom_ht_rehash(SharedModule *self, uint32_t ncap);
XJS_LOCAL uint32_t module_intern_atom(SharedModule *self, const uint8_t *s, uint32_t len);
XJS_LOCAL uint32_t module_intern_cstr(SharedModule *self, StrView s);
XJS_LOCAL const uint8_t *module_atom_ptr(const SharedModule *self, uint32_t atom_id);
XJS_LOCAL uint32_t module_atom_len(const SharedModule *self, uint32_t atom_id);
XJS_LOCAL uint32_t module_add_const(SharedModule *self, JsVal v);
XJS_LOCAL uint32_t module_append_const(SharedModule *self, JsVal v);
XJS_LOCAL uint32_t module_emit(SharedModule *self, uint32_t ins);
XJS_LOCAL uint32_t module_add_ic_atom(SharedModule *self, uint32_t atom_id);
XJS_LOCAL uint32_t module_add_upval_desc(SharedModule *self, uint8_t is_local, uint8_t index);
XJS_LOCAL uint32_t module_add_proto(SharedModule *self, uint32_t name_atom, uint8_t arity, uint16_t flags);
XJS_LOCAL uint16_t module_intern_global(SharedModule *self, uint32_t atom_id);
XJS_LOCAL int32_t module_find_global(const SharedModule *self, uint32_t atom_id);
XJS_LOCAL size_t module_byte_footprint(const SharedModule *self);
XJS_LOCAL void xjb_header(const SharedModule *m, uint32_t *hdr);
XJS_LOCAL bool xjb_save(const SharedModule *m, const char *path);
XJS_LOCAL bool xjb_load(SharedModule *m, const char *path);

#endif
