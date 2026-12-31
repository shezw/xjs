/*
 * XJS Engine
 * src/core/mem.c    2026-12-30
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

// All sizes include only storage requested from the allocator. A failed
// resize must leave the old block and its accounting intact.
static bool mem_can_grow(XjsMem *m, size_t bytes) {
    size_t budget = m->limit ? m->limit : SIZE_MAX;
    if (m->live_bytes > budget || bytes > budget - m->live_bytes) {
        m->oom = true;
        return false;
    }
    return true;
}

static void mem_account(XjsMem *m, size_t bytes) {
    m->live_bytes += bytes;
    if (m->live_bytes > m->peak_bytes) m->peak_bytes = m->live_bytes;
}

static void mem_release_bytes(XjsMem *m, size_t bytes) {
    m->live_bytes = m->live_bytes >= bytes ? m->live_bytes - bytes : 0;
}

XJS_LOCAL void *mem_alloc(XjsMem *m, size_t bytes) {
    if (!bytes || !mem_can_grow(m, bytes)) return NULL;
    void *ptr = m->ops.alloc ? m->ops.alloc(m->ops.opaque, bytes) : malloc(bytes);
    if (!ptr) {
        m->oom = true;
        return NULL;
    }
    mem_account(m, bytes);
    return ptr;
}

XJS_LOCAL void *mem_zalloc(XjsMem *m, size_t bytes) {
    void *ptr = mem_alloc(m, bytes);
    if (ptr) memset(ptr, 0, bytes);
    return ptr;
}

XJS_LOCAL void mem_free_sized(XjsMem *m, void *ptr, size_t bytes) {
    if (!ptr) return;
    if (m->ops.free)
        (m->ops.free)(m->ops.opaque, ptr, bytes);
    else
        free(ptr);
    mem_release_bytes(m, bytes);
}

XJS_LOCAL void *mem_realloc_sized(XjsMem *m, void *ptr, size_t old_size, size_t new_size) {
    if (!ptr) return mem_alloc(m, new_size);
    if (!new_size) {
        mem_free_sized(m, ptr, old_size);
        return NULL;
    }
    if (new_size > old_size && !mem_can_grow(m, new_size - old_size)) return NULL;
    void *next =
        m->ops.realloc ? (m->ops.realloc)(m->ops.opaque, ptr, old_size, new_size) : realloc(ptr, new_size);
    if (!next) {
        m->oom = true;
        return NULL;
    }
    if (new_size >= old_size)
        mem_account(m, new_size - old_size);
    else
        mem_release_bytes(m, old_size - new_size);
    return next;
}

// An optional shrink may fail without turning a successful collection into
// an allocation failure. Preserve an earlier failure.
XJS_LOCAL void *mem_try_shrink(XjsMem *m, void *ptr, uint32_t old_cap, uint32_t new_cap, size_t stride) {
    if (m->oom || !new_cap || new_cap >= old_cap) return NULL;
    void *next = mem_realloc_sized(m, ptr, old_cap * stride, new_cap * stride);
    if (!next) m->oom = false;
    return next;
}
