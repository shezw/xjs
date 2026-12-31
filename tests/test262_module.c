/*
 * XJS Engine
 * tests/test262_module.c    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

// Only this test host links the file loader into the embedded engine.
#define XJS_EMBED         1
#define XJS_MODULE_LOADER 1
#include "core/engine.inc"

int32_t test262_entry(XjsVm *vm, const char *path, bool check_only, const char *script, uint32_t len) {
    ModuleLoader loader = {0};
    loader_set_defaults(&loader);
    loader.runtime_lookup = true;
    loader.regexp_driver = vm->iso.regexp_driver;
    int status;
    if (script && !loader_needs_loader(&loader, path, (const uint8_t *)script, len, true)) {
        status = xjs_eval(vm, script, len, NULL);
        goto done;
    }
    if (!loader_compile_entry(&loader, &vm->mod, path, (const uint8_t *)script, len)) {
        memcpy(vm->last_err, loader.err_msg, sizeof(vm->last_err));
        status = loader.resolution_error ? 6 : XJS_ERR_SYNTAX;
        goto done;
    }
    if (check_only) {
        status = XJS_OK;
        goto done;
    }

    vm_sync_module(&vm->iso, &vm->mod);
    if (vm->iso.heap.mem.oom) {
        status = XJS_ERR_OOM;
        goto done;
    }
    loader_attach(&loader, &vm->iso);
    vm_run(&vm->iso);
    if (vm->iso.heap.mem.oom)
        status = XJS_ERR_OOM;
    else if (vm->iso.has_exception)
        status = XJS_ERR_EXCEPTION;
    else if (vm->iso.module_pending)
        status = 13;
    else if (vm->iso.has_error)
        status = XJS_ERR_INVALID;
    else
        status = xjs_drain_microtasks(vm);
    loader_detach(&loader);
done:
    loader_destroy(&loader);
    return status;
}
