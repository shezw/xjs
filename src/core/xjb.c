/*
 * XJS Engine
 * src/core/xjb.c    2026-12-30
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

#if defined(XJS_EMBED)
static bool compatible(void) {
    uint32_t one = 1;
    return *((uint8_t *)&one) == 1 && sizeof(FnProto) == 28 && sizeof(AtomEntry) == 12 &&
           sizeof(UpvalDesc) == 4 && sizeof(uint64_t) == 8;
}

static uint64_t image_size(const uint32_t *h) {
    return 40ull + 4ull * h[2] + 8ull * h[3] + h[4] + 12ull * h[5] + 28ull * h[6] + 4ull * h[7] + 4ull * h[8] +
           4ull * h[9];
}

static uint32_t append_bytes(uint8_t *dest, uint32_t pos, const void *src, uint32_t size) {
    if (size != 0) {
        memcpy(&dest[pos], src, (size_t)size);
    }
    return pos + size;
}

XJS_LOCAL XjsStatus xjb_encode(const SharedModule *m, uint8_t **out, size_t *size) {
    if (!compatible() || m->images != NULL) {
        return XJS_ERR_INVALID;
    }
    uint32_t h[10] = {0};
    xjb_header(m, h);
    // Keep the ordinary file format. A trailing NOP outside any function
    // aligns the first constant without extending executable ranges.
    h[2] += h[2] & 1u;
    uint64_t len = image_size(h);
    if (len > 0x7FFFFFFFull) {
        return XJS_ERR_OOM;
    }
    uint8_t *buf = malloc((size_t)len);
    if (buf == NULL) {
        return XJS_ERR_OOM;
    }
    uint32_t pos = append_bytes(buf, 0, h, 40);
    pos = append_bytes(buf, pos, m->code, m->code_len * 4);
    if (h[2] != m->code_len) {
        memset(&buf[pos], 0, 4);
        pos += 4;
    }
    pos = append_bytes(buf, pos, m->consts, h[3] * 8);
    pos = append_bytes(buf, pos, m->str_pool, h[4]);
    pos = append_bytes(buf, pos, m->atoms, h[5] * 12);
    pos = append_bytes(buf, pos, m->protos, h[6] * 28);
    pos = append_bytes(buf, pos, m->upvals, h[7] * 4);
    pos = append_bytes(buf, pos, m->ic_atoms, h[8] * 4);
    pos = append_bytes(buf, pos, m->global_atoms, h[9] * 4);
    *out = buf;
    *size = (size_t)pos;
    return XJS_OK;
}

// Reserve before publishing lengths. If one allocation fails, all
// existing code, constants and VM bindings remain addressable.
XJS_LOCAL void *reserve(void *old, uint32_t *cap, uint32_t need, size_t width) {
    if (need <= *cap) {
        return old;
    }
    uint32_t n = *cap == 0 ? 16u : *cap;
    while (n < need && n < 0x20000000u) {
        n *= 2;
    }
    if (n < need || (uint64_t)n * (uint64_t)width > 0x7FFFFFFFull) {
        return NULL;
    }
    void *p = realloc(old, (size_t)n * width);
    if (p != NULL) {
        *cap = n;
    }
    return p;
}

static bool prepare(SharedModule *m, const uint32_t *h, bool rom) {
    void *p = reserve(m->protos, &m->protos_cap, m->protos_len + h[6], sizeof(FnProto));
    if (p == NULL) {
        return false;
    }
    m->protos = (FnProto *)p;
    p = reserve(m->proto_images, &m->proto_images_cap, m->protos_len + h[6], sizeof(XjbImage *));
    if (p == NULL) {
        return false;
    }
    m->proto_images = (XjbImage **)p;
    if (h[7] != 0) {
        p = reserve(m->upvals, &m->upvals_cap, m->upvals_len + h[7], sizeof(UpvalDesc));
        if (p == NULL) {
            return false;
        }
        m->upvals = (UpvalDesc *)p;
    }
    if (h[8] != 0) {
        p = reserve(m->ic_atoms, &m->ic_cap, m->ic_total + h[8], 4);
        if (p == NULL) {
            return false;
        }
        m->ic_atoms = (uint32_t *)p;
    }
    if (h[9] != 0) {
        p = reserve(m->global_atoms, &m->globals_cap, m->globals_len + h[9], 4);
        if (p == NULL) {
            return false;
        }
        m->global_atoms = (uint32_t *)p;
    }
    p = reserve(m->atoms, &m->atoms_cap, m->atoms_len + h[5], sizeof(AtomEntry));
    if (p == NULL) {
        return false;
    }
    m->atoms = (AtomEntry *)p;
    if (rom && m->atoms_cap > m->rom_ptrs_cap) {
        uint32_t old_cap = m->rom_ptrs_cap;
        uint32_t new_cap = m->rom_ptrs_cap;
        p = reserve((void *)m->rom_ptrs, &new_cap, m->atoms_cap, sizeof(const char *));
        if (p == NULL) {
            return false;
        }
        m->rom_ptrs = (const char **)p;
        memset(&m->rom_ptrs[old_cap], 0, (size_t)(new_cap - old_cap) * sizeof(const char *));
        m->rom_ptrs_cap = new_cap;
    }
    uint32_t str_need = m->str_len + h[4];
    if (m->atoms_cap <= 0x04000000u && m->atoms_cap * 16u > str_need) {
        str_need = m->atoms_cap * 16u;
    }
    p = reserve(m->str_pool, &m->str_cap, str_need, 1);
    if (p == NULL) {
        return false;
    }
    m->str_pool = (uint8_t *)p;
    uint32_t slots = 128;
    while (slots <= (m->atoms_len + h[5]) * 2) {
        slots *= 2;
    }
    if (slots > m->atom_ht_cap) {
        module_atom_ht_rehash(m, slots);
    }
    return m->atom_ht_cap >= slots;
}

static uint32_t read32(const uint8_t *p) {
    uint32_t v = 0;
    memcpy(&v, p, 4);
    return v;
}

static bool valid_code(const XjbImage *img, const FnProto *f, const uint32_t *h) {
    if (f->name_atom >= h[5] || f->arity > f->max_regs || f->code_off >= h[2] || f->code_len == 0 ||
        f->code_len > h[2] - f->code_off || f->upval_base > h[7] || f->upval_count > h[7] - f->upval_base ||
        f->ic_base > h[8] || f->ic_count > h[8] - f->ic_base) {
        return false;
    }
    uint32_t end = f->code_off + f->code_len;
    for (uint32_t i = f->code_off; i < end; i++) {
        uint32_t ins = img->code[i];
        uint8_t op = dec_op(ins);
        uint32_t operand = (uint32_t)dec_bx(ins);
        if (op > OP_DEL_GLOBAL) {
            return false;
        }
        if (op == OP_CONST_HIGH) {
            if (i + 1 >= end) {
                return false;
            }
            i += 1;
            uint32_t low = img->code[i];
            op = dec_op(low);
            if (op != OP_LOADK && op != OP_LOAD_BIGINT && op != OP_TEMPLATE) {
                return false;
            }
            operand = (ins & 0xFFFF0000u) | low >> 16;
        }
        if (op == OP_LOADK || op == OP_LOAD_BIGINT || op == OP_TEMPLATE) {
            if (operand >= h[3]) {
                return false;
            }
            if (op == OP_TEMPLATE) {
                JsVal count = img->constants[operand];
                if (!val_is_i32(count) || val_as_u32(count) > (h[3] - operand - 1) / 2) {
                    return false;
                }
            }
        } else if (op == OP_GET_GLOBAL || op == OP_GET_GLOBAL_SAFE || op == OP_SET_GLOBAL ||
                   op == OP_DECLARE_GLOBAL || op == OP_INIT_GLOBAL || op == OP_DEL_GLOBAL) {
            if (operand >= h[9]) {
                return false;
            }
        } else if (op == OP_CLOSURE || op == OP_FRESH_CLOSURE) {
            if (operand >= h[6]) {
                return false;
            }
        } else if (op == OP_GET_UPVAL || op == OP_SET_UPVAL) {
            uint8_t slot = op == OP_GET_UPVAL ? dec_b(ins) : dec_a(ins);
            if (slot >= f->upval_count) {
                return false;
            }
        } else if (op == OP_CALL_DIRECT) {
            if (dec_b(ins) >= h[6]) {
                return false;
            }
        } else if (op == OP_GET_PROP || op == OP_SET_PROP || op == OP_DEL_PROP || op == OP_DEF_METHOD ||
                   op == OP_SUPER_METHOD || (op >= OP_DEF_STATIC && op <= OP_DEF_STATIC_SET) ||
                   (op >= OP_GET_PRIV && op <= OP_HAS_PRIV) || op == OP_DEF_CLASS_GET ||
                   op == OP_DEF_CLASS_SET) {
            if (dec_c(ins) >= f->ic_count) {
                return false;
            }
        } else if ((op >= OP_JMP && op <= OP_FOR_LT_INC) || op == OP_JMP_NOT_NULLISH ||
                   op == OP_JMP_NOT_UNDEF || op == OP_TRY_PUSH || op == OP_FINALLY_PUSH || op == OP_LEAVE) {
            int32_t dest = (int32_t)(i + 1) + dec_sbx(ins);
            if (dest < (int32_t)f->code_off || dest >= (int32_t)end) {
                return false;
            }
        }
    }
    return true;
}

static void discard_unlinked(XjbImage *img, const bool *linked) {
    if (!(*linked)) {
        image_release(img);
        free(img);
    }
}

// The compiler is the trusted producer. Check section boundaries and all
// relocation operands before adding any bindings to a live module.
XJS_LOCAL XjsStatus xjb_link(SharedModule *m, const uint8_t *data, size_t size, bool rom, uint32_t *entry) {
    if (!compatible() || size < 40 || size > 0x7ffffff0u) {
        return XJS_ERR_INVALID;
    }
    uint32_t h[10] = {0};
    memcpy(h, data, 40);
    if ((h[0] & 0xFFFFFFu) != (XJB_MAGIC & 0xFFFFFFu) ||
        !((h[0] >= XJB_MAGIC && h[0] <= XJB9_MAGIC) || h[0] == XJBA_MAGIC || h[0] == XJBB_MAGIC) ||
        image_size(h) != (uint64_t)size || h[1] >= h[6] || h[2] == 0 || h[5] < 11 || h[6] > 65535 ||
        m->protos_len > 65535 - h[6] || h[9] > 65535 || m->globals_len > 65535 - h[9] || h[4] > 0x20000000u ||
        m->str_len > 0x20000000u - h[4] || m->atoms_len > 0x10000000u - h[5] ||
        m->ic_total > 0x20000000u - h[8] || m->upvals_len > 0x20000000u - h[7] ||
        m->image_constants > 0x7FFFFFFFu - h[3]) {
        return XJS_ERR_INVALID;
    }
    XjbImage *img = calloc(1, sizeof(XjbImage));
    if (img == NULL) {
        return XJS_ERR_OOM;
    }
    bool linked = false;
    XjbImage *saved_img = img;
    const uint8_t *start = data;
    uint32_t const_pos = 40 + h[2] * 4;
    if (!rom || (((uintptr_t)data + const_pos) & 7u) != 0) {
        // Odd instruction counts occur in older files. Offset the start
        // by one word in that case, keeping both types naturally aligned.
        uint8_t *buf = malloc(size + 4);
        if (buf == NULL) {
            discard_unlinked(saved_img, &linked);
            return XJS_ERR_OOM;
        }
        img->storage = buf;
        uint8_t *dest = &buf[const_pos & 7];
        memcpy(dest, data, size);
        start = dest;
    }
    img->bytes = start;
    img->size = size;
    img->code = (const uint32_t *)&start[40];
    img->code_len = h[2];
    img->constants = (const uint64_t *)&start[const_pos];
    img->constants_len = h[3];
    img->version = h[0];
    img->atoms_len = h[5];
    img->proto_base = m->protos_len;
    img->entry = img->proto_base + h[1];
    img->template_top = 0xFFFFFFFFu - m->image_constants;
    const uint8_t *pool = &start[const_pos + 8 * h[3]];
    const uint8_t *atoms = &pool[h[4]];
    const uint8_t *protos = &atoms[h[5] * 12];
    const uint8_t *upvals = &protos[h[6] * 28];
    const uint8_t *ics = &upvals[h[7] * 4];
    const uint8_t *globals = &ics[h[8] * 4];
    uint32_t offset = 0;
    for (uint32_t i = 0; i < h[5]; i++) {
        AtomEntry atom = {0};
        memcpy(&atom, &atoms[i * 12], 12);
        if (atom.off != offset || offset >= h[4] || atom.len >= h[4] - offset || pool[offset + atom.len] != 0) {
            discard_unlinked(saved_img, &linked);
            return XJS_ERR_INVALID;
        }
        offset += atom.len + 1;
    }
    if (offset != h[4]) {
        discard_unlinked(saved_img, &linked);
        return XJS_ERR_INVALID;
    }
    for (uint32_t i = 0; i < h[3]; i++) {
        JsVal v = img->constants[i];
        if (val_is_num(v) || (v >= JS_UNDEFINED && v <= JS_HOLE_V)) {
            continue;
        }
        if (val_is_str(v) && (val_as_u32(v) & STR_SHARED_BIT) != 0 &&
            (val_as_u32(v) & ~STR_SHARED_BIT) < h[5]) {
            continue;
        }
        // The compiler can materialize the three preinstalled error constructors.
        if (val_is_class(v) && val_as_u32(v) <= (FUNC_CLASS_BIT | CLASS_ID_RANGEERROR)) {
            continue;
        }
        if (val_is_func(v)) {
            uint32_t id = val_as_u32(v);
            if (id < h[6] || (id >= FUNC_NATIVE_BIT && id <= (FUNC_NATIVE_BIT | NATIVE_MAP_CLEAR)) ||
                id == (FUNC_NATIVE_BIT | NATIVE_SET_PROTO)) {
                continue;
            }
        }
        discard_unlinked(saved_img, &linked);
        return XJS_ERR_INVALID;
    }
    for (uint32_t i = 0; i < h[8] + h[9]; i++) {
        if (read32(&ics[i * 4]) >= h[5]) {
            discard_unlinked(saved_img, &linked);
            return XJS_ERR_INVALID;
        }
    }
    for (uint32_t i = 0; i < h[6]; i++) {
        FnProto f = {0};
        memcpy(&f, &protos[i * 28], 28);
        if ((i == h[1] && f.upval_count != 0) || !valid_code(img, &f, h)) {
            discard_unlinked(saved_img, &linked);
            return XJS_ERR_INVALID;
        }
    }
    img->atoms = (uint32_t *)malloc((size_t)h[5] * 4);
    if (img->atoms == NULL) {
        discard_unlinked(saved_img, &linked);
        return XJS_ERR_OOM;
    }
    if (h[9] != 0) {
        img->globals = (uint16_t *)malloc((size_t)h[9] * 2);
        if (img->globals == NULL) {
            discard_unlinked(saved_img, &linked);
            return XJS_ERR_OOM;
        }
    }
    if (!prepare(m, h, rom)) {
        discard_unlinked(saved_img, &linked);
        return XJS_ERR_OOM;
    }
    const uint8_t *rom_pool = &data[const_pos + 8 * h[3]];
    for (uint32_t i = 0; i < h[5]; i++) {
        AtomEntry atom = {0};
        memcpy(&atom, &atoms[i * 12], 12);
        uint32_t id = module_intern_atom(m, &pool[atom.off], atom.len);
        img->atoms[i] = id;
        if (rom && m->rom_ptrs != NULL && id < m->rom_ptrs_cap && m->rom_ptrs[id] == NULL) {
            m->rom_ptrs[id] = (const char *)&rom_pool[atom.off];
        }
    }
    for (uint32_t i = 0; i < h[9]; i++) {
        img->globals[i] = module_intern_global(m, img->atoms[read32(&globals[i * 4])]);
    }
    for (uint32_t i = 0; i < h[8]; i++) {
        m->ic_atoms[m->ic_total + i] = img->atoms[read32(&ics[i * 4])];
    }
    if (h[7] != 0) {
        memcpy(&m->upvals[m->upvals_len], upvals, (size_t)h[7] * 4);
    }
    for (uint32_t i = m->proto_images_len; i < m->protos_len; i++) {
        m->proto_images[i] = NULL;
    }
    for (uint32_t i = 0; i < h[6]; i++) {
        FnProto *f = &m->protos[m->protos_len + i];
        memcpy(f, &protos[i * 28], 28);
        f->name_atom = img->atoms[f->name_atom];
        f->ic_base += m->ic_total;
        f->upval_base += m->upvals_len;
        m->proto_images[m->protos_len + i] = img;
    }
    img->next = m->images;
    m->images = img;
    m->protos_len += h[6];
    m->proto_images_len = m->protos_len;
    m->ic_total += h[8];
    m->upvals_len += h[7];
    m->image_constants += h[3];
    *entry = img->entry;
    linked = true;
    discard_unlinked(saved_img, &linked);
    return XJS_OK;
}
#endif
