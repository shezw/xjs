/*
 * XJS Engine
 * src/core/bytecode.c    2026-12-30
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

XJS_LOCAL uint32_t enc_abc(uint8_t op, uint8_t a, uint8_t b, uint8_t c) {
    return (((uint32_t)op | (uint32_t)a << 8) | (uint32_t)b << 16) | (uint32_t)c << 24;
}

XJS_LOCAL uint32_t enc_abx(uint8_t op, uint8_t a, uint16_t bx) {
    return ((uint32_t)op | (uint32_t)a << 8) | (uint32_t)bx << 16;
}

XJS_LOCAL uint32_t enc_asbx(uint8_t op, uint8_t a, int32_t sbx) {
    uint32_t u = (uint32_t)(sbx + SBX_BIAS);
    return ((uint32_t)op | (uint32_t)a << 8) | (u & 0xFFFFu) << 16;
}

XJS_LOCAL uint8_t dec_op(uint32_t ins) {
    return (uint8_t)(ins & 0xFFu);
}

XJS_LOCAL uint8_t dec_a(uint32_t ins) {
    return (uint8_t)(ins >> 8 & 0xFFu);
}

XJS_LOCAL uint8_t dec_b(uint32_t ins) {
    return (uint8_t)(ins >> 16 & 0xFFu);
}

XJS_LOCAL uint8_t dec_c(uint32_t ins) {
    return (uint8_t)(ins >> 24 & 0xFFu);
}

XJS_LOCAL uint16_t dec_bx(uint32_t ins) {
    return (uint16_t)(ins >> 16 & 0xFFFFu);
}

XJS_LOCAL int32_t dec_sbx(uint32_t ins) {
    return (int32_t)(ins >> 16 & 0xFFFFu) - SBX_BIAS;
}

XJS_LOCAL uint32_t fnv1a_32(const uint8_t *data, uint32_t len) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < len; i++) {
        h ^= (uint32_t)data[i];
        h *= 16777619u;
    }
    return h;
}

XJS_LOCAL JsVal image_constant(const XjbImage *self, uint32_t k) {
    JsVal v = self->constants[k];
    if (val_is_str(v)) {
        return val_shared_str(self->atoms[val_as_u32(v) & ~STR_SHARED_BIT]);
    }
    if (val_is_func(v) && (val_as_u32(v) & FUNC_KIND_MASK) == 0) {
        return val_func(self->proto_base + val_as_u32(v));
    }
    return v;
}

XJS_LOCAL void image_release(XjbImage *self) {
    free(self->storage);
    free(self->atoms);
    free(self->globals);
}

XJS_LOCAL XjbImage *module_image_at(const SharedModule *self, uint32_t index) {
    if (index < self->proto_images_len) {
        return self->proto_images[index];
    }
    return NULL;
}

XJS_LOCAL const uint32_t *module_code_for(const SharedModule *self, uint32_t index) {
    const XjbImage *image = module_image_at(self, index);
    return image ? image->code : self->code;
}

XJS_LOCAL void module_init(SharedModule *self) {
    *self = (SharedModule){0};
    // Atoms 0 through 10 have fixed IDs in bytecode.
    module_intern_cstr(self, STR("undefined"));  // 0
    module_intern_cstr(self, STR("boolean"));    // 1
    module_intern_cstr(self, STR("number"));     // 2
    module_intern_cstr(self, STR("string"));     // 3
    module_intern_cstr(self, STR("object"));     // 4
    module_intern_cstr(self, STR("function"));   // 5
    module_intern_cstr(self, STR("name"));       // 6
    module_intern_cstr(self, STR("message"));    // 7
    module_intern_cstr(self, STR("Error"));      // 8
    module_intern_cstr(self, STR("TypeError"));  // 9
    module_intern_cstr(self, STR("RangeError")); // 10
}

XJS_LOCAL void module_destroy(SharedModule *self) {
    while (self->images) {
        XjbImage *image = self->images;
        self->images = image->next;
        image_release(image);
        free(image);
    }
    free(self->proto_images);
    free(self->proto_files);
    free(self->proto_muted);
    free(self->proto_base_cols);
    free(self->rom_ptrs);
    free(self->code);
    free(self->consts);
    free(self->str_pool);
    free(self->atoms);
    free(self->protos);
    free(self->upvals);
    free(self->ic_atoms);
    free(self->global_atoms);
    free(self->atom_ht);
    *self = (SharedModule){0};
}

static bool module_grow(SharedModule *self, void **ptr, uint32_t *cap, uint32_t need, uint32_t init_cap, size_t elem_sz) {
    if (self->oom) {
        return false;
    }
    if (need <= *cap) {
        return true;
    }
    uint32_t ncap = *cap == 0 ? init_cap : *cap * 2;
    while (ncap < need && ncap < 0x40000000u) {
        ncap *= 2;
    }
    if (ncap < need || (uint64_t)ncap * (uint64_t)elem_sz > 0x7FFFFFFFull) {
        self->oom = true;
        return false;
    }
    void *np = realloc(*ptr, (size_t)ncap * elem_sz);
    if (np == NULL) {
        self->oom = true;
        return false;
    }
    *ptr = np;
    *cap = ncap;
    return true;
}

XJS_LOCAL void module_atom_ht_rehash(SharedModule *self, uint32_t ncap) {
    if (self->oom) {
        return;
    }
    uint32_t *nht = malloc((size_t)ncap * sizeof(uint32_t));
    if (nht == NULL) {
        self->oom = true;
        return;
    }
    for (uint32_t i = 0; i < ncap; i++) {
        nht[i] = 0xFFFFFFFFu;
    }
    uint32_t mask = ncap - 1;
    for (uint32_t id = 0; id < self->atoms_len; id++) {
        uint32_t slot = self->atoms[id].hash & mask;
        while (nht[slot] != 0xFFFFFFFFu) {
            slot = (slot + 1) & mask;
        }
        nht[slot] = id;
    }
    {
        uint32_t *old = self->atom_ht;
        if (old) {
            free(old);
        }
    }
    self->atom_ht = nht;
    self->atom_ht_cap = ncap;
}

XJS_LOCAL uint32_t module_intern_atom(SharedModule *self, const uint8_t *s, uint32_t len) {
    uint32_t h = fnv1a_32(s, len);
    if (self->atom_ht != NULL && self->atom_ht_cap > 0) {
        uint32_t mask = self->atom_ht_cap - 1;
        uint32_t slot = h & mask;
        while (self->atom_ht[slot] != 0xFFFFFFFFu) {
            uint32_t id = self->atom_ht[slot];
            AtomEntry *a = &self->atoms[id];
            if (a->hash == h && a->len == len) {
                if (len == 0 || memcmp(&self->str_pool[a->off], s, (size_t)len) == 0) {
                    return id;
                }
            }
            slot = (slot + 1) & mask;
        }
    }
    if (!module_grow(self, (void **)&self->atoms, &self->atoms_cap, self->atoms_len + 1, 64, sizeof(AtomEntry))) {
        return 0;
    }
    uint32_t str_need = self->str_len + len + 1;
    if (self->atoms_cap <= 0x04000000u && self->atoms_cap * 16u > str_need) {
        str_need = self->atoms_cap * 16u;
    }
    if (!module_grow(self, (void **)&self->str_pool, &self->str_cap, str_need, 1024, 1)) {
        return 0;
    }
    uint32_t off = self->str_len;
    if (len > 0) {
        memcpy(&self->str_pool[off], s, (size_t)len);
    }
    self->str_pool[off + len] = 0;
    self->str_len += len + 1;
    uint32_t id = self->atoms_len;
    AtomEntry atom = {0};
    atom.off = off;
    atom.len = len;
    atom.hash = h;
    self->atoms[id] = atom;
    self->atoms_len += 1;
    if ((self->atoms_len + 1) * 2 > self->atom_ht_cap) {
        uint32_t ncap = self->atom_ht_cap == 0 ? 128 : self->atom_ht_cap * 2;
        while (ncap < (self->atoms_len + 1) * 2) {
            ncap *= 2;
        }
        module_atom_ht_rehash(self, ncap);
    } else if (self->atom_ht != NULL) {
        uint32_t mask = self->atom_ht_cap - 1;
        uint32_t slot = h & mask;
        while (self->atom_ht[slot] != 0xFFFFFFFFu) {
            slot = (slot + 1) & mask;
        }
        self->atom_ht[slot] = id;
    }
    return id;
}

XJS_LOCAL uint32_t module_intern_cstr(SharedModule *self, StrView s) {
    return module_intern_atom(self, s.ptr, (uint32_t)s.len);
}

XJS_LOCAL const uint8_t *module_atom_ptr(const SharedModule *self, uint32_t atom_id) {
    AtomEntry *a = &self->atoms[atom_id];
    return &self->str_pool[a->off];
}

XJS_LOCAL uint32_t module_atom_len(const SharedModule *self, uint32_t atom_id) {
    return self->atoms[atom_id].len;
}

XJS_LOCAL uint32_t module_add_const(SharedModule *self, JsVal v) {
    for (uint32_t i = 0; i < self->consts_len; i++) {
        if (self->consts[i] == v) {
            return i;
        }
    }
    return module_append_const(self, v);
}

XJS_LOCAL uint32_t module_append_const(SharedModule *self, JsVal v) {
    if (!module_grow(self, (void **)&self->consts, &self->consts_cap, self->consts_len + 1, 64, sizeof(uint64_t))) {
        return 0;
    }
    uint32_t idx = self->consts_len;
    self->consts[idx] = v;
    self->consts_len += 1;
    return idx;
}

XJS_LOCAL uint32_t module_emit(SharedModule *self, uint32_t ins) {
    if (!module_grow(self, (void **)&self->code, &self->code_cap, self->code_len + 1, 256, sizeof(uint32_t))) {
        return 0;
    }
    uint32_t idx = self->code_len;
    self->code[idx] = ins;
    self->code_len += 1;
    return idx;
}

XJS_LOCAL uint32_t module_add_ic_atom(SharedModule *self, uint32_t atom_id) {
    if (!module_grow(self, (void **)&self->ic_atoms, &self->ic_cap, self->ic_total + 1, 64, sizeof(uint32_t))) {
        return 0;
    }
    uint32_t idx = self->ic_total;
    self->ic_atoms[idx] = atom_id;
    self->ic_total += 1;
    return idx;
}

XJS_LOCAL uint32_t module_add_upval_desc(SharedModule *self, uint8_t is_local, uint8_t index) {
    if (!module_grow(self, (void **)&self->upvals, &self->upvals_cap, self->upvals_len + 1, 32, sizeof(UpvalDesc))) {
        return 0;
    }
    uint32_t idx = self->upvals_len;
    UpvalDesc record = {0};
    record.is_local = is_local;
    record.index = index;
    record.pad = 0;
    self->upvals[idx] = record;
    self->upvals_len += 1;
    return idx;
}

XJS_LOCAL uint32_t module_add_proto(SharedModule *self, uint32_t name_atom, uint8_t arity, uint16_t flags) {
    FnProto p = {0};
    p.name_atom = name_atom;
    p.arity = arity;
    p.flags = flags;
    if (!module_grow(self, (void **)&self->protos, &self->protos_cap, self->protos_len + 1, 16, sizeof(FnProto))) {
        return 0;
    }
    uint32_t idx = self->protos_len;
    self->protos[idx] = p;
    self->protos_len += 1;
    return idx;
}

XJS_LOCAL uint16_t module_intern_global(SharedModule *self, uint32_t atom_id) {
    for (uint32_t i = 0; i < self->globals_len; i++) {
        if (self->global_atoms[i] == atom_id) {
            return (uint16_t)i;
        }
    }
    if (!module_grow(self, (void **)&self->global_atoms, &self->globals_cap, self->globals_len + 1, 32, sizeof(uint32_t))) {
        return 0;
    }
    uint32_t idx = self->globals_len;
    self->global_atoms[idx] = atom_id;
    self->globals_len += 1;
    return (uint16_t)idx;
}

XJS_LOCAL int32_t module_find_global(const SharedModule *self, uint32_t atom_id) {
    for (uint32_t i = 0; i < self->globals_len; i++) {
        if (self->global_atoms[i] == atom_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

XJS_LOCAL size_t module_byte_footprint(const SharedModule *self) {
    return (size_t)self->code_len * sizeof(uint32_t) + (size_t)self->consts_len * sizeof(uint64_t) +
           (size_t)self->str_len + (size_t)self->atoms_len * sizeof(AtomEntry) +
           (size_t)self->protos_len * sizeof(FnProto) + (size_t)self->upvals_len * sizeof(UpvalDesc) +
           (size_t)self->ic_total * sizeof(uint32_t) + (size_t)self->globals_len * sizeof(uint32_t);
}

XJS_LOCAL void xjb_header(const SharedModule *m, uint32_t *hdr) {
    hdr[0] = XJB_MAGIC;
    // Emit the oldest format that describes all instructions in the module.
    for (uint32_t i = 0; i < m->code_len; i++) {
        uint8_t op = dec_op(m->code[i]);
        if (op >= OP_DEL_GLOBAL) {
            hdr[0] = XJBB_MAGIC;
            break;
        }
        if (op >= OP_TEMPLATE) {
            hdr[0] = XJBA_MAGIC;
        }
        if (hdr[0] == XJBA_MAGIC) {
            continue;
        }
        if (op >= OP_TO_OBJECT) {
            hdr[0] = XJB9_MAGIC;
        }
        if (hdr[0] == XJB9_MAGIC) {
            continue;
        }
        if (op >= OP_ITER_TAKE) {
            hdr[0] = XJB8_MAGIC;
        }
        if (hdr[0] == XJB8_MAGIC) {
            continue;
        }
        if (op >= OP_GEN_START || op == OP_YIELD) {
            hdr[0] = XJB7_MAGIC;
        }
        if (hdr[0] == XJB7_MAGIC) {
            continue;
        }
        if (op >= OP_PRIVATE_KEY) {
            hdr[0] = XJB6_MAGIC;
        }
        if (hdr[0] == XJB6_MAGIC) {
            continue;
        }
        if (op >= OP_CHECK_BINDING || (op >= OP_GET_PRIV && op <= OP_HAS_PRIV)) {
            hdr[0] = XJB5_MAGIC;
        }
        if (op == OP_JS_ADDI && hdr[0] == XJB_MAGIC) {
            hdr[0] = XJB4_MAGIC;
        }
    }
    for (uint32_t i = 0; i < m->protos_len; i++) {
        if (hdr[0] >= XJB5_MAGIC) {
            break;
        }
        if ((m->protos[i].flags & FN_FLAG_STRICT) != 0) {
            hdr[0] = XJB5_MAGIC;
            break;
        }
    }
    for (uint32_t i = 0; i < m->upvals_len && hdr[0] < XJB6_MAGIC; i++) {
        if (m->upvals[i].is_local == CAPTURE_CONTEXT) {
            hdr[0] = XJB6_MAGIC;
        }
    }
    if (hdr[0] < XJB6_MAGIC && m->entry_proto < m->protos_len &&
        (m->protos[m->entry_proto].flags & FN_FLAG_MODULE) != 0) {
        hdr[0] = XJB6_MAGIC;
    }
    hdr[1] = m->entry_proto;
    hdr[2] = m->code_len;
    hdr[3] = m->consts_len;
    hdr[4] = m->str_len;
    hdr[5] = m->atoms_len;
    hdr[6] = m->protos_len;
    hdr[7] = m->upvals_len;
    hdr[8] = m->ic_total;
    hdr[9] = m->globals_len;
}

// XJB3 through XJBB store only fixed-width records. Never serialize a VM
// pointer or a host-sized length. The wire layout is little-endian.
_Static_assert(sizeof(JsVal) == 8, "XJB value size");
_Static_assert(sizeof(AtomEntry) == 12, "XJB atom size");
_Static_assert(sizeof(FnProto) == 28 && offsetof(FnProto, flags) == 26, "XJB prototype layout");
_Static_assert(sizeof(UpvalDesc) == 4, "XJB capture size");

#if !defined(XJS_ASTER_EMBED)
static bool xjb_write_array(FILE *stream, const void *data, size_t width, uint32_t n) {
    return n == 0 || fwrite(data, width, n, stream) == n;
}

static bool xjb_write(const SharedModule *m, FILE *stream) {
    if (m->images) return false;
    uint32_t header[10];
    xjb_header(m, header);
    return fwrite(header, sizeof(header), 1, stream) == 1 &&
           xjb_write_array(stream, m->code, sizeof(*m->code), m->code_len) &&
           xjb_write_array(stream, m->consts, sizeof(*m->consts), m->consts_len) &&
           xjb_write_array(stream, m->str_pool, sizeof(*m->str_pool), m->str_len) &&
           xjb_write_array(stream, m->atoms, sizeof(*m->atoms), m->atoms_len) &&
           xjb_write_array(stream, m->protos, sizeof(*m->protos), m->protos_len) &&
           xjb_write_array(stream, m->upvals, sizeof(*m->upvals), m->upvals_len) &&
           xjb_write_array(stream, m->ic_atoms, sizeof(*m->ic_atoms), m->ic_total) &&
           xjb_write_array(stream, m->global_atoms, sizeof(*m->global_atoms), m->globals_len);
}

XJS_LOCAL bool xjb_save(const SharedModule *m, const char *path) {
    if (m->images) return false;
    FILE *stream = fopen(path, "wb");
    if (!stream) return false;
    bool ok = xjb_write(m, stream);
    return fclose(stream) == 0 && ok;
}

static void *xjb_read_array(FILE *stream, uint32_t n, size_t width) {
    if (!n || n > SIZE_MAX / width) return NULL;
    void *data = malloc(n * width);
    if (data && fread(data, width, n, stream) != n) {
        free(data);
        return NULL;
    }
    return data;
}

static bool xjb_read(SharedModule *out, FILE *stream) {
    uint32_t h[10];
    if (fread(h, sizeof(h), 1, stream) != 1) return false;
    switch (h[0]) {
        case XJB_MAGIC:
        case XJB4_MAGIC:
        case XJB5_MAGIC:
        case XJB6_MAGIC:
        case XJB7_MAGIC:
        case XJB8_MAGIC:
        case XJB9_MAGIC:
        case XJBA_MAGIC:
        case XJBB_MAGIC:
            break;
        default:
            return false;
    }
    if (h[1] >= h[6] || !h[2]) return false;
    SharedModule m = {
        .entry_proto = h[1], .legacy_private_keys = h[0] < XJB5_MAGIC, .legacy_generators = h[0] < XJB7_MAGIC};
    m.code_len = m.code_cap = h[2];
    m.consts_len = m.consts_cap = h[3];
    m.str_len = m.str_cap = h[4];
    m.atoms_len = m.atoms_cap = h[5];
    m.protos_len = m.protos_cap = h[6];
    m.upvals_len = m.upvals_cap = h[7];
    m.ic_total = m.ic_cap = h[8];
    m.globals_len = m.globals_cap = h[9];

    m.code = xjb_read_array(stream, m.code_len, sizeof(*m.code));
    if (!m.code) goto fail;
    m.consts = xjb_read_array(stream, m.consts_len, sizeof(*m.consts));
    if (m.consts_len && !m.consts) goto fail;
    m.str_pool = xjb_read_array(stream, m.str_len, sizeof(*m.str_pool));
    if (m.str_len && !m.str_pool) goto fail;
    m.atoms = xjb_read_array(stream, m.atoms_len, sizeof(*m.atoms));
    if (m.atoms_len && !m.atoms) goto fail;
    m.protos = xjb_read_array(stream, m.protos_len, sizeof(*m.protos));
    if (!m.protos) goto fail;
    m.upvals = xjb_read_array(stream, m.upvals_len, sizeof(*m.upvals));
    if (m.upvals_len && !m.upvals) goto fail;
    m.ic_atoms = xjb_read_array(stream, m.ic_total, sizeof(*m.ic_atoms));
    if (m.ic_total && !m.ic_atoms) goto fail;
    m.global_atoms = xjb_read_array(stream, m.globals_len, sizeof(*m.global_atoms));
    if (m.globals_len && !m.global_atoms) goto fail;
    *out = m;
    return true;
fail:
    module_destroy(&m);
    return false;
}

XJS_LOCAL bool xjb_load(SharedModule *m, const char *path) {
    FILE *stream = fopen(path, "rb");
    if (!stream) return false;
    bool ok = xjb_read(m, stream);
    fclose(stream);
    return ok;
}
#endif
