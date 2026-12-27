/*
 * XJS Engine: Platform Executable Memory Shim for ARM64 Baseline JIT
 * Active on macOS Apple Silicon (aarch64); cleanly no-ops on embedded / other targets.
 */
#ifndef XJS_JIT_MEM_H
#define XJS_JIT_MEM_H

#include <stddef.h>
#include <stdint.h>

/* Never dispatch machine code for a different instruction set. */
static inline int xjs_jit_can_arm64(void) {
#if defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__))
    return 1;
#else
    return 0;
#endif
}

static inline int xjs_jit_can_arm32(void) {
#if defined(__linux__) && defined(__arm__)
    return 1;
#else
    return 0;
#endif
}

#if defined(__APPLE__) && defined(__aarch64__)
#include <sys/mman.h>
#include <pthread.h>
#include <libkern/OSCacheControl.h>

static inline void *xjs_jit_alloc(size_t bytes) {
    void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
}

static inline void xjs_jit_free(void *ptr, size_t bytes) {
    if (ptr != NULL && bytes > 0) {
        munmap(ptr, bytes);
    }
}

static inline void xjs_jit_begin_write(void) {
    pthread_jit_write_protect_np(0);
}

static inline void xjs_jit_end_write(void *ptr, size_t bytes) {
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(ptr, bytes);
}
#elif defined(__linux__) && (defined(__arm__) || defined(__aarch64__) || defined(__riscv))
#include <sys/mman.h>

static inline void *xjs_jit_alloc(size_t bytes) {
    void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
}

static inline void xjs_jit_free(void *ptr, size_t bytes) {
    if (ptr != NULL && bytes > 0) {
        munmap(ptr, bytes);
    }
}

static inline void xjs_jit_begin_write(void) {
}

static inline void xjs_jit_end_write(void *ptr, size_t bytes) {
    if (ptr != NULL && bytes > 0) {
        __builtin___clear_cache((char *)ptr, (char *)ptr + bytes);
    }
}
#else
static inline void *xjs_jit_alloc(size_t bytes) { (void)bytes; return NULL; }
static inline void  xjs_jit_free(void *ptr, size_t bytes) { (void)ptr; (void)bytes; }
static inline void  xjs_jit_begin_write(void) {}
static inline void  xjs_jit_end_write(void *ptr, size_t bytes) { (void)ptr; (void)bytes; }
#endif

#endif /* XJS_JIT_MEM_H */
