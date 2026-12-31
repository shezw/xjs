/*
 * XJS Engine
 * src/core/backend.c    2026-12-30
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

#if !defined(XJS_RUNTIME_ONLY)
XJS_LOCAL void vm_attach_backend(VmIsolate *iso, bool arm32_only) {
#if defined(XJS_ARM64)
    if (arm32_only) return;
    void *ctx = jit_arm64_create();
    if (ctx) vm_attach_jit(iso, ctx, jit_arm64_dispatch, jit_arm64_destroy);
#elif defined(XJS_ARM32)
    (void)arm32_only;
    void *ctx = jit_arm32_create();
    if (ctx) vm_attach_jit(iso, ctx, jit_arm32_dispatch, jit_arm32_destroy);
#else
    (void)iso;
    (void)arm32_only;
#endif
}
#endif
