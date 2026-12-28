// XJS Engine
// include/xjs_build.h    2026-12-28
//  ______     __  __     ______     ______     __     __
// /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
// \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
//  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
//   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
//
// @link    : https://github.com/shezw/xjs
// @author  : shezw
// @email   : hello@shezw.com

#ifndef XJS_BUILD_H
#define XJS_BUILD_H

/* Set only when compiling the standalone bytecode interpreter. All other
 * builds retain the per-isolate JIT, mutable module and embedding hooks. */
static inline int xjs_runtime_only(void) {
#ifdef XJS_RUNTIME_ONLY
    return 1;
#else
    return 0;
#endif
}

#endif
