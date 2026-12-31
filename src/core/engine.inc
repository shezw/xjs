/*
 * XJS Engine
 * src/core/engine.inc    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

// Keep the hot interpreter and its helpers in one translation unit.
#define XJS_AMALGAMATION 1
#include "internal.h"

#include "value.c"
#include "utf16.c"
#include "bytecode.c"
#include "mem.c"
#if defined(ESP_PLATFORM) && defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("Os")
#endif
#include "bigint.c"
#if defined(ESP_PLATFORM) && defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
#include "heap.c"
#if defined(ESP_PLATFORM) && defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("Os")
#endif
#include "json.c"
#include "regexp.c"
#if defined(ESP_PLATFORM) && defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
#include "vm.c"
#if defined(ESP_PLATFORM) && defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("O2")
#endif
#if !defined(XJS_RUNTIME_ONLY)
#include "compiler.c"
#endif
#if defined(ESP_PLATFORM) && defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#pragma GCC push_options
#pragma GCC optimize("Os")
#endif
#if defined(XJS_EMBED)
#include "xjb.c"
#endif
#if defined(XJS_MODULE_LOADER)
#include "module_loader.c"
#endif
#if defined(XJS_ARM64)
#include "jit_arm64.c"
#endif
#if defined(XJS_ARM32)
#include "jit_arm32.c"
#endif
#if !defined(XJS_RUNTIME_ONLY)
#include "backend.c"
#endif
#if defined(ESP_PLATFORM) && defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
#if defined(XJS_EMBED)
#include "api.c"
#endif
#if defined(XJS_CLI)
#include "worker.c"
#endif
