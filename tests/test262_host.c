/*
 * XJS Engine
 * tests/test262_host.c    2026-12-28
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 *
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

// One process and one fresh standard-library VM per Test262 variant.
// Never wrap the test in a function or combine it with the harness.
#include "xjs.h"
#include "xjs_build.h"
#include "xjs_stdlib.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Test-only statuses in addition to XjsStatus. */
enum { RESOLUTION = 6, HARNESS = 7, PENDING = 13 };
extern int32_t test262_entry(XjsVm *vm, const char *path, bool check_only, const char *script, uint32_t len);

static XjsVal host_print(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    (void)data;
    (void)self;
    XjsVal value = xjs_to_string(vm, argc ? argv[0] : xjs_undefined());
    size_t len = 0;
    const char *text = xjs_as_cstr(vm, value, &len);
    if (text) fwrite(text, 1, len, stdout);
    putchar('\n');
    fflush(stdout);
    return xjs_undefined();
}

/* $262.evalScript uses ScriptEvaluation. An indirect eval creates
   configurable var bindings and would give misleading test results. */
static XjsVal host_eval_script(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    (void)data;
    (void)self;
    XjsVal result = xjs_undefined();
    size_t len = 0;
    const char *src = argc ? xjs_as_cstr(vm, argv[0], &len) : NULL;
    if (!src || !len) return result;
    /* Parsing can relocate the atom that owns the source string. */
    char *copy = xjs_stdlib_resize(vm, NULL, 0, len);
    if (!copy) return result;
    memcpy(copy, src, len);
    XjsStatus status = xjs_eval(vm, copy, len, &result);
    xjs_stdlib_resize(vm, copy, len, 0);
    if (status == XJS_ERR_SYNTAX) {
        const char *msg = xjs_last_error_msg(vm);
        XjsVal text = xjs_string(vm, msg, strlen(msg)), error;
        XjsVal ctor = xjs_error_constructor(vm, "SyntaxError");
        if (xjs_construct(vm, ctor, 1, &text, &error) == XJS_OK) xjs_throw(vm, error);
    }
    return result;
}

static XjsVal host_detach(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    (void)data;
    (void)self;
    xjs_detach_array_buffer(vm, argc ? argv[0] : xjs_undefined());
    return xjs_undefined();
}

static XjsVal host_gc(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *argv) {
    (void)data;
    (void)self;
    (void)argc;
    (void)argv;
    xjs_gc_collect(vm);
    return xjs_undefined();
}

static bool binding(XjsVm *vm, const char *name, XjsVal value) {
    return xjs_set_global(vm, name, value) &&
        xjs_obj_define_prop(vm, xjs_global_object(vm), xjs_string(vm, name, strlen(name)),
            XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE, value, xjs_undefined(), xjs_undefined());
}

static int script(XjsVm *vm, const char *path, bool strict, bool check_only, bool entry) {
    static const char prefix[] = "\"use strict\";\n";
    const size_t start = strict ? sizeof(prefix) - 1 : 0;
    FILE *fp = fopen(path, "rb");
    if (!fp) return XJS_ERR_IO;
    int status = XJS_ERR_IO;
    long size;
    if (fseek(fp, 0, SEEK_END) || (size = ftell(fp)) < 0 ||
        (unsigned long)size > UINT32_MAX - sizeof(prefix) || fseek(fp, 0, SEEK_SET))
        goto out;
    size_t len = start + (size_t)size;
    char *text = malloc(len + 1);
    if (!text) {
        status = XJS_ERR_OOM;
        goto out;
    }
    memcpy(text, prefix, start);
    if (fread(text + start, 1, (size_t)size, fp) == (size_t)size) {
        text[len] = '\0';
        XjsVal result;
        if (check_only)
            status = xjs_compile_script(vm, text, len, &result);
        else if (entry)
            status = test262_entry(vm, path, false, text, (uint32_t)len);
        else
            status = xjs_eval(vm, text, len, &result);
    }
    free(text);
out:
    fclose(fp);
    return status;
}

static void error_details(XjsVm *vm) {
    XjsVal error = xjs_get_exception(vm);
    xjs_pin(vm, error);
    xjs_clear_exception(vm);
    const char *name = "<thrown>";
    XjsVal message = error;
    if (xjs_is_object(error)) {
        // A string or a plain object with a matching .name is not a TypeError.
        static const char *const types[] = {
            "Test262Error", "TypeError", "RangeError", "ReferenceError", "SyntaxError",
            "EvalError", "URIError", "AggregateError", "Error"
        };
        XjsVal ctor = xjs_obj_get(vm, error, "constructor");
        for (size_t i = 0; i < sizeof(types) / sizeof(*types); ++i) {
            XjsVal expected = xjs_get_global(vm, types[i]);
            if (xjs_is_function(expected) && xjs_strict_eq(vm, expected, ctor)) {
                name = types[i];
                break;
            }
        }
        message = xjs_obj_get(vm, error, "message");
    }
    fprintf(stderr, "Uncaught %s", name);
    size_t n = 0;
    const char *s = xjs_as_cstr(vm, message, &n);
    if (s) fprintf(stderr, ": %.*s", (int)(n < 512 ? n : 512), s);
    fputc('\n', stderr);
    xjs_unpin(vm, error);
}

static int run(XjsVm *vm, int argc, char **argv, bool module, bool strict, bool check_only) {
    xjs_install_stdlib(vm);
    XjsVal env = xjs_new_object(vm);
    if (!binding(vm, "$262", env) ||
        !xjs_obj_set(vm, env, "global", xjs_global_object(vm)) ||
        !xjs_obj_set(vm, env, "evalScript", xjs_new_native_function(vm, host_eval_script, NULL)) ||
        !xjs_obj_set(vm, env, "detachArrayBuffer", xjs_new_native_function(vm, host_detach, NULL)) ||
        !xjs_obj_set(vm, env, "gc", xjs_new_native_function(vm, host_gc, NULL)) ||
        !binding(vm, "print", xjs_new_native_function(vm, host_print, NULL)))
        return HARNESS;

    for (int i = 1; i < argc; ++i) {
        int status = script(vm, argv[i], false, false, false);
        if (status != XJS_OK) {
            fprintf(stderr, "Harness %s (status %d): %s\n", argv[i], status, xjs_last_error_msg(vm));
            if (status == XJS_ERR_EXCEPTION) error_details(vm);
            return HARNESS;
        }
    }
    int status = module ? test262_entry(vm, argv[0], check_only, NULL, 0)
                        : script(vm, argv[0], strict, check_only, true);
    if (status == XJS_OK && !check_only) status = xjs_drain_microtasks(vm);
    XjsStats stats;
    xjs_stats(vm, &stats);
    if (stats.oom_triggered) status = XJS_ERR_OOM;
    switch (status) {
        case XJS_OK: break;
        case XJS_ERR_SYNTAX:
        case RESOLUTION: fprintf(stderr, "%s\n", xjs_last_error_msg(vm)); break;
        case XJS_ERR_EXCEPTION: error_details(vm); break;
        case XJS_ERR_OOM: fprintf(stderr, "Out of memory\n"); break;
        case PENDING: fprintf(stderr, "Top-level await still pending\n"); break;
        default: fprintf(stderr, "Host error %d loading %s\n", status, argv[0]); break;
    }
    return status;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--build-info")) {
        printf("XJS C11 pointer_bits=%zu jit=%s\n", sizeof(void *) * 8, xjs_build_backend());
        return 0;
    }
    bool strict = false, module = false, check_only = false, no_jit = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; ++i) {
        if (!strcmp(argv[i], "--strict")) strict = true;
        else if (!strcmp(argv[i], "--module")) module = true;
        else if (!strcmp(argv[i], "--check")) check_only = true;
        else if (!strcmp(argv[i], "--no-jit")) no_jit = true;
        else return XJS_ERR_INVALID;
    }
    if (i == argc || (strict && module)) {
        fprintf(stderr, "Usage: test262-host [--strict|--module] [--check] [--no-jit] test [harness...]\n");
        return XJS_ERR_INVALID;
    }
    XjsConfig cfg = { .memory_limit = 8 * 1024 * 1024 };
    XjsVm *vm = xjs_vm_create(&cfg);
    if (!vm) return XJS_ERR_OOM;
    if (no_jit) xjs_set_jit_enabled(vm, false);
    int status = run(vm, argc - i, argv + i, module, strict, check_only);
    xjs_vm_destroy(vm);
    return status;
}
