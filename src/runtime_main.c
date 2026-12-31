/*
 * XJS Engine
 * src/runtime_main.c    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#define XJS_RUNTIME_ONLY 1
#include "core/engine.inc"

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: xjs-rt <module.xjb>\n");
        return 1;
    }
    SharedModule module = {0};
    if (!xjb_load(&module, argv[1])) {
        fprintf(stderr, "Failed to load %s\n", argv[1]);
        return 1;
    }
    int status = 1;
    VmIsolate *vm = standalone_isolate(&module);
    if (vm) {
        JsVal value = vm_run(vm);
        status = vm_finish_script(vm);
        if (!status && value != JS_UNDEFINED) vm_print_val(vm, value);
        destroy_standalone(vm);
    }
    module_destroy(&module);
    return status;
}
