/*
 * XJS Engine
 * src/core/xjb.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_XJB_MEMORY_H
#define XJS_CORE_XJB_MEMORY_H

XJS_LOCAL XjsStatus xjb_encode(const SharedModule *m, uint8_t **out, size_t *size);
XJS_LOCAL void *reserve(void *old, uint32_t *cap, uint32_t need, size_t width);
XJS_LOCAL XjsStatus xjb_link(SharedModule *m, const uint8_t *data, size_t size, bool rom, uint32_t *entry);

#endif
