/*
 * XJS Engine
 * src/core/worker.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_WORKER_H
#define XJS_CORE_WORKER_H

struct WorkerTask {
    const SharedModule *mod;
    TransferBin *handoff_bin;
    int32_t iterations;
    JsVal last_result;
    uint64_t spawn_init_ns;
    uint64_t exec_ns;
    size_t isolate_bytes;
    uint64_t ic_hits;
    uint64_t ic_misses;
};

struct MultiCoreReport {
    int32_t nthreads;
    uint64_t wall_ns;
    uint64_t avg_isolate_init_ns;
    size_t avg_isolate_bytes;
    double checksum;
    uint64_t total_ic_hits;
    uint64_t total_ic_misses;
};

struct BinHandoffReport {
    int32_t nthreads;
    uint32_t total_records;
    uint64_t prepare_ns;
    uint64_t handoff_and_exec_ns;
    double total_sum;
};

#endif
