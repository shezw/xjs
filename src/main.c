/*
 * XJS Engine
 * src/main.c    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#define XJS_CLI           1
#define XJS_MODULE_LOADER 1
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

static void check_result(bool ok, const char *reason) {
    if (!ok) {
        fprintf(stderr, "XJS check failed: %s\n", reason);
        exit(EXIT_FAILURE);
    }
}

#include "core/engine.inc"

static bool compile_str(SharedModule *m, StrView code) {
    Compiler c = {0};
    compiler_set_defaults(&c);
    if (!compiler_compile(&c, m, code.ptr, (uint32_t)code.len)) {
        printf("Compile error: %s\n", &c.err_msg[0]);
        module_destroy(m);
        return false;
    }
    return true;
}

static double eval_to_f64(StrView code) {
    SharedModule module;
    module_init(&module);
    check_result(compile_str(&module, code), "eval compile failed");
    VmIsolate *iso = standalone_isolate(&module);
    check_result(iso != NULL, "isolate allocation");
    iso->quiet_print = true;
    double number = val_as_f64(vm_run(iso));
    destroy_standalone(iso);
    module_destroy(&module);
    return number;
}

static int32_t run_selftest(void) {
    printf("[xjs selftest] 1. Arithmetic, scoping, control flow & recursion...\n");
    check_result(eval_to_f64(STR("let a = 10; let b = 32; a + b;")) == 42.0, "basic add");
    check_result(eval_to_f64(STR("let s = 0; for (let i = 0; i < 100; i++) { s += i; } s;")) == 4950.0,
                 "fused for loop");
    check_result(
        eval_to_f64(STR("function fib(n) { if (n < 2) return n; return fib(n - 1) + fib(n - 2); } fib(20);")) ==
            6765.0,
        "fib(20)");
    printf("[xjs selftest] 2. Objects, Shape transitions & Monomorphic IC...\n");
    StrView obj_js =
        STR("function makePoint(x, y) { return { x: x, y: y, vx: 1, vy: 2 }; } let p = makePoint(10, 20); for "
            "(let i = 0; i < 1000; i++) { p.x += p.vx; p.y += p.vy; } p.x + p.y;");
    SharedModule m_obj = {0};
    module_init(&m_obj);
    check_result(compile_str(&m_obj, obj_js), "compile obj_js");
    VmIsolate *iso_obj = standalone_isolate(&m_obj);
    if (iso_obj == NULL) {
        module_destroy(&m_obj);
        return 1;
    }
    iso_obj->track_ic = true;
    JsVal r_obj = vm_run(iso_obj);
    check_result(val_as_f64(r_obj) == 3030.0, "object IC result");
    check_result((iso_obj->ic_hits > 3900 && iso_obj->ic_misses <= 12), "monomorphic IC hit rate > 99%");
    printf("  -> result=%.0f, IC hits=%llu, IC misses=%llu (hit rate %.2f%%)\n", val_as_f64(r_obj),
           iso_obj->ic_hits, iso_obj->ic_misses,
           (double)iso_obj->ic_hits * 100.0 / (double)(iso_obj->ic_hits + iso_obj->ic_misses));
    destroy_standalone(iso_obj);
    module_destroy(&m_obj);
    printf("[xjs selftest] 3. Arrays, Sieve of Eratosthenes & floating-point Math.sqrt...\n");
    StrView sieve_js = STR("const N = 1000; let flags = []; for (let i = 0; i < N; i++) { flags.push(1); } let "
                           "count = 0; for (let i = 2; i < N; i++) { if (flags[i]) { count++; for (let j = i * "
                           "i; j < N; j += i) { flags[j] = 0; } } } count;");
    check_result(eval_to_f64(sieve_js) == 168.0, "primes under 1000 == 168");
    double sq = eval_to_f64(STR("Math.sqrt(144) + 0.5;"));
    check_result(fabs(sq - 12.5) < 1e-9, "Math.sqrt");
    printf("[xjs selftest] 4. AOT `.xjb` bytecode save/load roundtrip...\n");
    SharedModule m_aot = {0};
    module_init(&m_aot);
    check_result(compile_str(&m_aot, STR("function sq(x) { return x * x; } let acc = 0; for (let i = 1; i < "
                                         "11; i++) { acc += sq(i); } acc;")),
                 "compile aot");
    FILE *roundtrip = tmpfile();
    check_result(roundtrip && xjb_write(&m_aot, roundtrip), "save .xjb");
    module_destroy(&m_aot);
    SharedModule m_loaded = {0};
    check_result(fseek(roundtrip, 0, SEEK_SET) == 0 && xjb_read(&m_loaded, roundtrip), "load .xjb");
    fclose(roundtrip);
    VmIsolate *iso_loaded = standalone_isolate(&m_loaded);
    if (iso_loaded == NULL) {
        module_destroy(&m_loaded);
        return 1;
    }
    check_result(val_as_f64(vm_run(iso_loaded)) == 385.0, "loaded .xjb execution == 385");
    destroy_standalone(iso_loaded);
    module_destroy(&m_loaded);
    printf("[xjs selftest] 5. Multi-core SharedModule + Zero-Copy TransferBin handoff...\n");
    StrView bin_js = STR("let n = __bin_count(); let acc = 0.0; for (let i = 0; i < n; i++) { acc += "
                         "(__bin_field(i, 1) + __bin_field(i, 2)) * __bin_field(i, 3); } acc;");
    SharedModule m_bin = {0};
    module_init(&m_bin);
    check_result(compile_str(&m_bin, bin_js), "compile bin_js");
    BinHandoffReport brep = run_bin_zero_copy_handoff(&m_bin, 4, 10000);
    // Verify against exact C calculation
    double expected = 0.0;
    for (uint32_t gid = 0; gid < 40000u; gid++) {
        double x = (double)(gid & 255u) * 0.5;
        double y = (double)(gid >> 3 & 255u) * 0.25;
        expected += (x + y) * 1.5;
    }
    check_result(fabs(brep.total_sum - expected) < 1e-3, "zero-copy TransferBin exact sum");
    printf("  -> 4 workers x 10k records = %.2f (expected %.2f) OK!\n", brep.total_sum, expected);
    module_destroy(&m_bin);
    printf("[xjs selftest] 6. Lexical Closures, Shared Upvalues & Arrow Functions...\n");
    StrView clo_js =
        STR("function mk(start) { let x = start; const inc = () => { x += 2; return x; }; const add = d => { x "
            "+= d; return x; }; return { inc, add }; } let c = mk(10); c.inc() + c.add(5) + c.inc();");
    // 12 + 17 + 19 = 48
    check_result(eval_to_f64(clo_js) == 48.0, "shared mutable upvalue closure == 48");
    printf("[xjs selftest] 7. Native JSON.stringify / JSON.parse & Mark-Sweep GC Reclamation...\n");
    StrView json_gc_js = STR("let acc = 0; for (let k = 0; k < 200; k++) { let arr = []; for (let i = 0; i < "
                             "200; i++) { arr.push({ id: i, tag: 't-' + i }); } let s = JSON.stringify({ "
                             "items: arr }); let p = JSON.parse(s); acc += p.items[199].id; } acc;");
    SharedModule m_gc = {0};
    module_init(&m_gc);
    check_result(compile_str(&m_gc, json_gc_js), "compile json_gc_js");
    VmIsolate *iso_gc = standalone_isolate(&m_gc);
    if (iso_gc == NULL) {
        module_destroy(&m_gc);
        return 1;
    }
    JsVal r_gc = vm_run(iso_gc);
    check_result(val_as_f64(r_gc) == 39800.0, "JSON+GC result == 39800");
    check_result(iso_gc->heap.gc_runs > 0, "Mark-Sweep GC actually ran");
    printf("  -> result=%.0f, GC runs=%u, live_objs=%u, heap=%zu KB (reclaimed!)\n", val_as_f64(r_gc),
           iso_gc->heap.gc_runs, iso_gc->heap.live_objects, vm_byte_footprint(iso_gc) / 1024);
    destroy_standalone(iso_gc);
    module_destroy(&m_gc);
    printf("[xjs selftest] 8. Aster WORKLOAD_BRIDGE (200K JS->C native crossings)...\n");
    check_result(
        eval_to_f64(STR("let acc = 0; for (let i = 0; i < 200000; i++) acc = __native_inc(acc); acc;")) ==
            200000.0,
        "bridge 200k");
    printf("[xjs selftest] ALL PASSED!\n");
    return 0;
}

static void bench_single(StrView label, StrView code) {
    SharedModule m = {0};
    module_init(&m);
    check_result(compile_str(&m, code), "bench compile");
    VmIsolate *iso = standalone_isolate(&m);
    if (iso == NULL) {
        printf("Could not create XJS isolate\n");
        module_destroy(&m);
        return;
    }
    VmIsolate *saved_iso = iso;
    iso->quiet_print = true;
    uint64_t t0 = now_ns();
    JsVal res = vm_run(iso);
    uint64_t t1 = now_ns();
    double ms = (double)(t1 - t0) / 1e6;
    printf("  %-26s | %8.2f ms | result=%-14.4f | mod=%4zu B | iso=%5zu B | IC=%llu/%llu\n",
           (const char *)label.ptr, ms, val_as_f64(res), module_byte_footprint(&m), vm_byte_footprint(iso),
           iso->ic_hits, iso->ic_misses);
    destroy_standalone(saved_iso);
    module_destroy(&m);
}

static int32_t run_benchmarks(void) {
    printf(
        "=================================================================================================\n");
    printf(" XJS Phase-0 Core Prototype Benchmark Suite (64-bit NaN-boxing + Register VM + Monomorphic IC)\n");
    printf(
        "=================================================================================================\n");
    // 1. Tight integer loop (10,000,000 iterations)
    StrView loop_js = STR("let s = 0; for (let i = 0; i < 10000000; i++) { s += (i & 7); } s;");
    // 2. Recursive fib(32) (~7.0M calls)
    StrView fib_js = STR("function fib(n) { if (n < 2) return n; return fib(n - 1) + fib(n - 2); } fib(32);");
    // 3. Object property hot loop (2,000,000 iterations x 4 prop reads + 2 prop writes = 12M IC ops)
    StrView prop_js = STR("let p = { x: 0.0, y: 0.0, vx: 0.25, vy: 0.75 }; for (let i = 0; i < 2000000; i++) { "
                          "p.x += p.vx; p.y += p.vy; } p.x + p.y;");
    // 4. Sieve of Eratosthenes up to 200,000 (array allocation & indexed loop)
    StrView sieve_js = STR("const N = 200000; let flags = []; for (let i = 0; i < N; i++) { flags.push(1); } "
                           "let count = 0; for (let i = 2; i < N; i++) { if (flags[i]) { count++; for (let j = "
                           "i * i; j < N; j += i) { flags[j] = 0; } } } count;");
    // 5. Floating-point physics integration (1,000,000 steps on object particles)
    StrView physics_js =
        STR("let a = { x: 1.0, y: 2.0, vx: 0.01, vy: -0.02, m: 1.5 }; let b = { x: -1.5, y: 0.5, vx: -0.01, "
            "vy: 0.01, m: 2.0 }; let dt = 0.001; for (let i = 0; i < 1000000; i++) { let dx = a.x - b.x; let "
            "dy = a.y - b.y; let d2 = dx * dx + dy * dy + 0.01; let inv = dt / (d2 * Math.sqrt(d2)); a.vx -= "
            "dx * b.m * inv; a.vy -= dy * b.m * inv; b.vx += dx * a.m * inv; b.vy += dy * a.m * inv; a.x += "
            "a.vx * dt; a.y += a.vy * dt; b.x += b.vx * dt; b.y += b.vy * dt; } a.x + b.y;");
    printf("\n[1] Single-Core Execution:\n");
    bench_single(STR("tight_loop (10M)"), loop_js);
    bench_single(STR("fib(32) (~7M calls)"), fib_js);
    bench_single(STR("obj_ic_prop (2M x 6 ops)"), prop_js);
    bench_single(STR("sieve (200K)"), sieve_js);
    bench_single(STR("physics_f64 (1M steps)"), physics_js);
    // 2. Multi-Core SharedModule Scaling (1, 2, 4, 8 workers executing 8 total jobs of fib(30))
    printf("\n[2] Multi-Core Scaling (Shared Immutable Module, 0-copy bytecode/atoms, total work = 8 x "
           "fib(30)):\n");
    StrView mc_js = STR("function fib(n) { if (n < 2) return n; return fib(n - 1) + fib(n - 2); } fib(30);");
    SharedModule m_mc = {0};
    module_init(&m_mc);
    check_result(compile_str(&m_mc, mc_js), "compile mc_js");
    int32_t thread_counts[4] = {1, 2, 4, 8};
    double base_ms = 0.0;
    for (int32_t k = 0; k < 4; k++) {
        int32_t nt = thread_counts[checked_index(k, 4)];
        int32_t per_t = 8 / nt;
        MultiCoreReport rep = run_multicore_module(&m_mc, nt, per_t);
        double ms = (double)rep.wall_ns / 1e6;
        if (k == 0) {
            base_ms = ms;
        }
        double speedup = base_ms / ms;
        printf("  %d worker(s) x %d runs     | wall=%7.2f ms | speedup=%5.2fx | isolate_init=%5.1f us | "
               "iso_mem=%5zu B | shared_mod=%zu B\n",
               nt, per_t, ms, speedup, (double)rep.avg_isolate_init_ns / 1e3, rep.avg_isolate_bytes,
               module_byte_footprint(&m_mc));
    }
    // 3. Zero-Copy record buffer Cross-Core Ownership Handoff (4 workers x 500K records = 2M records)
    printf("\n[3] Cross-Core Zero-Copy Buffer Ownership Handoff (2,000,000 structured records = 64 MB):\n");
    StrView bin_js = STR("let n = __bin_count(); let acc = 0.0; for (let i = 0; i < n; i++) { acc += "
                         "(__bin_field(i, 1) + __bin_field(i, 2)) * __bin_field(i, 3); } acc;");
    SharedModule m_bin = {0};
    module_init(&m_bin);
    check_result(compile_str(&m_bin, bin_js), "compile bin_js");
    int32_t bin_threads[3] = {1, 4, 8};
    for (int32_t k = 0; k < 3; k++) {
        int32_t nt = bin_threads[checked_index(k, 3)];
        uint32_t per_w = 2000000u / (uint32_t)nt;
        BinHandoffReport brep = run_bin_zero_copy_handoff(&m_bin, nt, per_w);
        double exec_ms = (double)brep.handoff_and_exec_ns / 1e6;
        double mrec_s = (double)brep.total_records / 1e6 / (exec_ms / 1e3);
        printf("  %d worker(s) (%7u rec) | prep=%6.2f ms | zero-copy+JS=%6.2f ms | %.2f M rec/s | sum=%.1f\n",
               nt, brep.total_records, (double)brep.prepare_ns / 1e6, exec_ms, mrec_s, brep.total_sum);
    }
    module_destroy(&m_bin);
    module_destroy(&m_mc);
    return 0;
}

// The execution timer excludes file input, compilation, and isolate creation.
static int run_module(SharedModule *module, ModuleLoader *loader, bool native, bool timed) {
    VmIsolate *iso = standalone_isolate(module);
    if (!iso) {
        printf("Could not create XJS isolate\n");
        return 1;
    }
    if (native) vm_attach_backend(iso, false);
    if (loader) loader_attach(loader, iso);
    uint64_t start = timed ? now_ns() : 0;
    JsVal value = vm_run(iso);
    int status = vm_finish_script(iso);
    if (timed) printf("XJS_EXEC_MS=%.3f\n", (double)(now_ns() - start) / 1e6);
    if (!loader && !status && value != JS_UNDEFINED) vm_print_val(iso, value);
    if (loader) loader_detach(loader);
    destroy_standalone(iso);
    return status;
}

static int process_file(const char *path, const char *output, bool native, bool timed) {
    uint32_t len = 0;
    uint8_t *source = loader_read_file(path, &len);
    if (!source) {
        printf("Cannot open %s\n", path);
        return 1;
    }
    SharedModule module;
    module_init(&module);
    ModuleLoader loader = {0};
    loader_set_defaults(&loader);
    loader.runtime_lookup = !output;

    int status = 1;
    if (loader_needs_loader(&loader, path, source, len, false)) {
        free(source);
        if (!loader_compile_entry(&loader, &module, path, NULL, 0)) {
            loader_print_error(&loader);
            goto done;
        }
    } else {
        Compiler compiler = {0};
        compiler_set_defaults(&compiler);
        bool compiled = compiler_compile(&compiler, &module, source, len);
        free(source);
        if (!compiled) {
            printf("Compile error: %s\n", compiler.err_msg);
            goto done;
        }
    }

    if (!output)
        status = run_module(&module, &loader, native, timed);
    else if (xjb_save(&module, output)) {
        printf("Compiled %s -> %s (%zu bytes module, %u insns, %u ICs)\n", path, output,
               module_byte_footprint(&module), module.code_len, module.ic_total);
        status = 0;
    } else
        fprintf(stderr, "Cannot save bytecode %s\n", output);
done:
    module_destroy(&module);
    loader_destroy(&loader);
    return status;
}

static void build_info(void) {
#ifdef XJS_WITH_REGEXP
    int regexp = 1;
#else
    int regexp = 0;
#endif
    printf("XJS C11 pointer_bits=%zu jit=%s regexp=%d\n", sizeof(void *) * 8, xjs_build_backend(), regexp);
}

int main(int argc, char **argv) {
    bool native = !xjs_interpreter_only();
    if (argc > 1 && !strcmp(argv[1], "--no-jit")) {
        native = false;
        ++argv;
        --argc;
    }
    if (argc < 2) {
        puts("Usage: xjs [--no-jit] <selftest | bench | run <file.js> | bench-file <file.js> | eval "
             "\"<code>\" | compile <in.js> <out.xjb> | run-bc <in.xjb> | --build-info>");
        return 0;
    }
    const char *cmd = argv[1];
    if (!strcmp(cmd, "--build-info")) {
        build_info();
        return 0;
    }
    if (!strcmp(cmd, "selftest")) return run_selftest();
    if (!strcmp(cmd, "bench")) return run_benchmarks();
    if (argc >= 3 && (!strcmp(cmd, "run") || !strcmp(cmd, "bench-file")))
        return process_file(argv[2], NULL, native, !strcmp(cmd, "bench-file"));
    if (argc >= 4 && !strcmp(cmd, "compile")) return process_file(argv[2], argv[3], false, false);

    SharedModule module = {0};
    if (argc >= 3 && !strcmp(cmd, "eval")) {
        module_init(&module);
        if (!compile_str(&module, str_view(argv[2]))) return 1;
    } else if (argc >= 3 && !strcmp(cmd, "run-bc")) {
        if (!xjb_load(&module, argv[2])) {
            printf("Cannot load bytecode %s\n", argv[2]);
            return 1;
        }
    } else {
        printf("Unknown command: %s\n", cmd);
        return 1;
    }
    int status = run_module(&module, NULL, native, false);
    module_destroy(&module);
    return status;
}
