/*
 * XJS Engine
 * src/core/mem.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_MEM_H
#define XJS_CORE_MEM_H

struct XjsMem {
    XjsAllocOps ops;
    size_t limit; // 0 => unlimited
    size_t live_bytes;
    size_t peak_bytes;
    bool oom;
};

XJS_LOCAL void *mem_alloc(XjsMem *self, size_t size);
XJS_LOCAL void *mem_zalloc(XjsMem *self, size_t size);
XJS_LOCAL void *mem_realloc_sized(XjsMem *self, void *ptr, size_t old_size, size_t new_size);
XJS_LOCAL void *mem_try_shrink(XjsMem *self, void *ptr, uint32_t old_cap, uint32_t new_cap, size_t stride);
XJS_LOCAL void mem_free_sized(XjsMem *self, void *ptr, size_t old_size);

#endif
