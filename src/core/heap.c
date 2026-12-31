/*
 * XJS Engine
 * src/core/heap.c    2026-12-30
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

static void heap_ext_pin_add_int_ref(IsolateHeap *self, JsVal v);
static uint32_t heap_drop_pin(IsolateHeap *self, JsVal v);
static void heap_release_str(IsolateHeap *self, LocalStr *s);
static void heap_free_empty_pages(IsolateHeap *self);
static ShortStrings *heap_trim_pages(IsolateHeap *self, ShortStrings *node);
static uint32_t heap_reserve_str(IsolateHeap *self);
static ShapeSlot heap_create_edge(IsolateHeap *self, uint32_t from_shape, uint32_t atom_id);
static void heap_gc_mark_reaction(IsolateHeap *self, uint32_t rid);

// Shared strings, class records and static functions have isolate lifetime.
// Their mutable property objects are traced separately as roots.
static bool slot_needs_mark(JsVal v) {
    if (v < (JS_BIGINT_ZERO | (uint64_t)BIG_DIGITS_BIT)) {
        return false;
    }
    if (val_is_str(v) && (val_as_u32(v) & STR_SHARED_BIT) != 0) {
        return false;
    }
    return !val_is_func(v) || val_is_closure(v) || val_is_resolver(v);
}

// DOM prototypes can have hundreds of C accessors. Once any
// accessor needs tracing the flag stays set, even after deletion.
XJS_LOCAL void aux_note_accessor(JsObjectAux *self, JsVal getter, JsVal setter) {
    if (slot_needs_mark(getter) || slot_needs_mark(setter)) {
        self->accessors = ACCESSOR_TRACED;
    } else if (self->accessors == 0) {
        self->accessors = ACCESSOR_STATIC;
    }
}

// Large prototype objects contain hundreds of accessors. Append an index
// to their existing descriptor allocation. Indices stay stable for ICs
// and enumeration, including after a property is deleted and redefined.
static size_t desc_bytes(uint32_t cap) {
    size_t stride = sizeof(JsPropDesc);
    if (cap >= 32) {
        stride += 2 * sizeof(uint32_t);
    }
    return (size_t)cap * stride;
}

static void desc_insert(JsObjectAux *ax, uint32_t i) {
    uint32_t *buckets = (uint32_t *)&ax->descs[ax->descs_cap];
    uint32_t mask = ax->descs_cap * 2 - 1;
    uint32_t pos = ax->descs[i].atom_id * 2654435761u & mask;
    while (buckets[pos] != 0) {
        pos = (pos + 1) & mask;
    }
    buckets[pos] = i + 1;
}

static int32_t desc_index(JsObjectAux *ax, uint32_t atom_id) {
    if ((ax->desc_keys & 1u << (atom_id & 31u)) == 0) {
        return -1;
    }
    if (ax->descs_cap >= 32) {
        uint32_t *buckets = (uint32_t *)&ax->descs[ax->descs_cap];
        uint32_t mask = ax->descs_cap * 2 - 1;
        uint32_t pos = atom_id * 2654435761u & mask;
        while (buckets[pos] != 0) {
            uint32_t i = buckets[pos] - 1;
            if (ax->descs[i].atom_id == atom_id) {
                return (int32_t)i;
            }
            pos = (pos + 1) & mask;
        }
        return -1;
    }
    for (uint32_t i = 0; i < ax->descs_len; i++) {
        if (ax->descs[i].atom_id == atom_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

XJS_LOCAL uint8_t hidden_slot_bit(int32_t slot) {
    return (slot >= 0 && slot < 8) ? (uint8_t)(1u << (uint32_t)slot) : 0;
}

XJS_LOCAL uint32_t array_lower_bound(const JsArray *self, uint32_t index) {
    uint32_t lo = 0;
    uint32_t hi = (uint32_t)self->data[0];
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if ((uint32_t)self->data[2 * mid + 1] < index) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

XJS_LOCAL uint32_t array_next_index(const JsArray *self, uint32_t start) {
    if (self->sparse == 0) {
        return start;
    }
    uint32_t pos = array_lower_bound((JsArray *)self, start);
    return pos < (uint32_t)self->data[0] ? (uint32_t)self->data[2 * pos + 1] : FREE_NONE;
}

static JsVal array_element(const JsArray *self, uint32_t idx) {
    if (idx >= self->len) {
        return JS_HOLE_V;
    }
    if (self->sparse == 0) {
        return self->data[idx];
    }
    uint32_t pos = array_lower_bound((JsArray *)self, idx);
    if (pos < (uint32_t)self->data[0] && (uint32_t)self->data[2 * pos + 1] == idx) {
        return self->data[2 * pos + 2];
    }
    return JS_HOLE_V;
}

XJS_LOCAL bool array_has(const JsArray *self, uint32_t idx) {
    return array_element((JsArray *)self, idx) != JS_HOLE_V;
}

XJS_LOCAL JsVal array_get(const JsArray *self, uint32_t idx) {
    JsVal value = array_element((JsArray *)self, idx);
    return value == JS_HOLE_V ? JS_UNDEFINED : value;
}

XJS_LOCAL void array_truncate(JsArray *self, uint32_t len) {
    if (self->sparse != 0 && len < self->len) {
        self->data[0] = (uint64_t)array_lower_bound(self, len);
    }
    self->len = len;
}

XJS_LOCAL bool wide_text_grow(WideText *self, XjsMem *mem, uint32_t count) {
    if (count > 0x3FFFFFFFu) {
        mem->oom = true;
        return false;
    }
    if (count <= self->capacity) {
        return true;
    }
    uint32_t extra = count < 524288u ? count / 8 : 65536u;
    uint32_t cap = count + extra;
    if (mem->limit != 0 && (size_t)(cap - self->capacity) * 2 > mem->limit - mem->live_bytes) {
        cap = count;
    }
    {
        void *ptr = mem_realloc_sized(mem, self->units, (size_t)self->capacity * 2, (size_t)cap * 2);
        if (ptr) {
            self->units = (uint16_t *)ptr;
            self->capacity = cap;
            return true;
        }
    }
    return false;
}

XJS_LOCAL void wide_text_release(WideText *self, XjsMem *mem) {
    if (self->refs != 0) {
        self->refs -= 1;
    }
    if (self->refs == 0) {
        mem_free_sized(mem, self->units, (size_t)self->capacity * 2);
        mem_free_sized(mem, self, sizeof(WideText));
    }
}

static void local_str_release(LocalStr *self, XjsMem *mem) {
    {
        uint8_t *d = self->data;
        if (d) {
            if (self->wide != 0) {
                wide_text_release((WideText *)d, mem);
            } else {
                mem_free_sized(mem, d, (size_t)self->cap);
            }
            self->data = NULL;
        }
    }
}

// Convert the last live prefix in place. Move the source far enough
// forward that UTF-8 output never overwrites an unread UTF-16 unit.
XJS_LOCAL bool local_str_flatten(LocalStr *self, XjsMem *mem) {
    WideText *w = (WideText *)self->data;
    const uint16_t *src = (const uint16_t *)w->units;
    uint32_t n = 0;
    uint32_t ahead = 0;
    for (uint32_t i = 0; i < self->len; i++) {
        uint32_t c = (uint32_t)src[i];
        if (c < 128) {
            n += 1;
        } else if (c < 2048) {
            n += 2;
        } else if (c >= 0xDC00u && c <= 0xDFFFu && i != 0 && src[i - 1] >= 0xD800u && src[i - 1] <= 0xDBFFu) {
            n += 1;
        } else {
            n += 3;
        }
        uint32_t read = (i + 1) * 2;
        if (n > read && n - read > ahead) {
            ahead = n - read;
        }
    }
    uint32_t cap = n + 1;
    uint8_t *dst = NULL;
    if (w->refs == 1) {
        ahead = (ahead + 1) & ~1u;
        uint32_t size = self->len * 2 + ahead;
        if (cap < size) {
            cap = size;
        }
        uint32_t old = w->capacity * 2;
        if (cap > old) {
            dst = (uint8_t *)mem_realloc_sized(mem, w->units, (size_t)old, (size_t)cap);
            if (dst == NULL) {
                return false;
            }
        } else {
            dst = (uint8_t *)w->units;
            cap = old;
        }
        if (ahead != 0) {
            memmove(&dst[ahead], dst, (size_t)self->len * 2);
        }
        src = (const uint16_t *)&dst[ahead];
        w->units = NULL;
        w->capacity = 0;
    } else {
        dst = (uint8_t *)mem_alloc(mem, (size_t)cap);
        if (dst == NULL) {
            return false;
        }
    }
    uint32_t pos = 0;
    for (uint32_t i = 0; i < self->len; i++) {
        utf8_append(dst, &pos, (uint32_t)src[i]);
    }
    dst[pos] = 0;
    wide_text_release(w, mem);
    if (cap > pos + 1u && cap - (pos + 1u) >= 2048u) {
        void *shrunk = mem_try_shrink(mem, dst, cap, pos + 1u, 1);
        if (shrunk != NULL) {
            dst = (uint8_t *)shrunk;
            cap = pos + 1u;
        }
    }
    self->data = dst;
    self->len = pos;
    self->cap = cap;
    self->wide = 0;
    return true;
}

XJS_LOCAL uint32_t *closure_upval_ptr(JsClosure *self) {
    if (self->upval_count <= (uint16_t)CLO_INLINE_UPVALS) {
        return &self->inline_upvals[0];
    }
    return self->upval_ids;
}

// A cursor names the next insertion, so clear() can reuse storage and
// rehashing can compact tombstones without skipping live entries.
XJS_LOCAL uint32_t js_map_first_sequence(const JsMap *self) {
    return self->entries_len == 0 ? self->next_sequence : self->entries[0].sequence;
}

XJS_LOCAL uint32_t js_map_cursor_index(const JsMap *self, uint32_t sequence) {
    uint32_t i = sequence - js_map_first_sequence((JsMap *)self);
    if (i >= self->entries_len || self->entries[i].sequence != sequence) {
        uint32_t lo = 0;
        uint32_t hi = self->entries_len;
        while (lo < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1);
            if ((int32_t)(self->entries[mid].sequence - sequence) < 0) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        i = lo;
    }
    while (i < self->entries_len && self->entries[i].key == JS_HOLE_V) {
        i += 1;
    }
    return i;
}

// Array indices precede ordinary string keys. 2^32-1 is an ordinary key.
XJS_LOCAL uint32_t array_index(const uint8_t *p, uint32_t len) {
    if (len == 0 || len > 10 || p[0] < 48 || p[0] > 57 || (len > 1 && p[0] == 48)) {
        return 0xFFFFFFFFu;
    }
    uint64_t n = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (p[i] < 48 || p[i] > 57) {
            return 0xFFFFFFFFu;
        }
        n = n * 10 + (uint64_t)(p[i] - 48);
    }
    return n < 0xFFFFFFFFull ? (uint32_t)n : 0xFFFFFFFFu;
}

XJS_LOCAL void own_keys_release(OwnKeys *self, XjsMem *mem) {
    if (self->allocated != 0) {
        mem_free_sized(mem, self->ids, self->allocated);
    }
}

XJS_LOCAL void ic_entry_second_shape(IcEntry *self, JsObject *obj, uint16_t slot) {
    self->trans_from = obj->shape_id | IC_SECOND_SHAPE;
    self->trans_to = obj->proto_obj;
    self->trans_slot = slot;
}

XJS_LOCAL void transfer_bin_destroy(TransferBin *self) {
    free(self->records);
    *self = (TransferBin){0};
}

static void host_mark_trampoline(void *ctx, JsVal v) {
    {
        void *p = ctx;
        if (p) {
            IsolateHeap *h = (IsolateHeap *)p;
            heap_gc_mark_val(h, v);
        }
    }
}

static void host_count_trampoline(void *ctx, JsVal v) {
    {
        void *p = ctx;
        if (p) {
            IsolateHeap *h = (IsolateHeap *)p;
            heap_ext_pin_add_int_ref(h, v);
        }
    }
}

XJS_LOCAL void heap_set_defaults(IsolateHeap *self) {
    self->free_obj = 0xFFFFFFFFu;
    self->free_arr = 0xFFFFFFFFu;
    self->free_typed = 0xFFFFFFFFu;
    self->free_str = 0xFFFFFFFFu;
    self->free_clo = 0xFFFFFFFFu;
    self->free_upval = 0xFFFFFFFFu;
    self->free_promise = 0xFFFFFFFFu;
    self->free_reaction = 0xFFFFFFFFu;
    self->free_all_state = 0xFFFFFFFFu;
    self->free_async_frame = 0xFFFFFFFFu;
    self->free_map = 0xFFFFFFFFu;
    self->ext_pin_free = 0xFFFFFFFFu;
}

// Collect at a VM safe point while there is still room in a small
// object pool. Retained graphs get a longer interval after marking.
static uint32_t heap_gc_interval(const IsolateHeap *self, uint32_t live) {
    uint32_t slots = sizeof(void *) <= 4 ? 1024u : 8192u;
    if (self->mem.limit != 0) {
        size_t target = self->mem.limit / 4 / sizeof(JsObject);
        while (slots > 64 && (size_t)slots > target) {
            slots >>= 1;
        }
    }
    uint32_t floor = slots - (slots >> 2);
    uint32_t scaled = sizeof(void *) <= 4 ? (live * 2u) : (live * 3u);
    uint32_t next = scaled > floor ? scaled : floor;
    if (self->mem.limit != 0 && self->mem.live_bytes >= self->mem.limit - (self->mem.limit >> 3)) {
        size_t rem = self->mem.limit > self->mem.live_bytes ? (self->mem.limit - self->mem.live_bytes) : 0;
        size_t stride = self->free_obj != FREE_NONE ? 32u : sizeof(JsObject);
        uint32_t cap_by_rem = (uint32_t)(rem / stride);
        if (cap_by_rem < 64) {
            cap_by_rem = 64;
        }
        if (next > cap_by_rem) {
            next = cap_by_rem;
        }
    }
    return next;
}

// IDs are indices. Growing a large table by half preserves them
// without reserving a second table's worth of unused capacity.
static uint32_t heap_next_pool_cap(IsolateHeap *self, uint32_t cap, uint32_t initial, size_t stride) {
    if (cap == 0) {
        return initial;
    }
    uint32_t next = cap < 2048 ? cap * 2 : cap + cap / 2;
    if (next <= cap || (sizeof(size_t) == 4 && (size_t)next > 0xFFFFFFFFu / stride)) {
        self->mem.oom = true;
        return 0;
    }
    return next;
}

XJS_LOCAL void heap_init_with_mem(IsolateHeap *self, XjsMem *m) {
    self->mem = *m;
    self->objs = NULL;
    self->objs_len = 0;
    self->objs_cap = 0;
    self->free_obj = FREE_NONE;
    self->arrs = NULL;
    self->arrs_len = 0;
    self->arrs_cap = 0;
    self->free_arr = FREE_NONE;
    self->typeds = NULL;
    self->typeds_len = 0;
    self->typeds_cap = 0;
    self->free_typed = FREE_NONE;
    self->strs = NULL;
    self->strs_len = 0;
    self->strs_cap = 0;
    self->free_str = FREE_NONE;
    for (uint32_t i = 0; i < 3; i++) {
        self->string_pools[checked_index(i, 3)].partial = NULL;
    }
    self->closures = NULL;
    self->closures_len = 0;
    self->closures_cap = 0;
    self->free_clo = FREE_NONE;
    self->upvals = NULL;
    self->upvals_len = 0;
    self->upvals_cap = 0;
    self->free_upval = FREE_NONE;
    self->classes = NULL;
    self->classes_len = 0;
    self->classes_cap = 0;
    self->promises = NULL;
    self->promises_len = 0;
    self->promises_cap = 0;
    self->free_promise = FREE_NONE;
    self->reactions = NULL;
    self->reactions_len = 0;
    self->reactions_cap = 0;
    self->free_reaction = FREE_NONE;
    self->all_states = NULL;
    self->all_states_len = 0;
    self->all_states_cap = 0;
    self->free_all_state = FREE_NONE;
    self->async_frames = NULL;
    self->async_frames_len = 0;
    self->async_frames_cap = 0;
    self->free_async_frame = FREE_NONE;
    self->jobs = NULL;
    self->jobs_head = 0;
    self->jobs_tail = 0;
    self->jobs_cap = 0;
    self->maps = NULL;
    self->maps_len = 0;
    self->maps_cap = 0;
    self->free_map = FREE_NONE;
    self->shapes = NULL;
    self->shapes_len = 0;
    self->shapes_cap = 0;
    self->edge_ht = NULL;
    self->edge_ht_cap = 0;
    self->latom_pool = NULL;
    self->latom_pool_len = 0;
    self->latom_pool_cap = 0;
    self->latoms = NULL;
    self->latoms_len = 0;
    self->latoms_cap = 0;
    self->latom_ht = NULL;
    self->latom_ht_cap = 0;
    self->host_classes = NULL;
    self->host_class_count = 0;
    self->host_class_cap = 0;
    self->builtins = NULL;
    self->builtins_count = 0;
    self->builtins_cap = 0;
    self->host_natives = NULL;
    self->host_native_count = 0;
    self->host_native_cap = 0;
    self->proto_props = NULL;
    self->proto_props_cap = 0;
    self->symbols = NULL;
    self->symbols_len = 0;
    self->symbols_cap = 0;
    self->ext_pins = NULL;
    self->ext_pins_len = 0;
    self->ext_pins_cap = 0;
    self->ext_pin_ht = NULL;
    self->ext_pin_ht_cap = 0;
    self->ext_pin_used = 0;
    self->ext_pin_free = 0xFFFFFFFFu;
    self->mark_stack = NULL;
    self->mark_sp = 0;
    self->mark_cap = 0;
    self->alloc_since_gc = 0;
    self->short_since_gc = 0;
    self->typed_length_custom = 0;
    self->gc_threshold = heap_gc_interval(self, 0);
    self->gc_runs = 0;
    self->live_objects = 0;
    self->max_live_proto = 0;
    self->fin_cells = NULL;
    self->fired_fin_cells = NULL;
    self->arr_buf8_count = 0;
    self->arr_buf16_count = 0;
    self->arr_buf32_count = 0;
    self->gc_byte_threshold = 0;
    self->live_bytes_at_gc = 0;
    self->shapes_cap = 32;
    {
        void *p = mem_alloc(&self->mem, (size_t)self->shapes_cap * sizeof(Shape));
        if (p) {
            self->shapes = (Shape *)p;
            Shape shape = {0};
            shape.atom_id = 0xFFFFFFFFu;
            self->shapes[0] = shape;
            self->shapes_len = 1;
        } else {
            self->shapes_cap = 0;
            return;
        }
    }
    // Pre-allocate well-known Symbols 0..14
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.iterator").ptr, 15)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.asyncIterator").ptr, 20)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.toStringTag").ptr, 18)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.hasInstance").ptr, 18)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.toPrimitive").ptr, 18)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.species").ptr, 14)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.match").ptr, 12)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.replace").ptr, 14)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.search").ptr, 13)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.split").ptr, 12)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.isConcatSpreadable").ptr, 25)),
                    false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.unscopables").ptr, 18)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.matchAll").ptr, 15)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.dispose").ptr, 14)), false);
    heap_new_symbol(self, val_local_str(heap_new_local_str(self, STR("Symbol.asyncDispose").ptr, 19)), false);
    uint32_t err_cid = heap_new_class(self, JS_UNDEFINED, NO_CLASS, ATOM_ERROR, 1);
    heap_new_class(self, JS_UNDEFINED, err_cid, ATOM_TYPEERROR, 1);
    heap_new_class(self, JS_UNDEFINED, err_cid, ATOM_RANGEERROR, 1);
}

static void heap_free_obj_aux(IsolateHeap *self, JsObject *o) {
    {
        JsObjectAux *ax = o->aux;
        if (ax) {
            if (xjs_rx_available() != 0 && o->special_kind == OBJ_KIND_REGEX && ax->exotic_ctx != NULL) {
                xjs_rx_release(ax->exotic_ctx);
            }
            {
                JsPropDesc *ds = ax->descs;
                if (ds) {
                    mem_free_sized(&self->mem, ds, desc_bytes(ax->descs_cap));
                }
            }
            mem_free_sized(&self->mem, ax, sizeof(JsObjectAux));
            o->aux = NULL;
        }
    }
}

static void heap_finalize_host_object(IsolateHeap *self, JsObject *o) {
    if (xjs_runtime_only() == 0 && o->native_class_id > 0 && o->native_class_id <= self->host_class_count) {
        HostClassEntry *hc = &self->host_classes[(uint32_t)(o->native_class_id - 1)];
        {
            void (*fin)(void *, void *) = hc->finalizer_fn;
            if (fin) {
                fin(hc->opaque, o->native_ptr);
            }
        }
        o->native_class_id = 0;
        o->native_ptr = NULL;
    }
}

static void heap_drain_val_buf_pools(IsolateHeap *self) {
    while (self->arr_buf8_count > 0) {
        self->arr_buf8_count -= 1;
        mem_free_sized(&self->mem, self->arr_buf8_pool[self->arr_buf8_count], 8u * sizeof(uint64_t));
        self->arr_buf8_pool[self->arr_buf8_count] = NULL;
    }
    while (self->arr_buf16_count > 0) {
        self->arr_buf16_count -= 1;
        mem_free_sized(&self->mem, self->arr_buf16_pool[self->arr_buf16_count], 16u * sizeof(uint64_t));
        self->arr_buf16_pool[self->arr_buf16_count] = NULL;
    }
    while (self->arr_buf32_count > 0) {
        self->arr_buf32_count -= 1;
        mem_free_sized(&self->mem, self->arr_buf32_pool[self->arr_buf32_count], 32u * sizeof(uint64_t));
        self->arr_buf32_pool[self->arr_buf32_count] = NULL;
    }
}

XJS_LOCAL void heap_destroy(IsolateHeap *self) {
    while (self->fin_cells != NULL) {
        FinRegCell *fc = self->fin_cells;
        self->fin_cells = fc->next;
        mem_free_sized(&self->mem, fc, sizeof(FinRegCell));
    }
    while (self->fired_fin_cells != NULL) {
        FinRegCell *fc = self->fired_fin_cells;
        self->fired_fin_cells = fc->next;
        mem_free_sized(&self->mem, fc, sizeof(FinRegCell));
    }
    heap_drain_val_buf_pools(self);
    {
        JsObject *candidate = self->objs;
        if (candidate != NULL) {
            JsObject *objs = candidate;
            for (uint32_t i = 0; i < self->objs_len; i++) {
                if (objs[i].gc_state != SLOT_FREE) {
                    heap_finalize_host_object(self, &objs[i]);
                }
                heap_free_obj_aux(self, &objs[i]);
                {
                    uint64_t *ov = objs[i].overflow;
                    if (ov) {
                        mem_free_sized(&self->mem, ov, (size_t)objs[i].overflow_cap * sizeof(uint64_t));
                    }
                }
            }
            mem_free_sized(&self->mem, objs, (size_t)self->objs_cap * sizeof(JsObject));
            self->objs = NULL;
            self->objs_cap = 0;
        }
    }
    {
        JsArray *candidate2 = self->arrs;
        if (candidate2 != NULL) {
            JsArray *arrs = candidate2;
            for (uint32_t i = 0; i < self->arrs_len; i++) {
                uint64_t *d = arrs[i].data;
                if (d) {
                    mem_free_sized(&self->mem, d, (size_t)arrs[i].cap * sizeof(uint64_t));
                }
            }
            mem_free_sized(&self->mem, arrs, (size_t)self->arrs_cap * sizeof(JsArray));
            self->arrs = NULL;
            self->arrs_cap = 0;
        }
    }
    {
        JsTypedArray *tds = self->typeds;
        if (tds) {
            for (uint32_t i = 0; i < self->typeds_len; i++) {
                if (tds[i].gc_alive != 0 && tds[i].owns_data != 0) {
                    uint8_t *d = tds[i].data;
                    if (d) {
                        mem_free_sized(&self->mem, d, (size_t)tds[i].byte_len);
                    }
                }
            }
            mem_free_sized(&self->mem, tds, (size_t)self->typeds_cap * sizeof(JsTypedArray));
            self->typeds = NULL;
            self->typeds_cap = 0;
        }
    }
    {
        LocalStr *candidate3 = self->strs;
        if (candidate3 != NULL) {
            LocalStr *strs = candidate3;
            for (uint32_t i = 0; i < self->strs_len; i++) {
                heap_release_str(self, &strs[i]);
            }
            mem_free_sized(&self->mem, strs, (size_t)self->strs_cap * sizeof(LocalStr));
            self->strs = NULL;
            self->strs_cap = 0;
        }
    }
    heap_free_empty_pages(self);
    {
        JsClosure *cls = self->closures;
        if (cls) {
            for (uint32_t i = 0; i < self->closures_len; i++) {
                uint32_t *u = cls[i].upval_ids;
                if (u) {
                    mem_free_sized(&self->mem, u, (size_t)cls[i].upval_count * sizeof(uint32_t));
                }
            }
            mem_free_sized(&self->mem, cls, (size_t)self->closures_cap * sizeof(JsClosure));
            self->closures = NULL;
            self->closures_cap = 0;
        }
    }
    {
        JsUpval *ups = self->upvals;
        if (ups) {
            mem_free_sized(&self->mem, ups, (size_t)self->upvals_cap * sizeof(JsUpval));
            self->upvals = NULL;
            self->upvals_cap = 0;
        }
    }
    {
        JsClass *ctb = self->classes;
        if (ctb) {
            mem_free_sized(&self->mem, ctb, (size_t)self->classes_cap * sizeof(JsClass));
            self->classes = NULL;
            self->classes_cap = 0;
        }
    }
    {
        JsPromise *prs = self->promises;
        if (prs) {
            mem_free_sized(&self->mem, prs, (size_t)self->promises_cap * sizeof(JsPromise));
            self->promises = NULL;
            self->promises_cap = 0;
        }
    }
    {
        PromiseReaction *rxs = self->reactions;
        if (rxs) {
            mem_free_sized(&self->mem, rxs, (size_t)self->reactions_cap * sizeof(PromiseReaction));
            self->reactions = NULL;
            self->reactions_cap = 0;
        }
    }
    {
        JsPromiseAllState *als = self->all_states;
        if (als) {
            mem_free_sized(&self->mem, als, (size_t)self->all_states_cap * sizeof(JsPromiseAllState));
            self->all_states = NULL;
            self->all_states_cap = 0;
        }
    }
    {
        JsAsyncFrame *afs = self->async_frames;
        if (afs) {
            for (uint32_t i = 0; i < self->async_frames_len; i++) {
                {
                    uint64_t *sr = afs[i].saved_regs;
                    if (sr) {
                        mem_free_sized(&self->mem, sr, (size_t)afs[i].saved_reg_cap * sizeof(uint64_t));
                    }
                }
                {
                    AsyncTrySave *st = afs[i].saved_trys;
                    if (st) {
                        mem_free_sized(&self->mem, st, (size_t)afs[i].saved_try_count * sizeof(AsyncTrySave));
                    }
                }
            }
            mem_free_sized(&self->mem, afs, (size_t)self->async_frames_cap * sizeof(JsAsyncFrame));
            self->async_frames = NULL;
            self->async_frames_cap = 0;
        }
    }
    {
        Microtask *jb = self->jobs;
        if (jb) {
            mem_free_sized(&self->mem, jb, (size_t)self->jobs_cap * sizeof(Microtask));
            self->jobs = NULL;
            self->jobs_cap = 0;
        }
    }
    {
        JsMap *mps = self->maps;
        if (mps) {
            for (uint32_t i = 0; i < self->maps_len; i++) {
                {
                    MapEntry *ent = mps[i].entries;
                    if (ent) {
                        mem_free_sized(&self->mem, ent, (size_t)mps[i].entries_cap * sizeof(MapEntry));
                    }
                }
                {
                    int32_t *bk = mps[i].buckets;
                    if (bk) {
                        mem_free_sized(&self->mem, bk, (size_t)mps[i].buckets_cap * sizeof(int32_t));
                    }
                }
            }
            mem_free_sized(&self->mem, mps, (size_t)self->maps_cap * sizeof(JsMap));
            self->maps = NULL;
            self->maps_cap = 0;
        }
    }
    {
        Shape *sh = self->shapes;
        if (sh) {
            mem_free_sized(&self->mem, sh, (size_t)self->shapes_cap * sizeof(Shape));
            self->shapes = NULL;
            self->shapes_cap = 0;
        }
    }
    {
        uint32_t *eh = self->edge_ht;
        if (eh) {
            mem_free_sized(&self->mem, eh, (size_t)self->edge_ht_cap * sizeof(uint32_t));
            self->edge_ht = NULL;
            self->edge_ht_cap = 0;
        }
    }
    {
        uint8_t *lp = self->latom_pool;
        if (lp) {
            mem_free_sized(&self->mem, lp, (size_t)self->latom_pool_cap);
            self->latom_pool = NULL;
            self->latom_pool_cap = 0;
        }
    }
    {
        AtomEntry *la = self->latoms;
        if (la) {
            mem_free_sized(&self->mem, la, (size_t)self->latoms_cap * sizeof(AtomEntry));
            self->latoms = NULL;
            self->latoms_cap = 0;
        }
    }
    {
        uint32_t *lh = self->latom_ht;
        if (lh) {
            mem_free_sized(&self->mem, lh, (size_t)self->latom_ht_cap * sizeof(uint32_t));
            self->latom_ht = NULL;
            self->latom_ht_cap = 0;
        }
    }
    {
        uint64_t *ms = self->mark_stack;
        if (ms) {
            mem_free_sized(&self->mem, ms, (size_t)self->mark_cap * sizeof(uint64_t));
            self->mark_stack = NULL;
            self->mark_cap = 0;
        }
    }
    {
        HostClassEntry *hc = self->host_classes;
        if (hc) {
            for (uint16_t i = 0; i < self->host_class_count; i++) {
                if (hc[i].exotic != NULL) {
                    mem_free_sized(&self->mem, hc[i].exotic, sizeof(HostExoticOps));
                }
            }
            mem_free_sized(&self->mem, hc, (size_t)self->host_class_cap * sizeof(HostClassEntry));
            self->host_classes = NULL;
            self->host_class_cap = 0;
        }
    }
    {
        BuiltinEntry *candidate4 = self->builtins;
        if (candidate4 != NULL) {
            BuiltinEntry *builtins = candidate4;
            mem_free_sized(&self->mem, builtins, (size_t)self->builtins_cap * sizeof(BuiltinEntry));
            self->builtins = NULL;
            self->builtins_cap = 0;
            self->builtins_count = 0;
        }
    }
    {
        HostNativeEntry *hn = self->host_natives;
        if (hn) {
            mem_free_sized(&self->mem, hn, (size_t)self->host_native_cap * sizeof(HostNativeEntry));
            self->host_natives = NULL;
            self->host_native_cap = 0;
        }
    }
    {
        uint32_t *pp = self->proto_props;
        if (pp) {
            mem_free_sized(&self->mem, pp, (size_t)self->proto_props_cap * sizeof(uint32_t));
            self->proto_props = NULL;
            self->proto_props_cap = 0;
        }
    }
    {
        JsSymbolEntry *sy = self->symbols;
        if (sy) {
            mem_free_sized(&self->mem, sy, (size_t)self->symbols_cap * sizeof(JsSymbolEntry));
            self->symbols = NULL;
            self->symbols_cap = 0;
        }
    }
    {
        ExtPinEntry *ep = self->ext_pins;
        if (ep) {
            mem_free_sized(&self->mem, ep, (size_t)self->ext_pins_cap * sizeof(ExtPinEntry));
            self->ext_pins = NULL;
            self->ext_pins_cap = 0;
        }
    }
    {
        uint32_t *eph = self->ext_pin_ht;
        if (eph) {
            mem_free_sized(&self->mem, eph, (size_t)self->ext_pin_ht_cap * sizeof(uint32_t));
            self->ext_pin_ht = NULL;
            self->ext_pin_ht_cap = 0;
        }
    }
    self->objs_len = 0;
    self->arrs_len = 0;
    self->typeds_len = 0;
    self->strs_len = 0;
    self->closures_len = 0;
    self->upvals_len = 0;
    self->classes_len = 0;
    self->promises_len = 0;
    self->reactions_len = 0;
    self->all_states_len = 0;
    self->async_frames_len = 0;
    self->jobs_head = 0;
    self->jobs_tail = 0;
    self->maps_len = 0;
    self->shapes_len = 0;
    self->latoms_len = 0;
    self->latom_pool_len = 0;
    self->host_class_count = 0;
    self->host_native_count = 0;
    self->symbols_len = 0;
    self->ext_pins_len = 0;
}

XJS_LOCAL uint16_t heap_register_host_class(IsolateHeap *self, void *opaque, XjsTraceFn trace_fn,
                                            XjsFinalizerFn fin_fn) {
    if (self->host_class_count >= 65000) {
        return 0;
    }
    if (self->host_class_count >= self->host_class_cap) {
        // The last doubling would turn 32,768 into zero in a u16.
        uint16_t ncap =
            self->host_class_cap == 0 ? 64 : (self->host_class_cap >= 32500 ? 65000 : self->host_class_cap * 2);
        {
            void *np = mem_realloc_sized(&self->mem, self->host_classes,
                                         (size_t)self->host_class_cap * sizeof(HostClassEntry),
                                         (size_t)ncap * sizeof(HostClassEntry));
            if (np) {
                self->host_classes = (HostClassEntry *)np;
                self->host_class_cap = ncap;
            } else {
                return 0;
            }
        }
    }
    uint16_t id = self->host_class_count + 1;
    HostClassEntry hostClass = {0};
    hostClass.opaque = opaque;
    hostClass.trace_fn = trace_fn;
    hostClass.finalizer_fn = fin_fn;
    self->host_classes[(uint32_t)self->host_class_count] = hostClass;
    self->host_class_count = id;
    return id;
}

XJS_LOCAL HostExoticOps *heap_ensure_host_exotic(IsolateHeap *self, uint16_t hidx) {
    if (hidx >= self->host_class_count) {
        return NULL;
    }
    HostClassEntry *hc = &self->host_classes[hidx];
    if (hc->exotic == NULL) {
        hc->exotic = (HostExoticOps *)mem_zalloc(&self->mem, sizeof(HostExoticOps));
    }
    return hc->exotic;
}

XJS_LOCAL BuiltinEntry *heap_builtin_entry(IsolateHeap *self, uint32_t id, bool create) {
    for (uint32_t i = 0; i < self->builtins_count; i++) {
        if (self->builtins[i].id == id) {
            return &self->builtins[i];
        }
    }
    if (!create) {
        return NULL;
    }
    if (self->builtins_count == self->builtins_cap) {
        uint32_t cap = self->builtins_cap == 0 ? 16 : self->builtins_cap * 2;
        {
            void *p =
                mem_realloc_sized(&self->mem, self->builtins, (size_t)self->builtins_cap * sizeof(BuiltinEntry),
                                  (size_t)cap * sizeof(BuiltinEntry));
            if (p) {
                self->builtins = (BuiltinEntry *)p;
                self->builtins_cap = cap;
            } else {
                return NULL;
            }
        }
    }
    BuiltinEntry item = {.prop_obj = 0xFFFFFFFFu, .name_atom = 0xFFFFFFFFu};
    item.id = (uint16_t)id;
    uint32_t idx = self->builtins_count;
    self->builtins[idx] = item;
    self->builtins_count += 1;
    return &self->builtins[idx];
}

XJS_LOCAL uint32_t heap_register_host_native(IsolateHeap *self, XjsNativeFn fn_ptr, void *user_data) {
    if (self->host_native_count >= self->host_native_cap) {
        uint32_t ncap = self->host_native_cap == 0 ? 128 : self->host_native_cap * 2;
        {
            void *np = mem_realloc_sized(&self->mem, self->host_natives,
                                         (size_t)self->host_native_cap * sizeof(HostNativeEntry),
                                         (size_t)ncap * sizeof(HostNativeEntry));
            if (np) {
                self->host_natives = (HostNativeEntry *)np;
                self->host_native_cap = ncap;
            } else {
                return 0xFFFFFFFFu;
            }
        }
    }
    uint32_t idx = self->host_native_count;
    HostNativeEntry native = {.prop_obj = 0xFFFFFFFFu, .name_atom = 65535};
    native.fn_ptr = fn_ptr;
    native.user_data = user_data;
    native.prop_obj = NO_PROTO;
    self->host_natives[idx] = native;
    self->host_native_count += 1;
    return HOST_NATIVE_BASE + idx;
}

XJS_LOCAL uint32_t heap_new_symbol(IsolateHeap *self, JsVal desc, bool is_global) {
    if (self->symbols_len + 1 > self->symbols_cap) {
        uint32_t ncap = self->symbols_cap == 0 ? 32 : self->symbols_cap * 2;
        {
            void *np =
                mem_realloc_sized(&self->mem, self->symbols, (size_t)self->symbols_cap * sizeof(JsSymbolEntry),
                                  (size_t)ncap * sizeof(JsSymbolEntry));
            if (np) {
                self->symbols = (JsSymbolEntry *)np;
                self->symbols_cap = ncap;
            } else {
                return 0;
            }
        }
    }
    uint32_t id = self->symbols_len;
    JsSymbolEntry symbol = {0};
    symbol.desc = desc;
    symbol.is_global = is_global ? 1 : 0;
    self->symbols[id] = symbol;
    self->symbols_len += 1;
    return id;
}

static uint32_t heap_ext_pin_hash(JsVal v) {
    uint64_t x = v ^ v >> 33;
    x = x * 0xff51afd7ed558ccd;
    return (uint32_t)(x ^ x >> 33);
}

static void heap_ext_pin_rehash(IsolateHeap *self, uint32_t ncap) {
    uint32_t *table = self->ext_pin_ht;
    if (ncap != self->ext_pin_ht_cap) {
        void *p = mem_alloc(&self->mem, (size_t)ncap * sizeof(uint32_t));
        if (p) {
            table = (uint32_t *)p;
        } else {
            return;
        }
    }
    {
        uint32_t *nht = table;
        if (nht) {
            uint32_t mask = ncap - 1;
            for (uint32_t i = 0; i < ncap; i++) {
                nht[i] = 0xFFFFFFFFu;
            }
            uint32_t live = 0;
            for (uint32_t i = 0; i < self->ext_pins_len; i++) {
                if (self->ext_pins[i].refcount > 0) {
                    uint32_t slot = heap_ext_pin_hash(self->ext_pins[i].val) & mask;
                    while (nht[slot] != 0xFFFFFFFFu) {
                        slot = (slot + 1) & mask;
                    }
                    nht[slot] = i;
                    live += 1;
                }
            }
            if (ncap != self->ext_pin_ht_cap) {
                uint32_t *old = self->ext_pin_ht;
                if (old) {
                    mem_free_sized(&self->mem, old, (size_t)self->ext_pin_ht_cap * sizeof(uint32_t));
                }
            }
            self->ext_pin_ht = nht;
            self->ext_pin_ht_cap = ncap;
            self->ext_pin_used = live;
        }
    }
}

XJS_LOCAL void heap_pin_val(IsolateHeap *self, JsVal v) {
    if (!val_is_obj(v) && !val_is_arr(v) && !val_is_str(v) && !val_is_typed(v) && !val_is_promise(v) &&
        !val_is_closure(v) && !val_is_resolver(v) && !val_is_heap_bigint(v) && !val_is_symbol(v)) {
        return;
    }
    uint32_t h = heap_ext_pin_hash(v);
    if (self->ext_pin_ht != NULL && self->ext_pin_ht_cap > 0) {
        uint32_t mask = self->ext_pin_ht_cap - 1;
        uint32_t slot = h & mask;
        uint32_t first_tomb = 0xFFFFFFFFu;
        while (true) {
            uint32_t idx = self->ext_pin_ht[slot];
            if (idx == 0xFFFFFFFFu) {
                // Not found; insert into ext_pins
                uint32_t pid = 0;
                if (self->ext_pin_free != 0xFFFFFFFFu) {
                    pid = self->ext_pin_free;
                    self->ext_pin_free = (uint32_t)self->ext_pins[pid].val;
                } else {
                    if (self->ext_pins_len + 1 > self->ext_pins_cap) {
                        uint32_t ncap = self->ext_pins_cap == 0 ? 256 : self->ext_pins_cap * 2;
                        {
                            void *np = mem_realloc_sized(&self->mem, self->ext_pins,
                                                         (size_t)self->ext_pins_cap * sizeof(ExtPinEntry),
                                                         (size_t)ncap * sizeof(ExtPinEntry));
                            if (np) {
                                self->ext_pins = (ExtPinEntry *)np;
                                self->ext_pins_cap = ncap;
                            } else {
                                return;
                            }
                        }
                    }
                    pid = self->ext_pins_len;
                    self->ext_pins_len += 1;
                }
                ExtPinEntry pin = {0};
                pin.val = v;
                pin.refcount = 1;
                self->ext_pins[pid] = pin;
                if (first_tomb != 0xFFFFFFFFu) {
                    self->ext_pin_ht[first_tomb] = pid;
                } else {
                    self->ext_pin_ht[slot] = pid;
                    self->ext_pin_used += 1;
                }
                if ((self->ext_pin_used + 1) * 4 > self->ext_pin_ht_cap * 3) {
                    // Occupied slots include tombstones. A stream of short-lived
                    // callback roots should not grow the table on every rebuild.
                    uint32_t live_pins = 0;
                    for (uint32_t i = 0; i < self->ext_pins_len; i++) {
                        if (self->ext_pins[i].refcount > 0) {
                            live_pins += 1;
                        }
                    }
                    uint32_t ncap = self->ext_pin_ht_cap;
                    while ((live_pins + 1) * 2 > ncap) {
                        ncap *= 2;
                    }
                    heap_ext_pin_rehash(self, ncap);
                }
                return;
            }
            if (idx == 0xFFFFFFFEu) {
                if (first_tomb == 0xFFFFFFFFu) {
                    first_tomb = slot;
                }
            } else if (self->ext_pins[idx].val == v) {
                self->ext_pins[idx].refcount += 1;
                return;
            }
            slot = (slot + 1) & mask;
        }
    }
    // First insert ever: initialize table and insert
    if (self->ext_pins_cap == 0) {
        void *np = mem_alloc(&self->mem, 256 * sizeof(ExtPinEntry));
        if (np) {
            self->ext_pins = (ExtPinEntry *)np;
            self->ext_pins_cap = 256;
        } else {
            return;
        }
    }
    uint32_t pid = self->ext_pins_len;
    ExtPinEntry pin = {0};
    pin.val = v;
    pin.refcount = 1;
    self->ext_pins[pid] = pin;
    self->ext_pins_len += 1;
    heap_ext_pin_rehash(self, 512);
}

static void heap_ext_pin_add_int_ref(IsolateHeap *self, JsVal v) {
    if (!val_is_obj(v) && !val_is_arr(v) && !val_is_str(v) && !val_is_typed(v) && !val_is_promise(v) &&
        !val_is_closure(v) && !val_is_resolver(v) && !val_is_heap_bigint(v) && !val_is_symbol(v)) {
        return;
    }
    if (self->ext_pin_ht == NULL || self->ext_pin_ht_cap == 0) {
        return;
    }
    uint32_t mask = self->ext_pin_ht_cap - 1;
    uint32_t slot = heap_ext_pin_hash(v) & mask;
    while (true) {
        uint32_t idx = self->ext_pin_ht[slot];
        if (idx == 0xFFFFFFFFu) {
            return;
        }
        if (idx != 0xFFFFFFFEu && self->ext_pins[idx].val == v) {
            self->ext_pins[idx].gc_int_refs += 1;
            return;
        }
        slot = (slot + 1) & mask;
    }
}

XJS_LOCAL void heap_unpin_val(IsolateHeap *self, JsVal v) {
    heap_drop_pin(self, v);
}

// Return the number of pins left, or FREE_NONE if the value was not pinned.
static uint32_t heap_drop_pin(IsolateHeap *self, JsVal v) {
    if (!val_is_obj(v) && !val_is_arr(v) && !val_is_str(v) && !val_is_typed(v) && !val_is_promise(v) &&
        !val_is_closure(v) && !val_is_resolver(v) && !val_is_heap_bigint(v) && !val_is_symbol(v)) {
        return FREE_NONE;
    }
    if (self->ext_pin_ht == NULL || self->ext_pin_ht_cap == 0) {
        return FREE_NONE;
    }
    uint32_t mask = self->ext_pin_ht_cap - 1;
    uint32_t slot = heap_ext_pin_hash(v) & mask;
    while (true) {
        uint32_t idx = self->ext_pin_ht[slot];
        if (idx == 0xFFFFFFFFu) {
            return FREE_NONE;
        }
        if (idx != 0xFFFFFFFEu && self->ext_pins[idx].val == v) {
            if (self->ext_pins[idx].refcount > 1) {
                self->ext_pins[idx].refcount -= 1;
                return self->ext_pins[idx].refcount;
            } else {
                self->ext_pins[idx].refcount = 0;
                self->ext_pins[idx].val = (uint64_t)self->ext_pin_free;
                self->ext_pin_free = idx;
                self->ext_pin_ht[slot] = 0xFFFFFFFEu;
                return 0;
            }
        }
        slot = (slot + 1) & mask;
    }
    return FREE_NONE;
}

static void heap_latom_ht_rehash(IsolateHeap *self, uint32_t ncap) {
    {
        void *p = mem_alloc(&self->mem, (size_t)ncap * sizeof(uint32_t));
        if (p) {
            uint32_t *nht = (uint32_t *)p;
            uint32_t mask = ncap - 1;
            for (uint32_t i = 0; i < ncap; i++) {
                nht[i] = 0xFFFFFFFFu;
            }
            for (uint32_t i = 0; i < self->latoms_len; i++) {
                uint32_t slot = self->latoms[i].hash & mask;
                while (nht[slot] != 0xFFFFFFFFu) {
                    slot = (slot + 1) & mask;
                }
                nht[slot] = i;
            }
            {
                uint32_t *old = self->latom_ht;
                if (old) {
                    mem_free_sized(&self->mem, old, (size_t)self->latom_ht_cap * sizeof(uint32_t));
                }
            }
            self->latom_ht = nht;
            self->latom_ht_cap = ncap;
        }
    }
}

XJS_LOCAL uint32_t heap_find_or_intern_atom(IsolateHeap *self, const SharedModule *m, const uint8_t *s,
                                            uint32_t len) {
    uint32_t h = fnv1a_32(s, len);
    if (m != NULL && m->atom_ht != NULL && m->atom_ht_cap > 0) {
        uint32_t mask = m->atom_ht_cap - 1;
        uint32_t slot = h & mask;
        while (m->atom_ht[slot] != 0xFFFFFFFFu) {
            uint32_t id = m->atom_ht[slot];
            AtomEntry *a = &m->atoms[id];
            if (a->hash == h && a->len == len) {
                if (len == 0 || memcmp(&m->str_pool[a->off], s, (size_t)len) == 0) {
                    return id;
                }
            }
            slot = (slot + 1) & mask;
        }
    } else if (m != NULL) {
        for (uint32_t i = 0; i < m->atoms_len; i++) {
            AtomEntry *a = &m->atoms[i];
            if (a->hash == h && a->len == len) {
                if (len == 0 || memcmp(&m->str_pool[a->off], s, (size_t)len) == 0) {
                    return i;
                }
            }
        }
    }
    if (self->latom_ht != NULL && self->latom_ht_cap > 0) {
        uint32_t mask = self->latom_ht_cap - 1;
        uint32_t slot = h & mask;
        while (self->latom_ht[slot] != 0xFFFFFFFFu) {
            uint32_t id = self->latom_ht[slot];
            AtomEntry *a = &self->latoms[id];
            if (a->hash == h && a->len == len) {
                if (len == 0 || memcmp(&self->latom_pool[a->off], s, (size_t)len) == 0) {
                    return id | ATOM_LOCAL_BIT;
                }
            }
            slot = (slot + 1) & mask;
        }
    }
    if (self->latom_pool_len + len + 1 > self->latom_pool_cap) {
        uint32_t ncap = self->latom_pool_cap == 0 ? 512 : self->latom_pool_cap * 2;
        while (ncap < self->latom_pool_len + len + 1) {
            ncap *= 2;
        }
        {
            void *np =
                mem_realloc_sized(&self->mem, self->latom_pool, (size_t)self->latom_pool_cap, (size_t)ncap);
            if (np) {
                self->latom_pool = (uint8_t *)np;
                self->latom_pool_cap = ncap;
            } else {
                return 0;
            }
        }
    }
    uint32_t off = self->latom_pool_len;
    if (len > 0) {
        memcpy(&self->latom_pool[off], s, (size_t)len);
    }
    self->latom_pool[off + len] = 0;
    self->latom_pool_len += len + 1;
    if (self->latoms_len + 1 > self->latoms_cap) {
        uint32_t ncap = self->latoms_cap == 0 ? 32 : self->latoms_cap * 2;
        {
            void *np = mem_realloc_sized(&self->mem, self->latoms, (size_t)self->latoms_cap * sizeof(AtomEntry),
                                         (size_t)ncap * sizeof(AtomEntry));
            if (np) {
                self->latoms = (AtomEntry *)np;
                self->latoms_cap = ncap;
            } else {
                return 0;
            }
        }
    }
    uint32_t lid = self->latoms_len;
    AtomEntry atom = {0};
    atom.off = off;
    atom.len = len;
    atom.hash = h;
    self->latoms[lid] = atom;
    self->latoms_len += 1;
    if ((self->latoms_len + 1) * 2 > self->latom_ht_cap) {
        uint32_t ncap = self->latom_ht_cap == 0 ? 64 : self->latom_ht_cap * 2;
        while ((self->latoms_len + 1) * 2 > ncap) {
            ncap *= 2;
        }
        heap_latom_ht_rehash(self, ncap);
    } else if (self->latom_ht != NULL) {
        uint32_t mask = self->latom_ht_cap - 1;
        uint32_t slot = h & mask;
        while (self->latom_ht[slot] != 0xFFFFFFFFu) {
            slot = (slot + 1) & mask;
        }
        self->latom_ht[slot] = lid;
    }
    return lid | ATOM_LOCAL_BIT;
}

XJS_LOCAL void heap_resolve_atom(const IsolateHeap *self, const SharedModule *m, uint32_t atom_id,
                                 const uint8_t **out_ptr, uint32_t *out_len) {
    if ((atom_id & ATOM_LOCAL_BIT) != 0) {
        uint32_t lid = atom_id & ~ATOM_LOCAL_BIT;
        if (self->latoms == NULL || lid >= self->latoms_len) {
            *out_ptr = NULL;
            *out_len = 0;
            return;
        }
        AtomEntry *a = &self->latoms[lid];
        *out_ptr = &self->latom_pool[a->off];
        *out_len = a->len;
    } else {
        if (m == NULL || atom_id >= m->atoms_len) {
            *out_ptr = NULL;
            *out_len = 0;
            return;
        }
        *out_ptr = module_atom_ptr((SharedModule *)m, atom_id);
        *out_len = module_atom_len((SharedModule *)m, atom_id);
    }
}

static inline void heap_check_byte_threshold(IsolateHeap *self) {
    if (self->alloc_since_gc == 0) {
        return;
    }
    if (self->mem.live_bytes < self->live_bytes_at_gc) {
        self->live_bytes_at_gc = self->mem.live_bytes;
        return;
    }
    size_t grew = self->mem.live_bytes - self->live_bytes_at_gc;
    if (self->gc_byte_threshold != 0 && grew >= self->gc_byte_threshold) {
        self->gc_threshold = self->alloc_since_gc;
        return;
    }
    if (self->mem.limit != 0 && self->mem.live_bytes >= self->mem.limit - (self->mem.limit >> 2)) {
        size_t budget_left =
            self->mem.limit > self->live_bytes_at_gc ? (self->mem.limit - self->live_bytes_at_gc) : 0;
        uint32_t min_ticks = budget_left <= 131072u ? 64u : 256u;
        if (self->alloc_since_gc >= min_ticks && grew >= (budget_left >> 1)) {
            self->gc_threshold = self->alloc_since_gc;
        }
    }
}

XJS_LOCAL uint32_t heap_new_object_with_proto(IsolateHeap *self, uint32_t proto_obj) {
    if (self->mem.oom) {
        return 0;
    }
    self->alloc_since_gc += 1;
    uint32_t id = 0;
    if (self->free_obj != FREE_NONE) {
        id = self->free_obj;
        self->free_obj = self->objs[id].proto_obj;
    } else {
        if (self->objs_len + 1 > self->objs_cap) {
            uint32_t ncap = heap_next_pool_cap(self, self->objs_cap, 64, sizeof(JsObject));
            if (ncap == 0) {
                return 0;
            }
            {
                void *np = mem_realloc_sized(&self->mem, self->objs, (size_t)self->objs_cap * sizeof(JsObject),
                                             (size_t)ncap * sizeof(JsObject));
                if (np) {
                    self->objs = (JsObject *)np;
                    self->objs_cap = ncap;
                } else {
                    return 0;
                }
            }
        }
        id = self->objs_len;
        self->objs_len += 1;
    }
    // A large table can outgrow the budget before the normal interval.
    // Request a VM safe point while a small reserve still remains. Do
    // not repeatedly trace a fully live table on every allocation.
    if (self->free_obj == FREE_NONE && self->objs_len + 64 >= self->objs_cap &&
        ((self->objs_cap >= 4096 && self->alloc_since_gc >= self->objs_cap / 4) ||
         (self->mem.limit != 0 && self->alloc_since_gc >= 64 &&
          self->mem.live_bytes + ((size_t)(self->objs_cap >> 1) * sizeof(JsObject)) + 65536u >= self->mem.limit))) {
        self->gc_threshold = self->alloc_since_gc;
    }
    heap_check_byte_threshold(self);
    JsObject *o = &self->objs[id];
    o->shape_id = 0;
    o->proto_obj = proto_obj;
    o->overflow_cap = 0;
    o->native_class_id = 0;
    o->gc_state = SLOT_LIVE;
    o->hidden_slots = 0;
    o->integrity = INTEGRITY_OPEN;
    o->special_kind = OBJ_KIND_NORMAL;
    o->native_ptr = NULL;
    o->overflow = NULL;
    o->aux = NULL;
    for (uint32_t i = 0; i < OBJ_INLINE_SLOTS; i++) {
        o->inline_slots[checked_index(i, 8)] = JS_UNDEFINED;
    }
    return id;
}

XJS_LOCAL JsObjectAux *heap_ensure_obj_aux(IsolateHeap *self, uint32_t obj_id) {
    if (obj_id >= self->objs_len) {
        return NULL;
    }
    JsObject *o = &self->objs[obj_id];
    if (o->aux == NULL) {
        void *p = mem_zalloc(&self->mem, sizeof(JsObjectAux));
        if (p) {
            JsObjectAux *ax = (JsObjectAux *)p;
            ax->aux_val0 = JS_UNDEFINED;
            ax->aux_val1 = JS_UNDEFINED;
            ax->aux_val2 = JS_UNDEFINED;
            o->aux = ax;
        }
    }
    return o->aux;
}

XJS_LOCAL int32_t heap_obj_find_desc_idx(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id) {
    if (obj_id >= self->objs_len) {
        return -1;
    }
    JsObjectAux *ax_opt = self->objs[obj_id].aux;
    {
        JsObjectAux *ax = ax_opt;
        if (ax) {
            return desc_index(ax, atom_id);
        }
    }
    return -1;
}

XJS_LOCAL JsPropDesc *heap_obj_find_desc(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id) {
    if (obj_id >= self->objs_len) {
        return NULL;
    }
    JsObjectAux *ax_opt = self->objs[obj_id].aux;
    {
        JsObjectAux *ax = ax_opt;
        if (ax) {
            int32_t i = desc_index(ax, atom_id);
            if (i >= 0) {
                return &ax->descs[(uint32_t)i];
            }
        }
    }
    return NULL;
}

// Shapes fix the physical slot for the lifetime of the object. Keep
// that slot, but move a deleted/recreated key to the logical end. Only
// recreated keys need an explicit position. Untouched ones keep their
// relative order in the gaps between the explicit positions.
static void heap_reinsert_key(IsolateHeap *self, uint32_t oid, JsPropDesc *d) {
    JsObjectAux *ax = self->objs[oid].aux;
    uint32_t shape = self->objs[oid].shape_id;
    int32_t slot = heap_shape_lookup(self, shape, d->atom_id);
    if (slot < 0) {
        return;
    }
    uint32_t count = (uint32_t)self->shapes[shape].prop_count;
    uint32_t old = (uint32_t)d->position;
    if (old == 0) {
        uint32_t rank = (uint32_t)slot + 1;
        for (uint32_t i = 0; i < ax->descs_len; i++) {
            JsPropDesc *other = &ax->descs[i];
            if (other->position != 0 && heap_shape_lookup(self, shape, other->atom_id) < slot) {
                rank -= 1;
            }
        }
        // Find the rank-th unoccupied position.
        uint32_t lo = rank;
        uint32_t hi = count;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            uint32_t free_slots = mid;
            for (uint32_t i = 0; i < ax->descs_len; i++) {
                uint16_t pos = ax->descs[i].position;
                if (pos != 0 && pos <= mid) {
                    free_slots -= 1;
                }
            }
            if (free_slots < rank) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        old = lo;
    }
    for (uint32_t i = 0; i < ax->descs_len; i++) {
        if (ax->descs[i].position > old) {
            ax->descs[i].position -= 1;
        }
    }
    d->position = (uint16_t)count;
    ax->reordered = 1;
}

XJS_LOCAL JsPropDesc *heap_obj_upsert_desc(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id) {
    JsObjectAux *ax_opt = heap_ensure_obj_aux(self, obj_id);
    if (ax_opt == NULL) {
        return NULL;
    }
    JsObjectAux *ax = ax_opt;
    int32_t existing = desc_index(ax, atom_id);
    if (existing >= 0) {
        JsPropDesc *entry = &ax->descs[(uint32_t)existing];
        if ((entry->flags & PROP_DELETED) != 0) {
            heap_reinsert_key(self, obj_id, entry);
        }
        return entry;
    }
    if (ax->descs_len + 1 > ax->descs_cap) {
        uint32_t ncap = ax->descs_cap == 0 ? 4 : ax->descs_cap * 2;
        {
            void *np = mem_realloc_sized(&self->mem, ax->descs, desc_bytes(ax->descs_cap), desc_bytes(ncap));
            if (np) {
                ax->descs = (JsPropDesc *)np;
                ax->descs_cap = ncap;
                if (ncap >= 32) {
                    memset(&ax->descs[ncap], 0, (size_t)ncap * 2 * sizeof(uint32_t));
                    for (uint32_t i = 0; i < ax->descs_len; i++) {
                        desc_insert(ax, i);
                    }
                }
            } else {
                return NULL;
            }
        }
    }
    uint32_t idx = ax->descs_len;
    JsPropDesc desc = {.flags = 7};
    desc.atom_id = atom_id;
    desc.flags = PROP_DEFAULT;
    // Promote the compact attributes the first time a property needs
    // a full descriptor. A later delete and re-add is enumerable again.
    if (self->objs[obj_id].hidden_slots != 0) {
        int32_t slot = heap_shape_lookup(self, self->objs[obj_id].shape_id, atom_id);
        uint8_t bit = hidden_slot_bit(slot);
        if ((self->objs[obj_id].hidden_slots & bit) != 0) {
            self->objs[obj_id].hidden_slots &= ~bit;
            desc.flags = PROP_WRITABLE | PROP_CONFIGURABLE;
        }
    }
    desc.getter = JS_UNDEFINED;
    desc.setter = JS_UNDEFINED;
    ax->descs[idx] = desc;
    ax->desc_keys |= 1u << (atom_id & 31u);
    ax->descs_len += 1;
    if (ax->descs_cap >= 32) {
        desc_insert(ax, idx);
    }
    return &ax->descs[idx];
}

XJS_LOCAL bool heap_hide_inline(IsolateHeap *self, uint32_t oid, uint32_t atom, int32_t slot) {
    uint8_t bit = hidden_slot_bit(slot);
    if (bit == 0 || heap_obj_find_desc(self, oid, atom) != NULL) {
        return false;
    }
    self->objs[oid].hidden_slots |= bit;
    return true;
}

XJS_LOCAL void heap_define_hidden(IsolateHeap *self, uint32_t oid, uint32_t atom, JsVal value) {
    int32_t slot = heap_store_data_slot(self, oid, atom, value);
    if (slot < 0 || self->mem.oom || heap_hide_inline(self, oid, atom, slot)) {
        return;
    }
    {
        JsPropDesc *d = heap_obj_upsert_desc(self, oid, atom);
        if (d) {
            d->flags = PROP_WRITABLE | PROP_CONFIGURABLE;
            d->getter = JS_UNDEFINED;
            d->setter = JS_UNDEFINED;
        }
    }
}

XJS_LOCAL void heap_obj_define_accessor(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id, bool is_setter,
                                        JsVal fn_val, bool enumerable) {
    if (obj_id >= self->objs_len) {
        return;
    }
    // Ensure shape slot exists so key appears in property enumeration
    JsObject *o = &self->objs[obj_id];
    if (heap_shape_lookup(self, o->shape_id, atom_id) < 0) {
        ShapeSlot resolved = heap_shape_transition(self, o->shape_id, atom_id);
        uint32_t ns = resolved.shape;
        uint16_t nsl = resolved.slot;
        if (!self->mem.oom) {
            o = &self->objs[obj_id];
            o->shape_id = ns;
            heap_obj_write_slot(self, o, nsl, JS_UNDEFINED);
        }
    }
    {
        JsPropDesc *d = heap_obj_upsert_desc(self, obj_id, atom_id);
        if (d) {
            if ((d->flags & PROP_ACCESSOR) == 0) {
                d->getter = JS_UNDEFINED;
                d->setter = JS_UNDEFINED;
            }
            d->flags = PROP_ACCESSOR | PROP_CONFIGURABLE;
            if (enumerable) {
                d->flags |= PROP_ENUMERABLE;
            }
            if (is_setter) {
                d->setter = fn_val;
            } else {
                d->getter = fn_val;
            }
            {
                JsObjectAux *ax = self->objs[obj_id].aux;
                if (ax) {
                    aux_note_accessor(ax, d->getter, d->setter);
                }
            }
        }
    }
}

XJS_LOCAL bool heap_obj_delete_prop(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id) {
    if (obj_id >= self->objs_len) {
        return true;
    }
    JsObject *o = &self->objs[obj_id];
    if (o->integrity >= INTEGRITY_SEALED) {
        return !heap_obj_has_own_prop(self, obj_id, atom_id);
    }
    {
        JsPropDesc *d = heap_obj_find_desc(self, obj_id, atom_id);
        if (d) {
            if ((d->flags & PROP_DELETED) != 0) {
                return true;
            }
            if ((d->flags & PROP_CONFIGURABLE) == 0) {
                return false;
            }
            d->flags = (d->flags | PROP_DELETED) & ~PROP_ACCESSOR;
            d->getter = JS_UNDEFINED;
            d->setter = JS_UNDEFINED;
            int32_t sl = heap_shape_lookup(self, o->shape_id, atom_id);
            if (sl >= 0) {
                heap_obj_write_slot(self, o, (uint16_t)sl, JS_UNDEFINED);
            }
            return true;
        }
    }
    int32_t sl = heap_shape_lookup(self, o->shape_id, atom_id);
    if (sl < 0) {
        return true;
    }
    {
        JsPropDesc *d = heap_obj_upsert_desc(self, obj_id, atom_id);
        if (!d) {
            return false;
        }
        d->flags = PROP_DELETED;
    }
    o = &self->objs[obj_id];
    heap_obj_write_slot(self, o, (uint16_t)sl, JS_UNDEFINED);
    return true;
}

XJS_LOCAL bool heap_obj_has_own_prop(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id) {
    if (obj_id >= self->objs_len) {
        return false;
    }
    {
        JsPropDesc *d = heap_obj_find_desc(self, obj_id, atom_id);
        if (d) {
            if ((d->flags & PROP_DELETED) != 0) {
                return false;
            }
            if ((d->flags & PROP_ACCESSOR) != 0) {
                return true;
            }
        }
    }
    return heap_shape_lookup(self, self->objs[obj_id].shape_id, atom_id) >= 0;
}

XJS_LOCAL bool heap_obj_has_prop(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id) {
    uint32_t cur = obj_id;
    uint32_t guard = 0;
    while (cur != NO_PROTO && cur < self->objs_len && guard < 32) {
        if (heap_obj_has_own_prop(self, cur, atom_id)) {
            return true;
        }
        cur = self->objs[cur].proto_obj;
        guard += 1;
    }
    return false;
}

XJS_LOCAL uint32_t heap_new_object(IsolateHeap *self) {
    return heap_new_object_with_proto(self, NO_PROTO);
}

XJS_LOCAL uint32_t heap_new_host_object(IsolateHeap *self, uint16_t host_class_id, void *native_ptr) {
    uint32_t id = heap_new_object(self);
    if (self->mem.oom) {
        return 0;
    }
    JsObject *o = &self->objs[id];
    o->native_class_id = host_class_id;
    o->native_ptr = native_ptr;
    return id;
}

XJS_LOCAL uint32_t heap_new_class(IsolateHeap *self, JsVal ctor_fn, uint32_t parent_class, uint32_t name_atom,
                                  uint8_t is_builtin_error) {
    if (self->mem.oom) {
        return 0;
    }
    uint32_t parent_proto_obj = NO_PROTO;
    uint32_t parent_static_obj = NO_PROTO;
    if (parent_class != NO_CLASS && parent_class < self->classes_len) {
        parent_proto_obj = self->classes[parent_class].proto_obj;
        parent_static_obj = self->classes[parent_class].static_obj;
    }
    uint32_t proto_oid = heap_new_object_with_proto(self, parent_proto_obj);
    if (self->mem.oom) {
        return 0;
    }
    uint32_t static_oid = heap_new_object_with_proto(self, parent_static_obj);
    if (self->mem.oom) {
        return 0;
    }
    if (self->classes_len + 1 > self->classes_cap) {
        uint32_t ncap = self->classes_cap == 0 ? 16 : self->classes_cap * 2;
        {
            void *np = mem_realloc_sized(&self->mem, self->classes, (size_t)self->classes_cap * sizeof(JsClass),
                                         (size_t)ncap * sizeof(JsClass));
            if (np) {
                self->classes = (JsClass *)np;
                self->classes_cap = ncap;
            } else {
                return 0;
            }
        }
    }
    uint32_t cid = self->classes_len;
    JsClass klass = {.parent_class = 0xFFFFFFFFu, .proto_obj = 0xFFFFFFFFu, .static_obj = 0xFFFFFFFFu};
    klass.ctor_fn = ctor_fn;
    klass.parent_class = parent_class;
    klass.proto_obj = proto_oid;
    klass.static_obj = static_oid;
    klass.name_atom = name_atom;
    klass.is_builtin_error = is_builtin_error;
    klass.gc_alive = 1;
    self->classes[cid] = klass;
    self->classes_len += 1;
    return cid;
}

XJS_LOCAL uint32_t heap_func_prop_obj(IsolateHeap *self, JsVal fn_v, bool create, uint32_t fn_proto) {
    if (!val_is_func(fn_v)) {
        return NO_PROTO;
    }
    uint32_t raw = val_as_u32(fn_v);
    if ((raw & FUNC_CLASS_BIT) != 0) {
        uint32_t cid = raw & ~FUNC_CLASS_BIT;
        return cid < self->classes_len ? self->classes[cid].static_obj : NO_PROTO;
    }
    if ((raw & FUNC_NATIVE_BIT) != 0) {
        uint32_t nid = raw & ~FUNC_NATIVE_BIT;
        if (xjs_runtime_only() == 0 && nid >= HOST_NATIVE_BASE) {
            uint32_t hidx = nid - HOST_NATIVE_BASE;
            if (hidx < self->host_native_count) {
                if (self->host_natives[hidx].prop_obj == NO_PROTO && create) {
                    self->host_natives[hidx].prop_obj = heap_new_object_with_proto(self, fn_proto);
                }
                return self->host_natives[hidx].prop_obj;
            }
        } else if (nid < HOST_NATIVE_BASE) {
            BuiltinEntry *info = heap_builtin_entry(self, nid, create);
            if (info) {
                if (info->prop_obj == NO_PROTO && create) {
                    info->prop_obj = heap_new_object_with_proto(self, fn_proto);
                }
                return info->prop_obj;
            }
        }
        return NO_PROTO;
    }
    if ((raw & FUNC_CLOSURE_BIT) != 0) {
        uint32_t cid = raw & ~FUNC_CLOSURE_BIT;
        if (cid < self->closures_len) {
            if (self->closures[cid].prop_obj == NO_PROTO && create) {
                self->closures[cid].prop_obj = heap_new_object_with_proto(self, fn_proto);
            }
            return self->closures[cid].prop_obj;
        }
        return NO_PROTO;
    }
    if ((raw & FUNC_RESOLVER_BIT) != 0) {
        // Keep the resolving pair allocation-free until a property is
        // observed. The two callbacks already keep their owner alive.
        uint32_t pid = raw & FUNC_RESOLVER_ID_MASK;
        bool reject = (raw & FUNC_RESOLVER_REJ_BIT) != 0;
        JsVal *slot;
        if ((pid & FUNC_REACTION_BIT) != 0) {
            uint32_t rid = pid & ~FUNC_REACTION_BIT;
            if (rid >= self->reactions_len) {
                return NO_PROTO;
            }
            // REACT_THENABLE clears the saved method before calling it.
            PromiseReaction *rx = &self->reactions[rid];
            slot = reject ? &rx->on_rejected : &rx->on_fulfilled;
        } else {
            if (pid >= self->promises_len) {
                return NO_PROTO;
            }
            uint32_t oid = self->promises[pid].props_or_next;
            if (oid == NO_PROTO) {
                if (!create) {
                    return NO_PROTO;
                }
                oid = heap_new_object(self);
                if (self->mem.oom) {
                    return NO_PROTO;
                }
                self->promises[pid].props_or_next = oid;
            }
            if (!create && self->objs[oid].aux == NULL) {
                return NO_PROTO;
            }
            {
                JsObjectAux *ax = heap_ensure_obj_aux(self, oid);
                if (ax) {
                    slot = reject ? &ax->aux_val1 : &ax->aux_val0;
                } else {
                    return NO_PROTO;
                }
            }
        }
        if (!val_is_obj(*slot)) {
            if (!create) {
                return NO_PROTO;
            }
            *slot = val_obj(heap_new_object_with_proto(self, fn_proto));
        }
        return val_as_u32(*slot);
    }
    uint32_t pidx = raw;
    if (pidx >= self->proto_props_cap) {
        if (!create) {
            return NO_PROTO;
        }
        uint32_t ncap = self->proto_props_cap == 0 ? 64 : self->proto_props_cap * 2;
        while (ncap <= pidx) {
            ncap *= 2;
        }
        {
            void *np = mem_realloc_sized(&self->mem, self->proto_props,
                                         (size_t)self->proto_props_cap * sizeof(uint32_t),
                                         (size_t)ncap * sizeof(uint32_t));
            if (np) {
                uint32_t *arr = (uint32_t *)np;
                for (uint32_t i = self->proto_props_cap; i < ncap; i++) {
                    arr[i] = NO_PROTO;
                }
                self->proto_props = arr;
                self->proto_props_cap = ncap;
            } else {
                return NO_PROTO;
            }
        }
    }
    if (self->proto_props[pidx] == NO_PROTO && create) {
        self->proto_props[pidx] = heap_new_object_with_proto(self, fn_proto);
    }
    return self->proto_props[pidx];
}

XJS_LOCAL bool heap_is_instanceof(IsolateHeap *self, JsVal obj_v, JsVal cls_v) {
    if (!val_is_obj(obj_v) || !val_is_class(cls_v)) {
        return false;
    }
    uint32_t cid = val_as_u32(cls_v) & ~FUNC_CLASS_BIT;
    if (cid >= self->classes_len) {
        return false;
    }
    uint32_t target_proto = self->classes[cid].proto_obj;
    uint32_t cur = self->objs[val_as_u32(obj_v)].proto_obj;
    uint32_t guard = 0;
    while (cur != NO_PROTO && guard < 64) {
        if (cur == target_proto) {
            return true;
        }
        cur = self->objs[cur].proto_obj;
        guard += 1;
    }
    return false;
}

XJS_LOCAL uint32_t heap_new_array(IsolateHeap *self, uint32_t init_cap) {
    if (self->mem.oom) {
        return 0;
    }
    if (sizeof(size_t) == 4 && init_cap > 0x1FFFFFFFu) {
        self->mem.oom = true;
        return 0;
    }
    self->alloc_since_gc += 1;
    uint32_t id = 0;
    if (self->free_arr != FREE_NONE) {
        id = self->free_arr;
        self->free_arr = self->arrs[id].next_free;
    } else {
        if (self->arrs_len + 1 > self->arrs_cap) {
            uint32_t ncap = heap_next_pool_cap(self, self->arrs_cap, 32, sizeof(JsArray));
            if (ncap == 0) {
                return 0;
            }
            {
                void *np = mem_realloc_sized(&self->mem, self->arrs, (size_t)self->arrs_cap * sizeof(JsArray),
                                             (size_t)ncap * sizeof(JsArray));
                if (np) {
                    self->arrs = (JsArray *)np;
                    self->arrs_cap = ncap;
                } else {
                    return 0;
                }
            }
        }
        id = self->arrs_len;
        self->arrs_len += 1;
    }
    if (self->free_arr == FREE_NONE && self->arrs_len + 64 >= self->arrs_cap && self->mem.limit != 0 &&
        self->alloc_since_gc >= 64 &&
        self->mem.live_bytes + ((size_t)(self->arrs_cap >> 1) * sizeof(JsArray)) + 65536u >= self->mem.limit) {
        self->gc_threshold = self->alloc_since_gc;
    }
    JsArray *a = &self->arrs[id];
    a->len = 0;
    a->cap = 0;
    a->data = NULL;
    a->prop_obj = NO_PROTO;
    a->indexed_props = 0;
    a->sparse = 0;
    a->fixed_length = 0;
    a->joining = 0;
    a->arguments_object = 0;
    a->gc_state = SLOT_LIVE;
    a->next_free = FREE_NONE;
    if (init_cap > 0) {
        uint32_t actual_cap = init_cap <= 8u ? 8u : (init_cap <= 16u ? 16u : (init_cap <= 32u ? 32u : init_cap));
        if (actual_cap == 8u && self->arr_buf8_count > 0) {
            self->arr_buf8_count -= 1;
            a->data = self->arr_buf8_pool[self->arr_buf8_count];
            a->cap = 8u;
        } else if (actual_cap == 16u && self->arr_buf16_count > 0) {
            self->arr_buf16_count -= 1;
            a->data = self->arr_buf16_pool[self->arr_buf16_count];
            a->cap = 16u;
        } else if (actual_cap == 32u && self->arr_buf32_count > 0) {
            self->arr_buf32_count -= 1;
            a->data = self->arr_buf32_pool[self->arr_buf32_count];
            a->cap = 32u;
        } else {
            void *dp = mem_alloc(&self->mem, (size_t)actual_cap * sizeof(uint64_t));
            if (dp) {
                a->data = (uint64_t *)dp;
                a->cap = actual_cap;
                // Charge one extra allocation per 512 bytes of array storage
                // so large temporary arrays prompt GC at a VM safe point.
                self->alloc_since_gc += actual_cap >> 6;
            }
        }
    }
    heap_check_byte_threshold(self);
    return id;
}

XJS_LOCAL uint32_t heap_new_array_len(IsolateHeap *self, uint32_t len) {
    if (len > 65536) {
        uint32_t id = heap_new_array(self, 0);
        if (!self->mem.oom) {
            heap_arr_set(self, id, len - 1, JS_HOLE_V);
        }
        return id;
    }
    uint32_t id = heap_new_array(self, len);
    if (self->mem.oom || self->arrs == NULL) {
        return 0;
    }
    JsArray *a = &self->arrs[id];
    if (a->cap >= len) {
        a->len = len;
        for (uint32_t i = 0; i < len; i++) {
            a->data[i] = JS_HOLE_V;
        }
    }
    return id;
}

static bool heap_arr_reserve(IsolateHeap *self, JsArray *a, uint32_t idx) {
    // Indices and capacity are u32, and byte counts must fit size_t.
    uint32_t max_cap = sizeof(size_t) == 4 ? 0x1FFFFFFFu : 0xFFFFFFFFu;
    if (idx >= max_cap) {
        self->mem.oom = true;
        return false;
    }
    uint32_t ncap = a->cap == 0 ? 8 : a->cap;
    while (ncap <= idx) {
        ncap = ncap > max_cap / 2 ? idx + 1 : ncap * 2;
    }
    if (a->cap == 0 && ncap == 8u && self->arr_buf8_count > 0) {
        self->arr_buf8_count -= 1;
        a->data = self->arr_buf8_pool[self->arr_buf8_count];
        a->cap = 8u;
        return true;
    }
    if (a->cap == 0 && ncap == 16u && self->arr_buf16_count > 0) {
        self->arr_buf16_count -= 1;
        a->data = self->arr_buf16_pool[self->arr_buf16_count];
        a->cap = 16u;
        return true;
    }
    if (a->cap == 0 && ncap == 32u && self->arr_buf32_count > 0) {
        self->arr_buf32_count -= 1;
        a->data = self->arr_buf32_pool[self->arr_buf32_count];
        a->cap = 32u;
        return true;
    }
    if (a->cap == 8u && ncap == 16u && self->arr_buf16_count > 0) {
        self->arr_buf16_count -= 1;
        uint64_t *nd = self->arr_buf16_pool[self->arr_buf16_count];
        if (a->len > 0) {
            memcpy(nd, a->data, (size_t)a->len * sizeof(uint64_t));
        }
        if (self->arr_buf8_count < 512u &&
            (self->mem.limit == 0 || self->mem.live_bytes < self->mem.limit - (self->mem.limit >> 2))) {
            self->arr_buf8_pool[self->arr_buf8_count++] = a->data;
        } else {
            mem_free_sized(&self->mem, a->data, 8u * sizeof(uint64_t));
        }
        a->data = nd;
        a->cap = 16u;
        return true;
    }
    if (a->cap == 16u && ncap == 32u && self->arr_buf32_count > 0) {
        self->arr_buf32_count -= 1;
        uint64_t *nd = self->arr_buf32_pool[self->arr_buf32_count];
        if (a->len > 0) {
            memcpy(nd, a->data, (size_t)a->len * sizeof(uint64_t));
        }
        if (self->arr_buf16_count < 256u &&
            (self->mem.limit == 0 || self->mem.live_bytes < self->mem.limit - (self->mem.limit >> 2))) {
            self->arr_buf16_pool[self->arr_buf16_count++] = a->data;
        } else {
            mem_free_sized(&self->mem, a->data, 16u * sizeof(uint64_t));
        }
        a->data = nd;
        a->cap = 32u;
        return true;
    }
    {
        void *np = mem_realloc_sized(&self->mem, a->data, (size_t)a->cap * sizeof(uint64_t),
                                     (size_t)ncap * sizeof(uint64_t));
        if (np) {
            self->alloc_since_gc += (ncap - a->cap) >> 6;
            a->data = (uint64_t *)np;
            a->cap = ncap;
            heap_check_byte_threshold(self);
            return true;
        }
    }
    return false;
}

// Keep the dense path for ordinary growth. A large hole must not
// allocate or initialize every element up to a 32-bit index.
static bool heap_make_sparse(IsolateHeap *self, JsArray *a) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < a->len; i++) {
        if (a->data[i] != JS_HOLE_V) {
            n += 1;
        }
    }
    if (n >= 0x7FFFFFFFu) {
        self->mem.oom = true;
        return false;
    }
    if (a->prop_obj == NO_PROTO) {
        a->prop_obj = heap_new_object(self);
    }
    if (self->mem.oom) {
        return false;
    }
    JsArray tmp = {.prop_obj = NO_PROTO, .gc_state = SLOT_FREE, .next_free = 0xFFFFFFFFu};
    if (!heap_arr_reserve(self, &tmp, n * 2)) {
        return false;
    }
    tmp.data[0] = (uint64_t)n;
    uint32_t dst = 1;
    for (uint32_t i = 0; i < a->len; i++) {
        if (a->data[i] == JS_HOLE_V) {
            continue;
        }
        tmp.data[dst++] = (uint64_t)i;
        tmp.data[dst++] = a->data[i];
    }
    {
        uint64_t *candidate = a->data;
        if (candidate != NULL) {
            uint64_t *data = candidate;
            mem_free_sized(&self->mem, data, (size_t)a->cap * sizeof(uint64_t));
        }
    }
    a->data = tmp.data;
    a->cap = tmp.cap;
    a->sparse = 1;
    a->indexed_props = 1;
    return true;
}

static void heap_sparse_write(IsolateHeap *self, JsArray *a, uint32_t idx, JsVal v) {
    uint32_t n = (uint32_t)a->data[0];
    uint32_t pos = array_lower_bound(a, idx);
    uint32_t key = pos * 2 + 1;
    if (pos < n && (uint32_t)a->data[key] == idx) {
        if (v != JS_HOLE_V) {
            a->data[key + 1] = v;
            return;
        }
        if (pos + 1 < n) {
            memmove(&a->data[key], &a->data[key + 2], (size_t)(n - pos - 1) * 2 * sizeof(uint64_t));
        }
        a->data[0] = (uint64_t)(n - 1);
    } else if (v != JS_HOLE_V) {
        if (n >= 0x7FFFFFFFu) {
            self->mem.oom = true;
            return;
        }
        if (n * 2 + 2 >= a->cap && !heap_arr_reserve(self, a, n * 2 + 2)) {
            return;
        }
        if (pos < n) {
            memmove(&a->data[key + 2], &a->data[key], (size_t)(n - pos) * 2 * sizeof(uint64_t));
        }
        a->data[key] = (uint64_t)idx;
        a->data[key + 1] = v;
        a->data[0] = (uint64_t)(n + 1);
    }
    if (idx >= a->len) {
        a->len = idx + 1;
    }
}

XJS_LOCAL void heap_arr_push(IsolateHeap *self, uint32_t arr_id, JsVal v) {
    if (self->mem.oom || arr_id >= self->arrs_len) {
        return;
    }
    JsArray *a = &self->arrs[arr_id];
    if (a->sparse != 0) {
        if (a->len != FREE_NONE) {
            heap_sparse_write(self, a, a->len, v);
        }
        return;
    }
    if (a->len >= a->cap && !heap_arr_reserve(self, a, a->len)) {
        return;
    }
    a->data[a->len] = v;
    a->len += 1;
}

XJS_LOCAL void heap_arr_set(IsolateHeap *self, uint32_t arr_id, uint32_t idx, JsVal v) {
    if (self->mem.oom || arr_id >= self->arrs_len) {
        return;
    }
    JsArray *a = &self->arrs[arr_id];
    if (idx == FREE_NONE) {
        return;
    }
    if (a->sparse != 0 || (idx >= a->len && idx - a->len >= 65536)) {
        if (a->sparse != 0 || heap_make_sparse(self, a)) {
            heap_sparse_write(self, a, idx, v);
        }
        return;
    }
    if (idx >= a->cap && !heap_arr_reserve(self, a, idx)) {
        return;
    }
    if (idx >= a->len) {
        for (uint32_t i = a->len; i < idx; i++) {
            a->data[i] = JS_HOLE_V;
        }
        a->len = idx + 1;
    }
    a->data[idx] = v;
}

XJS_LOCAL uint32_t heap_typed_elem_size(uint8_t kind) {
    if (kind == TYPED_INT16 || kind == TYPED_UINT16 || kind == TYPED_FLOAT16) {
        return 2;
    }
    if (kind == TYPED_INT32 || kind == TYPED_FLOAT32 || kind == TYPED_UINT32) {
        return 4;
    }
    if (kind == TYPED_FLOAT64 || kind == TYPED_BIGINT64 || kind == TYPED_BIGUINT64) {
        return 8;
    }
    return 1;
}

XJS_LOCAL uint32_t heap_new_typed_array(IsolateHeap *self, uint8_t kind, uint32_t len) {
    if (len > 0xFFFFFFFFu / heap_typed_elem_size(kind)) {
        self->mem.oom = true;
        return 0;
    }
    if (self->mem.oom) {
        return 0;
    }
    self->alloc_since_gc += 1;
    uint32_t id = 0;
    if (self->free_typed != FREE_NONE) {
        id = self->free_typed;
        self->free_typed = self->typeds[id].props_or_next;
    } else {
        if (self->typeds_len + 1 > self->typeds_cap) {
            uint32_t ncap = self->typeds_cap == 0 ? 16 : self->typeds_cap * 2;
            {
                void *np =
                    mem_realloc_sized(&self->mem, self->typeds, (size_t)self->typeds_cap * sizeof(JsTypedArray),
                                      (size_t)ncap * sizeof(JsTypedArray));
                if (np) {
                    self->typeds = (JsTypedArray *)np;
                    self->typeds_cap = ncap;
                } else {
                    return 0;
                }
            }
        }
        id = self->typeds_len;
        self->typeds_len += 1;
    }
    uint32_t elem_sz = heap_typed_elem_size(kind);
    uint32_t blen = len * elem_sz;
    uint8_t *buf = NULL;
    if (blen > 0) {
        void *bp = mem_zalloc(&self->mem, (size_t)blen);
        if (bp) {
            buf = (uint8_t *)bp;
        } else {
            blen = 0;
            len = 0;
        }
    }
    JsTypedArray typed = {.owns_data = 1, .props_or_next = 0xFFFFFFFFu, .buf_id = 0xFFFFFFFFu};
    typed.data = buf;
    typed.len = len;
    typed.byte_len = blen;
    typed.kind = kind;
    typed.gc_alive = 1;
    typed.props_or_next = FREE_NONE;
    typed.buf_id = FREE_NONE;
    typed.extent = blen;
    self->alloc_since_gc += blen >> 9;
    self->typeds[id] = typed;
    heap_check_byte_threshold(self);
    return id;
}

// Only pay for an ArrayBuffer object when the backing store escapes.
// Transfer ownership without moving the bytes held by the embedder.
XJS_LOCAL uint32_t heap_typed_buffer(IsolateHeap *self, uint32_t id) {
    if (self->typeds[id].buf_id != FREE_NONE) {
        return self->typeds[id].buf_id;
    }
    if (typed_buffer_kind(self->typeds[id].kind)) {
        return id;
    }
    uint32_t buffer = heap_new_typed_array(self, TYPED_ARRAYBUF, 0);
    if (self->mem.oom) {
        return FREE_NONE;
    }
    // new_typed_array can relocate the pool. Acquire both pointers afterwards.
    JsTypedArray *view = &self->typeds[id];
    JsTypedArray *owner = &self->typeds[buffer];
    owner->data = view->data;
    owner->len = view->byte_len;
    owner->byte_len = view->byte_len;
    owner->extent = view->byte_len;
    view->extent = view->len;
    view->owns_data = 0;
    view->buf_id = buffer;
    return buffer;
}

XJS_LOCAL uint32_t heap_new_typed_view(IsolateHeap *self, uint8_t kind, uint32_t backing_id,
                                       uint32_t byte_offset, uint32_t elem_len) {
    if (self->mem.oom || backing_id >= self->typeds_len) {
        return 0;
    }
    if ((self->typeds[backing_id].flags & VIEW_INVALID) != 0) {
        return FREE_NONE;
    }
    uint32_t bytes = self->typeds[backing_id].byte_len;
    uint32_t width = heap_typed_elem_size(kind);
    uint32_t absolute_offset = self->typeds[backing_id].byte_offset + byte_offset;
    if (byte_offset > bytes || elem_len > (bytes - byte_offset) / width || absolute_offset % width != 0) {
        return FREE_NONE;
    }
    // The embedding API can also supply a view. Keep one level of
    // ownership so a relocation can update every alias in one pass.
    if (!typed_buffer_kind(self->typeds[backing_id].kind) || self->typeds[backing_id].buf_id != FREE_NONE) {
        byte_offset = absolute_offset;
        backing_id = heap_typed_buffer(self, backing_id);
        if (backing_id == FREE_NONE) {
            return FREE_NONE;
        }
    }
    self->alloc_since_gc += 1;
    uint32_t id = 0;
    if (self->free_typed != FREE_NONE) {
        id = self->free_typed;
        self->free_typed = self->typeds[id].props_or_next;
    } else {
        if (self->typeds_len + 1 > self->typeds_cap) {
            uint32_t ncap = self->typeds_cap == 0 ? 16 : self->typeds_cap * 2;
            {
                void *np =
                    mem_realloc_sized(&self->mem, self->typeds, (size_t)self->typeds_cap * sizeof(JsTypedArray),
                                      (size_t)ncap * sizeof(JsTypedArray));
                if (np) {
                    self->typeds = (JsTypedArray *)np;
                    self->typeds_cap = ncap;
                } else {
                    return 0;
                }
            }
        }
        id = self->typeds_len;
        self->typeds_len += 1;
    }
    JsTypedArray *b = &self->typeds[backing_id];
    uint32_t elem_sz = heap_typed_elem_size(kind);
    uint32_t blen = elem_len * elem_sz;
    uint8_t *dptr = b->data != NULL ? &b->data[byte_offset] : NULL;
    JsTypedArray typed = {.owns_data = 1, .props_or_next = 0xFFFFFFFFu, .buf_id = 0xFFFFFFFFu};
    typed.data = dptr;
    typed.len = elem_len;
    typed.byte_len = blen;
    typed.kind = kind;
    typed.gc_alive = 1;
    typed.owns_data = 0;
    typed.props_or_next = FREE_NONE;
    typed.buf_id = backing_id;
    typed.byte_offset = byte_offset;
    typed.extent = elem_len;
    typed.flags = b->flags & (BUF_RESIZABLE | BUF_IMMUTABLE);
    self->typeds[id] = typed;
    return id;
}

// A fixed view can become valid again when the buffer grows. Keep
// the original offset and extent even while its exposed length is zero.
static void heap_refresh_views(IsolateHeap *self, uint32_t id) {
    JsTypedArray *owner = &self->typeds[id];
    for (uint32_t i = 0; i < self->typeds_len; i++) {
        JsTypedArray *view = &self->typeds[i];
        if (view->gc_alive == 0 || view->buf_id != id) {
            continue;
        }
        uint32_t offset = view->byte_offset;
        uint32_t width = heap_typed_elem_size(view->kind);
        view->flags = (view->flags & VIEW_TRACKING) | owner->flags;
        uint32_t slots = offset > owner->byte_len ? 0 : (owner->byte_len - offset) / width;
        uint32_t count = (view->flags & VIEW_TRACKING) != 0 ? slots : view->extent;
        if ((owner->flags & BUF_DETACHED) != 0 || offset > owner->byte_len || count > slots) {
            view->data = NULL;
            view->len = 0;
            view->byte_len = 0;
            view->flags |= VIEW_OOB;
        } else {
            view->data = owner->data != NULL ? &owner->data[offset] : NULL;
            view->len = count;
            view->byte_len = count * width;
        }
    }
}

XJS_LOCAL bool heap_resize_buffer(IsolateHeap *self, uint32_t id, uint32_t size, bool refresh) {
    JsTypedArray *owner = &self->typeds[id];
    uint32_t old = owner->byte_len;
    if (size == old) {
        return true;
    }
    if (size == 0) {
        mem_free_sized(&self->mem, owner->data, (size_t)old);
        owner->data = NULL;
    } else {
        void *data = mem_realloc_sized(&self->mem, owner->data, (size_t)old, (size_t)size);
        if (data == NULL) {
            return false;
        }
        owner->data = (uint8_t *)data;
        if (size > old) {
            memset(&owner->data[old], 0, (size_t)(size - old));
            self->alloc_since_gc += (size - old) >> 9;
        }
    }
    owner->byte_len = size;
    owner->len = size;
    if (refresh) {
        heap_refresh_views(self, id);
    }
    return true;
}

XJS_LOCAL void heap_detach_buffer(IsolateHeap *self, uint32_t id) {
    JsTypedArray *owner = &self->typeds[id];
    mem_free_sized(&self->mem, owner->data, (size_t)owner->byte_len);
    owner->data = NULL;
    owner->len = 0;
    owner->byte_len = 0;
    owner->extent = 0;
    owner->flags |= BUF_DETACHED;
    heap_refresh_views(self, id);
}

// Large BigInts share the GC and allocator of immutable byte buffers
// with strings. The payload is never exposed as a string or serialized.
XJS_LOCAL void heap_big_view(const IsolateHeap *self, JsVal v, BigDigits *out) {
    uint32_t bits = val_bigint_id(v);
    uint32_t id = bits & BIG_MAG_MASK;
    out->neg = (bits & BIG_SIGN_BIT) != 0;
    if ((bits & BIG_DIGITS_BIT) == 0) {
        out->small = id;
        out->words = &out->small;
        out->len = id != 0 ? 1 : 0;
    } else {
        out->words = (uint32_t *)self->strs[id].data;
        out->len = self->strs[id].len / 4;
    }
}

XJS_LOCAL JsVal heap_big_adopt(IsolateHeap *self, BigDigits *v) {
    if (self->mem.oom) {
        return JS_UNDEFINED;
    }
    uint32_t sign = v->neg ? BIG_SIGN_BIT : 0;
    if (v->len == 0) {
        return JS_BIGINT_ZERO;
    }
    if (v->len == 1 && v->words[0] <= BIG_MAG_MASK) {
        return val_bigint(sign | v->words[0]);
    }
    uint32_t id = heap_adopt_local_str(self, (uint8_t *)v->words, v->len * 4, v->cap * 4);
    v->cap = 0; // adopt_local_str owns the allocation even on failure
    if (id > BIG_MAG_MASK || self->mem.oom) {
        self->mem.oom = true;
        return JS_UNDEFINED;
    }
    return val_bigint((sign | BIG_DIGITS_BIT) | id);
}

XJS_LOCAL bool heap_big_equal(const IsolateHeap *self, JsVal a, JsVal b) {
    if (a == b) {
        return true;
    }
    if (!val_is_heap_bigint(a) || !val_is_heap_bigint(b)) {
        return false;
    }
    BigDigits x = {0};
    BigDigits y = {0};
    heap_big_view((IsolateHeap *)self, a, &x);
    heap_big_view((IsolateHeap *)self, b, &y);
    return big_compare(&x, &y) == 0;
}

XJS_LOCAL JsVal heap_big_string(IsolateHeap *self, JsVal v, uint32_t radix) {
    BigDigits x = {0};
    heap_big_view(self, v, &x);
    uint32_t cap = x.len * 32 + 2;
    {
        void *p = mem_alloc(&self->mem, (size_t)cap);
        if (p) {
            uint32_t len = big_format(&x, &self->mem, radix, (uint8_t *)p);
            if (len == 0) {
                mem_free_sized(&self->mem, p, (size_t)cap);
                return JS_UNDEFINED;
            }
            uint32_t id = heap_adopt_local_str(self, (uint8_t *)p, len, cap);
            return self->mem.oom ? JS_UNDEFINED : val_local_str(id);
        }
    }
    return JS_UNDEFINED;
}

XJS_LOCAL JsVal heap_big_from_bits(IsolateHeap *self, uint64_t bits, bool signed_value) {
    bool neg = signed_value && bits >> 63 != 0;
    BigDigits big = {0};
    if (!big_set_u64(&big, &self->mem, neg ? 0ull - bits : bits, neg)) {
        return JS_UNDEFINED;
    }
    uint64_t result = heap_big_adopt(self, &big);
    big_release(&big, &self->mem);
    return result;
}

XJS_LOCAL uint64_t heap_big_bits(IsolateHeap *self, JsVal v) {
    BigDigits big = {0};
    heap_big_view(self, v, &big);
    return big_low64(&big);
}

XJS_LOCAL JsVal heap_typed_get(IsolateHeap *self, uint32_t tid, uint32_t idx) {
    JsTypedArray *t = &self->typeds[tid];
    if (idx >= t->len || t->data == NULL) {
        return JS_UNDEFINED;
    }
    switch (t->kind) {
        case TYPED_UINT8:
        case TYPED_UINT8C: {
            return val_i32((int32_t)t->data[idx]);
        }
        case TYPED_INT8: {
            return val_i32((int32_t)((int8_t *)t->data)[idx]);
        }
        case TYPED_INT16: {
            return val_i32((int32_t)((int16_t *)t->data)[idx]);
        }
        case TYPED_UINT16: {
            return val_i32((int32_t)((uint16_t *)t->data)[idx]);
        }
        case TYPED_INT32: {
            return val_i32(((int32_t *)t->data)[idx]);
        }
        case TYPED_UINT32: {
            return val_num((double)((uint32_t *)t->data)[idx]);
        }
        case TYPED_FLOAT32: {
            return val_f64((double)((float *)t->data)[idx]);
        }
        case TYPED_BIGINT64:
        case TYPED_BIGUINT64: {
            return heap_big_from_bits(self, ((uint64_t *)t->data)[idx], t->kind == TYPED_BIGINT64);
        }
        case TYPED_FLOAT16: {
            return val_f64(xjs_half_to_float(((uint16_t *)t->data)[idx]));
        }
        case TYPED_FLOAT64: {
            return val_f64(((double *)t->data)[idx]);
        }
        default: {
            return JS_UNDEFINED;
        }
    }
}

XJS_LOCAL void heap_typed_set(IsolateHeap *self, uint32_t tid, uint32_t idx, JsVal v) {
    JsTypedArray *t = &self->typeds[tid];
    if (idx >= t->len || t->data == NULL || (t->flags & BUF_IMMUTABLE) != 0) {
        return;
    }
    switch (t->kind) {
        case TYPED_UINT8: {
            t->data[idx] = (uint8_t)(val_to_i32(v) & 255);
            break;
        }
        case TYPED_UINT8C: {
            double dv = val_as_f64(v);
            if (dv != dv || dv <= 0.0) {
                t->data[idx] = 0;
            } else if (dv >= 255.0) {
                t->data[idx] = 255;
            } else {
                uint8_t low = (uint8_t)dv;
                double half = (double)low + 0.5;
                if (dv > half || (dv == half && (low & 1) != 0)) {
                    low += 1;
                }
                t->data[idx] = low;
            }
            break;
        }
        case TYPED_INT8: {
            ((int8_t *)t->data)[idx] = (int8_t)val_to_i32(v);
            break;
        }
        case TYPED_INT16: {
            ((int16_t *)t->data)[idx] = (int16_t)val_to_i32(v);
            break;
        }
        case TYPED_UINT16: {
            ((uint16_t *)t->data)[idx] = (uint16_t)val_to_i32(v);
            break;
        }
        case TYPED_INT32: {
            ((int32_t *)t->data)[idx] = val_to_i32(v);
            break;
        }
        case TYPED_UINT32: {
            ((uint32_t *)t->data)[idx] = (uint32_t)val_to_i32(v);
            break;
        }
        case TYPED_FLOAT32: {
            ((float *)t->data)[idx] = (float)val_as_f64(v);
            break;
        }
        case TYPED_BIGINT64:
        case TYPED_BIGUINT64: {
            if (val_is_bigint(v)) {
                ((uint64_t *)t->data)[idx] = heap_big_bits(self, v);
            }
            break;
        }
        case TYPED_FLOAT16: {
            ((uint16_t *)t->data)[idx] = xjs_float_to_half(val_as_f64(v));
            break;
        }
        case TYPED_FLOAT64: {
            ((double *)t->data)[idx] = val_as_f64(v);
            break;
        }
        default: {
        }
    }
}

XJS_LOCAL uint32_t heap_new_short_str(IsolateHeap *self, const uint8_t *first, uint32_t left,
                                      const uint8_t *last, uint32_t right) {
    if (self->mem.oom) {
        return 0;
    }
    if (left >= 32 || right >= 32 - left) {
        self->mem.oom = true;
        return 0;
    }
    // A 256-byte page holds 32, 16 or 8 strings including their NULs.
    uint32_t size = left + right;
    uint32_t group = size < 8 ? 0 : (size < 16 ? 1 : 2);
    uint32_t width = 8u << group;
    StringPool *pool = &self->string_pools[checked_index(group, 3)];
    if (pool->partial == NULL) {
        void *p = mem_alloc(&self->mem, sizeof(ShortStrings));
        if (p == NULL) {
            return 0;
        }
        ShortStrings *fresh = (ShortStrings *)p;
        fresh->head = 32;
        fresh->live = 0;
        fresh->used = 0;
        fresh->next = NULL;
        pool->partial = fresh;
    }
    uint32_t id = heap_reserve_str(self);
    if (id == FREE_NONE) {
        return 0;
    }
    ShortStrings *page = pool->partial;
    uint8_t slot = page->head;
    if (slot == 32) {
        slot = page->used;
        page->used += 1;
    } else {
        page->head = page->data[checked_index(((uint32_t)slot * width), 256)];
    }
    page->live += 1;
    if (page->live == 32u >> group) {
        pool->partial = page->next;
    }
    uint8_t *buf = &page->data[checked_index(((uint32_t)slot * width), 256)];
    if (left > 0) {
        memcpy(buf, first, (size_t)left);
    }
    if (right > 0) {
        memcpy(&buf[left], last, (size_t)right);
    }
    uint32_t len = left + right;
    buf[len] = 0;
    if (left >= 3 && right >= 3 && buf[left - 3] == 0xEDu && buf[left] == 0xEDu) {
        len = utf8_pair_surrogates(buf, len);
    }
    LocalStr s = {0};
    s.data = buf;
    s.len = len;
    s.gc_alive = 1;
    s.small = (slot + 1) | (uint8_t)(group << 6);
    self->strs[id] = s;
    uint32_t str_shift =
        (self->gc_byte_threshold != 0 ||
         (self->mem.limit != 0 && self->mem.live_bytes >= self->mem.limit - (self->mem.limit >> 3)))
            ? 3u
            : 6u;
    self->alloc_since_gc += 1 + ((left + right + 1) >> str_shift);
    if (group == 0) {
        self->short_since_gc += 1;
    }
    // Avoid growing a full table for a burst of short-lived UI text.
    // Keep the normal interval when >= 37.5% of the table is retained live strings.
    // Only request a collection. The VM runs it at the next safe point.
    if (self->free_str == FREE_NONE && self->strs_cap >= 2048 && self->strs_len + 64 >= self->strs_cap &&
        self->short_since_gc >= (self->strs_cap >> 2) + (self->strs_cap >> 3)) {
        self->gc_threshold = self->alloc_since_gc;
    }
    heap_check_byte_threshold(self);
    return id;
}

static void heap_release_str(IsolateHeap *self, LocalStr *s) {
    if (xjs_runtime_only() != 0 || s->small == 0) {
        local_str_release(s, &self->mem);
        return;
    }
    // Pairing UTF-16 surrogates can shorten the string after allocation.
    // Recover the original slot width from the tag, never from len.
    uint32_t group = (uint32_t)s->small >> 6;
    uint8_t index = (s->small & 0x3Fu) - 1;
    uint32_t width = 8u << group;
    uint8_t *bytes = s->data;
    ShortStrings *page = (ShortStrings *)((size_t)bytes - (size_t)index * (size_t)width);
    if (page->live == 32u >> group) {
        StringPool *pool = &self->string_pools[checked_index(group, 3)];
        page->next = pool->partial;
        pool->partial = page;
    }
    bytes[0] = page->head;
    page->head = index;
    page->live -= 1;
    s->small = 0;
    s->data = NULL;
}

static void heap_free_empty_pages(IsolateHeap *self) {
    if (xjs_runtime_only() != 0) {
        return;
    }
    for (uint32_t i = 0; i < 3; i++) {
        self->string_pools[checked_index(i, 3)].partial =
            heap_trim_pages(self, self->string_pools[checked_index(i, 3)].partial);
    }
}

static ShortStrings *heap_trim_pages(IsolateHeap *self, ShortStrings *node) {
    ShortStrings *keep = NULL;
    while (node != NULL) {
        ShortStrings *p = node;
        node = p->next;
        if (p->live == 0) {
            mem_free_sized(&self->mem, p, sizeof(ShortStrings));
        } else {
            p->next = keep;
            keep = p;
        }
    }
    return keep;
}

XJS_LOCAL uint32_t heap_new_local_str(IsolateHeap *self, const uint8_t *data, uint32_t len) {
    if (self->mem.oom) {
        return 0;
    }
    if (xjs_runtime_only() == 0 && len < 32) {
        return heap_new_short_str(self, data, len, NULL, 0);
    }
    uint32_t cap = len + 1;
    void *bp = mem_alloc(&self->mem, (size_t)cap);
    if (bp == NULL) {
        return 0;
    }
    uint8_t *buf = (uint8_t *)bp;
    if (len > 0) {
        memcpy(buf, data, (size_t)len);
    }
    buf[len] = 0;
    return heap_adopt_local_str(self, buf, len, cap);
}

static uint32_t heap_reserve_str(IsolateHeap *self) {
    uint32_t id = 0;
    if (self->free_str != FREE_NONE) {
        id = self->free_str;
        self->free_str = self->strs[id].hash_or_next;
    } else {
        if (self->strs_len + 1 > self->strs_cap) {
            uint32_t ncap = heap_next_pool_cap(self, self->strs_cap, 32, sizeof(LocalStr));
            if (ncap == 0) {
                return FREE_NONE;
            }
            {
                void *np = mem_realloc_sized(&self->mem, self->strs, (size_t)self->strs_cap * sizeof(LocalStr),
                                             (size_t)ncap * sizeof(LocalStr));
                if (np) {
                    self->strs = (LocalStr *)np;
                    self->strs_cap = ncap;
                } else {
                    return FREE_NONE;
                }
            }
        }
        id = self->strs_len;
        self->strs_len += 1;
    }
    if (self->free_str == FREE_NONE && self->strs_len + 64 >= self->strs_cap && self->mem.limit != 0 &&
        self->alloc_since_gc >= 64 &&
        self->mem.live_bytes + ((size_t)(self->strs_cap >> 1) * sizeof(LocalStr)) + 65536u >= self->mem.limit) {
        self->gc_threshold = self->alloc_since_gc;
    }
    return id;
}

XJS_LOCAL JsVal heap_wide_prefix(IsolateHeap *self, WideText *w, uint32_t len, uint32_t appended) {
    w->refs += 1;
    uint32_t id = heap_reserve_str(self);
    if (id == FREE_NONE) {
        wide_text_release(w, &self->mem);
        return JS_UNDEFINED;
    }
    self->alloc_since_gc += 1 + (appended >> 2);
    LocalStr prefix = {0};
    prefix.data = (uint8_t *)w;
    prefix.len = len;
    prefix.wide = 1;
    prefix.gc_alive = 1;
    self->strs[id] = prefix;
    w->used = len;
    return val_local_str(id);
}

XJS_LOCAL uint32_t heap_adopt_local_str(IsolateHeap *self, uint8_t *buf, uint32_t len, uint32_t cap) {
    if (cap > len + 1u && cap - (len + 1u) >= 2048u) {
        void *shrunk = mem_try_shrink(&self->mem, buf, cap, len + 1u, 1);
        if (shrunk != NULL) {
            buf = (uint8_t *)shrunk;
            cap = len + 1u;
        }
    }
    // Charge external string bytes in value slots (8 B when above half of an explicit
    // byte budget or with a byte GC threshold, or sizeof(JsObject) = 64 B otherwise).
    uint32_t cap_shift =
        (self->gc_byte_threshold != 0 || (self->mem.limit != 0 && self->mem.live_bytes >= (self->mem.limit >> 1)))
            ? 3u
            : 6u;
    self->alloc_since_gc += 1 + (cap >> cap_shift);
    uint32_t id = heap_reserve_str(self);
    if (id == FREE_NONE) {
        mem_free_sized(&self->mem, buf, (size_t)cap);
        return 0;
    }
    LocalStr strEntry = {0};
    strEntry.data = buf;
    strEntry.len = len;
    strEntry.cap = cap;
    strEntry.hash_or_next = 0;
    strEntry.gc_alive = 1;
    self->strs[id] = strEntry;
    heap_check_byte_threshold(self);
    return id;
}

XJS_LOCAL uint32_t heap_new_upval(IsolateHeap *self, uint32_t stack_slot) {
    if (self->mem.oom) {
        return 0;
    }
    self->alloc_since_gc += 1;
    uint32_t id = 0;
    if (self->free_upval != FREE_NONE) {
        id = self->free_upval;
        self->free_upval = self->upvals[id].next_id;
    } else {
        if (self->upvals_len + 1 > self->upvals_cap) {
            uint32_t ncap = self->upvals_cap == 0 ? 32 : self->upvals_cap * 2;
            {
                void *np =
                    mem_realloc_sized(&self->mem, self->upvals, (size_t)self->upvals_cap * sizeof(JsUpval),
                                      (size_t)ncap * sizeof(JsUpval));
                if (np) {
                    self->upvals = (JsUpval *)np;
                    self->upvals_cap = ncap;
                } else {
                    return 0;
                }
            }
        }
        id = self->upvals_len;
        self->upvals_len += 1;
    }
    JsUpval upval = {.next_id = FREE_NONE};
    upval.is_open = true;
    upval.gc_alive = 1;
    upval.stack_slot = stack_slot;
    upval.next_id = FREE_NONE;
    upval.closed_val = JS_UNDEFINED;
    self->upvals[id] = upval;
    return id;
}

XJS_LOCAL uint32_t heap_new_closure(IsolateHeap *self, uint32_t proto_idx, uint16_t upval_count) {
    if (self->mem.oom) {
        return 0;
    }
    self->alloc_since_gc += 1;
    uint32_t id = 0;
    if (self->free_clo != FREE_NONE) {
        id = self->free_clo;
        self->free_clo = self->closures[id].next_free;
    } else {
        if (self->closures_len + 1 > self->closures_cap) {
            uint32_t ncap = self->closures_cap == 0 ? 32 : self->closures_cap * 2;
            {
                void *np = mem_realloc_sized(&self->mem, self->closures,
                                             (size_t)self->closures_cap * sizeof(JsClosure),
                                             (size_t)ncap * sizeof(JsClosure));
                if (np) {
                    self->closures = (JsClosure *)np;
                    self->closures_cap = ncap;
                } else {
                    return 0;
                }
            }
        }
        id = self->closures_len;
        self->closures_len += 1;
    }
    uint32_t *uarr = NULL;
    if (upval_count > (uint16_t)CLO_INLINE_UPVALS) {
        void *up = mem_alloc(&self->mem, (size_t)upval_count * sizeof(uint32_t));
        if (up) {
            uarr = (uint32_t *)up;
        } else {
            upval_count = 0;
        }
    }
    JsClosure closure = {.next_free = 0xFFFFFFFFu, .prop_obj = NO_PROTO};
    closure.proto_idx = proto_idx;
    closure.upval_count = upval_count;
    closure.gc_alive = 1;
    closure.next_free = FREE_NONE;
    closure.upval_ids = uarr;
    self->closures[id] = closure;
    heap_check_byte_threshold(self);
    return id;
}

XJS_LOCAL uint32_t heap_new_promise(IsolateHeap *self) {
    if (self->mem.oom) {
        return 0;
    }
    self->alloc_since_gc += 1;
    uint32_t id = 0;
    if (self->free_promise != FREE_NONE) {
        id = self->free_promise;
        self->free_promise = self->promises[id].props_or_next;
    } else {
        if (self->promises_len + 1 > self->promises_cap) {
            uint32_t ncap = self->promises_cap == 0 ? 32 : self->promises_cap * 2;
            {
                void *np = mem_realloc_sized(&self->mem, self->promises,
                                             (size_t)self->promises_cap * sizeof(JsPromise),
                                             (size_t)ncap * sizeof(JsPromise));
                if (np) {
                    self->promises = (JsPromise *)np;
                    self->promises_cap = ncap;
                } else {
                    return 0;
                }
            }
        }
        id = self->promises_len;
        self->promises_len += 1;
    }
    JsPromise promise = {
        .reactions_head = 0xFFFFFFFFu, .reactions_tail = 0xFFFFFFFFu, .props_or_next = 0xFFFFFFFFu};
    promise.state = PROMISE_PENDING;
    promise.gc_alive = 1;
    promise.reactions_head = FREE_NONE;
    promise.reactions_tail = FREE_NONE;
    promise.props_or_next = NO_PROTO;
    promise.result = JS_UNDEFINED;
    self->promises[id] = promise;
    return id;
}

XJS_LOCAL uint32_t heap_new_reaction(IsolateHeap *self, uint8_t kind, uint32_t target_promise, uint32_t aux_id,
                                     uint32_t slot_idx, JsVal on_ful, JsVal on_rej) {
    if (self->mem.oom) {
        return FREE_NONE;
    }
    uint32_t id = 0;
    if (self->free_reaction != FREE_NONE) {
        id = self->free_reaction;
        self->free_reaction = self->reactions[id].next_free;
    } else {
        if (self->reactions_len + 1 > self->reactions_cap) {
            uint32_t ncap = self->reactions_cap == 0 ? 32 : self->reactions_cap * 2;
            {
                void *np = mem_realloc_sized(&self->mem, self->reactions,
                                             (size_t)self->reactions_cap * sizeof(PromiseReaction),
                                             (size_t)ncap * sizeof(PromiseReaction));
                if (np) {
                    self->reactions = (PromiseReaction *)np;
                    self->reactions_cap = ncap;
                } else {
                    return FREE_NONE;
                }
            }
        }
        id = self->reactions_len;
        self->reactions_len += 1;
    }
    PromiseReaction reaction = {
        .target_promise = 0xFFFFFFFFu, .next_reaction = 0xFFFFFFFFu, .next_free = 0xFFFFFFFFu};
    reaction.kind = kind;
    reaction.gc_alive = 1;
    reaction.target_promise = target_promise;
    reaction.aux_id = aux_id;
    reaction.slot_idx = slot_idx;
    reaction.next_reaction = FREE_NONE;
    reaction.next_free = FREE_NONE;
    reaction.on_fulfilled = on_ful;
    reaction.on_rejected = on_rej;
    self->reactions[id] = reaction;
    return id;
}

XJS_LOCAL uint32_t heap_new_all_state(IsolateHeap *self, uint32_t arr_id, uint32_t out_promise,
                                      uint32_t remaining) {
    if (self->mem.oom) {
        return FREE_NONE;
    }
    uint32_t id = 0;
    if (self->free_all_state != FREE_NONE) {
        id = self->free_all_state;
        self->free_all_state = self->all_states[id].next_free;
    } else {
        if (self->all_states_len + 1 > self->all_states_cap) {
            uint32_t ncap = self->all_states_cap == 0 ? 16 : self->all_states_cap * 2;
            {
                void *np = mem_realloc_sized(&self->mem, self->all_states,
                                             (size_t)self->all_states_cap * sizeof(JsPromiseAllState),
                                             (size_t)ncap * sizeof(JsPromiseAllState));
                if (np) {
                    self->all_states = (JsPromiseAllState *)np;
                    self->all_states_cap = ncap;
                } else {
                    return FREE_NONE;
                }
            }
        }
        id = self->all_states_len;
        self->all_states_len += 1;
    }
    JsPromiseAllState allState = {.next_free = 0xFFFFFFFFu};
    allState.arr_id = arr_id;
    allState.out_promise = out_promise;
    allState.remaining = remaining;
    allState.gc_alive = 1;
    allState.next_free = FREE_NONE;
    self->all_states[id] = allState;
    return id;
}

XJS_LOCAL uint32_t heap_new_async_frame(IsolateHeap *self, uint32_t proto_idx, uint32_t closure_id,
                                        JsVal this_val, uint32_t result_promise) {
    if (self->mem.oom) {
        return FREE_NONE;
    }
    self->alloc_since_gc += 1;
    uint32_t id = 0;
    if (self->free_async_frame != FREE_NONE) {
        id = self->free_async_frame;
        self->free_async_frame = self->async_frames[id].next_free;
    } else {
        if (self->async_frames_len + 1 > self->async_frames_cap) {
            uint32_t ncap = self->async_frames_cap == 0 ? 16 : self->async_frames_cap * 2;
            {
                void *np = mem_realloc_sized(&self->mem, self->async_frames,
                                             (size_t)self->async_frames_cap * sizeof(JsAsyncFrame),
                                             (size_t)ncap * sizeof(JsAsyncFrame));
                if (np) {
                    self->async_frames = (JsAsyncFrame *)np;
                    self->async_frames_cap = ncap;
                } else {
                    return FREE_NONE;
                }
            }
        }
        id = self->async_frames_len;
        self->async_frames_len += 1;
    }
    JsAsyncFrame frame = {.closure_id = 0xFFFFFFFFu,
                          .state = FRAME_RUNNING,
                          .requests = JS_UNDEFINED,
                          .next_free = 0xFFFFFFFFu,
                          .suspended_upvals = 0xFFFFFFFFu};
    frame.proto_idx = proto_idx;
    frame.closure_id = closure_id;
    frame.result_promise = result_promise;
    frame.this_val = this_val;
    frame.gc_alive = 1;
    frame.next_free = FREE_NONE;
    self->async_frames[id] = frame;
    return id;
}

XJS_LOCAL void heap_free_async_frame_buffers(IsolateHeap *self, JsAsyncFrame *af) {
    {
        uint64_t *sr = af->saved_regs;
        if (sr) {
            mem_free_sized(&self->mem, sr, (size_t)af->saved_reg_cap * sizeof(uint64_t));
            af->saved_regs = NULL;
        }
    }
    {
        AsyncTrySave *st = af->saved_trys;
        if (st) {
            mem_free_sized(&self->mem, st, (size_t)af->saved_try_count * sizeof(AsyncTrySave));
            af->saved_trys = NULL;
        }
    }
    af->saved_reg_count = 0;
    af->saved_reg_cap = 0;
    af->saved_try_count = 0;
}

XJS_LOCAL void heap_enqueue_job(IsolateHeap *self, uint8_t kind, uint8_t is_rejected, uint32_t target_id,
                                JsVal val) {
    if (self->mem.oom) {
        return;
    }
    if (self->jobs_head == self->jobs_tail) {
        self->jobs_head = 0;
        self->jobs_tail = 0;
    }
    if (self->jobs_tail >= self->jobs_cap) {
        uint32_t active = self->jobs_tail - self->jobs_head;
        if (self->jobs_head > 0 && active * 2 <= self->jobs_cap) {
            memmove(self->jobs, &self->jobs[self->jobs_head], (size_t)active * sizeof(Microtask));
            self->jobs_head = 0;
            self->jobs_tail = active;
        } else {
            uint32_t ncap = self->jobs_cap == 0 ? 64 : self->jobs_cap * 2;
            {
                void *np = mem_realloc_sized(&self->mem, self->jobs, (size_t)self->jobs_cap * sizeof(Microtask),
                                             (size_t)ncap * sizeof(Microtask));
                if (np) {
                    self->jobs = (Microtask *)np;
                    self->jobs_cap = ncap;
                } else {
                    return;
                }
            }
        }
    }
    Microtask task = {0};
    task.kind = kind;
    task.is_rejected = is_rejected;
    task.target_id = target_id;
    task.val = val;
    self->jobs[self->jobs_tail] = task;
    self->jobs_tail += 1;
}

XJS_LOCAL bool heap_has_pending_jobs(const IsolateHeap *self) {
    return self->jobs_head < self->jobs_tail;
}

XJS_LOCAL bool heap_dequeue_job(IsolateHeap *self, Microtask *out) {
    if (self->jobs_head >= self->jobs_tail) {
        return false;
    }
    *out = *(&self->jobs[self->jobs_head]);
    self->jobs_head += 1;
    if (self->jobs_head == self->jobs_tail) {
        self->jobs_head = 0;
        self->jobs_tail = 0;
    }
    return true;
}

static void heap_free_map_buffers(IsolateHeap *self, JsMap *mp) {
    {
        MapEntry *ent = mp->entries;
        if (ent) {
            mem_free_sized(&self->mem, ent, (size_t)mp->entries_cap * sizeof(MapEntry));
            mp->entries = NULL;
        }
    }
    {
        int32_t *bk = mp->buckets;
        if (bk) {
            mem_free_sized(&self->mem, bk, (size_t)mp->buckets_cap * sizeof(int32_t));
            mp->buckets = NULL;
        }
    }
    mp->entries_len = 0;
    mp->entries_cap = 0;
    mp->next_sequence = 0;
    mp->buckets_cap = 0;
    mp->size = 0;
}

XJS_LOCAL uint32_t heap_new_map_obj(IsolateHeap *self, bool is_set) {
    if (self->mem.oom) {
        return 0;
    }
    uint32_t mid = 0;
    if (self->free_map != FREE_NONE) {
        mid = self->free_map;
        self->free_map = self->maps[mid].next_free;
    } else {
        if (self->maps_len + 1 > self->maps_cap) {
            uint32_t ncap = self->maps_cap == 0 ? 16 : self->maps_cap * 2;
            {
                void *np = mem_realloc_sized(&self->mem, self->maps, (size_t)self->maps_cap * sizeof(JsMap),
                                             (size_t)ncap * sizeof(JsMap));
                if (np) {
                    self->maps = (JsMap *)np;
                    self->maps_cap = ncap;
                } else {
                    return 0;
                }
            }
        }
        mid = self->maps_len;
        self->maps_len += 1;
    }
    JsMap map = {.next_free = 0xFFFFFFFFu};
    map.is_set = is_set ? 1 : 0;
    map.gc_alive = 1;
    map.next_free = FREE_NONE;
    self->maps[mid] = map;
    uint32_t oid = heap_new_object(self);
    if (self->mem.oom) {
        return 0;
    }
    JsObject *o = &self->objs[oid];
    o->special_kind = is_set ? OBJ_KIND_SET : OBJ_KIND_MAP;
    o->native_ptr = (void *)(size_t)mid;
    return oid;
}

static uint32_t heap_map_hash_key(IsolateHeap *self, const SharedModule *m, JsVal k) {
    if (val_is_heap_bigint(k)) {
        LocalStr *s = &self->strs[val_as_u32(k) & BIG_MAG_MASK];
        if (s->hash_or_next == 0) {
            s->hash_or_next = fnv1a_32((const uint8_t *)s->data, s->len);
        }
        return s->hash_or_next ^ (val_as_u32(k) & BIG_SIGN_BIT);
    }
    if (val_is_str(k)) {
        uint32_t raw = val_as_u32(k);
        if ((raw & STR_SHARED_BIT) != 0) {
            return m->atoms[raw & ~STR_SHARED_BIT].hash;
        }
        LocalStr *s = &self->strs[raw];
        if (s->hash_or_next == 0) {
            if (s->wide != 0 && !local_str_flatten(s, &self->mem)) {
                return 0;
            }
            s->hash_or_next = fnv1a_32((const uint8_t *)s->data, s->len);
        }
        return s->hash_or_next;
    }
    if (val_is_i32(k)) {
        uint32_t x = val_as_u32(k);
        x = (x ^ x >> 16) * 0x45d9f3bu;
        return x ^ x >> 16;
    }
    if (val_is_f64(k)) {
        double d = val_raw_f64(k);
        if (d == 0.0) {
            return 0u;
        }
        if (d != d) {
            return 0x7FF80000u;
        }
        if (d >= -2147483648.0 && d <= 2147483647.0) {
            int32_t iv = (int32_t)d;
            if ((double)iv == d) {
                uint32_t x = (uint32_t)iv;
                x = (x ^ x >> 16) * 0x45d9f3bu;
                return x ^ x >> 16;
            }
        }
        uint64_t bits = k;
        uint32_t lo = (uint32_t)(bits & 0xFFFFFFFFull);
        uint32_t hi = (uint32_t)(bits >> 32);
        return (lo ^ hi) * 2654435761u;
    }
    uint32_t lo = (uint32_t)(k & 0xFFFFFFFFull);
    uint32_t hi = (uint32_t)(k >> 32);
    return (lo ^ hi * 31u) * 2654435761u;
}

static bool heap_map_keys_equal(const IsolateHeap *self, const SharedModule *m, JsVal a, JsVal b) {
    if (a == b) {
        return true;
    }
    if (val_is_heap_bigint(a)) {
        return heap_big_equal((IsolateHeap *)self, a, b);
    }
    if (val_is_str(a) && val_is_str(b)) {
        uint32_t ra = val_as_u32(a);
        uint32_t rb = val_as_u32(b);
        if ((ra & STR_SHARED_BIT) != 0 && (rb & STR_SHARED_BIT) != 0) {
            return false;
        }
        const uint8_t *ap = NULL;
        uint32_t alen = 0;
        const uint8_t *bp = NULL;
        uint32_t blen = 0;
        if ((ra & STR_SHARED_BIT) != 0) {
            ap = module_atom_ptr((SharedModule *)m, ra & ~STR_SHARED_BIT);
            alen = module_atom_len((SharedModule *)m, ra & ~STR_SHARED_BIT);
        } else if (self->strs[ra].wide != 0) {
            return false; // key hashing flattens wide strings
        } else {
            ap = (const uint8_t *)self->strs[ra].data;
            alen = self->strs[ra].len;
        }
        if ((rb & STR_SHARED_BIT) != 0) {
            bp = module_atom_ptr((SharedModule *)m, rb & ~STR_SHARED_BIT);
            blen = module_atom_len((SharedModule *)m, rb & ~STR_SHARED_BIT);
        } else if (self->strs[rb].wide != 0) {
            return false;
        } else {
            bp = (const uint8_t *)self->strs[rb].data;
            blen = self->strs[rb].len;
        }
        if (alen != blen) {
            return false;
        }
        return alen == 0 || memcmp(ap, bp, (size_t)alen) == 0;
    }
    if (val_is_num(a) && val_is_num(b)) {
        double da = val_as_f64(a);
        double db = val_as_f64(b);
        if (da != da && db != db) {
            return true;
        }
        return da == db;
    }
    return false;
}

static void heap_map_rehash(IsolateHeap *self, JsMap *mp, uint32_t new_bcap) {
    void *bp = mem_alloc(&self->mem, (size_t)new_bcap * sizeof(int32_t));
    if (bp == NULL) {
        return;
    }
    int32_t *nb = (int32_t *)bp;
    for (uint32_t i = 0; i < new_bcap; i++) {
        nb[i] = -1;
    }
    {
        int32_t *old_b = mp->buckets;
        if (old_b) {
            mem_free_sized(&self->mem, old_b, (size_t)mp->buckets_cap * sizeof(int32_t));
        }
    }
    mp->buckets = nb;
    mp->buckets_cap = new_bcap;
    uint32_t mask = new_bcap - 1;
    uint32_t w = 0;
    for (uint32_t r = 0; r < mp->entries_len; r++) {
        if (mp->entries[r].key != JS_HOLE_V) {
            if (w != r) {
                mp->entries[w] = mp->entries[r];
            }
            uint32_t idx = mp->entries[w].hash & mask;
            while (nb[idx] != -1) {
                idx = (idx + 1) & mask;
            }
            nb[idx] = (int32_t)w;
            w += 1;
        }
    }
    mp->entries_len = w;
}

static int32_t heap_map_find_entry(IsolateHeap *self, const SharedModule *m, JsMap *mp, JsVal key, uint32_t h) {
    if (mp->buckets_cap == 0 || mp->size == 0) {
        return -1;
    }
    uint32_t mask = mp->buckets_cap - 1;
    uint32_t idx = h & mask;
    int32_t *bk = mp->buckets;
    while (true) {
        int32_t ei = bk[idx];
        if (ei == -1) {
            return -1;
        }
        if (ei >= 0) {
            MapEntry *e = &mp->entries[(uint32_t)ei];
            if (e->key != JS_HOLE_V && e->hash == h && heap_map_keys_equal(self, m, e->key, key)) {
                return ei;
            }
        }
        idx = (idx + 1) & mask;
    }
    return -1;
}

XJS_LOCAL void heap_map_set(IsolateHeap *self, const SharedModule *m, uint32_t mid, JsVal key, JsVal val) {
    if (self->mem.oom || mid >= self->maps_len) {
        return;
    }
    JsMap *mp = &self->maps[mid];
    uint32_t h = heap_map_hash_key(self, m, key);
    int32_t existing = heap_map_find_entry(self, m, mp, key, h);
    if (existing >= 0) {
        mp->entries[(uint32_t)existing].val = val;
        return;
    }
    if (mp->buckets_cap == 0 || (mp->entries_len + 1) * 2 >= mp->buckets_cap) {
        uint32_t ncap = mp->buckets_cap == 0
                            ? 16
                            : (mp->size * 4 > mp->buckets_cap ? mp->buckets_cap * 2 : mp->buckets_cap);
        if (ncap < 16) {
            ncap = 16;
        }
        heap_map_rehash(self, mp, ncap);
        if (self->mem.oom) {
            return;
        }
    }
    if (mp->entries_len + 1 > mp->entries_cap) {
        uint32_t ecap = mp->entries_cap == 0 ? 8 : mp->entries_cap * 2;
        {
            void *np = mem_realloc_sized(&self->mem, mp->entries, (size_t)mp->entries_cap * sizeof(MapEntry),
                                         (size_t)ecap * sizeof(MapEntry));
            if (np) {
                mp->entries = (MapEntry *)np;
                mp->entries_cap = ecap;
            } else {
                return;
            }
        }
    }
    uint32_t ei = mp->entries_len;
    MapEntry entry = {0};
    entry.key = (val_is_num(key) && val_as_f64(key) == 0.0) ? val_i32(0) : key;
    entry.val = val;
    entry.sequence = mp->next_sequence;
    mp->next_sequence += 1;
    entry.hash = h;
    mp->entries[ei] = entry;
    mp->entries_len += 1;
    mp->size += 1;
    uint32_t mask = mp->buckets_cap - 1;
    uint32_t idx = h & mask;
    int32_t *bk = mp->buckets;
    while (bk[idx] >= 0) {
        idx = (idx + 1) & mask;
    }
    bk[idx] = (int32_t)ei;
}

XJS_LOCAL JsVal heap_map_get(IsolateHeap *self, const SharedModule *m, uint32_t mid, JsVal key) {
    if (mid >= self->maps_len) {
        return JS_UNDEFINED;
    }
    JsMap *mp = &self->maps[mid];
    uint32_t h = heap_map_hash_key(self, m, key);
    int32_t ei = heap_map_find_entry(self, m, mp, key, h);
    return ei >= 0 ? mp->entries[(uint32_t)ei].val : JS_UNDEFINED;
}

XJS_LOCAL bool heap_map_has(IsolateHeap *self, const SharedModule *m, uint32_t mid, JsVal key) {
    if (mid >= self->maps_len) {
        return false;
    }
    JsMap *mp = &self->maps[mid];
    uint32_t h = heap_map_hash_key(self, m, key);
    return heap_map_find_entry(self, m, mp, key, h) >= 0;
}

XJS_LOCAL bool heap_map_delete(IsolateHeap *self, const SharedModule *m, uint32_t mid, JsVal key) {
    if (mid >= self->maps_len) {
        return false;
    }
    JsMap *mp = &self->maps[mid];
    if (mp->buckets_cap == 0 || mp->size == 0) {
        return false;
    }
    uint32_t h = heap_map_hash_key(self, m, key);
    uint32_t mask = mp->buckets_cap - 1;
    uint32_t idx = h & mask;
    int32_t *bk = mp->buckets;
    while (true) {
        int32_t ei = bk[idx];
        if (ei == -1) {
            return false;
        }
        if (ei >= 0) {
            MapEntry *e = &mp->entries[(uint32_t)ei];
            if (e->key != JS_HOLE_V && e->hash == h && heap_map_keys_equal(self, m, e->key, key)) {
                e->key = JS_HOLE_V;
                e->val = JS_UNDEFINED;
                bk[idx] = -2;
                mp->size -= 1;
                return true;
            }
        }
        idx = (idx + 1) & mask;
    }
    return false;
}

XJS_LOCAL void heap_map_clear(IsolateHeap *self, uint32_t mid) {
    if (mid >= self->maps_len) {
        return;
    }
    JsMap *mp = &self->maps[mid];
    mp->entries_len = 0;
    mp->size = 0;
    {
        int32_t *bk = mp->buckets;
        if (bk) {
            for (uint32_t i = 0; i < mp->buckets_cap; i++) {
                bk[i] = -1;
            }
        }
    }
}

XJS_LOCAL void heap_own_keys(IsolateHeap *self, const SharedModule *m, uint32_t oid, bool non_enum,
                             uint8_t symbols, OwnKeys *out) {
    if (self->mem.oom || oid >= self->objs_len) {
        return;
    }
    uint32_t sh = self->objs[oid].shape_id;
    uint32_t cap = (uint32_t)self->shapes[sh].prop_count;
    out->ids = &out->small[0];
    if (cap > 16) {
        size_t size = (size_t)cap * sizeof(uint32_t);
        {
            void *buf = mem_alloc(&self->mem, size);
            if (buf) {
                out->ids = (uint32_t *)buf;
                out->allocated = size;
            } else {
                return;
            }
        }
    }
    // Reverse the shape chain into insertion order, then compact in
    // place. The common case of named keys needs no sorting.
    uint32_t pos = cap;
    if (self->objs[oid].aux != NULL && self->objs[oid].aux->reordered != 0) {
        memset(out->ids, 0, (size_t)cap * sizeof(uint32_t));
        for (uint32_t id = sh; id != 0; id = self->shapes[id].parent_id) {
            JsPropDesc *d = heap_obj_find_desc(self, oid, self->shapes[id].atom_id);
            if (d) {
                if (d->position != 0) {
                    out->ids[d->position - 1] = id;
                }
            }
        }
        while (sh != 0) {
            uint32_t id = sh;
            sh = self->shapes[sh].parent_id;
            {
                JsPropDesc *d = heap_obj_find_desc(self, oid, self->shapes[id].atom_id);
                if (d) {
                    if (d->position != 0) {
                        continue;
                    }
                }
            }
            while (pos > 0 && out->ids[pos - 1] != 0) {
                pos -= 1;
            }
            if (pos == 0) {
                break;
            }
            pos -= 1;
            out->ids[pos] = id;
        }
    } else {
        while (sh != 0) {
            pos -= 1;
            out->ids[pos] = sh;
            sh = self->shapes[sh].parent_id;
        }
    }
    uint32_t indexes = 0;
    uint32_t strings = 0;
    for (uint32_t i = 0; i < cap; i++) {
        uint32_t sid = out->ids[i];
        uint32_t atom = self->shapes[sid].atom_id;
        if ((atom & ((ATOM_LOCAL_BIT | ATOM_SYM_BIT) | ATOM_PRIVATE_BIT)) == ATOM_PRIVATE_BIT) {
            continue;
        }
        bool sym = (atom & ATOM_SYM_BIT) != 0;
        if ((sym && symbols == 0) || (!sym && symbols == 2)) {
            continue;
        }
        if (!non_enum && self->objs[oid].hidden_slots != 0) {
            uint16_t slot = self->shapes[sid].prop_count - 1;
            if ((self->objs[oid].hidden_slots & hidden_slot_bit((int32_t)slot)) != 0) {
                continue;
            }
        }
        if (self->objs[oid].aux != NULL) {
            JsPropDesc *d = heap_obj_find_desc(self, oid, atom);
            if (d) {
                if ((d->flags & (PROP_DELETED | PROP_PRIVATE)) != 0 ||
                    (!non_enum && (d->flags & PROP_ENUMERABLE) == 0)) {
                    continue;
                }
            }
        }
        uint32_t at = out->count;
        if (!sym) {
            const uint8_t *p = NULL;
            uint32_t len = 0;
            heap_resolve_atom(self, m, atom, &p, &len);
            if (p == NULL) {
                continue;
            }
            at = strings;
            // A namespace is inserted in UTF-16 order, including index names.
            uint32_t idx =
                self->objs[oid].special_kind == OBJ_KIND_NAMESPACE ? 0xFFFFFFFFu : array_index(p, len);
            if (idx != 0xFFFFFFFFu) {
                uint32_t lo = 0;
                uint32_t hi = indexes;
                while (lo < hi) {
                    uint32_t mid = (lo + hi) / 2;
                    uint32_t other = self->shapes[out->ids[mid]].atom_id;
                    heap_resolve_atom(self, m, other, &p, &len);
                    if (array_index(p, len) < idx) {
                        lo = mid + 1;
                    } else {
                        hi = mid;
                    }
                }
                at = lo;
                indexes += 1;
            }
            strings += 1;
        }
        if (at < out->count) {
            memmove(&out->ids[at + 1], &out->ids[at], (size_t)(out->count - at) * sizeof(uint32_t));
        }
        out->ids[at] = sid;
        out->count += 1;
    }
}

XJS_LOCAL void heap_obj_spread_from(IsolateHeap *self, const SharedModule *m, uint32_t dst_oid,
                                    uint32_t src_oid) {
    if (self->mem.oom || dst_oid >= self->objs_len || src_oid >= self->objs_len) {
        return;
    }
    OwnKeys keys = {0};
    heap_own_keys(self, m, src_oid, false, 1, &keys);
    for (uint32_t k = 0; k < keys.count; k++) {
        Shape *s = &self->shapes[keys.ids[k]];
        JsVal v = heap_obj_read_slot(&self->objs[src_oid], s->prop_count - 1);
        heap_obj_set_prop_direct(self, dst_oid, s->atom_id, v);
        if (self->mem.oom) {
            own_keys_release(&keys, &self->mem);
            return;
        }
    }
    own_keys_release(&keys, &self->mem);
}

XJS_IRAM_ATTR XJS_LOCAL int32_t heap_shape_lookup(const IsolateHeap *self, uint32_t shape_id, uint32_t atom_id) {
    if (shape_id == 0 || (self->shapes[shape_id].keys & 1u << (atom_id & 31u)) == 0) {
        return -1;
    }
    uint32_t cur = shape_id;
    while (cur != 0) {
        Shape *s = &self->shapes[cur];
        // Consecutively interned keys (e.g. a large array-like object)
        // occupy consecutive slots. Skip the whole run on a miss.
        uint32_t back = (uint32_t)(s->run_flags & SHAPE_RUN_MASK);
        uint32_t distance = s->atom_id - atom_id;
        if (distance <= back) {
            return (int32_t)((uint32_t)s->prop_count - 1 - distance);
        }
        cur = self->shapes[cur - back].parent_id;
    }
    return -1;
}

static void heap_edge_ht_rehash(IsolateHeap *self, uint32_t ncap) {
    {
        void *np = mem_alloc(&self->mem, (size_t)ncap * sizeof(uint32_t));
        if (np) {
            uint32_t *nht = (uint32_t *)np;
            for (uint32_t i = 0; i < ncap; i++) {
                nht[i] = 0xFFFFFFFFu;
            }
            uint32_t mask = ncap - 1;
            // A transition is fully described by its destination shape.
            // Shape zero is the empty root and has no incoming edge.
            for (uint32_t i = 1; i < self->shapes_len; i++) {
                uint32_t h = self->shapes[i].parent_id * 2654435761u ^ self->shapes[i].atom_id * 2246822519u;
                uint32_t slot = h & mask;
                while (nht[slot] != 0xFFFFFFFFu) {
                    slot = (slot + 1) & mask;
                }
                nht[slot] = i;
            }
            {
                uint32_t *old = self->edge_ht;
                if (old) {
                    mem_free_sized(&self->mem, old, (size_t)self->edge_ht_cap * sizeof(uint32_t));
                }
            }
            self->edge_ht = nht;
            self->edge_ht_cap = ncap;
        }
    }
}

XJS_LOCAL ShapeSlot heap_shape_transition(IsolateHeap *self, uint32_t from_shape, uint32_t atom_id) {
    uint32_t id = heap_lookup_edge(self, from_shape, atom_id);
    if (id != 0) {
        return (ShapeSlot){id, ((uint16_t)(self->shapes[id].prop_count - 1))};
    }
    return heap_create_edge(self, from_shape, atom_id);
}

XJS_IRAM_ATTR XJS_LOCAL uint32_t heap_lookup_edge(const IsolateHeap *self, uint32_t from_shape, uint32_t atom_id) {
    uint32_t h = from_shape * 2654435761u ^ atom_id * 2246822519u;
    if (self->edge_ht != NULL && self->edge_ht_cap > 0) {
        uint32_t mask = self->edge_ht_cap - 1;
        uint32_t slot = h & mask;
        while (self->edge_ht[slot] != 0xFFFFFFFFu) {
            uint32_t id = self->edge_ht[slot];
            Shape *s = &self->shapes[id];
            if (s->parent_id == from_shape && s->atom_id == atom_id) {
                return id;
            }
            slot = (slot + 1) & mask;
        }
    }
    return 0;
}

static ShapeSlot heap_create_edge(IsolateHeap *self, uint32_t from_shape, uint32_t atom_id) {
    uint32_t h = from_shape * 2654435761u ^ atom_id * 2246822519u;
    if (self->shapes_len + 1 > self->shapes_cap) {
        uint32_t ncap = self->shapes_cap * 2;
        {
            void *np = mem_realloc_sized(&self->mem, self->shapes, (size_t)self->shapes_cap * sizeof(Shape),
                                         (size_t)ncap * sizeof(Shape));
            if (np) {
                self->shapes = (Shape *)np;
                self->shapes_cap = ncap;
            } else {
                return (ShapeSlot){from_shape, ((uint16_t)0)};
            }
        }
    }
    uint16_t new_slot = self->shapes[from_shape].prop_count;
    if (new_slot == 65535) {
        self->mem.oom = true;
        return (ShapeSlot){from_shape, ((uint16_t)0)};
    }
    uint32_t new_shape_id = self->shapes_len;
    Shape shape = {0};
    shape.parent_id = from_shape;
    shape.atom_id = atom_id;
    shape.keys = self->shapes[from_shape].keys | 1u << (atom_id & 31u);
    uint16_t suffix = self->shapes[from_shape].run_flags;
    shape.run_flags = suffix & SHAPE_SYMBOL;
    if (from_shape != 0 && from_shape + 1 == new_shape_id && (suffix & SHAPE_RUN_MASK) != SHAPE_RUN_MASK &&
        atom_id != 0 && self->shapes[from_shape].atom_id + 1 == atom_id) {
        shape.run_flags = suffix + 1;
    }
    if ((atom_id & ATOM_SYM_BIT) != 0 && (atom_id & ~ATOM_SYM_BIT) > SYM_ASYNC_DISPOSE) {
        shape.run_flags |= SHAPE_SYMBOL;
    }
    shape.prop_count = new_slot + 1;
    self->shapes[new_shape_id] = shape;
    self->shapes_len += 1;
    if (self->shapes_len * 2 > self->edge_ht_cap) {
        uint32_t ncap = self->edge_ht_cap == 0 ? 64 : self->edge_ht_cap * 2;
        while (ncap < self->shapes_len * 2) {
            ncap *= 2;
        }
        heap_edge_ht_rehash(self, ncap);
    } else if (self->edge_ht != NULL) {
        uint32_t mask = self->edge_ht_cap - 1;
        uint32_t slot = h & mask;
        while (self->edge_ht[slot] != 0xFFFFFFFFu) {
            slot = (slot + 1) & mask;
        }
        self->edge_ht[slot] = new_shape_id;
    }
    return (ShapeSlot){new_shape_id, new_slot};
}

XJS_IRAM_ATTR XJS_LOCAL JsVal heap_obj_read_slot(const JsObject *o, uint16_t slot) {
    if (slot < OBJ_INLINE_SLOTS) return o->inline_slots[slot];
    uint32_t i = slot - OBJ_INLINE_SLOTS;
    return (i < o->overflow_cap && o->overflow) ? o->overflow[i] : JS_UNDEFINED;
}

static void heap_recycle_val_buf(IsolateHeap *self, uint64_t *buf, uint32_t cap) {
    if (buf == NULL) {
        return;
    }
    bool under_limit = self->mem.limit == 0 || self->mem.live_bytes < self->mem.limit - (self->mem.limit >> 2);
    if (under_limit) {
        if (cap == 8u && self->arr_buf8_count < 512u) {
            self->arr_buf8_pool[self->arr_buf8_count++] = buf;
            return;
        }
        if (cap == 16u && self->arr_buf16_count < 256u) {
            self->arr_buf16_pool[self->arr_buf16_count++] = buf;
            return;
        }
        if (cap == 32u && self->arr_buf32_count < 256u) {
            self->arr_buf32_pool[self->arr_buf32_count++] = buf;
            return;
        }
    }
    mem_free_sized(&self->mem, buf, (size_t)cap * sizeof(uint64_t));
}

// Any allocation happens on the first store past the current capacity.
// Never publish a new capacity or discard the old slots on allocation failure.
XJS_LOCAL void heap_grow_slots(IsolateHeap *heap, JsObject *o, uint16_t index) {
    uint32_t old_cap = o->overflow_cap;
    uint32_t cap = old_cap ? old_cap : OBJ_INLINE_SLOTS;
    while (cap <= index) cap *= 2;
    if (cap > UINT16_MAX) cap = UINT16_MAX;
    JsVal *slots = NULL;
    if (cap == 8u && heap->arr_buf8_count > 0) {
        slots = heap->arr_buf8_pool[--heap->arr_buf8_count];
    } else if (cap == 16u && heap->arr_buf16_count > 0) {
        slots = heap->arr_buf16_pool[--heap->arr_buf16_count];
    } else if (cap == 32u && heap->arr_buf32_count > 0) {
        slots = heap->arr_buf32_pool[--heap->arr_buf32_count];
    }
    if (slots != NULL) {
        if (old_cap > 0 && o->overflow != NULL) {
            memcpy(slots, o->overflow, (size_t)old_cap * sizeof(*slots));
            heap_recycle_val_buf(heap, o->overflow, old_cap);
        }
    } else {
        slots = mem_realloc_sized(&heap->mem, o->overflow, (size_t)old_cap * sizeof(*slots),
                                  (size_t)cap * sizeof(*slots));
        if (!slots) return;
    }
    for (uint32_t i = old_cap; i < cap; ++i) slots[i] = JS_UNDEFINED;
    o->overflow = slots;
    o->overflow_cap = (uint16_t)cap;
}

XJS_IRAM_ATTR XJS_LOCAL bool heap_obj_write_slot(IsolateHeap *heap, JsObject *o, uint16_t slot, JsVal v) {
    if (slot < OBJ_INLINE_SLOTS) {
        o->inline_slots[slot] = v;
        return true;
    }
    uint32_t i = slot - OBJ_INLINE_SLOTS;
    if (i >= o->overflow_cap) {
        heap_grow_slots(heap, o, i);
        if (i >= o->overflow_cap) return false;
    }
    o->overflow[i] = v;
    return true;
}

XJS_LOCAL void heap_obj_set_prop_direct(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id, JsVal v) {
    heap_store_data_slot(self, obj_id, atom_id, v);
}

XJS_LOCAL int32_t heap_store_data_slot(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id, JsVal v) {
    if (self->mem.oom || obj_id >= self->objs_len) {
        return -1;
    }
    JsObject *o = &self->objs[obj_id];
    if (o->integrity == INTEGRITY_FROZEN) {
        return -1;
    }
    if (o->aux != NULL) {
        JsPropDesc *d = heap_obj_find_desc(self, obj_id, atom_id);
        if (d) {
            if ((d->flags & PROP_DELETED) != 0) {
                if (o->integrity != INTEGRITY_OPEN) {
                    return -1;
                }
                heap_reinsert_key(self, obj_id, d);
                d->flags = PROP_DEFAULT;
            } else if ((d->flags & PROP_WRITABLE) == 0 && (d->flags & PROP_ACCESSOR) == 0) {
                return -1;
            }
        }
    }
    int32_t slot = heap_shape_lookup(self, o->shape_id, atom_id);
    if (slot >= 0) {
        heap_obj_write_slot(self, o, (uint16_t)slot, v);
        return slot;
    }
    if (o->integrity != INTEGRITY_OPEN) {
        return -1;
    }
    ShapeSlot resolved = heap_shape_transition(self, o->shape_id, atom_id);
    uint32_t new_shape = resolved.shape;
    uint16_t new_slot = resolved.slot;
    if (self->mem.oom) {
        return -1;
    }
    o = &self->objs[obj_id];
    o->shape_id = new_shape;
    heap_obj_write_slot(self, o, new_slot, v);
    return (int32_t)new_slot;
}

XJS_LOCAL JsVal heap_obj_get_prop_no_ic(IsolateHeap *self, uint32_t obj_id, uint32_t atom_id) {
    uint32_t cur = obj_id;
    uint32_t guard = 0;
    while (cur != NO_PROTO && cur < self->objs_len && guard < 32) {
        JsObject *o = &self->objs[cur];
        bool is_del = false;
        if (o->aux != NULL) {
            JsPropDesc *d = heap_obj_find_desc(self, cur, atom_id);
            if (d) {
                if ((d->flags & PROP_DELETED) != 0) {
                    is_del = true;
                }
            }
        }
        if (!is_del) {
            int32_t slot = heap_shape_lookup(self, o->shape_id, atom_id);
            if (slot >= 0) {
                return heap_obj_read_slot(o, (uint16_t)slot);
            }
        }
        cur = o->proto_obj;
        guard += 1;
    }
    return JS_UNDEFINED;
}

static void heap_gc_push(IsolateHeap *self, JsVal v) {
    if (self->mark_sp + 1 > self->mark_cap) {
        uint32_t ncap = self->mark_cap == 0 ? 1024 : self->mark_cap * 2;
        {
            void *np =
                mem_realloc_sized(&self->mem, self->mark_stack, (size_t)self->mark_cap * sizeof(uint64_t),
                                  (size_t)ncap * sizeof(uint64_t));
            if (np) {
                self->mark_stack = (uint64_t *)np;
                self->mark_cap = ncap;
            } else {
                return;
            }
        }
    }
    self->mark_stack[self->mark_sp] = v;
    self->mark_sp += 1;
}

static inline void heap_note_func_proto(IsolateHeap *self, JsVal v) {
    if (val_is_func(v)) {
        uint32_t raw = val_as_u32(v);
        if ((raw & (FUNC_CLOSURE_BIT | FUNC_NATIVE_BIT | FUNC_CLASS_BIT | FUNC_RESOLVER_BIT)) == 0 &&
            raw > self->max_live_proto) {
            self->max_live_proto = raw;
        }
    }
}

XJS_LOCAL void heap_gc_mark_val(IsolateHeap *self, JsVal v) {
    if (val_is_obj(v)) {
        uint32_t id = val_as_u32(v);
        if (id < self->objs_len && self->objs[id].gc_state == SLOT_LIVE) {
            self->objs[id].gc_state = SLOT_MARKED;
            heap_gc_push(self, v);
        }
    } else if (val_is_closure(v)) {
        uint32_t id = val_as_u32(v) & ~FUNC_CLOSURE_BIT;
        if (id < self->closures_len && self->closures[id].gc_alive != 0) {
            if (self->closures[id].proto_idx > self->max_live_proto) {
                self->max_live_proto = self->closures[id].proto_idx;
            }
            if (self->closures[id].gc_mark == 0) {
                self->closures[id].gc_mark = 1;
                if (self->closures[id].upval_count != 0 || self->closures[id].prop_obj != NO_PROTO) {
                    heap_gc_push(self, v);
                }
            }
        }
    } else if (val_is_str(v)) {
        uint32_t raw = val_as_u32(v);
        if ((raw & STR_SHARED_BIT) == 0 && raw < self->strs_len && self->strs[raw].gc_alive != 0) {
            self->strs[raw].gc_mark = 1;
        }
    } else if (val_is_arr(v)) {
        uint32_t id = val_as_u32(v);
        if (id < self->arrs_len && self->arrs[id].gc_state == SLOT_LIVE) {
            self->arrs[id].gc_state = SLOT_MARKED;
            heap_gc_push(self, v);
        }
    } else if (val_is_typed(v)) {
        uint32_t id = val_as_u32(v);
        if (id < self->typeds_len && self->typeds[id].gc_alive != 0 && self->typeds[id].gc_mark == 0) {
            self->typeds[id].gc_mark = 1;
            if (self->typeds[id].buf_id != FREE_NONE || self->typeds[id].props_or_next != NO_PROTO) {
                heap_gc_push(self, v);
            }
        }
    } else if (val_is_promise(v)) {
        uint32_t pid = val_as_u32(v);
        if (pid < self->promises_len && self->promises[pid].gc_alive != 0 && self->promises[pid].gc_mark == 0) {
            self->promises[pid].gc_mark = 1;
            heap_gc_push(self, v);
        }
    } else if (val_is_symbol(v)) {
        uint32_t sid = val_symbol_id(v);
        if (sid < self->symbols_len) {
            self->symbols[sid].gc_mark = 1;
        }
    } else if (val_is_heap_bigint(v)) {
        uint32_t id = val_as_u32(v) & BIG_MAG_MASK;
        if (id < self->strs_len) {
            self->strs[id].gc_mark = 1;
        }
    } else if (val_is_resolver(v)) {
        uint32_t pid = val_as_u32(v) & FUNC_RESOLVER_ID_MASK;
        if ((pid & FUNC_REACTION_BIT) != 0) {
            heap_gc_mark_reaction(self, pid & ~FUNC_REACTION_BIT);
        } else {
            heap_gc_mark_val(self, val_promise(pid));
        }
    } else {
        heap_note_func_proto(self, v);
    }
}

XJS_LOCAL void heap_gc_mark_async_frame(IsolateHeap *self, uint32_t aid) {
    if (aid >= self->async_frames_len) {
        return;
    }
    JsAsyncFrame *af = &self->async_frames[aid];
    if (af->gc_alive == 0) {
        return;
    }
    if (af->proto_idx > self->max_live_proto) {
        self->max_live_proto = af->proto_idx;
    }
    if (af->gc_mark != 0) {
        return;
    }
    af->gc_mark = 1;
    if (af->result_promise != FREE_NONE) {
        heap_gc_mark_val(self, val_promise(af->result_promise));
    }
    heap_gc_mark_val(self, af->requests);
    heap_gc_mark_val(self, af->this_val);
    heap_gc_mark_val(self, af->args_val);
    if (af->closure_id != FREE_NONE) {
        heap_gc_mark_val(self, val_closure(af->closure_id));
    }
    uint32_t uid = af->suspended_upvals;
    while (uid != FREE_NONE) {
        JsUpval *u = &self->upvals[uid];
        u->gc_mark = 1;
        heap_gc_mark_val(self, u->closed_val);
        uid = u->next_id;
    }
    if (af->saved_reg_count != 0) {
        const uint64_t *sr = af->saved_regs != NULL ? af->saved_regs : af->inline_regs;
        for (uint8_t i = 0; i < af->saved_reg_count; i++) {
            heap_gc_mark_val(self, sr[i]);
        }
    }
}

static void heap_gc_mark_reaction(IsolateHeap *self, uint32_t rid) {
    if (rid >= self->reactions_len) {
        return;
    }
    PromiseReaction *rx = &self->reactions[rid];
    if (rx->gc_alive == 0 || rx->gc_mark != 0) {
        return;
    }
    rx->gc_mark = 1;
    if (rx->target_promise != FREE_NONE) {
        heap_gc_mark_val(self, val_promise(rx->target_promise));
    }
    heap_gc_mark_val(self, rx->on_fulfilled);
    heap_gc_mark_val(self, rx->on_rejected);
    if (rx->kind == REACT_ASYNC_RESUME) {
        heap_gc_mark_async_frame(self, rx->aux_id);
    } else if (rx->kind == REACT_ALL) {
        uint32_t asid = rx->aux_id;
        if (asid < self->all_states_len && self->all_states[asid].gc_alive != 0 &&
            self->all_states[asid].gc_mark == 0) {
            self->all_states[asid].gc_mark = 1;
            heap_gc_mark_val(self, val_arr(self->all_states[asid].arr_id));
            heap_gc_mark_val(self, val_promise(self->all_states[asid].out_promise));
        }
    }
}

XJS_LOCAL void heap_gc_mark_slots(IsolateHeap *self, const JsVal *slots, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        JsVal v = slots[i];
        if (slot_needs_mark(v)) {
            heap_gc_mark_val(self, v);
        } else {
            heap_note_func_proto(self, v);
        }
    }
}

// An unregistered Symbol or an object may be held weakly. Functions
// stored directly in the shared module, classes and well-known symbols
// have isolate lifetime. Closures and resolver functions have GC slots.
XJS_LOCAL bool heap_can_hold_weakly(const IsolateHeap *self, JsVal v) {
    if (val_is_symbol(v)) {
        uint32_t id = val_symbol_id(v);
        return id < self->symbols_len && self->symbols[id].is_global == 0;
    }
    return val_is_obj(v) || val_is_arr(v) || val_is_func(v) || val_is_typed(v) || val_is_promise(v);
}

static bool heap_gc_weak_live(const IsolateHeap *self, JsVal v) {
    uint32_t id = val_as_u32(v);
    if (val_is_obj(v)) {
        return id < self->objs_len && self->objs[id].gc_state == SLOT_MARKED;
    }
    if (val_is_arr(v)) {
        return id < self->arrs_len && self->arrs[id].gc_state == SLOT_MARKED;
    }
    if (val_is_typed(v)) {
        return id < self->typeds_len && self->typeds[id].gc_mark != 0;
    }
    if (val_is_closure(v)) {
        id &= ~FUNC_CLOSURE_BIT;
        return id < self->closures_len && self->closures[id].gc_mark != 0;
    }
    if (val_is_resolver(v)) {
        id &= FUNC_RESOLVER_ID_MASK;
        if ((id & FUNC_REACTION_BIT) != 0) {
            id &= ~FUNC_REACTION_BIT;
            return id < self->reactions_len && self->reactions[id].gc_mark != 0;
        }
    }
    if (val_is_promise(v) || val_is_resolver(v)) {
        return id < self->promises_len && self->promises[id].gc_mark != 0;
    }
    if (val_is_symbol(v)) {
        id = val_symbol_id(v);
        return id < self->symbols_len && (id <= SYM_ASYNC_DISPOSE || self->symbols[id].gc_mark != 0);
    }
    return true;
}

// WeakMap values become strong only when their key was reached through
// another path. A value can make a key in an earlier map reachable. Leaf
// views and symbols may become live without a mark-stack push.
static bool heap_gc_mark_finregs(IsolateHeap *self) {
    bool changed = false;
    for (FinRegCell *fc = self->fin_cells; fc != NULL; fc = fc->next) {
        if (fc->finreg_oid < self->objs_len && self->objs[fc->finreg_oid].gc_state == SLOT_MARKED) {
            uint32_t prev_sp = self->mark_sp;
            bool was_live = !slot_needs_mark(fc->held_value) || heap_gc_weak_live(self, fc->held_value);
            if (!was_live && val_is_str(fc->held_value)) {
                uint32_t raw = val_as_u32(fc->held_value);
                was_live = (raw & STR_SHARED_BIT) != 0 || (raw < self->strs_len && self->strs[raw].gc_mark != 0);
            }
            if (!was_live && val_is_heap_bigint(fc->held_value)) {
                uint32_t id = val_as_u32(fc->held_value) & BIG_MAG_MASK;
                was_live = id < self->strs_len && self->strs[id].gc_mark != 0;
            }
            heap_gc_mark_val(self, fc->held_value);
            if (self->mark_sp != prev_sp || !was_live) {
                changed = true;
            }
        }
    }
    return changed && !self->mem.oom;
}

static bool heap_gc_mark_ephemerons(IsolateHeap *self, uint32_t head) {
    bool changed = false;
    for (uint32_t id = head; id != FREE_NONE; id = self->maps[id].next_free) {
        JsMap *mp = &self->maps[id];
        if (mp->is_set != 0) {
            continue;
        }
        for (uint32_t i = 0; i < mp->entries_len; i++) {
            MapEntry *e = &mp->entries[i];
            if (e->key != JS_HOLE_V && heap_gc_weak_live(self, e->key)) {
                bool live = heap_gc_weak_live(self, e->val);
                heap_gc_mark_val(self, e->val);
                if (!live && heap_gc_weak_live(self, e->val)) {
                    changed = true;
                }
            }
        }
    }
    return changed && !self->mem.oom;
}

static void heap_gc_prune_weak_maps(IsolateHeap *self, uint32_t head) {
    while (head != FREE_NONE) {
        JsMap *mp = &self->maps[head];
        head = mp->next_free;
        mp->next_free = FREE_NONE;
        if (self->mem.oom) {
            continue;
        }
        for (uint32_t b = 0; b < mp->buckets_cap; b++) {
            int32_t i = mp->buckets[b];
            if (i < 0) {
                continue;
            }
            MapEntry *e = &mp->entries[(uint32_t)i];
            if (heap_gc_weak_live(self, e->key)) {
                continue;
            }
            e->key = JS_HOLE_V;
            e->val = JS_UNDEFINED;
            mp->buckets[b] = -2;
            mp->size -= 1;
        }
    }
}

// Run trial deletion after tracing the VM roots. A marked wrapper has
// already traced all its children, so counting its outgoing pins cannot
// change reachability. Only unmarked wrappers may form detached cycles.
static uint32_t heap_trim_cap(uint32_t used, uint32_t cap);

static void heap_gc_mark_pins(IsolateHeap *self) {
    if (self->ext_pin_used == 0) {
        return;
    }
    bool has_unmarked_pin = false;
    for (uint32_t ep = 0; ep < self->ext_pins_len; ep++) {
        self->ext_pins[ep].gc_int_refs = 0;
        if (self->ext_pins[ep].refcount > 0) {
            JsVal pv = self->ext_pins[ep].val;
            if ((val_is_func(pv) && !val_is_closure(pv) && !val_is_resolver(pv)) || val_is_str(pv) ||
                val_is_heap_bigint(pv)) {
                heap_gc_mark_val(self, pv);
            } else if (!heap_gc_weak_live(self, pv)) {
                has_unmarked_pin = true;
            }
        }
    }
    if (!has_unmarked_pin) {
        return;
    }
    if (xjs_runtime_only() == 0 && self->host_class_count > 0) {
        for (uint32_t oi = 0; oi < self->objs_len; oi++) {
            JsObject *ho = &self->objs[oi];
            if (ho->gc_state == SLOT_LIVE && ho->native_class_id > 0 &&
                ho->native_class_id <= self->host_class_count && ho->native_ptr != NULL) {
                HostClassEntry *hc = &self->host_classes[(uint32_t)(ho->native_class_id - 1)];
                {
                    void (*tf)(void *, void *, XjsMarkFn, void *) = hc->trace_fn;
                    if (tf) {
                        tf(hc->opaque, ho->native_ptr, host_count_trampoline, (void *)self);
                    }
                }
            }
        }
    }
    for (uint32_t ep = 0; ep < self->ext_pins_len; ep++) {
        if (self->ext_pins[ep].refcount > self->ext_pins[ep].gc_int_refs) {
            heap_gc_mark_val(self, self->ext_pins[ep].val);
        }
    }
}

XJS_LOCAL void heap_gc_drain_mark_stack(IsolateHeap *self) {
    for (uint32_t c = 0; c < self->classes_len; c++) {
        if (self->classes[c].proto_obj != NO_PROTO) {
            heap_gc_mark_val(self, val_obj(self->classes[c].proto_obj));
        }
        if (self->classes[c].static_obj != NO_PROTO) {
            heap_gc_mark_val(self, val_obj(self->classes[c].static_obj));
        }
        heap_gc_mark_val(self, self->classes[c].ctor_fn);
    }
    // Trace Symbols descriptions, host native prop objects, and external C host GC pins!
    for (uint32_t s = 0; s < self->symbols_len; s++) {
        heap_gc_mark_val(self, self->symbols[s].desc);
    }
    for (uint32_t i = 0; i < self->builtins_count; i++) {
        if (self->builtins[i].prop_obj != NO_PROTO) {
            heap_gc_mark_val(self, val_obj(self->builtins[i].prop_obj));
        }
    }
    for (uint32_t hn = 0; xjs_runtime_only() == 0 && hn < self->host_native_count; hn++) {
        if (self->host_natives[hn].prop_obj != NO_PROTO) {
            heap_gc_mark_val(self, val_obj(self->host_natives[hn].prop_obj));
        }
    }
    {
        uint32_t *pp = self->proto_props;
        if (pp) {
            for (uint32_t i = 0; i < self->proto_props_cap; i++) {
                if (pp[i] != NO_PROTO) {
                    heap_gc_mark_val(self, val_obj(pp[i]));
                }
            }
        }
    }
    // Trace all pending microtasks as GC roots
    for (uint32_t j = self->jobs_head; j < self->jobs_tail; j++) {
        Microtask *mt = &self->jobs[j];
        heap_gc_mark_val(self, mt->val);
        if (mt->kind == JOB_REACTION) {
            heap_gc_mark_reaction(self, mt->target_id);
        } else if (mt->kind == JOB_ASYNC_RESUME) {
            heap_gc_mark_async_frame(self, mt->target_id);
        }
    }
    // Both weak lists use fields that are idle on live slots.
    bool pins_pending = self->ext_pins_len != 0;
    uint32_t weak_head = FREE_NONE;
    uint32_t weak_maps = FREE_NONE;
    while (true) {
        if (self->mark_sp == 0) {
            if (pins_pending) {
                pins_pending = false;
                heap_gc_mark_pins(self);
                continue;
            }
            {
                bool prog = weak_maps != FREE_NONE && heap_gc_mark_ephemerons(self, weak_maps);
                if (self->fin_cells != NULL && heap_gc_mark_finregs(self)) {
                    prog = true;
                }
                if (!prog) {
                    break;
                }
            }
            continue;
        }
        self->mark_sp -= 1;
        JsVal v = self->mark_stack[self->mark_sp];
        if (val_is_obj(v)) {
            JsObject *o = &self->objs[val_as_u32(v)];
            if (o->proto_obj != NO_PROTO) {
                heap_gc_mark_val(self, val_obj(o->proto_obj));
            }
            {
                JsObjectAux *ax = o->aux;
                if (ax) {
                    if (o->special_kind == OBJ_KIND_GEN && val_is_i32(ax->aux_val0)) {
                        heap_gc_mark_async_frame(self, val_as_u32(ax->aux_val0));
                    }
                    if (xjs_runtime_only() != 0 || o->special_kind != OBJ_KIND_WEAKREF) {
                        if (slot_needs_mark(ax->aux_val0)) {
                            heap_gc_mark_val(self, ax->aux_val0);
                        } else {
                            heap_note_func_proto(self, ax->aux_val0);
                        }
                    } else {
                        ax->weak_next = weak_head;
                        weak_head = val_as_u32(v);
                    }
                    if (slot_needs_mark(ax->aux_val1)) {
                        heap_gc_mark_val(self, ax->aux_val1);
                    } else {
                        heap_note_func_proto(self, ax->aux_val1);
                    }
                    if (slot_needs_mark(ax->aux_val2)) {
                        heap_gc_mark_val(self, ax->aux_val2);
                    } else {
                        heap_note_func_proto(self, ax->aux_val2);
                    }
                    if (ax->accessors == ACCESSOR_TRACED) {
                        for (uint32_t di = 0; di < ax->descs_len; di++) {
                            JsPropDesc *d = &ax->descs[di];
                            if ((d->flags & PROP_ACCESSOR) != 0) {
                                if (slot_needs_mark(d->getter)) {
                                    heap_gc_mark_val(self, d->getter);
                                } else {
                                    heap_note_func_proto(self, d->getter);
                                }
                                if (slot_needs_mark(d->setter)) {
                                    heap_gc_mark_val(self, d->setter);
                                } else {
                                    heap_note_func_proto(self, d->setter);
                                }
                            }
                        }
                    }
                }
            }
            // Trace C host wrapper outgoing JS edges (e.g. DOM listeners, child wrappers)!
            if (xjs_runtime_only() == 0 && o->native_class_id > 0 &&
                o->native_class_id <= self->host_class_count) {
                HostClassEntry *hc = &self->host_classes[(uint32_t)(o->native_class_id - 1)];
                {
                    void (*tf)(void *, void *, XjsMarkFn, void *) = hc->trace_fn;
                    if (tf) {
                        tf(hc->opaque, o->native_ptr, host_mark_trampoline, (void *)self);
                    }
                }
            }
            // Trace Map / Set collection entries
            if (o->special_kind == OBJ_KIND_MAP || o->special_kind == OBJ_KIND_SET ||
                o->special_kind == OBJ_KIND_WEAKMAP || o->special_kind == OBJ_KIND_WEAKSET) {
                uint32_t mid = (uint32_t)(size_t)o->native_ptr;
                if (mid < self->maps_len && self->maps[mid].gc_alive != 0 && self->maps[mid].gc_mark == 0) {
                    self->maps[mid].gc_mark = 1;
                    JsMap *mp = &self->maps[mid];
                    if (o->special_kind == OBJ_KIND_WEAKMAP || o->special_kind == OBJ_KIND_WEAKSET) {
                        mp->next_free = weak_maps;
                        weak_maps = mid;
                    } else {
                        for (uint32_t mi = 0; mi < mp->entries_len; mi++) {
                            if (mp->entries[mi].key != JS_HOLE_V) {
                                heap_gc_mark_val(self, mp->entries[mi].key);
                                if (mp->is_set == 0) {
                                    heap_gc_mark_val(self, mp->entries[mi].val);
                                }
                            }
                        }
                    }
                }
            }
            // A symbol used only as a live property key is a strong edge.
            if ((self->shapes[o->shape_id].run_flags & SHAPE_SYMBOL) != 0) {
                for (uint32_t sh = o->shape_id; sh != 0; sh = self->shapes[sh].parent_id) {
                    uint32_t atom = self->shapes[sh].atom_id;
                    if ((atom & ATOM_SYM_BIT) == 0) {
                        continue;
                    }
                    uint32_t sid = atom & ~ATOM_SYM_BIT;
                    if (sid <= SYM_ASYNC_DISPOSE || sid >= self->symbols_len ||
                        self->symbols[sid].gc_mark != 0) {
                        continue;
                    }
                    // We already have the shape edge. Only a tombstone can
                    // make it absent, including after an accessor deletion.
                    {
                        JsPropDesc *d = heap_obj_find_desc(self, val_as_u32(v), atom);
                        if (d) {
                            if ((d->flags & PROP_DELETED) != 0) {
                                continue;
                            }
                        }
                    }
                    self->symbols[sid].gc_mark = 1;
                }
            }
            uint16_t nprops = self->shapes[o->shape_id].prop_count;
            uint32_t inline_n = (uint32_t)nprops < OBJ_INLINE_SLOTS ? (uint32_t)nprops : OBJ_INLINE_SLOTS;
            heap_gc_mark_slots(self, &o->inline_slots[0], inline_n);
            if ((uint32_t)nprops > OBJ_INLINE_SLOTS && o->overflow != NULL) {
                uint32_t ov_n = (uint32_t)nprops - OBJ_INLINE_SLOTS;
                if (ov_n > (uint32_t)o->overflow_cap) {
                    ov_n = (uint32_t)o->overflow_cap;
                }
                heap_gc_mark_slots(self, (const uint64_t *)o->overflow, ov_n);
            }
        } else if (val_is_typed(v)) {
            JsTypedArray *t = &self->typeds[val_as_u32(v)];
            if (t->buf_id != FREE_NONE) {
                heap_gc_mark_val(self, val_typed(t->buf_id));
            }
            if (t->props_or_next != NO_PROTO) {
                heap_gc_mark_val(self, val_obj(t->props_or_next));
            }
        } else if (val_is_arr(v)) {
            JsArray *a = &self->arrs[val_as_u32(v)];
            if (a->prop_obj != NO_PROTO) {
                heap_gc_mark_val(self, val_obj(a->prop_obj));
            }
            if (a->sparse != 0) {
                uint32_t n = (uint32_t)a->data[0];
                for (uint32_t i = 0; i < n; i++) {
                    heap_gc_mark_val(self, a->data[2 * i + 2]);
                }
            } else if (a->len > 0) {
                heap_gc_mark_slots(self, (const uint64_t *)a->data, a->len);
            }
        } else if (val_is_closure(v)) {
            JsClosure *c = &self->closures[val_as_u32(v) & ~FUNC_CLOSURE_BIT];
            if (c->prop_obj != NO_PROTO) {
                heap_gc_mark_val(self, val_obj(c->prop_obj));
            }
            if (c->upval_count > 0) {
                uint32_t *uarr = closure_upval_ptr(c);
                for (uint16_t i = 0; i < c->upval_count; i++) {
                    uint32_t uid = uarr[i];
                    // Sibling closures share captures. Trace each value once.
                    if (uid < self->upvals_len && self->upvals[uid].gc_alive != 0 &&
                        self->upvals[uid].gc_mark == 0) {
                        self->upvals[uid].gc_mark = 1;
                        if (!self->upvals[uid].is_open) {
                            if (slot_needs_mark(self->upvals[uid].closed_val)) {
                                heap_gc_mark_val(self, self->upvals[uid].closed_val);
                            } else {
                                heap_note_func_proto(self, self->upvals[uid].closed_val);
                            }
                        }
                    }
                }
            }
        } else if (val_is_promise(v)) {
            JsPromise *p = &self->promises[val_as_u32(v)];
            if (p->props_or_next != NO_PROTO) {
                heap_gc_mark_val(self, val_obj(p->props_or_next));
            }
            heap_gc_mark_val(self, p->result);
            uint32_t rid = p->reactions_head;
            while (rid != FREE_NONE && rid < self->reactions_len) {
                heap_gc_mark_reaction(self, rid);
                rid = self->reactions[rid].next_reaction;
            }
        }
    }
    // Sweep clears marks in slot order. Resolve weak edges first so
    // targets in lower-numbered slots are still marked here.
    if (weak_maps != FREE_NONE) {
        heap_gc_prune_weak_maps(self, weak_maps);
    }
    while (weak_head != FREE_NONE) {
        JsObjectAux *ax = self->objs[weak_head].aux;
        weak_head = ax->weak_next;
        ax->weak_next = FREE_NONE;
        if (self->mem.oom) {
            continue; // An incomplete trace cannot prove death.
        }
        if (!heap_gc_weak_live(self, ax->aux_val0)) {
            ax->aux_val0 = JS_UNDEFINED;
        }
    }
    if (!self->mem.oom && self->fin_cells != NULL) {
        FinRegCell **pp = &self->fin_cells;
        FinRegCell **fired_tail = &self->fired_fin_cells;
        while (*fired_tail != NULL) {
            fired_tail = &(*fired_tail)->next;
        }
        while (*pp != NULL) {
            FinRegCell *fc = *pp;
            if (fc->finreg_oid >= self->objs_len || self->objs[fc->finreg_oid].gc_state != SLOT_MARKED) {
                *pp = fc->next;
                mem_free_sized(&self->mem, fc, sizeof(FinRegCell));
            } else if (!heap_gc_weak_live(self, fc->target)) {
                *pp = fc->next;
                fc->next = NULL;
                *fired_tail = fc;
                fired_tail = &fc->next;
            } else {
                if (fc->unreg_token != JS_UNDEFINED && !heap_gc_weak_live(self, fc->unreg_token)) {
                    fc->unreg_token = JS_UNDEFINED;
                }
                pp = &fc->next;
            }
        }
    }
    for (uint32_t s = 0; s < self->symbols_len; s++) {
        self->symbols[s].gc_mark = 0;
    }
}

// Match normal growth steps so the next large graph is no more
// expensive to regrow than in a fresh VM. Only release large tails.
static uint32_t heap_trim_cap_min(uint32_t used, uint32_t cap, uint32_t floor_cap) {
    uint32_t next = floor_cap;
    while (next < used && next <= cap / 2) {
        next += next < 2048 ? next : next / 2;
    }
    return next <= cap / 2 ? next : cap;
}

static uint32_t heap_trim_cap(uint32_t used, uint32_t cap) {
    return heap_trim_cap_min(used, cap, 256);
}

XJS_LOCAL void heap_gc_sweep(IsolateHeap *self) {
    uint32_t live = 0;
    for (uint32_t i = 0; i < self->objs_len; i++) {
        JsObject *o = &self->objs[i];
        if (o->gc_state != SLOT_FREE) {
            if (o->gc_state == SLOT_MARKED) {
                o->gc_state = SLOT_LIVE;
                live += 1;
            } else {
                heap_finalize_host_object(self, o);
                heap_free_obj_aux(self, o);
                {
                    uint64_t *ov = o->overflow;
                    if (ov) {
                        heap_recycle_val_buf(self, ov, o->overflow_cap);
                        o->overflow = NULL;
                    }
                }
                o->overflow_cap = 0;
                o->gc_state = SLOT_FREE;
                o->proto_obj = self->free_obj;
                self->free_obj = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->arrs_len; i++) {
        JsArray *a = &self->arrs[i];
        if (a->gc_state != SLOT_FREE) {
            if (a->gc_state == SLOT_MARKED) {
                a->gc_state = SLOT_LIVE;
                live += 1;
            } else {
                {
                    uint64_t *d = a->data;
                    if (d) {
                        heap_recycle_val_buf(self, d, a->cap);
                        a->data = NULL;
                    }
                }
                a->len = 0;
                a->cap = 0;
                a->gc_state = SLOT_FREE;
                a->next_free = self->free_arr;
                self->free_arr = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->typeds_len; i++) {
        JsTypedArray *t = &self->typeds[i];
        if (t->gc_alive != 0) {
            if (t->gc_mark != 0) {
                t->gc_mark = 0;
                live += 1;
            } else {
                if (t->owns_data != 0) {
                    uint8_t *d = t->data;
                    if (d) {
                        mem_free_sized(&self->mem, d, (size_t)t->byte_len);
                        t->data = NULL;
                    }
                } else {
                    t->data = NULL;
                }
                t->len = 0;
                t->byte_len = 0;
                t->gc_alive = 0;
                t->props_or_next = self->free_typed;
                self->free_typed = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->strs_len; i++) {
        LocalStr *s = &self->strs[i];
        if (s->gc_alive != 0) {
            if (s->gc_mark != 0) {
                s->gc_mark = 0;
                live += 1;
            } else {
                heap_release_str(self, s);
                s->len = 0;
                s->cap = 0;
                s->gc_alive = 0;
                s->hash_or_next = self->free_str;
                self->free_str = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->closures_len; i++) {
        JsClosure *c = &self->closures[i];
        if (c->gc_alive != 0) {
            if (c->gc_mark != 0) {
                c->gc_mark = 0;
                live += 1;
            } else {
                {
                    uint32_t *u = c->upval_ids;
                    if (u) {
                        mem_free_sized(&self->mem, u, (size_t)c->upval_count * sizeof(uint32_t));
                        c->upval_ids = NULL;
                    }
                }
                c->upval_count = 0;
                c->gc_alive = 0;
                c->next_free = self->free_clo;
                self->free_clo = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->upvals_len; i++) {
        JsUpval *u = &self->upvals[i];
        if (u->gc_alive != 0) {
            if (u->gc_mark != 0 || u->is_open) {
                u->gc_mark = 0;
                live += 1;
            } else {
                u->gc_alive = 0;
                u->next_id = self->free_upval;
                self->free_upval = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->promises_len; i++) {
        JsPromise *p = &self->promises[i];
        if (p->gc_alive != 0) {
            if (p->gc_mark != 0) {
                p->gc_mark = 0;
                live += 1;
            } else {
                p->gc_alive = 0;
                p->reactions_head = FREE_NONE;
                p->reactions_tail = FREE_NONE;
                p->result = JS_UNDEFINED;
                p->props_or_next = self->free_promise;
                self->free_promise = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->reactions_len; i++) {
        PromiseReaction *r = &self->reactions[i];
        if (r->gc_alive != 0) {
            if (r->gc_mark != 0) {
                r->gc_mark = 0;
                live += 1;
            } else {
                r->gc_alive = 0;
                r->next_reaction = FREE_NONE;
                r->next_free = self->free_reaction;
                self->free_reaction = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->all_states_len; i++) {
        JsPromiseAllState *al = &self->all_states[i];
        if (al->gc_alive != 0) {
            if (al->gc_mark != 0) {
                al->gc_mark = 0;
                live += 1;
            } else {
                al->gc_alive = 0;
                al->next_free = self->free_all_state;
                self->free_all_state = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->async_frames_len; i++) {
        JsAsyncFrame *af = &self->async_frames[i];
        if (af->gc_alive != 0) {
            if (af->gc_mark != 0) {
                af->gc_mark = 0;
                live += 1;
            } else {
                heap_free_async_frame_buffers(self, af);
                af->gc_alive = 0;
                af->next_free = self->free_async_frame;
                self->free_async_frame = i;
            }
        }
    }
    for (uint32_t i = 0; i < self->maps_len; i++) {
        JsMap *mp = &self->maps[i];
        if (mp->gc_alive != 0) {
            if (mp->gc_mark != 0) {
                mp->gc_mark = 0;
                live += 1;
            } else {
                heap_free_map_buffers(self, mp);
                mp->gc_alive = 0;
                mp->next_free = self->free_map;
                self->free_map = i;
            }
        }
    }
    heap_free_empty_pages(self);
    if (self->objs_cap >= 4096 && live * 2 < self->objs_cap) {
        uint32_t end = self->objs_len;
        while (end != 0 && self->objs[end - 1].gc_state == SLOT_FREE) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap(end, self->objs_cap);
        if (cap < self->objs_cap) {
            void *p = mem_try_shrink(&self->mem, self->objs, self->objs_cap, cap, sizeof(JsObject));
            if (p) {
                self->objs = (JsObject *)p;
                self->objs_cap = cap;
                self->objs_len = end;
                self->free_obj = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->objs[i].gc_state == SLOT_FREE) {
                        self->objs[i].proto_obj = self->free_obj;
                        self->free_obj = i;
                    }
                }
            }
        }
    }
    if (self->strs_cap >= 8192 && live * 4 < self->strs_cap) {
        uint32_t end = self->strs_len;
        while (end != 0 && self->strs[end - 1].gc_alive == 0) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap(end, self->strs_cap);
        if (cap < self->strs_cap) {
            void *p = mem_try_shrink(&self->mem, self->strs, self->strs_cap, cap, sizeof(LocalStr));
            if (p) {
                self->strs = (LocalStr *)p;
                self->strs_cap = cap;
                self->strs_len = end;
                self->free_str = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->strs[i].gc_alive == 0) {
                        self->strs[i].hash_or_next = self->free_str;
                        self->free_str = i;
                    }
                }
            }
        }
    }
    self->live_objects = live;
    self->alloc_since_gc = 0;
    self->short_since_gc = 0;
    self->gc_runs += 1;
    if (self->mem.limit != 0 && self->mem.live_bytes >= self->mem.limit - (self->mem.limit >> 2)) {
        heap_drain_val_buf_pools(self);
    }
    self->live_bytes_at_gc = self->mem.live_bytes;
    self->gc_threshold = heap_gc_interval(self, live);
    while (self->fired_fin_cells != NULL) {
        FinRegCell *fc = self->fired_fin_cells;
        self->fired_fin_cells = fc->next;
        JsVal cb = (fc->finreg_oid < self->objs_len && self->objs[fc->finreg_oid].gc_state != SLOT_FREE &&
                    self->objs[fc->finreg_oid].aux != NULL)
                       ? self->objs[fc->finreg_oid].aux->aux_val0
                       : JS_UNDEFINED;
        JsVal held = fc->held_value;
        mem_free_sized(&self->mem, fc, sizeof(FinRegCell));
        if (cb != JS_UNDEFINED && !self->mem.oom) {
            uint32_t rid = heap_new_reaction(self, REACT_THEN, FREE_NONE, 0, 0, cb, JS_UNDEFINED);
            if (!self->mem.oom) {
                heap_enqueue_job(self, JOB_REACTION, 0, rid, held);
            }
        }
    }
}

// Explicit host GC only. An optional shrink may be refused by the
// allocator. In that case both the old table and free list stay valid.
XJS_LOCAL void heap_trim_idle_pools(IsolateHeap *self) {
    heap_drain_val_buf_pools(self);
    if (self->objs_cap >= 512) {
        uint32_t end = self->objs_len;
        while (end != 0 && self->objs[end - 1].gc_state == SLOT_FREE) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap_min(end, self->objs_cap, 256);
        if (cap < self->objs_cap) {
            void *p = mem_try_shrink(&self->mem, self->objs, self->objs_cap, cap, sizeof(JsObject));
            if (p) {
                self->objs = (JsObject *)p;
                self->objs_cap = cap;
                self->objs_len = end;
                self->free_obj = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->objs[i].gc_state == SLOT_FREE) {
                        self->objs[i].proto_obj = self->free_obj;
                        self->free_obj = i;
                    }
                }
            }
        }
    }
    if (self->arrs_cap >= 256) {
        uint32_t end = self->arrs_len;
        while (end != 0 && self->arrs[end - 1].gc_state == SLOT_FREE) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap_min(end, self->arrs_cap, 128);
        if (cap < self->arrs_cap) {
            void *p = mem_try_shrink(&self->mem, self->arrs, self->arrs_cap, cap, sizeof(JsArray));
            if (p) {
                self->arrs = (JsArray *)p;
                self->arrs_cap = cap;
                self->arrs_len = end;
                self->free_arr = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->arrs[i].gc_state == SLOT_FREE) {
                        self->arrs[i].next_free = self->free_arr;
                        self->free_arr = i;
                    }
                }
            }
        }
    }
    if (self->strs_cap >= 512) {
        uint32_t end = self->strs_len;
        while (end != 0 && self->strs[end - 1].gc_alive == 0) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap_min(end, self->strs_cap, 256);
        if (cap < self->strs_cap) {
            void *p = mem_try_shrink(&self->mem, self->strs, self->strs_cap, cap, sizeof(LocalStr));
            if (p) {
                self->strs = (LocalStr *)p;
                self->strs_cap = cap;
                self->strs_len = end;
                self->free_str = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->strs[i].gc_alive == 0) {
                        self->strs[i].hash_or_next = self->free_str;
                        self->free_str = i;
                    }
                }
            }
        }
    }
    if (self->ext_pin_ht_cap > 512) {
        uint32_t live_pins = 0;
        for (uint32_t i = 0; i < self->ext_pins_len; i++) {
            if (self->ext_pins[i].refcount > 0) {
                live_pins += 1;
            }
        }
        uint32_t ncap = 512;
        while ((live_pins + 1) * 2 > ncap) {
            ncap *= 2;
        }
        if (ncap < self->ext_pin_ht_cap) {
            heap_ext_pin_rehash(self, ncap);
        }
    }
    if (self->promises_cap >= 128) {
        uint32_t end = self->promises_len;
        while (end != 0 && self->promises[end - 1].gc_alive == 0) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap_min(end, self->promises_cap, 32);
        if (cap < self->promises_cap) {
            void *p = mem_try_shrink(&self->mem, self->promises, self->promises_cap, cap, sizeof(JsPromise));
            if (p) {
                self->promises = (JsPromise *)p;
                self->promises_cap = cap;
                self->promises_len = end;
                self->free_promise = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->promises[i].gc_alive == 0) {
                        self->promises[i].props_or_next = self->free_promise;
                        self->free_promise = i;
                    }
                }
            }
        }
    }
    if (self->reactions_cap >= 128) {
        uint32_t end = self->reactions_len;
        while (end != 0 && self->reactions[end - 1].gc_alive == 0) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap_min(end, self->reactions_cap, 32);
        if (cap < self->reactions_cap) {
            void *p = mem_try_shrink(&self->mem, self->reactions, self->reactions_cap, cap,
                                     sizeof(PromiseReaction));
            if (p) {
                self->reactions = (PromiseReaction *)p;
                self->reactions_cap = cap;
                self->reactions_len = end;
                self->free_reaction = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->reactions[i].gc_alive == 0) {
                        self->reactions[i].next_free = self->free_reaction;
                        self->free_reaction = i;
                    }
                }
            }
        }
    }
    if (self->closures_cap >= 128) {
        uint32_t end = self->closures_len;
        while (end != 0 && self->closures[end - 1].gc_alive == 0) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap_min(end, self->closures_cap, 32);
        if (cap < self->closures_cap) {
            void *p = mem_try_shrink(&self->mem, self->closures, self->closures_cap, cap, sizeof(JsClosure));
            if (p) {
                self->closures = (JsClosure *)p;
                self->closures_cap = cap;
                self->closures_len = end;
                self->free_clo = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->closures[i].gc_alive == 0) {
                        self->closures[i].next_free = self->free_clo;
                        self->free_clo = i;
                    }
                }
            }
        }
    }
    if (self->upvals_cap >= 128) {
        uint32_t end = self->upvals_len;
        while (end != 0 && self->upvals[end - 1].gc_alive == 0) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap_min(end, self->upvals_cap, 32);
        if (cap < self->upvals_cap) {
            void *p = mem_try_shrink(&self->mem, self->upvals, self->upvals_cap, cap, sizeof(JsUpval));
            if (p) {
                self->upvals = (JsUpval *)p;
                self->upvals_cap = cap;
                self->upvals_len = end;
                self->free_upval = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->upvals[i].gc_alive == 0) {
                        self->upvals[i].next_id = self->free_upval;
                        self->free_upval = i;
                    }
                }
            }
        }
    }
    if (self->async_frames_cap >= 64) {
        uint32_t end = self->async_frames_len;
        while (end != 0 && self->async_frames[end - 1].gc_alive == 0) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap_min(end, self->async_frames_cap, 16);
        if (cap < self->async_frames_cap) {
            void *p = mem_try_shrink(&self->mem, self->async_frames, self->async_frames_cap, cap,
                                     sizeof(JsAsyncFrame));
            if (p) {
                self->async_frames = (JsAsyncFrame *)p;
                self->async_frames_cap = cap;
                self->async_frames_len = end;
                self->free_async_frame = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->async_frames[i].gc_alive == 0) {
                        self->async_frames[i].next_free = self->free_async_frame;
                        self->free_async_frame = i;
                    }
                }
            }
        }
    }
    if (self->typeds_cap >= 128) {
        uint32_t end = self->typeds_len;
        while (end != 0 && self->typeds[end - 1].gc_alive == 0) {
            end -= 1;
        }
        uint32_t cap = heap_trim_cap_min(end, self->typeds_cap, 16);
        if (cap < self->typeds_cap) {
            void *p = mem_try_shrink(&self->mem, self->typeds, self->typeds_cap, cap, sizeof(JsTypedArray));
            if (p) {
                self->typeds = (JsTypedArray *)p;
                self->typeds_cap = cap;
                self->typeds_len = end;
                self->free_typed = FREE_NONE;
                for (uint32_t i = 0; i < end; i++) {
                    if (self->typeds[i].gc_alive == 0) {
                        self->typeds[i].props_or_next = self->free_typed;
                        self->free_typed = i;
                    }
                }
            }
        }
    }
    if (self->jobs_head == self->jobs_tail && self->jobs_cap > 64) {
        void *p = mem_try_shrink(&self->mem, self->jobs, self->jobs_cap, 64, sizeof(Microtask));
        if (p) {
            self->jobs = (Microtask *)p;
            self->jobs_cap = 64;
            self->jobs_head = 0;
            self->jobs_tail = 0;
        }
    }
    if (self->mark_sp == 0 && self->mark_cap > 1024) {
        void *p = mem_try_shrink(&self->mem, self->mark_stack, self->mark_cap, 1024, sizeof(uint64_t));
        if (p) {
            self->mark_stack = (uint64_t *)p;
            self->mark_cap = 1024;
        }
    }
    for (uint32_t mi = 0; mi < self->maps_len; mi++) {
        JsMap *mp = &self->maps[mi];
        if (mp->gc_alive != 0 && mp->entries_cap > 16 && mp->size * 4 <= mp->entries_cap) {
            uint32_t nbcap = 16;
            while (nbcap <= mp->size * 2) {
                nbcap *= 2;
            }
            heap_map_rehash(self, mp, nbcap);
            uint32_t necap = 8;
            while (necap < mp->entries_len) {
                necap *= 2;
            }
            if (necap < mp->entries_cap) {
                void *p = mem_try_shrink(&self->mem, mp->entries, mp->entries_cap, necap, sizeof(MapEntry));
                if (p) {
                    mp->entries = (MapEntry *)p;
                    mp->entries_cap = necap;
                }
            }
        }
    }
}

XJS_LOCAL size_t heap_byte_footprint(const IsolateHeap *self) {
    return self->mem.live_bytes;
}
