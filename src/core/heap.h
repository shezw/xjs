/*
 * XJS Engine
 * src/core/heap.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_HEAP_H
#define XJS_CORE_HEAP_H

#define OBJ_INLINE_SLOTS  8u
#define CLO_INLINE_UPVALS 4u
#define FREE_NONE         0xFFFFFFFFu
#define NO_PROTO          0xFFFFFFFFu
#define NO_CLASS          0xFFFFFFFFu
#define ATOM_LOCAL_BIT    0x80000000u
#define ATOM_SYM_BIT      0x40000000u
// Reserved for private keys. Only legacy bytecode uses shared atom IDs here.
// User strings, including ones that look like compiler names, stay visible.
#define ATOM_PRIVATE_BIT 0x20000000u
#define HOST_NATIVE_BASE 0x1000u
// Well-known Symbol IDs (0..12)
#define SYM_ITERATOR             0u
#define SYM_ASYNC_ITERATOR       1u
#define SYM_TO_STRING_TAG        2u
#define SYM_HAS_INSTANCE         3u
#define SYM_TO_PRIMITIVE         4u
#define SYM_SPECIES              5u
#define SYM_MATCH                6u
#define SYM_REPLACE              7u
#define SYM_SEARCH               8u
#define SYM_SPLIT                9u
#define SYM_IS_CONCAT_SPREADABLE 10u
#define SYM_UNSCOPABLES          11u
#define SYM_MATCH_ALL            12u
#define SYM_DISPOSE              13u
#define SYM_ASYNC_DISPOSE        14u
// Large functions may share an IC between reads and writes of the same
// property. Tag the second read shape so it cannot become a SET transition.
#define IC_SECOND_SHAPE 0x80000000u
#define IC_ABSENT_TAG   0xC0000000u
#define IC_ABSENT_SLOT  0xFFFEu

enum {
    PROMISE_PENDING = 0,
    PROMISE_FULFILLED = 1,
    PROMISE_REJECTED = 2,
    PROMISE_LOCKED = 1,   // Consumed the initial resolver pair.
    PROMISE_HANDLED = 2,  // Attached at least one reaction.
    PROMISE_REPORTED = 4, // The host delivered an unhandled rejection.
    REACT_THEN = 0,
    REACT_ASYNC_RESUME = 1,
    REACT_ALL = 2,
    REACT_RACE = 3,
    REACT_FORWARD = 4,
    REACT_FINALLY = 5,
    REACT_THENABLE = 6,
    JOB_REACTION = 0,
    JOB_ASYNC_RESUME = 1,
    JOB_CALLBACK = 2,
    OBJ_KIND_NORMAL = 0,
    OBJ_KIND_MAP = 1,
    OBJ_KIND_SET = 2,
    OBJ_KIND_PROXY = 3,
    OBJ_KIND_REGEX = 4,
    OBJ_KIND_DATE = 5,
    OBJ_KIND_WEAKMAP = 6,
    OBJ_KIND_WEAKSET = 7,
    OBJ_KIND_WEAKREF = 8,
    OBJ_KIND_FINREG = 9,
    OBJ_KIND_BOUND_FN = 10,
    OBJ_KIND_GEN = 11,
    OBJ_KIND_EXOTIC = 12,
    OBJ_KIND_RE_ITER = 13,
    OBJ_KIND_INDEX_ITER = 14,
    OBJ_KIND_BOXED_STRING = 15,
    OBJ_KIND_BOXED_PRIMITIVE = 16,
    OBJ_KIND_REVOKER = 17,
    OBJ_KIND_NAMESPACE = 18,
    OBJ_KIND_RAW_JSON = 19,
    // Slots 20..23 are reserved for iterator helpers and disposable stacks.
    OBJ_KIND_ERROR = 24,
    PROP_WRITABLE = 1,
    PROP_ENUMERABLE = 2,
    PROP_CONFIGURABLE = 4,
    PROP_ACCESSOR = 8,
    PROP_DELETED = 16,
    PROP_PRIVATE = 32,
    PROP_DEFAULT = 7, // writable | enumerable | configurable
    HOST_CTOR = 1,
    HOST_MATH = 2,
    ACCESSOR_STATIC = 1,
    ACCESSOR_TRACED = 2,
    // Free, allocated and marked are mutually exclusive. A single state
    // leaves room for metadata without growing either JIT-visible header.
    SLOT_FREE = 0,
    SLOT_LIVE = 1,
    SLOT_MARKED = 2,
    // Monotonic integrity levels share the original byte checked by both JITs.
    INTEGRITY_OPEN = 0,
    INTEGRITY_FIXED = 1,
    INTEGRITY_SEALED = 2,
    INTEGRITY_FROZEN = 3,
    FRAME_RUNNING = 0,
    FRAME_AWAIT = 1,
    FRAME_DONE = 2,
    FRAME_START = 3,
    FRAME_YIELD = 4,
    FRAME_DELEGATE = 5,
    RESUME_NEXT = 0,
    RESUME_THROW = 1,
    RESUME_RETURN = 2,
    // Compress adjacent atom IDs in runs of at most 32768 slots. The
    // remaining bit tells GC whether the chain can contain a weakly held
    // symbol. Splitting longer runs preserves all 65535 property slots.
    SHAPE_RUN_MASK = 0x7FFFu,
    SHAPE_SYMBOL = 0x8000u,
};

struct HostExoticOps {
    XjsExoticGetFn exotic_get;
    XjsExoticSetFn exotic_set;
    XjsExoticHasFn exotic_has;
    XjsExoticDelFn exotic_del;
    XjsExoticKeysFn exotic_keys;
    XjsExoticGetRecvFn exotic_get_recv;
    XjsExoticSetExtFn exotic_set_ext;
    XjsExoticDescFn exotic_desc;
    XjsExoticDefineFn exotic_define;
    XjsExoticPreventFn exotic_prevent;
    XjsExoticExtensibleFn exotic_extensible;
    XjsExoticKeysExtFn exotic_keys_ext;
};

struct HostClassEntry {
    void *opaque;
    XjsTraceFn trace_fn;
    XjsFinalizerFn finalizer_fn;
    HostExoticOps *exotic;
    bool index_only;
};

struct HostNativeEntry {
    XjsNativeFn fn_ptr;
    void *user_data;
    uint32_t prop_obj;
    uint8_t kind; // Math entries are pure for numeric arguments.
    uint8_t length;
    uint16_t name_atom;
};

// Native IDs below HOST_NATIVE_BASE are sparse, shared VM opcodes. Keep
// mutable properties per isolate, only for builtins it actually exposes.
struct BuiltinEntry {
    uint32_t prop_obj;
    uint32_t name_atom;
    uint16_t id;
    uint8_t length;
};

struct JsPropDesc {
    uint32_t atom_id;
    uint8_t flags;
    uint8_t pad0;
    uint16_t position; // 1-based enumeration position after re-insertion
    JsVal getter;
    JsVal setter;
};

struct JsObjectAux {
    JsPropDesc *descs;
    uint32_t descs_len;
    uint32_t descs_cap;
    uint8_t accessors;
    uint8_t reordered;
    uint8_t null_proto;
    uint8_t regexp_derived;
    uint32_t weak_next; // Only used while tracing a WeakRef.
    uint32_t desc_keys; // Low atom bits. Descriptors retain their keys on delete.
    JsVal aux_val0;     // Proxy target / Bound fn / WeakRef target / RegExp pattern
    JsVal aux_val1;     // Proxy handler / Bound this / RegExp flags
    JsVal aux_val2;     // Bound args array / FinReg callback
    double aux_f64;     // Date epoch ms
    void *exotic_ctx;
};

struct JsSymbolEntry {
    JsVal desc;
    uint8_t is_global;
    uint8_t gc_mark;
    uint16_t pad1;
};

struct ExtPinEntry {
    JsVal val;
    uint32_t refcount;
    uint32_t gc_int_refs;
};

struct FinRegCell {
    FinRegCell *next;
    uint32_t finreg_oid;
    JsVal target;
    JsVal held_value;
    JsVal unreg_token;
};

struct JsObject {
    uint32_t shape_id;
    uint32_t proto_obj; // Free slots use this index for the free list.
    uint16_t overflow_cap;
    uint16_t native_class_id; // 0 = ordinary JS object; >=1 = host external class
    uint8_t gc_state;
    uint8_t hidden_slots; // non-enumerable, writable, configurable data slots
    uint8_t integrity;
    uint8_t special_kind; // 0=normal, 1=Map, 2=Set, 3=Proxy, ...
    void *native_ptr;     // Opaque C host pointer (e.g. Aster ScriptNode*)
    JsVal inline_slots[OBJ_INLINE_SLOTS];
    JsVal *overflow;
    JsObjectAux *aux;
};

struct JsArray {
    JsVal *data;
    uint32_t len;
    uint32_t cap;
    uint32_t prop_obj;
    uint8_t gc_state;
    uint8_t joining;
    uint8_t indexed_props; // rare own descriptors in prop_obj
    uint8_t fixed_length;
    uint32_t next_free;
    uint8_t arguments_object;
    // Sparse storage uses the same allocation as dense elements. Slot 0
    // holds the count, followed by sorted (u32 index, JsVal value) pairs.
    // indexed_props also blocks the JIT's dense element path.
    uint8_t sparse;
};

struct JsTypedArray {
    uint8_t *data;
    uint32_t len;
    uint32_t byte_len;
    uint8_t kind;
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint8_t owns_data;
    uint32_t props_or_next; // property object while live, free-list link otherwise
    uint32_t buf_id;
    uint32_t byte_offset;
    uint32_t flags;
    uint32_t extent; // buffer maximum, or original element count of a fixed view
};

// Long sequences built from code units can be shared by immutable
// prefixes. No host pointer is exposed until that prefix is flattened.
struct WideText {
    uint16_t *units;
    uint32_t used;
    uint32_t capacity;
    uint32_t refs;
};

// Short UTF-8 strings share stable pages. Relocating the LocalStr table
// must never invalidate a borrowed C string. Only partial pages are linked.
struct StringPool {
    ShortStrings *partial;
};

struct ShortStrings {
    uint8_t data[256];
    ShortStrings *next;
    uint8_t head;
    uint8_t used;
    uint8_t live;
};

struct LocalStr {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;          // Allocated bytes. Shared prefixes and page slots use zero.
    uint32_t hash_or_next; // Lazy map hash while live, free-list link otherwise.
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint8_t wide;
    uint8_t small; // Pool in the top two bits, 1-based slot below. Zero means standalone.
};

struct JsUpval {
    bool is_open;
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint8_t context_op; // lexical context opcode, zero for ordinary bindings
    uint32_t stack_slot;
    uint32_t next_id; // Open capture chain or free list, never both.
    JsVal closed_val;
};

struct JsClosure {
    uint32_t proto_idx;
    uint16_t upval_count;
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint32_t next_free;
    uint32_t prop_obj;
    uint32_t inline_upvals[4];
    uint32_t *upval_ids;
};

struct JsClass {
    JsVal ctor_fn;
    uint32_t parent_class;
    uint32_t proto_obj;
    uint32_t static_obj;
    uint32_t name_atom;
    uint8_t is_builtin_error;
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint8_t no_prototype;
};

struct PromiseReaction {
    uint8_t kind;
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint8_t pad;
    uint32_t target_promise;
    uint32_t aux_id;   // AsyncFrame id (REACT_ASYNC_RESUME) or AllState id (REACT_ALL)
    uint32_t slot_idx; // index in Promise.all output array
    uint32_t next_reaction;
    uint32_t next_free;
    JsVal on_fulfilled;
    JsVal on_rejected;
};

struct JsPromise {
    uint8_t state; // 0=pending, 1=fulfilled, 2=rejected
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint8_t flags;
    uint32_t reactions_head;
    uint32_t reactions_tail;
    uint32_t props_or_next; // property object while live, free-list link otherwise
    JsVal result;
};

struct JsPromiseAllState {
    uint32_t arr_id;
    uint32_t out_promise;
    uint32_t remaining;
    uint8_t settled;
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint8_t pad;
    uint32_t next_free;
};

struct AsyncTrySave {
    uint32_t catch_pc;
    uint8_t err_reg;
    uint8_t cleanup;
    uint16_t pad1;
};

#define ASYNC_INLINE_REGS 16u

struct JsAsyncFrame {
    uint32_t proto_idx;
    uint32_t closure_id;
    uint32_t pc;
    uint32_t result_promise;
    JsVal this_val;
    JsVal args_val;
    JsVal *saved_regs;
    AsyncTrySave *saved_trys;
    uint8_t saved_reg_count;
    uint8_t saved_reg_cap;
    uint8_t saved_try_count;
    uint8_t resume_reg;
    uint8_t state;
    uint8_t generator; // 1 sync, 2 async
    bool awaiting_return;
    bool driving;
    JsVal requests;
    uint32_t request_pos;
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint8_t pad;
    uint32_t next_free; // Active caller while running, free list after sweep
    uint32_t suspended_upvals;
    JsVal inline_regs[ASYNC_INLINE_REGS];
};

struct Microtask {
    uint8_t kind;
    uint8_t is_rejected;
    uint16_t pad;
    uint32_t target_id;
    JsVal val;
};

struct MapEntry {
    JsVal key;
    JsVal val;
    uint32_t sequence; // surviving entries keep their insertion order across rehash
    uint32_t hash;
};

struct JsMap {
    MapEntry *entries;
    uint32_t entries_len;
    uint32_t entries_cap;
    uint32_t size;
    uint32_t next_sequence;
    int32_t *buckets;
    uint32_t buckets_cap;
    uint8_t is_set;
    uint8_t gc_mark;
    uint8_t gc_alive;
    uint8_t pad;
    uint32_t next_free;
};

struct Shape {
    uint32_t parent_id;
    uint32_t atom_id;
    uint32_t keys;      // A clear bit rules out this key on the whole parent chain.
    uint16_t run_flags; // Run length minus one and SHAPE_SYMBOL.
    uint16_t prop_count;
};

// Shape IDs remain stable across table growth. Small objects never allocate
// scratch storage. Larger snapshots are charged to the isolate's budget.
struct OwnKeys {
    uint32_t small[16];
    uint32_t *ids;
    uint32_t count;
    size_t allocated;
};

struct IcEntry {
    uint32_t shape_id;
    uint32_t proto_guard;
    uint32_t holder_obj;
    // SET: shape transition. Own GET: second shape, prototype and slot.
    // Inherited data guards one intermediate shape and the holder. For
    // accessors, slot_idx names a live descriptor. The transition fields
    // guard up to three intermediate shapes without enlarging each IC.
    uint32_t trans_from;
    uint32_t trans_to;
    uint16_t slot_idx;
    uint16_t trans_slot;
};

struct TransferRecord {
    int32_t id;
    double x;
    double y;
    double weight;
};

struct TransferBin {
    TransferRecord *records;
    uint32_t count;
};

struct IsolateHeap {
    XjsMem mem;
    JsObject *objs;
    uint32_t objs_len;
    uint32_t objs_cap;
    uint32_t free_obj;
    JsArray *arrs;
    uint32_t arrs_len;
    uint32_t arrs_cap;
    uint32_t free_arr;
    JsTypedArray *typeds;
    uint32_t typeds_len;
    uint32_t typeds_cap;
    uint32_t free_typed;
    uint32_t typed_length_custom;
    LocalStr *strs;
    uint32_t strs_len;
    uint32_t strs_cap;
    uint32_t free_str;
    StringPool string_pools[3];
    JsClosure *closures;
    uint32_t closures_len;
    uint32_t closures_cap;
    uint32_t free_clo;
    JsUpval *upvals;
    uint32_t upvals_len;
    uint32_t upvals_cap;
    uint32_t free_upval;
    JsClass *classes;
    uint32_t classes_len;
    uint32_t classes_cap;
    JsPromise *promises;
    uint32_t promises_len;
    uint32_t promises_cap;
    uint32_t free_promise;
    PromiseReaction *reactions;
    uint32_t reactions_len;
    uint32_t reactions_cap;
    uint32_t free_reaction;
    JsPromiseAllState *all_states;
    uint32_t all_states_len;
    uint32_t all_states_cap;
    uint32_t free_all_state;
    JsAsyncFrame *async_frames;
    uint32_t async_frames_len;
    uint32_t async_frames_cap;
    uint32_t free_async_frame;
    Microtask *jobs;
    uint32_t jobs_head;
    uint32_t jobs_tail;
    uint32_t jobs_cap;
    JsMap *maps;
    uint32_t maps_len;
    uint32_t maps_cap;
    uint32_t free_map;
    Shape *shapes;
    uint32_t shapes_len;
    uint32_t shapes_cap;
    uint32_t *edge_ht;
    uint32_t edge_ht_cap;
    uint8_t *latom_pool;
    uint32_t latom_pool_len;
    uint32_t latom_pool_cap;
    AtomEntry *latoms;
    uint32_t latoms_len;
    uint32_t latoms_cap;
    uint32_t *latom_ht;
    uint32_t latom_ht_cap;
    // Dynamic external host classes & host native callbacks (unlimited for Aster DOM/CSSOM/WebIDL)
    HostClassEntry *host_classes;
    uint16_t host_class_count;
    uint16_t host_class_cap;
    BuiltinEntry *builtins;
    uint32_t builtins_count;
    uint32_t builtins_cap;
    HostNativeEntry *host_natives;
    uint32_t host_native_count;
    uint32_t host_native_cap;
    uint32_t *proto_props;
    uint32_t proto_props_cap;
    // Symbols table (well-known symbols 0..12 pre-allocated)
    JsSymbolEntry *symbols;
    uint32_t symbols_len;
    uint32_t symbols_cap;
    // External C host GC pins (JS_DupValue / JS_FreeValue root table)
    ExtPinEntry *ext_pins;
    uint32_t ext_pins_len;
    uint32_t ext_pins_cap;
    uint32_t *ext_pin_ht;
    uint32_t ext_pin_ht_cap;
    uint32_t ext_pin_used;
    uint32_t ext_pin_free;
    JsVal *mark_stack;
    uint32_t mark_sp;
    uint32_t mark_cap;
    uint32_t alloc_since_gc;
    uint32_t short_since_gc;
    uint32_t gc_threshold;
    uint32_t gc_runs;
    uint32_t live_objects;
    uint32_t max_live_proto;
    FinRegCell *fin_cells;
    FinRegCell *fired_fin_cells;
    uint64_t *arr_buf8_pool[512];
    uint32_t arr_buf8_count;
    uint64_t *arr_buf16_pool[256];
    uint32_t arr_buf16_count;
    uint64_t *arr_buf32_pool[256];
    uint32_t arr_buf32_count;
    size_t gc_byte_threshold;
    size_t live_bytes_at_gc;
};

XJS_LOCAL void aux_note_accessor(JsObjectAux *self, JsVal getter, JsVal setter);
XJS_LOCAL uint8_t hidden_slot_bit(int32_t slot);
XJS_LOCAL uint32_t array_lower_bound(const JsArray *self, uint32_t index);
XJS_LOCAL uint32_t array_next_index(const JsArray *self, uint32_t start);
XJS_LOCAL bool array_has(const JsArray *self, uint32_t idx);
XJS_LOCAL JsVal array_get(const JsArray *self, uint32_t idx);
XJS_LOCAL void array_truncate(JsArray *self, uint32_t len);
XJS_LOCAL bool wide_text_grow(WideText *self, XjsMem *mem, uint32_t count);
XJS_LOCAL void wide_text_release(WideText *self, XjsMem *mem);
XJS_LOCAL bool local_str_flatten(LocalStr *self, XjsMem *mem);
XJS_LOCAL uint32_t *closure_upval_ptr(JsClosure *self);
XJS_LOCAL uint32_t js_map_first_sequence(const JsMap *self);
XJS_LOCAL uint32_t js_map_cursor_index(const JsMap *self, uint32_t sequence);
XJS_LOCAL uint32_t array_index(const uint8_t *p, uint32_t len);
XJS_LOCAL void own_keys_release(OwnKeys *self, XjsMem *mem);
XJS_LOCAL void ic_entry_second_shape(IcEntry *self, JsObject *obj, uint16_t slot);
XJS_LOCAL void transfer_bin_destroy(TransferBin *self);
XJS_LOCAL void heap_set_defaults(IsolateHeap *self);
XJS_LOCAL void heap_init_with_mem(IsolateHeap *self, XjsMem *m);
XJS_LOCAL void heap_destroy(IsolateHeap *self);
XJS_LOCAL uint16_t heap_register_host_class(IsolateHeap *self, void *opaque, XjsTraceFn trace_fn,
                                            XjsFinalizerFn fin_fn);
XJS_LOCAL BuiltinEntry *heap_builtin_entry(IsolateHeap *self, uint32_t id, bool create);
XJS_LOCAL uint32_t heap_register_host_native(IsolateHeap *self, XjsNativeFn fn_ptr, void *user_data);
XJS_LOCAL uint32_t heap_new_symbol(IsolateHeap *self, JsVal desc, bool is_global);
XJS_LOCAL void heap_pin_val(IsolateHeap *self, JsVal v);
XJS_LOCAL void heap_unpin_val(IsolateHeap *self, JsVal v);
XJS_LOCAL uint32_t heap_find_or_intern_atom(IsolateHeap *self, const SharedModule *m, const uint8_t *s,
                                            uint32_t len);
XJS_LOCAL void heap_resolve_atom(const IsolateHeap *self, const SharedModule *m, uint32_t atom_id,
                                 const uint8_t **out_ptr, uint32_t *out_len);
XJS_LOCAL uint32_t heap_new_object_with_proto(IsolateHeap *self, uint32_t proto_obj);
XJS_LOCAL JsObjectAux *heap_ensure_obj_aux(IsolateHeap *self, uint32_t obj_id);
XJS_LOCAL int32_t heap_obj_find_desc_idx(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id);
XJS_LOCAL JsPropDesc *heap_obj_find_desc(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id);
XJS_LOCAL JsPropDesc *heap_obj_upsert_desc(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id);
XJS_LOCAL bool heap_hide_inline(IsolateHeap *self, uint32_t oid, uint32_t atom, int32_t slot);
XJS_LOCAL void heap_define_hidden(IsolateHeap *self, uint32_t oid, uint32_t atom, JsVal value);
XJS_LOCAL void heap_obj_define_accessor(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id, bool is_setter,
                                        JsVal fn_val, bool enumerable);
XJS_LOCAL bool heap_obj_delete_prop(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id);
XJS_LOCAL bool heap_obj_has_own_prop(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id);
XJS_LOCAL bool heap_obj_has_prop(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id);
XJS_LOCAL uint32_t heap_new_object(IsolateHeap *self);
XJS_LOCAL uint32_t heap_new_host_object(IsolateHeap *self, uint16_t host_class_id, void *native_ptr);
XJS_LOCAL uint32_t heap_new_class(IsolateHeap *self, JsVal ctor_fn, uint32_t parent_class, uint32_t name_atom,
                                  uint8_t is_builtin_error);
XJS_LOCAL uint32_t heap_func_prop_obj(IsolateHeap *self, JsVal fn_v, bool create, uint32_t fn_proto);
XJS_LOCAL bool heap_is_instanceof(IsolateHeap *self, JsVal obj_v, JsVal cls_v);
XJS_LOCAL uint32_t heap_new_array(IsolateHeap *self, uint32_t init_cap);
XJS_LOCAL uint32_t heap_new_array_len(IsolateHeap *self, uint32_t len);
XJS_LOCAL void heap_arr_push(IsolateHeap *self, uint32_t arr_id, JsVal v);
XJS_LOCAL void heap_arr_set(IsolateHeap *self, uint32_t arr_id, uint32_t idx, JsVal v);
XJS_LOCAL uint32_t heap_typed_elem_size(uint8_t kind);
XJS_LOCAL uint32_t heap_new_typed_array(IsolateHeap *self, uint8_t kind, uint32_t len);
XJS_LOCAL uint32_t heap_typed_buffer(IsolateHeap *self, uint32_t id);
XJS_LOCAL uint32_t heap_new_typed_view(IsolateHeap *self, uint8_t kind, uint32_t backing_id,
                                       uint32_t byte_offset, uint32_t elem_len);
XJS_LOCAL bool heap_resize_buffer(IsolateHeap *self, uint32_t id, uint32_t size, bool refresh);
XJS_LOCAL void heap_detach_buffer(IsolateHeap *self, uint32_t id);
XJS_LOCAL void heap_big_view(const IsolateHeap *self, JsVal v, BigDigits *out);
XJS_LOCAL JsVal heap_big_adopt(IsolateHeap *self, BigDigits *v);
XJS_LOCAL bool heap_big_equal(const IsolateHeap *self, JsVal a, JsVal b);
XJS_LOCAL JsVal heap_big_string(IsolateHeap *self, JsVal v, uint32_t radix);
XJS_LOCAL JsVal heap_big_from_bits(IsolateHeap *self, uint64_t bits, bool signed_value);
XJS_LOCAL uint64_t heap_big_bits(IsolateHeap *self, JsVal v);
XJS_LOCAL JsVal heap_typed_get(IsolateHeap *self, uint32_t tid, uint32_t idx);
XJS_LOCAL void heap_typed_set(IsolateHeap *self, uint32_t tid, uint32_t idx, JsVal v);
XJS_LOCAL uint32_t heap_new_short_str(IsolateHeap *self, const uint8_t *first, uint32_t left,
                                      const uint8_t *last, uint32_t right);
XJS_LOCAL uint32_t heap_new_local_str(IsolateHeap *self, const uint8_t *data, uint32_t len);
XJS_LOCAL JsVal heap_wide_prefix(IsolateHeap *self, WideText *w, uint32_t len, uint32_t appended);
XJS_LOCAL uint32_t heap_adopt_local_str(IsolateHeap *self, uint8_t *buf, uint32_t len, uint32_t cap);
XJS_LOCAL uint32_t heap_new_upval(IsolateHeap *self, uint32_t stack_slot);
XJS_LOCAL uint32_t heap_new_closure(IsolateHeap *self, uint32_t proto_idx, uint16_t upval_count);
XJS_LOCAL uint32_t heap_new_promise(IsolateHeap *self);
XJS_LOCAL uint32_t heap_new_reaction(IsolateHeap *self, uint8_t kind, uint32_t target_promise, uint32_t aux_id,
                                     uint32_t slot_idx, JsVal on_ful, JsVal on_rej);
XJS_LOCAL uint32_t heap_new_all_state(IsolateHeap *self, uint32_t arr_id, uint32_t out_promise,
                                      uint32_t remaining);
XJS_LOCAL uint32_t heap_new_async_frame(IsolateHeap *self, uint32_t proto_idx, uint32_t closure_id,
                                        JsVal this_val, uint32_t result_promise);
XJS_LOCAL void heap_free_async_frame_buffers(IsolateHeap *self, JsAsyncFrame *af);
XJS_LOCAL void heap_enqueue_job(IsolateHeap *self, uint8_t kind, uint8_t is_rejected, uint32_t target_id,
                                JsVal val);
XJS_LOCAL bool heap_has_pending_jobs(const IsolateHeap *self);
XJS_LOCAL bool heap_dequeue_job(IsolateHeap *self, Microtask *out);
XJS_LOCAL uint32_t heap_new_map_obj(IsolateHeap *self, bool is_set);
XJS_LOCAL void heap_map_set(IsolateHeap *self, const SharedModule *m, uint32_t mid, JsVal key, JsVal val);
XJS_LOCAL JsVal heap_map_get(IsolateHeap *self, const SharedModule *m, uint32_t mid, JsVal key);
XJS_LOCAL bool heap_map_has(IsolateHeap *self, const SharedModule *m, uint32_t mid, JsVal key);
XJS_LOCAL bool heap_map_delete(IsolateHeap *self, const SharedModule *m, uint32_t mid, JsVal key);
XJS_LOCAL void heap_map_clear(IsolateHeap *self, uint32_t mid);
XJS_LOCAL void heap_own_keys(IsolateHeap *self, const SharedModule *m, uint32_t oid, bool non_enum,
                             uint8_t symbols, OwnKeys *out);
XJS_LOCAL void heap_obj_spread_from(IsolateHeap *self, const SharedModule *m, uint32_t dst_oid,
                                    uint32_t src_oid);
XJS_LOCAL int32_t heap_shape_lookup(const IsolateHeap *self, uint32_t shape_id, uint32_t atom_id);
XJS_LOCAL ShapeSlot heap_shape_transition(IsolateHeap *self, uint32_t from_shape, uint32_t atom_id);
XJS_LOCAL uint32_t heap_lookup_edge(const IsolateHeap *self, uint32_t from_shape, uint32_t atom_id);
XJS_LOCAL JsVal heap_obj_read_slot(const JsObject *o, uint16_t slot);
XJS_LOCAL void heap_grow_slots(IsolateHeap *heap, JsObject *o, uint16_t index);
XJS_LOCAL bool heap_obj_write_slot(IsolateHeap *self, JsObject *o, uint16_t slot, JsVal v);
XJS_LOCAL void heap_obj_set_prop_direct(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id, JsVal v);
XJS_LOCAL int32_t heap_store_data_slot(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id, JsVal v);
XJS_LOCAL JsVal heap_obj_get_prop_no_ic(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id);
XJS_LOCAL void heap_gc_mark_val(IsolateHeap *self, JsVal v);
XJS_LOCAL void heap_gc_mark_async_frame(IsolateHeap *self, uint32_t aid);
XJS_LOCAL void heap_gc_mark_slots(IsolateHeap *self, const JsVal *slots, uint32_t count);
XJS_LOCAL bool heap_can_hold_weakly(const IsolateHeap *self, JsVal v);
XJS_LOCAL void heap_gc_drain_mark_stack(IsolateHeap *self);
XJS_LOCAL void heap_gc_sweep(IsolateHeap *self);
XJS_LOCAL void heap_trim_idle_pools(IsolateHeap *self);
XJS_LOCAL size_t heap_byte_footprint(const IsolateHeap *self);
XJS_LOCAL HostExoticOps *heap_ensure_host_exotic(IsolateHeap *self, uint16_t hidx);

#endif
