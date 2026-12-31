/*
 * XJS Engine
 * bench/esp32s3/main/qjs_esp_compat.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_QJS_ESP_COMPAT_H
#define XJS_QJS_ESP_COMPAT_H

/* Force-included only when compiling upstream QuickJS on ESP-IDF (newlib / Xtensa)
 * so upstream bench/quickjs/quickjs.c remains unmodified. */
#include <malloc.h>
#include <pthread.h>
#include <time.h>

#if defined(ESP_PLATFORM)
/* ESP-IDF pthread condition variables do not expose pthread_condattr_setclock. */
static inline int xjs_esp_condattr_setclock_noop(pthread_condattr_t *attr, clockid_t clk) {
    (void)attr;
    (void)clk;
    return 0;
}
#define pthread_condattr_setclock(attr, clk) xjs_esp_condattr_setclock_noop((attr), (clk))
#endif

#endif /* XJS_QJS_ESP_COMPAT_H */
