/*
 * XJS Engine
 * src/core/worker.c    2026-12-30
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

#if defined(XJS_CLI)
#include <pthread.h>

enum { MAX_WORKERS = 16 };

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

// The module is immutable. A worker alone owns the records it receives,
// including when construction of its isolate fails.
static void *worker_entry(void *arg) {
    WorkerTask *task = arg;
    uint64_t start = now_ns();
    VmIsolate *vm = standalone_isolate(task->mod);
    if (vm) {
        vm->quiet_print = true;
        vm_attach_bin(vm, task->handoff_bin);
        uint64_t ready = now_ns();
        task->last_result = JS_UNDEFINED;
        for (int32_t i = 0; i < task->iterations; i++)
            task->last_result = vm_run(vm);
        task->exec_ns = now_ns() - ready;
        task->spawn_init_ns = ready - start;
        task->isolate_bytes = vm_byte_footprint(vm);
        task->ic_hits = vm->ic_hits;
        task->ic_misses = vm->ic_misses;
        destroy_standalone(vm);
    }
    if (task->handoff_bin) transfer_bin_destroy(task->handoff_bin);
    return NULL;
}

static void run_workers(WorkerTask *tasks, int count) {
    pthread_t threads[MAX_WORKERS];
    for (int i = 0; i < count; ++i)
        check_result(pthread_create(&threads[i], NULL, worker_entry, &tasks[i]) == 0, "could not start worker");
    for (int i = 0; i < count; ++i) {
        check_result(pthread_join(threads[i], NULL) == 0, "could not join worker");
        check_result(tasks[i].isolate_bytes != 0, "worker heap allocation failed");
    }
}

static MultiCoreReport run_multicore_module(const SharedModule *mod, int count, int iterations) {
    WorkerTask tasks[MAX_WORKERS] = {0};
    if (count < 1) count = 1;
    if (count > MAX_WORKERS) count = MAX_WORKERS;
    for (int i = 0; i < count; i++)
        tasks[i] = (WorkerTask){.mod = mod, .iterations = iterations};

    uint64_t start = now_ns();
    run_workers(tasks, count);
    MultiCoreReport report = {.nthreads = count, .wall_ns = now_ns() - start};
    for (int i = 0; i < count; ++i) {
        report.avg_isolate_init_ns += tasks[i].spawn_init_ns;
        report.avg_isolate_bytes += tasks[i].isolate_bytes;
        report.checksum += val_as_f64(tasks[i].last_result);
        report.total_ic_hits += tasks[i].ic_hits;
        report.total_ic_misses += tasks[i].ic_misses;
    }
    report.avg_isolate_init_ns /= (uint64_t)count;
    report.avg_isolate_bytes /= (size_t)count;
    return report;
}

static BinHandoffReport run_bin_zero_copy_handoff(const SharedModule *mod, int count, uint32_t rows) {
    WorkerTask tasks[MAX_WORKERS] = {0};
    TransferBin bins[MAX_WORKERS] = {0};
    if (count < 1) count = 1;
    if (count > MAX_WORKERS) count = MAX_WORKERS;
    check_result(rows <= UINT32_MAX / (uint32_t)count, "record count overflow");
    uint64_t start = now_ns();
    for (int w = 0; w < count; w++) {
        TransferBin *bin = &bins[w];
        bin->records = calloc(rows, sizeof(*bin->records));
        check_result(!rows || bin->records, "record allocation failed");
        bin->count = rows;
        for (uint32_t i = 0; i < rows; i++) {
            uint32_t id = (uint32_t)w * rows + i;
            bin->records[i] = (TransferRecord){
                .id = (int32_t)id, .x = (id & 255u) * 0.5, .y = ((id >> 3) & 255u) * 0.25, .weight = 1.5};
        }
        tasks[w] = (WorkerTask){.mod = mod, .handoff_bin = bin, .iterations = 1};
    }
    uint64_t ready = now_ns();
    run_workers(tasks, count);
    BinHandoffReport report = {.nthreads = count,
                               .total_records = rows * (uint32_t)count,
                               .prepare_ns = ready - start,
                               .handoff_and_exec_ns = now_ns() - ready};
    for (int w = 0; w < count; ++w)
        report.total_sum += val_as_f64(tasks[w].last_result);
    return report;
}
#endif
