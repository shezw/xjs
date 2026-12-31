/*
 * Pure C11 Host Embedding Acceptance Test for XJS (Aster Integration Contract)
 * projects/xjs/tests/c_host_test.c
 *
 * Verifies the Aster embedding contract using the C API and standard library.
 *   1. Custom host allocator accounting: live_bytes == 0 && live_blocks == 0 after destroy
 *   2. Tight memory budget (256 KiB) OOM containment without crash or memory leak
 *   3. Cross-boundary DOM Wrapper + self-capturing JS listener cycle GC reclamation & finalizer
 *   4. Zero-copy TypedArray raw byte pointer access from C host functions (Canvas/RingBuffer)
 *   5. Bidirectional JS -> C -> JS re-entrant callbacks & exception propagation across C/JS boundary
 */

#include "xjs.h"
#include "xjs_stdlib.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ─── 1. Strict Budget & Zero-Leak Test Allocator (mirrors Aster test_memory.h) ── */
typedef struct TestAlloc {
    size_t live_bytes;
    size_t peak_bytes;
    size_t live_blocks;
    size_t total_allocs;
    size_t attempts;
    size_t fail_at;
    bool fail_alloc;
    bool reject_shrink;
    size_t shrinks;
} TestAlloc;

static void *ta_alloc(void *opaque, size_t size) {
    TestAlloc *a = (TestAlloc *)opaque;
    if (a->fail_alloc || (a->fail_at && ++a->attempts == a->fail_at)) return NULL;
    void *p = malloc(size);
    if (!p) return NULL;
    a->live_bytes += size;
    a->live_blocks += 1;
    a->total_allocs += 1;
    if (a->live_bytes > a->peak_bytes) a->peak_bytes = a->live_bytes;
    return p;
}

static void *ta_realloc(void *opaque, void *ptr, size_t old_size, size_t new_size) {
    TestAlloc *a = (TestAlloc *)opaque;
    if (!ptr) return ta_alloc(opaque, new_size);
    if (a->fail_at && ++a->attempts == a->fail_at) return NULL;
    if (new_size < old_size) {
        ++a->shrinks;
        if (a->reject_shrink) return NULL;
    }
    void *np = realloc(ptr, new_size);
    if (!np) return NULL;
    a->live_bytes = a->live_bytes - old_size + new_size;
    if (a->live_bytes > a->peak_bytes) a->peak_bytes = a->live_bytes;
    return np;
}

static void ta_free(void *opaque, void *ptr, size_t old_size) {
    TestAlloc *a = (TestAlloc *)opaque;
    if (!ptr) return;
    assert(a->live_bytes >= old_size);
    assert(a->live_blocks > 0);
    a->live_bytes -= old_size;
    a->live_blocks -= 1;
    free(ptr);
}

static XjsConfig make_cfg(TestAlloc *ta, size_t limit) {
    XjsConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.allocator.opaque  = ta;
    cfg.allocator.alloc   = ta_alloc;
    cfg.allocator.realloc = ta_realloc;
    cfg.allocator.free    = ta_free;
    cfg.memory_limit      = limit;
    cfg.quiet_print       = false;
    return cfg;
}

/* ─── 2. Simulated Aster DOM Node Wrapper with Self-Capturing JS Listener ─── */
typedef struct DomNode {
    int     id;
    int     clicks;
    XjsVal  on_click_cb; /* Owned JS closure held inside C struct -> MUST be traced by GC! */
} DomNode;

typedef struct DomHostState {
    uint16_t class_id;
    int      finalized_count;
} DomHostState;

static void dom_trace(void *opaque, void *native_ptr, XjsMarkFn mark, void *mark_ctx) {
    (void)opaque;
    DomNode *n = (DomNode *)native_ptr;
    if (n && !xjs_is_undefined(n->on_click_cb)) {
        mark(mark_ctx, n->on_click_cb);
    }
}

static void dom_finalizer(void *opaque, void *native_ptr) {
    DomHostState *st = (DomHostState *)opaque;
    DomNode *n = (DomNode *)native_ptr;
    if (n) {
        free(n);
        st->finalized_count += 1;
    }
}

/* JS method: node.onClick(fn) */
static XjsVal dom_set_onclick(XjsVm *vm, void *user_data, XjsVal this_val, int argc, const XjsVal *argv) {
    DomHostState *st = (DomHostState *)user_data;
    DomNode *n = (DomNode *)xjs_get_native_ptr(vm, this_val, st->class_id);
    assert(n != NULL);
    if (argc >= 1 && xjs_is_function(argv[0])) {
        n->on_click_cb = argv[0];
    }
    return xjs_undefined();
}

/* JS method: node.dispatchClick(delta) -> C re-entrantly calls JS closure! */
static XjsVal dom_dispatch_click(XjsVm *vm, void *user_data, XjsVal this_val, int argc, const XjsVal *argv) {
    DomHostState *st = (DomHostState *)user_data;
    DomNode *n = (DomNode *)xjs_get_native_ptr(vm, this_val, st->class_id);
    assert(n != NULL);
    if (!xjs_is_function(n->on_click_cb)) return xjs_i32(0);

    XjsVal out = xjs_undefined();
    XjsVal arg0 = argc >= 1 ? argv[0] : xjs_i32(1);
    XjsStatus st_rc = xjs_call(vm, n->on_click_cb, this_val, 1, &arg0, &out);
    if (st_rc == XJS_ERR_EXCEPTION) {
        /* Exception stays pending on VM and unwinds into outer JS try/catch! */
        return xjs_undefined();
    }
    assert(st_rc == XJS_OK);
    return out;
}

/* JS native: sumBytes(uint8Array) -> Zero-copy C read of JS TypedArray! */
static XjsVal host_sum_bytes(XjsVm *vm, void *user_data, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)user_data; (void)this_val;
    if (argc < 1 || !xjs_is_typed_array(argv[0])) {
        xjs_throw(vm, xjs_string(vm, "expected TypedArray", 19));
        return xjs_undefined();
    }
    size_t blen = 0;
    uint8_t *ptr = xjs_typed_data(vm, argv[0], &blen);
    assert(ptr != NULL);
    int32_t sum = 0;
    for (size_t i = 0; i < blen; i++) {
        sum += ptr[i];
    }
    return xjs_i32(sum);
}

static void test_dom_cycle_gc_and_callbacks(void) {
    printf("[c_host_test] 1. Custom allocator + DOM Wrapper self-capturing cycle GC + C<->JS callbacks...\n");
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024); /* Aster 8 MiB budget */
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm != NULL);

    DomHostState dom_st = {0};
    dom_st.class_id = xjs_register_host_class(vm, &dom_st, dom_trace, dom_finalizer);
    assert(dom_st.class_id == 1);

    XjsVal fn_on       = xjs_new_native_function(vm, dom_set_onclick, &dom_st);
    XjsVal fn_dispatch = xjs_new_native_function(vm, dom_dispatch_click, &dom_st);

    /* Create a native DomNode wrapped as JS object */
    DomNode *raw_node = (DomNode *)calloc(1, sizeof(DomNode));
    raw_node->id = 42;
    raw_node->on_click_cb = xjs_undefined();
    XjsVal js_node = xjs_new_host_object(vm, dom_st.class_id, raw_node);
    assert(xjs_obj_set(vm, js_node, "clicks", xjs_i32(0)));
    assert(xjs_obj_set(vm, js_node, "onClick", fn_on));
    assert(xjs_obj_set(vm, js_node, "dispatchClick", fn_dispatch));
    assert(xjs_set_global(vm, "btn", js_node));

    /* JS installs a self-capturing closure: DomNode (C) -> closure (JS) -> btn (JS) -> DomNode (C)! */
    const char *s1 =
        /* A top-level binding would keep the node rooted across evaluations. */
        "(function(target) {"
        "target.onClick(delta => { target.clicks += delta; return target.clicks; });"
        "})(btn);"
        "btn.dispatchClick(5) + btn.dispatchClick(7);";
    XjsVal r1 = xjs_undefined();
    assert(xjs_eval(vm, s1, strlen(s1), &r1) == XJS_OK);
    assert(xjs_as_i32(r1) == 17); /* 5 + 12 = 17 */

    /* Trigger GC while global `btn` is still rooted: DomNode AND its traced closure MUST survive! */
    xjs_gc_collect(vm);
    assert(dom_st.finalized_count == 0);

    /* Verify closure survived GC and still works! */
    const char *s2 = "btn.dispatchClick(3);";
    XjsVal r2 = xjs_undefined();
    assert(xjs_eval(vm, s2, strlen(s2), &r2) == XJS_OK);
    assert(xjs_as_i32(r2) == 15); /* 12 + 3 = 15 */

    /* Drop global root -> now only the C<->JS cycle remains -> GC MUST collect & finalize DomNode! */
    assert(xjs_set_global(vm, "btn", xjs_null()));
    xjs_gc_collect(vm);
    assert(dom_st.finalized_count == 1);

    XjsStats st;
    xjs_stats(vm, &st);
    printf("  -> cycle reclaimed! finalized=%d, peak=%zu KB, gc_runs=%u\n",
           dom_st.finalized_count, st.peak_bytes / 1024, st.gc_runs);

    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    printf("  -> host allocator verified: live_bytes=0, live_blocks=0 (peak=%zu KB)\n", ta.peak_bytes / 1024);
}

/* Like a DOM wrapper, each edge is both pinned and reported to the tracer. */
typedef struct {
    XjsVm *vm;
    XjsVal edge;
    int finalized;
} PinnedNode;

static void pinned_node_trace(void *opaque, void *ptr, XjsMarkFn mark, void *ctx) {
    (void)opaque;
    PinnedNode *node = ptr;
    assert(node && !node->finalized);
    mark(ctx, node->edge);
}

static void pinned_node_finalize(void *opaque, void *ptr) {
    (void)opaque;
    PinnedNode *node = ptr;
    assert(node && !node->finalized);
    node->finalized++;
    xjs_unpin(node->vm, node->edge);
}

static void test_pinned_host_cycles(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    uint16_t cls = xjs_register_host_class(vm, NULL, pinned_node_trace, pinned_node_finalize);
    assert(cls);
    PinnedNode nodes[6] = {0};
    XjsVal refs[6];
    for (int i = 0; i < 6; i++) {
        nodes[i].vm = vm;
        refs[i] = xjs_new_host_object(vm, cls, &nodes[i]);
        assert(xjs_is_object(refs[i]));
    }
    for (int i = 0; i < 6; i++) {
        nodes[i].edge = refs[i ^ 1];
        xjs_pin(vm, nodes[i].edge);
    }
    /* One JS root, one external root and one detached cycle. */
    assert(xjs_set_global(vm, "root", refs[0]));
    xjs_pin(vm, refs[2]);
    xjs_gc_collect(vm);
    for (int i = 0; i < 6; i++) assert(nodes[i].finalized == (i >= 4));
    /* Move the surviving cycles between the two kinds of roots. */
    xjs_pin(vm, refs[1]);
    assert(xjs_set_global(vm, "root", refs[3]));
    xjs_unpin(vm, refs[2]);
    xjs_gc_collect(vm);
    for (int i = 0; i < 4; i++) assert(!nodes[i].finalized);
    assert(xjs_set_global(vm, "root", xjs_null()));
    xjs_unpin(vm, refs[1]);
    xjs_gc_collect(vm);
    for (int i = 0; i < 6; i++) assert(nodes[i].finalized == 1);
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks);
}

static void test_zero_copy_typed_array_and_exceptions(void) {
    printf("[c_host_test] 2. Zero-copy TypedArray C access & cross-boundary exception propagation...\n");
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm != NULL);
    xjs_install_stdlib(vm);

    assert(xjs_set_global(vm, "sumBytes", xjs_new_native_function(vm, host_sum_bytes, NULL)));

    const char *s1 =
        "const buf = new Uint8Array(1024);"
        "for (let i = 0; i < 1024; i++) buf[i] = i & 255;"
        "sumBytes(buf);";
    XjsVal r1 = xjs_undefined();
    assert(xjs_eval(vm, s1, strlen(s1), &r1) == XJS_OK);
    /* 4 * (0 + 1 + ... + 255) = 4 * 32640 = 130560 */
    assert(xjs_as_i32(r1) == 130560);

    /* Materializing a buffer must keep the pointer and transfer ownership
     * exactly once, even when allocating the buffer grows the typed pool. */
    XjsVal owners[32];
    for (int i = 0; i < 32; ++i) {
        XjsVal view = xjs_new_typed_array(vm, 0, 16);
        uint8_t *ptr = xjs_typed_data(vm, view, NULL);
        assert(ptr);
        ptr[3] = (uint8_t)(i + 1);
        XjsVal owner;
        assert(xjs_typed_info(vm, view, NULL, NULL, NULL, NULL, &owner) == ptr);
        assert(xjs_typed_kind(vm, owner) == 12 && xjs_typed_data(vm, owner, NULL) == ptr);
        assert(xjs_strict_eq(vm, owner, xjs_obj_get(vm, view, "buffer")));
        xjs_pin(vm, owner);
        owners[i] = owner;
    }
    xjs_gc_collect(vm);
    for (int i = 0; i < 32; ++i) {
        XjsVal alias = xjs_new_typed_view(vm, 0, owners[i], 3, 1);
        const uint8_t *ptr = xjs_typed_data(vm, alias, NULL);
        assert(ptr && *ptr == i + 1);
        xjs_unpin(vm, owners[i]);
    }
    xjs_gc_collect(vm);

    /* The C API accepts nested aliases. A move or detach must update even
     * those created outside the standard library and release the bytes once. */
    const char *create = "new ArrayBuffer(16,{maxByteLength:64})";
    XjsVal owner, result;
    assert(xjs_eval(vm, create, strlen(create), &owner) == XJS_OK);
    assert(xjs_set_global(vm, "resized", owner));
    XjsVal base = xjs_new_typed_view(vm, 0, owner, 4, 8);
    XjsVal sub = xjs_new_typed_view(vm, 0, base, 2, 4);
    xjs_pin(vm, sub);
    size_t bytes;
    uint32_t maximum = 0;
    assert(xjs_typed_state(vm, sub, &maximum) == XJS_RESIZABLE && maximum == 64);
    xjs_typed_data(vm, sub, &bytes)[0] = 33;
    assert(bytes == 4 && xjs_typed_data(vm, owner, NULL)[6] == 33);
    const char *resize = "resized.resize(64)";
    assert(xjs_eval(vm, resize, strlen(resize), NULL) == XJS_OK);
    xjs_gc_collect(vm);
    const uint8_t *ptr = xjs_typed_data(vm, sub, &bytes);
    assert(ptr && bytes == 4 && *ptr == 33 && ptr == xjs_typed_data(vm, owner, NULL) + 6);
    assert(xjs_detach_array_buffer(vm, owner) && xjs_detach_array_buffer(vm, owner));
    assert(!xjs_typed_data(vm, sub, &bytes) && !bytes);
    assert((xjs_typed_state(vm, sub, &maximum) & XJS_DETACHED) && !maximum);
    assert(!xjs_detach_array_buffer(vm, sub) && xjs_has_exception(vm));
    xjs_clear_exception(vm);
    xjs_unpin(vm, sub);
    xjs_gc_collect(vm);

    /* A copy would need more than 8 MiB. A same-size transfer moves the
     * store, including its initialized bytes, without allocating a duplicate. */
    const char *move =
        "(()=>{const b=new ArrayBuffer(5*1024*1024), v=new Uint8Array(b);"
        "v[42]=27; const c=b.transfer();"
        "return b.detached && v.byteLength===0 && new Uint8Array(c)[42]===27;})()";
    assert(xjs_eval(vm, move, strlen(move), &result) == XJS_OK);
    assert(xjs_strict_eq(vm, result, xjs_bool(true)));
    xjs_gc_collect(vm);

    /* A large default numeric sort stays inside the host allocator budget.
     * Retain the original view to verify that sorting a copy leaves it alone. */
    const char *sort_source =
        "(()=>{const a=new Int16Array(262144);"
        "a.fill(-32768);for(let i=0;i<65536;i++)a[100000+i]=i-32768;"
        "const b=a.toSorted();return a[100001]===-32767 && b[196608]===-32768 &&"
        "b[196609]===-32767 && b[262143]===32767;})()";
    XjsVal sorted = xjs_undefined();
    assert(xjs_eval(vm, sort_source, strlen(sort_source), &sorted) == XJS_OK);
    assert(xjs_strict_eq(vm, sorted, xjs_bool(true)));
    xjs_gc_collect(vm);
    assert(ta.peak_bytes <= 8 * 1024 * 1024);

    /* C host throws an exception -> caught inside JS try/catch! */
    const char *s2 = "let msg = ''; try { sumBytes(123); } catch (e) { msg = e; } msg;";
    XjsVal r2 = xjs_undefined();
    assert(xjs_eval(vm, s2, strlen(s2), &r2) == XJS_OK);
    size_t mlen = 0;
    const char *ms = xjs_as_cstr(vm, r2, &mlen);
    assert(ms != NULL && mlen == 19 && strcmp(ms, "expected TypedArray") == 0);

    /* Uncaught JS TypeError -> inspected cleanly by C host! */
    const char *s3 = "throw new TypeError('bad host arg');";
    assert(xjs_eval(vm, s3, strlen(s3), NULL) == XJS_ERR_EXCEPTION);
    assert(xjs_has_exception(vm));
    XjsVal exc = xjs_get_exception(vm);
    XjsVal emsg = xjs_obj_get(vm, exc, "message");
    const char *es = xjs_as_cstr(vm, emsg, &mlen);
    assert(es != NULL && strcmp(es, "bad host arg") == 0);
    xjs_clear_exception(vm);
    assert(!xjs_has_exception(vm));

    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    printf("  -> zero-copy TypedArray sum=130560 & bidirectional exceptions OK (0 leaks)\n");
}

static void test_atomic_waiters(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    assert(xjs_next_wait_ms(vm) == -1);
    XjsVal result;
    const char *start =
        "const store=new SharedArrayBuffer(16,{maxByteLength:32});"
        "const all=new Int32Array(store), tail=new BigInt64Array(store,8);"
        "let wakes='';"
        "Atomics.waitAsync(all,2,0).value.then(v=>wakes+='A'+v);"
        "Atomics.waitAsync(tail,0,0n).value.then(v=>wakes+='B'+v);"
        "Atomics.waitAsync(all,0,0).value.then(v=>wakes+='C'+v);"
        "store.grow(32);";
    assert(xjs_eval(vm, start, strlen(start), NULL) == XJS_OK);
    xjs_gc_collect(vm);
    assert(!xjs_has_pending_jobs(vm) && xjs_next_wait_ms(vm) == -1);
    const char *one = "Atomics.notify(tail,0,1)";
    assert(xjs_eval(vm, one, strlen(one), &result) == XJS_OK && xjs_as_i32(result) == 1);
    assert(xjs_has_pending_jobs(vm) && xjs_drain_microtasks(vm) == XJS_OK);
    xjs_gc_collect(vm);
    const char *two = "Atomics.notify(all,2)+Atomics.notify(all,0)";
    assert(xjs_eval(vm, two, strlen(two), &result) == XJS_OK && xjs_as_i32(result) == 2);
    assert(xjs_drain_microtasks(vm) == XJS_OK);
    const char *timer = "Atomics.waitAsync(all,0,0,1).value.then(v=>wakes+=v);";
    assert(xjs_eval(vm, timer, strlen(timer), NULL) == XJS_OK);
    assert(xjs_next_wait_ms(vm) >= 0);
    xjs_gc_collect(vm);
    /* Poll for at most one millisecond of requested wait time. */
    while (xjs_next_wait_ms(vm) > 0) { }
    assert(xjs_has_pending_jobs(vm));
    assert(xjs_step_microtask(vm) == 1);
    assert(xjs_drain_microtasks(vm) == XJS_OK && xjs_next_wait_ms(vm) == -1);
    assert(xjs_eval(vm, "wakes", 5, &result) == XJS_OK);
    assert(!strcmp(xjs_as_cstr(vm, result, NULL), "AokBokCoktimed-out"));
    const char *pending = "Atomics.waitAsync(all,0,0)";
    assert(xjs_eval(vm, pending, strlen(pending), NULL) == XJS_OK);
    xjs_vm_destroy(vm);
    assert(!ta.live_blocks && !ta.live_bytes);
    puts("[c_host_test] FIFO notifications, timeout and waiter GC passed");
}

static void test_tight_budget_oom_containment(void) {
    printf("[c_host_test] 3. Tight 256 KiB memory budget OOM containment (Aster 8 MiB gate)...\n");
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 256 * 1024); /* Strict 256 KiB cap */
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm != NULL);
    xjs_install_stdlib(vm);

    /* Deliberately retain arrays so GC cannot free them -> must hit XJS_ERR_OOM cleanly! */
    const char *oom_script =
        "const hold = [];"
        "for (let i = 0; i < 10000; i++) {"
        "  hold.push(new Uint8Array(4096));"
        "}"
        "hold.length;";
    XjsStatus rc = xjs_eval(vm, oom_script, strlen(oom_script), NULL);
    assert(rc == XJS_ERR_OOM);

    XjsStats st;
    xjs_stats(vm, &st);
    assert(st.oom_triggered == true);
    assert(ta.peak_bytes <= 256 * 1024);
    printf("  -> OOM cleanly contained! status=XJS_ERR_OOM, peak=%zu B <= limit=%zu B\n",
           ta.peak_bytes, st.memory_limit);

    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    printf("  -> post-OOM teardown verified: live_bytes=0, live_blocks=0!\n");
}

/* ─── Simulated Aster Async C11 Fetch / Event Loop ──────────────────────── */
typedef struct {
    XjsVal pending_promises[8];
    int32_t pending_ids[8];
    int count;
} FetchQueue;

static void fetch_queue_trace(void *opaque, void *native_ptr, XjsMarkFn mark, void *mark_ctx) {
    (void)opaque;
    FetchQueue *fq = (FetchQueue *)native_ptr;
    for (int i = 0; i < fq->count; i++) {
        mark(mark_ctx, fq->pending_promises[i]);
    }
}

static XjsVal host_fetch(XjsVm *vm, void *user_data, XjsVal this_val, int argc, const XjsVal *argv) {
    (void)this_val;
    FetchQueue *fq = (FetchQueue *)user_data;
    assert(fq->count < 8);
    int32_t id = argc >= 1 ? xjs_as_i32(argv[0]) : 0;
    XjsVal p = xjs_new_promise(vm);
    assert(xjs_is_promise(p));
    fq->pending_promises[fq->count] = p;
    fq->pending_ids[fq->count] = id;
    fq->count += 1;
    return p;
}

static void test_host_async_event_loop(void) {
    printf("[c_host_test] 4. Host-driven Promise / async-await event loop + suspended-frame GC...\n");
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm != NULL);
    xjs_install_stdlib(vm);

    FetchQueue fq = {0};
    uint16_t fq_cls = xjs_register_host_class(vm, NULL, fetch_queue_trace, NULL);
    assert(fq_cls == 1);
    assert(xjs_set_global(vm, "__hostFetchQueue", xjs_new_host_object(vm, fq_cls, &fq)));
    assert(xjs_set_global(vm, "hostFetch", xjs_new_native_function(vm, host_fetch, &fq)));

    const char *src =
        "async function loadPage() {"
        "  const box = { mt: 0 };"
        "  queueMicrotask(() => { box.mt += 1; });"
        "  const a = await hostFetch(10);"
        "  const b = await hostFetch(20);"
        "  let errBonus = 0;"
        "  try {"
        "    await hostFetch(-1);"
        "  } catch (e) {"
        "    errBonus = e === '404' ? 5 : -100;"
        "  }"
        "  return a + b + errBonus + box.mt;"
        "}"
        "const pagePromise = loadPage();"
        "pagePromise;";

    XjsVal p_res = xjs_undefined();
    assert(xjs_eval(vm, src, strlen(src), &p_res) == XJS_OK);
    assert(xjs_is_promise(p_res));
    assert(xjs_promise_state(vm, p_res) == 0); /* still pending on hostFetch(10) */
    assert(fq.count == 1 && fq.pending_ids[0] == 10);
    assert(xjs_promise_is_handled(vm, fq.pending_promises[0]));
    assert(!xjs_promise_is_handled(vm, p_res));

    /* Root p_res via global `pagePromise`, run GC while async frame is suspended! */
    xjs_gc_collect(vm);

    /* Tick 1: host completes fetch(10) -> 100 */
    assert(xjs_promise_resolve(vm, fq.pending_promises[0], xjs_i32(100)));
    assert(xjs_has_pending_jobs(vm));
    assert(xjs_drain_microtasks(vm) == XJS_OK);
    assert(!xjs_has_pending_jobs(vm));
    assert(fq.count == 2 && fq.pending_ids[1] == 20);
    assert(xjs_promise_state(vm, p_res) == 0);

    /* Run GC again mid-flight between two awaits */
    xjs_gc_collect(vm);

    /* Tick 2: host completes fetch(20) -> 200 */
    assert(xjs_promise_resolve(vm, fq.pending_promises[1], xjs_i32(200)));
    assert(xjs_drain_microtasks(vm) == XJS_OK);
    assert(fq.count == 3 && fq.pending_ids[2] == -1);
    assert(xjs_promise_state(vm, p_res) == 0);

    /* Tick 3: host rejects fetch(-1) -> '404', caught by JS try/catch inside async fn! */
    assert(xjs_promise_reject(vm, fq.pending_promises[2], xjs_string(vm, "404", 3)));
    assert(xjs_drain_microtasks(vm) == XJS_OK);

    /* Final promise must now be fulfilled with 100 + 200 + 5 + 1 = 306! */
    assert(xjs_promise_state(vm, p_res) == 1);
    assert(xjs_as_i32(xjs_promise_result(vm, p_res)) == 306);

    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    printf("  -> async event loop resolved=306 (incl. queueMicrotask) across 3 host ticks + mid-suspend GC (0 leaks!)\n");
}

static void test_map_set_modern_es_gc_zero_leak(void) {
    printf("[c_host_test] 5. Map/Set hash collections + destructuring/spread/templates GC zero-leak...\n");
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm != NULL);
    xjs_install_stdlib(vm);

    const char *src =
        "const m = new Map([['a', { v: 10 }], ['b', { v: 20 }]]);"
        "for (let i = 0; i < 300; i++) m.set(`k_${i}`, { v: i });"
        "m.delete('a');"
        "const s = new Set([1, 2, 2, 3, 4]);"
        "let total = 0;"
        "for (const [k, obj] of m) { total += (obj?.v ?? 0); }"
        "for (const x of s) { total += x; }"
        "const [first, ...rest] = [5, 6, 7];"
        "total + first + rest.length + m.size;";

    XjsVal r = xjs_undefined();
    assert(xjs_eval(vm, src, strlen(src), &r) == XJS_OK);
    /* b=20 + sum(0..299)=44850 + set(1+2+3+4=10) + first(5) + rest.length(2) + m.size(301) = 45188 */
    assert(xjs_as_i32(r) == 45188);

    xjs_gc_collect(vm);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    printf("  -> Map/Set + templates/spread/for-of verified result=45188 (live_bytes=0, live_blocks=0!)\n");
}

static void test_weak_target_order(void) {
    for (int target_first = 0; target_first <= 1; ++target_first) {
        XjsVm *vm = xjs_vm_create(NULL);
        assert(vm);
        XjsVal first = xjs_new_object(vm);
        XjsVal second = xjs_new_object(vm);
        XjsVal target = target_first ? first : second;
        XjsVal ref = target_first ? second : first;
        xjs_obj_set_special(vm, ref, XJS_OBJ_WEAKREF, target,
                            xjs_undefined(), xjs_undefined(), 0);
        xjs_pin(vm, ref);
        xjs_pin(vm, target);
        xjs_gc_collect(vm);
        XjsVal actual;
        assert(xjs_obj_get_special(vm, ref, NULL, &actual, NULL, NULL, NULL));
        assert(actual == target);
        xjs_unpin(vm, target);
        xjs_gc_collect(vm);
        (void)xjs_new_object(vm); /* The target's old slot can be reused. */
        assert(xjs_obj_get_special(vm, ref, NULL, &actual, NULL, NULL, NULL));
        assert(xjs_is_undefined(actual));
        xjs_unpin(vm, ref);
        xjs_vm_destroy(vm);
    }
    puts("[c_host_test] Weak target lifetime passed in both allocation orders.");
}

static void test_weak_collections(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 0);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    XjsVal wm = xjs_new_map_obj(vm, XJS_OBJ_WEAKMAP, xjs_null());
    XjsVal ws = xjs_new_map_obj(vm, XJS_OBJ_WEAKSET, xjs_null());
    xjs_pin(vm, wm);
    xjs_pin(vm, ws);
    XjsVal first = xjs_new_object(vm), second = xjs_new_array(vm);
    XjsVal last = xjs_new_symbol(vm, xjs_undefined(), false);
    xjs_pin(vm, first);
    /* Reverse insertion order requires more than one tracing pass. The
       cycle must be reclaimed once its sole external root disappears. */
    xjs_map_set(vm, wm, last, first);
    xjs_map_set(vm, wm, second, last);
    xjs_map_set(vm, wm, first, second);
    xjs_map_set(vm, ws, last, xjs_bool(true));
    xjs_gc_collect(vm);
    assert(xjs_map_size(vm, wm) == 3 && xjs_map_has(vm, ws, last));
    assert(xjs_map_get(vm, wm, xjs_map_get(vm, wm, first)) == last);
    xjs_unpin(vm, first);
    xjs_gc_collect(vm);
    assert(xjs_map_size(vm, wm) == 0 && xjs_map_size(vm, ws) == 0);

    XjsVal obj = xjs_new_object(vm);
    xjs_pin(vm, obj);
    XjsVal key = xjs_new_symbol(vm, xjs_undefined(), false);
    assert(xjs_obj_set_val(vm, obj, key, xjs_i32(1)));
    xjs_map_set(vm, wm, key, xjs_i32(8));
    /* The symbol is the only strong edge to the weak key. Grow a run of
       consecutive atoms beyond the 15-bit length and read both halves. */
    char field[24];
    for (int i = 0; i < 32772; ++i) {
        snprintf(field, sizeof field, "field%d", i);
        assert(xjs_obj_set(vm, obj, field, xjs_i32(i + 1)));
    }
    xjs_gc_collect(vm);
    assert(xjs_obj_get(vm, obj, "field0") == xjs_i32(1));
    assert(xjs_obj_get(vm, obj, "field32767") == xjs_i32(32768));
    assert(xjs_obj_get(vm, obj, "field32768") == xjs_i32(32769));
    assert(xjs_obj_get(vm, obj, "field32771") == xjs_i32(32772));
    assert(xjs_is_undefined(xjs_obj_get(vm, obj, "field32772")));
    assert(xjs_as_i32(xjs_map_get(vm, wm, key)) == 8);
    xjs_pin(vm, key);
    assert(xjs_obj_delete(vm, obj, key));
    xjs_gc_collect(vm);
    assert(xjs_map_size(vm, wm) == 1);
    xjs_unpin(vm, key);
    xjs_gc_collect(vm);
    assert(xjs_map_size(vm, wm) == 0);

    for (int i = 0; i < 128; ++i) {
        XjsVal k = xjs_new_object(vm);
        xjs_map_set(vm, wm, k, k);
        xjs_map_set(vm, ws, k, xjs_bool(true));
        xjs_gc_collect(vm);
        assert(!xjs_map_size(vm, wm) && !xjs_map_size(vm, ws));
    }
    xjs_map_set(vm, wm, xjs_i32(2), xjs_i32(1));
    assert(xjs_has_exception(vm));
    xjs_clear_exception(vm);
    assert(!xjs_map_size(vm, wm));
    xjs_unpin(vm, obj);
    xjs_unpin(vm, wm);
    xjs_unpin(vm, ws);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    puts("[c_host_test] Weak collections released cycles and retained live keys.");
}

static void test_gc_mark_oom(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 0);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    DomHostState dom = {0};
    dom.class_id = xjs_register_host_class(vm, &dom, dom_trace, dom_finalizer);
    DomNode *node = calloc(1, sizeof(*node));
    assert(node && dom.class_id);
    node->on_click_cb = xjs_undefined();
    XjsVal root = xjs_new_object(vm);
    XjsVal child = xjs_new_host_object(vm, dom.class_id, node);
    assert(xjs_obj_set(vm, root, "child", child));
    xjs_pin(vm, root);
    ta.fail_alloc = true;  /* Reject the first GC mark stack allocation. */
    xjs_gc_collect(vm);
    XjsStats stats;
    xjs_stats(vm, &stats);
    assert(stats.oom_triggered && dom.finalized_count == 0 && stats.gc_runs == 0);
    xjs_vm_destroy(vm);
    assert(dom.finalized_count == 1 && ta.live_bytes == 0 && ta.live_blocks == 0);
    puts("[c_host_test] Incomplete GC marking preserved the pinned graph.");
}

static void test_object_integrity(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 0);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    XjsVal o = xjs_new_object(vm), undef = xjs_undefined();
    xjs_pin(vm, o);
    XjsVal key = xjs_string(vm, "x", 1);
    xjs_pin(vm, key);
    assert(xjs_obj_set(vm, o, "x", xjs_i32(1)));
    xjs_obj_seal(vm, o);
    assert(!xjs_obj_is_extensible(vm, o) && xjs_obj_is_sealed(vm, o) && !xjs_obj_is_frozen(vm, o));
    assert(!xjs_obj_delete(vm, o, key));
    assert(!xjs_obj_define_prop(vm, o, key, XJS_PROP_DEFAULT, xjs_i32(2), undef, undef));
    assert(xjs_obj_set_val(vm, o, key, xjs_i32(2)));
    assert(xjs_as_i32(xjs_obj_get(vm, o, "x")) == 2);
    xjs_obj_freeze(vm, o);
    xjs_obj_seal(vm, o);
    xjs_obj_prevent_extensions(vm, o);
    assert(xjs_obj_is_frozen(vm, o));
    assert(!xjs_obj_define_prop(vm, o, key, XJS_PROP_ENUMERABLE, xjs_i32(3), undef, undef));
    assert(xjs_as_i32(xjs_obj_get_val(vm, o, key)) == 2);
    xjs_unpin(vm, key);
    xjs_unpin(vm, o);

    XjsVal array = xjs_new_array(vm);
    xjs_pin(vm, array);
    assert(xjs_arr_push(vm, array, xjs_i32(1)));
    assert(xjs_arr_set_len(vm, array, 8));
    xjs_obj_seal(vm, array);
    assert(xjs_arr_set(vm, array, 0, xjs_i32(2)));
    assert(!xjs_arr_set(vm, array, 1, xjs_i32(3)));
    assert(!xjs_arr_set_len(vm, array, 0) && xjs_arr_len(vm, array) == 1);
    xjs_obj_freeze(vm, array);
    assert(!xjs_arr_push(vm, array, xjs_i32(4)));
    assert(!xjs_arr_set_len(vm, array, 2));
    assert(!xjs_obj_set_val(vm, array, xjs_i32(0), xjs_i32(5)));
    assert(xjs_as_i32(xjs_arr_get(vm, array, 0)) == 2 && xjs_arr_len(vm, array) == 1);
    assert(!xjs_has_exception(vm));
    xjs_unpin(vm, array);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
}

static void test_object_churn(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 256 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    const char *src =
        "(function(n) {"
        "  const keep = []; let sum = 0;"
        "  for (let i = 0; i < n; i++) {"
        "    const p = {x:i, y:i&7};"
        "    if ((i&4095) === 0) keep[i>>12] = p;"
        "    sum += (p.x&255) + p.y;"
        "  }"
        "  for (let k = 0; k < 25; k++) {"
        "    if (keep[k].x !== k*4096) return -1;"
        "  }"
        "  return sum;"
        "})(100000);";
    XjsVal result;
    XjsStatus status = xjs_eval(vm, src, strlen(src), &result);
    XjsStats stats;
    xjs_stats(vm, &stats);
    printf("[c_host_test] Object churn status=%d peak=%zu B collections=%u\n",
           status, stats.peak_bytes, stats.gc_runs);
    assert(status == XJS_OK && xjs_as_i32(result) == 13092320);
    assert(stats.gc_runs && ta.peak_bytes <= cfg.memory_limit);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
}

static int stop_loop(void *opaque) {
    ++*(int *)opaque;
    return 1;
}

static void test_native_iterator_budget(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    const char *scripts[] = {
        ("Iterator.from({i:0,next(){return this.i<150000?{value:this.i++,done:false}:{done:true};}})"
         ".map(x=>x+1).filter(x=>!(x&1)).reduce((a,b)=>a+b,0)"),
        "new Uint8Array(200000).values().drop(199999).toArray().length",
        "Iterator.zip([new Uint8Array(60000),new Set([2,3])],{mode:'longest'}).reduce((n,row)=>n+1,0)"
    };
    const double expected[] = {5625075000.0, 1, 60000};
    for (size_t i = 0; i < sizeof(scripts) / sizeof(scripts[0]); i++) {
        XjsVal result;
        assert(xjs_eval(vm, scripts[i], strlen(scripts[i]), &result) == XJS_OK);
        assert(xjs_is_number(result) && xjs_as_f64(result) == expected[i]);
    }

    /* The callback contains no backward branch. Interruption and GC must
       work without waiting for one in the bytecode interpreter. */
    int interrupted = 0;
    xjs_set_interrupt_handler(vm, stop_loop, &interrupted);
    const char *loop = "new Uint8Array(200000).values().forEach(()=>{});";
    assert(xjs_eval(vm, loop, strlen(loop), NULL) == XJS_ERR_EXCEPTION);
    assert(interrupted == 1);
    xjs_clear_exception(vm);
    xjs_set_interrupt_handler(vm, NULL, NULL);
    XjsVal result;
    const char *after = "Iterator.from([3,4]).reduce((a,b)=>a+b)";
    assert(xjs_eval(vm, after, strlen(after), &result) == XJS_OK);
    assert(xjs_as_i32(result) == 7);
    XjsStats stats;
    xjs_stats(vm, &stats);
    assert(stats.gc_runs && !stats.oom_triggered && ta.peak_bytes <= cfg.memory_limit);
    printf("[c_host_test] Native iteration peak=%zu B collections=%u\n", ta.peak_bytes, stats.gc_runs);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
}

static XjsVal check_log(XjsVm *vm, void *opaque, XjsVal receiver, int argc, const XjsVal *args) {
    (void)vm;
    (void)receiver;
    int *expected = opaque;
    assert(*expected != 0 && argc == 1 && xjs_is_number(args[0]));
    assert(xjs_as_f64(args[0]) == *expected);
    *expected = 0;
    return xjs_undefined();
}

static char *read_script(const char *path, size_t *length) {
    FILE *file = fopen(path, "rb");
    assert(file);
    assert(fseek(file, 0, SEEK_END) == 0);
    long size = ftell(file);
    assert(size > 0);
    rewind(file);
    char *src = malloc((size_t)size + 1);
    assert(src && fread(src, 1, (size_t)size, file) == (size_t)size);
    src[size] = 0;
    fclose(file);
    *length = (size_t)size;
    return src;
}

/* The repeated-eval path runs the original benchmark including its log.
 * For the call path, return the same function without invoking it yet. */
static XjsVal eval_graph(XjsVm *vm, const char *path, bool return_function) {
    size_t size;
    char *src = read_script(path, &size);
    if (return_function) {
        char *call = strstr(src, "console.log(run());");
        assert(call);
        strcpy(call, "run;");
        size = strlen(src);
    }
    XjsVal result;
    XjsStatus status = xjs_eval(vm, src, size, &result);
    free(src);
    if (status != XJS_OK) fprintf(stderr, "%s eval failed, status=%d\n", path, status);
    assert(status == XJS_OK);
    return result;
}

static int keep_running(void *opaque) {
    ++*(unsigned *)opaque;
    return 0;
}

static void test_graph_budget(bool json_first, bool interpreter, int count, bool reuse) {
    const char *paths[] = {"bench/cases/06_aster_vdom.js", "bench/cases/07_aster_json.js"};
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    unsigned interrupts = 0;
    if (interpreter) {
        xjs_set_jit_enabled(vm, false);
        assert(!xjs_jit_enabled(vm));
        xjs_set_interrupt_handler(vm, keep_running, &interrupts);
    }
    xjs_install_stdlib(vm);
    int expected = 0;
    XjsVal functions[2];
    if (reuse) {
        for (int k = 0; k < 2; ++k) {
            functions[k] = eval_graph(vm, paths[k], true);
            assert(xjs_is_function(functions[k]));
            xjs_pin(vm, functions[k]);
        }
    } else {
        XjsVal log = xjs_new_native_function(vm, check_log, &expected);
        assert(xjs_obj_set(vm, xjs_get_global(vm, "console"), "log", log));
    }
    XjsStats stats;
    size_t warm_peak = 0;
    for (int i = 0; i < count; ++i) {
        if (i || reuse) xjs_gc_collect(vm);
        int k = (i % 2 == 0) == json_first;
        expected = k ? 3302120 : 40000;
        if (reuse) {
            XjsVal result;
            assert(xjs_call(vm, functions[k], xjs_undefined(), 0, NULL, &result) == XJS_OK);
            assert(xjs_is_number(result) && xjs_as_f64(result) == expected);
        } else {
            eval_graph(vm, paths[k], false);
            assert(expected == 0);
        }
        xjs_stats(vm, &stats);
        assert(!stats.oom_triggered && stats.live_bytes == ta.live_bytes);
        if (i == 3) warm_peak = stats.peak_bytes;
        if (count == 4 || i == 3 || i + 1 == count) {
            printf("[c_host_test] %s %s first=%s n=%d peak=%zu B collections=%u\n",
                   interpreter ? "interp" : "default", reuse ? "call" : "eval",
                   json_first ? "JSON" : "VDOM", i + 1, stats.peak_bytes, stats.gc_runs);
        }
    }
    if (reuse) {
        assert(ta.peak_bytes == warm_peak);
        for (int k = 0; k < 2; ++k) xjs_unpin(vm, functions[k]);
    }
    if (interpreter) assert(interrupts > 0);
    assert(ta.peak_bytes == stats.peak_bytes && ta.peak_bytes <= cfg.memory_limit);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
}

static void test_short_text_lifetime(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    /* Keep a string on both sides of each pool boundary. A borrowed view
     * must also survive relocation of the string table while it is pinned. */
    XjsVal live[96];
    char data[33] = "abcdefghijklmnopqrstuvwxyz012345";
    data[1] = 0;
    const char *ptrs[96];
    for (int i = 0; i < 96; i++) {
        data[3] = (char)('A' + i % 26);
        size_t n = (size_t)i % 33;
        live[i] = xjs_string(vm, data, n);
        xjs_pin(vm, live[i]);
        size_t size;
        ptrs[i] = xjs_as_cstr(vm, live[i], &size);
        assert(size == n && !memcmp(ptrs[i], data, n) && !ptrs[i][size]);
    }
    for (int i = 0; i < 96; i += 5) xjs_unpin(vm, live[i]);
    for (int pass = 0; pass < 3; pass++) {
        xjs_gc_collect(vm);
        for (int i = 0; i < 5000; i++) {
            XjsVal v = xjs_string(vm, data, (size_t)i % 33);
            assert(xjs_is_string(v));
        }
        xjs_gc_collect(vm);
        for (int i = 0; i < 96; i++) if (i % 5) {
            data[3] = (char)('A' + i % 26);
            size_t n;
            const char *p = xjs_as_cstr(vm, live[i], &n);
            assert(p == ptrs[i] && n == (size_t)i % 33 && !memcmp(p, data, n) && !p[n]);
        }
    }
    for (int i = 0; i < 96; i++) if (i % 5) xjs_unpin(vm, live[i]);
    /* A surrogate pair shrinks 8/16 input bytes to 6/14. The release
     * path must still return both slots to their original pages. */
    const char pair[] = "\xed\xa0\xbd\xed\xb8\x80" "0123456789";
    for (int i = 0; i < 64; i++) {
        size_t n = (i & 1) ? 8 : 16;
        XjsVal v = xjs_string(vm, pair, n);
        size_t len;
        const char *p = xjs_as_cstr(vm, v, &len);
        assert(len == n - 2 && !memcmp(p, "\xf0\x9f\x98\x80" "0123456789", len) && !p[len]);
    }
    xjs_gc_collect(vm);
    size_t allocs = ta.total_allocs;
    for (int i = 0; i < 320; i++) assert(xjs_is_string(xjs_string(vm, "12.50%", 6)));
    assert(ta.total_allocs - allocs <= 16);
    printf("[c_host_test] Stable short string views, 320 strings in %zu allocations.\n",
           ta.total_allocs - allocs);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
}

/* Short-lived native roots should only recycle slots. Hold the objects
 * in one array so the allocation counter sees table operations alone. */
static void test_pin_churn(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    XjsVal array = xjs_new_array(vm);
    xjs_pin(vm, array);
    for (unsigned i = 0; i < 2048; ++i)
        assert(xjs_arr_push(vm, array, xjs_new_object(vm)));
    size_t bytes = ta.live_bytes;
    size_t allocs = ta.total_allocs;
    for (unsigned i = 0; i < 2048; ++i) {
        XjsVal v = xjs_arr_get(vm, array, i);
        xjs_pin(vm, v);
        xjs_pin(vm, v);
        xjs_unpin(vm, v);
        xjs_unpin(vm, v);
    }
    assert(ta.live_bytes == bytes && ta.total_allocs == allocs);

    /* Genuine simultaneous roots still grow and survive collection. */
    for (unsigned i = 0; i < 1024; ++i) xjs_pin(vm, xjs_arr_get(vm, array, i));
    xjs_gc_collect(vm);
    for (unsigned i = 0; i < 1024; ++i) xjs_unpin(vm, xjs_arr_get(vm, array, i));
    xjs_unpin(vm, array);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
}

/* Keep a hole below the pinned graph. Allocation must skip the survivors
 * both after a successful shrink and after the host declines a resize. */
static void test_pool_trim(bool reject) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    XjsVal root = xjs_undefined();
    for (int i = 0; i < 2; ++i) {
        for (int j = 0; j < 8192; ++j) {
            XjsVal obj = xjs_new_object(vm);
            XjsVal arr = xjs_new_array(vm);
            XjsVal str = xjs_string(vm, i ? "new" : "old", 3);
            if (!i && j == 137) {
                assert(xjs_arr_push(vm, arr, str));
                assert(xjs_obj_set(vm, obj, "items", arr));
                root = obj;
                xjs_pin(vm, root);
            }
        }
        ta.reject_shrink = reject;
        xjs_gc_collect(vm);
        XjsStats stats;
        xjs_stats(vm, &stats);
        assert(!stats.oom_triggered && stats.live_bytes == ta.live_bytes);
        assert(ta.shrinks >= 3);
        if (!reject) assert(ta.live_bytes < 512 * 1024);
        XjsVal arr = xjs_obj_get(vm, root, "items");
        assert(xjs_arr_len(vm, arr) == 1);
        size_t size;
        const char *bytes = xjs_as_cstr(vm, xjs_arr_get(vm, arr, 0), &size);
        assert(bytes && size == 3 && !memcmp(bytes, "old", 3));
    }
    xjs_unpin(vm, root);
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks);
}

/* The receiver and the last argument have no pin or global reference. */
static XjsVal collect_with_args(XjsVm *vm, void *user_data, XjsVal receiver,
                                int argc, const XjsVal *argv) {
    (void)user_data;
    assert(argc == XJS_MAX_ARGS);
    xjs_gc_collect(vm);
    for (int i = 0; i < 512; ++i) xjs_string(vm, "reuse", 5);
    assert(xjs_as_i32(xjs_obj_get(vm, receiver, "marker")) == 91);
    size_t size = 0;
    const char *s = xjs_as_cstr(vm, argv[argc - 1], &size);
    assert(s && size == 4 && !memcmp(s, "tail", 4));
    return argv[0];
}

static XjsVal collect_during_ctor(XjsVm *vm, void *user_data, XjsVal receiver,
                                  int argc, const XjsVal *argv) {
    (void)user_data; (void)receiver; (void)argc; (void)argv;
    assert(xjs_is_undefined(xjs_get_new_target(vm)));
    xjs_gc_collect(vm);
    for (int i = 0; i < 512; ++i) xjs_new_object(vm);
    return xjs_undefined();
}

static XjsVal native_ctor_reentry(XjsVm *vm, void *data, XjsVal receiver,
                                   int argc, const XjsVal *argv) {
    (void)data;
    XjsVal target = xjs_get_new_target(vm);
    assert(target == xjs_get_global(vm, "HostBox"));
    assert(argc == 1 && xjs_is_function(argv[0]));
    XjsVal nested;
    assert(xjs_call(vm, argv[0], xjs_undefined(), 0, NULL, &nested) == XJS_OK);
    assert(xjs_get_new_target(vm) == target);
    assert(xjs_obj_set(vm, receiver, "nested", xjs_bool(xjs_is_undefined(nested))));
    return receiver;
}

static void test_argument_window(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    XjsVal args[XJS_MAX_ARGS], result, ctor;
    XjsVal fn = xjs_new_native_function(vm, collect_with_args, NULL);
    XjsVal receiver = xjs_new_object(vm);
    assert(xjs_obj_set(vm, receiver, "marker", xjs_i32(91)));
    for (int i = 0; i < XJS_MAX_ARGS; ++i) args[i] = xjs_i32(i + 17);
    args[XJS_MAX_ARGS - 1] = xjs_string(vm, "tail", 4);
    assert(xjs_call(vm, fn, receiver, XJS_MAX_ARGS, args, &result) == XJS_OK);
    assert(xjs_as_i32(result) == 17);
    assert(xjs_call(vm, fn, receiver, XJS_MAX_ARGS + 1, args, NULL) == XJS_ERR_INVALID);
    assert(xjs_call(vm, fn, receiver, 1, NULL, NULL) == XJS_ERR_INVALID);
    assert(xjs_call(vm, fn, receiver, -1, NULL, NULL) == XJS_ERR_INVALID);
    const char *src = "(class {constructor(){this.n=arguments.length;this.last=arguments[254];}});";
    assert(xjs_eval(vm, src, strlen(src), &ctor) == XJS_OK);
    args[XJS_MAX_ARGS - 1] = xjs_i32(37);
    assert(xjs_construct(vm, ctor, XJS_MAX_ARGS, args, &result) == XJS_OK);
    assert(xjs_as_i32(xjs_obj_get(vm, result, "n")) == XJS_MAX_ARGS);
    assert(xjs_as_i32(xjs_obj_get(vm, result, "last")) == 37);
    assert(xjs_construct(vm, ctor, XJS_MAX_ARGS + 1, args, NULL) == XJS_ERR_INVALID);
    assert(xjs_construct(vm, ctor, 1, NULL, NULL) == XJS_ERR_INVALID);
    assert(xjs_construct(vm, ctor, -1, NULL, NULL) == XJS_ERR_INVALID);

    assert(xjs_set_global(vm, "collectNow", xjs_new_native_function(vm, collect_during_ctor, NULL)));
    const char *reentry =
        "(class Box { #n=5; constructor(a){collectNow();"
        " this.sum=this.#n+a+arguments[0]; this.valid=new.target===Box;}});";
    assert(xjs_eval(vm, reentry, strlen(reentry), &ctor) == XJS_OK);
    assert(xjs_construct(vm, ctor, 1, args, &result) == XJS_OK);
    assert(xjs_as_i32(xjs_obj_get(vm, result, "sum")) == 39);
    assert(xjs_as_bool(xjs_obj_get(vm, result, "valid")));

    ctor = xjs_new_native_ctor(vm, native_ctor_reentry, NULL, "HostBox");
    assert(xjs_set_global(vm, "HostBox", ctor));
    XjsVal callback = xjs_get_global(vm, "collectNow");
    assert(xjs_construct(vm, ctor, 1, &callback, &result) == XJS_OK);
    assert(xjs_as_bool(xjs_obj_get(vm, result, "nested")));
    assert(xjs_is_undefined(xjs_get_new_target(vm)));

    /* Wide frames hit the register budget before the frame count limit.
       The catch handler must be able to make another call immediately. */
    unsigned interrupts = 0;
    xjs_set_interrupt_handler(vm, keep_running, &interrupts);
    const char *wide =
        "function deep(n){"
        " let a0,a1,a2,a3,a4,a5,a6,a7,a8,a9,b0,b1,b2,b3,b4,b5,b6,b7,b8,b9;"
        " let c0,c1,c2,c3,c4,c5,c6,c7,c8,c9,d0,d1,d2,d3,d4,d5,d6,d7,d8,d9;"
        " let e0,e1,e2,e3,e4,e5,e6,e7,e8,e9,f0,f1,f2,f3,f4,f5,f6,f7,f8,f9;"
        " let g0,g1,g2,g3,g4,g5,g6,g7,g8,g9,h0,h1,h2,h3,h4,h5,h6,h7,h8,h9;"
        " if(!n)return 0;return deep(n-1)+1;}"
        "let recovered=false;try{deep(220);}catch(e){recovered=e.name==='RangeError'&&deep(3)===3;}"
        "recovered;";
    assert(xjs_eval(vm, wide, strlen(wide), &result) == XJS_OK);
    assert(xjs_is_bool(result) && xjs_as_bool(result));
    xjs_set_interrupt_handler(vm, NULL, NULL);

    const char *forward =
        "const xs=[];for(let i=0;i<254;i++)xs.push(i);"
        "function size(){return arguments.length+arguments[254];}"
        "class A{constructor(){this.n=size(...arguments);}}"
        "class B extends A{}"
        "const f=size.bind(null,1), C=A.bind(null,1);"
        "let ok=f(...xs)===508 && new C(...xs).n===508;"
        "xs.push(254);"
        "ok=ok && size.apply(null,xs)===509 && Reflect.apply(size,null,xs)===509"
        " && Reflect.construct(B,xs).n===509;"
        "let errors=0;"
        "try{f(...xs);}catch(e){if(e.name==='RangeError')errors++;}"
        "try{new C(...xs);}catch(e){if(e.name==='RangeError')errors++;}"
        "xs.push(255);"
        "for(const go of [()=>size(...xs),()=>new B(...xs),()=>size.apply(null,xs),"
        " ()=>Reflect.apply(size,null,xs),()=>Reflect.construct(B,xs)]){"
        " try{go();}catch(e){if(e.name==='RangeError')errors++;}}"
        "ok && errors===7;";
    assert(xjs_eval(vm, forward, strlen(forward), &result) == XJS_OK);
    assert(xjs_is_bool(result) && xjs_as_bool(result));
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks && ta.peak_bytes <= cfg.memory_limit);
}

static void test_private_and_promise_lifetimes(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    const char *create =
        "new (class { #id=1; set #only(v){this.#id=v;}"
        "  has(o){return #id in o && #only in o;}"
        "})();";
    XjsVal first, other, result;
    assert(xjs_eval(vm, create, strlen(create), &first) == XJS_OK);
    xjs_pin(vm, first);
    xjs_gc_collect(vm);
    assert(xjs_eval(vm, create, strlen(create), &other) == XJS_OK);
    xjs_pin(vm, other);
    xjs_gc_collect(vm);
    XjsVal has = xjs_obj_get(vm, first, "has");
    assert(xjs_call(vm, has, first, 1, &first, &result) == XJS_OK);
    assert(xjs_is_bool(result) && xjs_as_bool(result));
    assert(xjs_call(vm, has, first, 1, &other, &result) == XJS_OK);
    assert(xjs_is_bool(result) && !xjs_as_bool(result));
    xjs_unpin(vm, other);
    xjs_unpin(vm, first);

    const char *stamp =
        "class Base { constructor(o){return o;} }"
        "class Derived extends Base { #field=2; static get(o){return o.#field;} }"
        "const frozen=Object.freeze({});"
        "const stamped=new Derived(frozen);"
        "let duplicate=false;"
        "try { new Derived(frozen); } catch(e){duplicate=e.name==='TypeError';}"
        "stamped===frozen && duplicate && Derived.get(frozen)===2 && Reflect.ownKeys(frozen).length===0;";
    assert(xjs_eval(vm, stamp, strlen(stamp), &result) == XJS_OK);
    assert(xjs_is_bool(result) && xjs_as_bool(result));

    /* The first resolution locks the promise even while the thenable is
       pending. Only the saved callback pair can settle it after collection. */
    const char *defer = "let ok,no; ({then(r,j){ok=r;no=j;}});";
    XjsVal thenable;
    assert(xjs_eval(vm, defer, strlen(defer), &thenable) == XJS_OK);
    XjsVal promise = xjs_new_promise(vm);
    xjs_pin(vm, promise);
    assert(xjs_promise_resolve(vm, promise, thenable));
    assert(xjs_promise_reject(vm, promise, xjs_i32(1)));
    assert(xjs_promise_state(vm, promise) == 0);
    xjs_gc_collect(vm);
    assert(xjs_step_microtask(vm) == 1);
    assert(!xjs_has_pending_jobs(vm) && xjs_promise_state(vm, promise) == 0);
    xjs_gc_collect(vm);
    const char *settle = "ok(23);no(44);ok(99);";
    assert(xjs_eval(vm, settle, strlen(settle), &result) == XJS_OK);
    assert(xjs_promise_state(vm, promise) == 1);
    assert(xjs_as_i32(xjs_promise_result(vm, promise)) == 23);
    xjs_unpin(vm, promise);

    /* No .buffer read has materialized a backing object. The property
       object must still be traced from the typed array itself. */
    const char *create_view =
        "new (class extends Uint16Array {tag={n:37}; #bias=4;"
        "  get total(){return this.tag.n+this.#bias;}})(2);";
    XjsVal view;
    assert(xjs_eval(vm, create_view, strlen(create_view), &view) == XJS_OK);
    xjs_pin(vm, view);
    xjs_gc_collect(vm);
    for (int i = 0; i < 64; ++i) (void)xjs_new_object(vm);
    assert(xjs_as_i32(xjs_obj_get(vm, view, "total")) == 41);
    xjs_unpin(vm, view);

    /* A host may keep just the resolving functions, including their own
       properties. They retain the pending promise through a full GC. */
    promise = xjs_new_promise(vm);
    XjsVal resolve = xjs_promise_resolver(promise, false);
    XjsVal reject = xjs_promise_resolver(promise, true);
    xjs_pin(vm, resolve);
    xjs_pin(vm, reject);
    assert(xjs_obj_set(vm, resolve, "token", xjs_i32(5)));
    assert(xjs_obj_set(vm, reject, "token", xjs_i32(9)));
    assert(xjs_obj_set(vm, promise, "token", xjs_i32(7)));
    xjs_gc_collect(vm);
    assert(xjs_as_i32(xjs_obj_get(vm, resolve, "token")) == 5);
    assert(xjs_as_i32(xjs_obj_get(vm, reject, "token")) == 9);
    assert(xjs_as_i32(xjs_obj_get(vm, promise, "token")) == 7);
    XjsVal value = xjs_i32(41);
    assert(xjs_call(vm, resolve, xjs_undefined(), 1, &value, &result) == XJS_OK);
    xjs_gc_collect(vm);
    assert(xjs_call(vm, reject, xjs_undefined(), 0, NULL, &result) == XJS_OK);
    assert(xjs_promise_state(vm, promise) == 1);
    assert(xjs_as_i32(xjs_promise_result(vm, promise)) == 41);
    xjs_unpin(vm, resolve);
    xjs_unpin(vm, reject);
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks && ta.peak_bytes <= cfg.memory_limit);
}

/* Force native re-entry while the only references are in registers, a
   suspended frame or a pending async request. Reuse dead slots immediately. */
static XjsVal collect_and_churn(XjsVm *vm, void *opaque, XjsVal receiver,
                                int argc, const XjsVal *argv) {
    (void)opaque; (void)receiver; (void)argc; (void)argv;
    xjs_gc_collect(vm);
    for (int i = 0; i < 80; ++i) {
        xjs_new_object(vm);
        xjs_new_array(vm);
        xjs_string(vm, "churn", 5);
    }
    return xjs_undefined();
}

static void test_suspended_lifetimes(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    assert(xjs_set_global(vm, "collect", xjs_new_native_function(vm, collect_and_churn, NULL)));
    const char *src =
        "const make=(n)=>({n});"
        "function* g(o){let saved=make(o.n);"
        "  try{yield x=>saved.n+=x;collect();yield saved.n;}"
        "  finally{collect();yield arguments[0].n;}}"
        "const it=g(make(12)),update=it.next().value;"
        "collect();const a=update(3);collect();const b=it.next().value;"
        "const c=it.return(make(9)).value;collect();const d=it.next();"
        "const e=Error({toString(){collect();return 'read';}},"
        "              {get cause(){collect();return make(7);}});"
        "const t={};Object.defineProperty(t,'x',{get value(){return make(23);},"
        "  get writable(){collect();return false;}});"
        "const text='x😀xy'.replace(/(?<x>x)/gu,(v,x,i,s,groups)=>{"
        "  collect();return groups.x+i;});"
        "const matches='😀a'.matchAll(/(?<one>.)/dgu);collect();"
        "const first=matches.next().value;collect();const second=matches.next().value;"
        "a===15 && b===15 && c===12 && d.done && d.value.n===9 && t.x.n===23 &&"
        "e.message==='read' && e.cause.n===7 && text==='x0😀x3y' &&"
        "first.groups.one==='😀' && first.indices.groups.one[1]===2 && second.index===2;";
    XjsVal result;
    assert(xjs_eval(vm, src, strlen(src), &result) == XJS_OK);
    assert(xjs_is_bool(result) && xjs_as_bool(result));

    /* The descriptor key, coerced input and live cursors must survive a
       collection inside ToPrimitive, valueOf and indexed getters. */
    const char *reentry =
        "(function(){"
        "  const sym=Symbol('k'),obj={};"
        "  const key={[Symbol.toPrimitive](hint){collect();return sym;}};"
        "  Object.defineProperty(obj,key,{value:make(19)});"
        "  const message=Error({[Symbol.toPrimitive](hint){collect();return hint;}});"
        "  const re=/x/dg;re.lastIndex={valueOf(){collect();return 2;}};"
        "  const item=re.exec({toString(){collect();return '😀'+'xy';}});"
        "  const arr=[0,make(22),make(25)],cursor=arr.values();"
        "  Object.defineProperty(arr,0,{get(){collect();return cursor.next().value;}});"
        "  const first=cursor.next();collect();const last=cursor.next();"
        "  const keys=new Map([[make(9),1],[make(10),2]]).keys();collect();"
        "  const loop=[1];loop.push(loop,3);"
        "  return obj[key].n===19 && message.message==='string' &&"
        "    item.index===2 && item.input==='😀xy' && item.indices[0][1]===3 &&"
        "    first.value.n===22 && last.value.n===25 && cursor.next().done &&"
        "    keys.next().value.n===9 && keys.next().value.n===10 && String(loop)==='1,,3';"
        "})();";
    assert(xjs_eval(vm, reentry, strlen(reentry), &result) == XJS_OK);
    assert(xjs_is_bool(result) && xjs_as_bool(result));

    /* Nothing retains the iterator after enqueueing these requests. */
    const char *pending =
        "async function* series(){let o=make(18);await 0;collect();"
        "try{const x=yield o;collect();yield make(x.n+1);}finally{yield make(8);}}"
        "function queue(){const q=series();return Promise.all(["
        "  q.next(), q.next(make(3)), q.return(Promise.resolve(make(41))), q.next()]);}"
        "queue();";
    assert(xjs_eval(vm, pending, strlen(pending), &result) == XJS_OK);
    xjs_pin(vm, result);
    int jobs = 0;
    while (xjs_has_pending_jobs(vm)) {
        xjs_gc_collect(vm);
        assert(++jobs < 100);
        assert(xjs_step_microtask(vm) == 1);
    }
    xjs_gc_collect(vm);
    assert(xjs_promise_state(vm, result) == 1);
    XjsVal values = xjs_promise_result(vm, result);
    const int expected[] = {18, 4, 8, 41};
    for (unsigned i = 0; i < 4; ++i) {
        XjsVal item = xjs_arr_get(vm, values, i);
        assert(xjs_as_bool(xjs_obj_get(vm, item, "done")) == (i == 3));
        assert(xjs_as_i32(xjs_obj_get(vm, xjs_obj_get(vm, item, "value"), "n")) == expected[i]);
    }
    xjs_unpin(vm, result);
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks && ta.peak_bytes <= cfg.memory_limit);
    puts("[c_host_test] Generators, queued requests and native callback roots passed.");
}

/* Fail each allocation or resize in turn, including those inside pattern
   compilation. Count the successful path first so the test follows changes
   in allocator layout and the version of libregexp used by the host. */
static size_t check_regexp_allocation(size_t fail_at) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    const char group[] = "(ab|cd)";
    char pattern[1024] = "(?<head>abc|def)";
    for (unsigned i = 0; i < 100; ++i) strcat(pattern, group);
    ta.fail_at = fail_at;
    XjsVal re = xjs_regexp_create(vm, pattern, strlen(pattern), "du", 2);
    ta.fail_at = 0;
    XjsStats st;
    xjs_stats(vm, &st);
    if (fail_at == SIZE_MAX) {
        assert(!st.oom_triggered && xjs_is_object(re));
    } else {
        assert(ta.attempts >= fail_at && st.oom_triggered && xjs_is_undefined(re));
    }
    assert(st.live_bytes == ta.live_bytes && st.peak_bytes == ta.peak_bytes);
    assert(st.peak_bytes <= cfg.memory_limit);
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks);
    return ta.attempts;
}

static void test_regexp_budget(void) {
    size_t attempts = check_regexp_allocation(SIZE_MAX);
    assert(attempts > 0);
    for (size_t i = 1; i <= attempts; ++i) check_regexp_allocation(i);
    printf("[c_host_test] RegExp allocation failures checked at %zu positions.\n", attempts);

    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    const char pattern[] = "(?<capture>.)";
    XjsVal re = xjs_regexp_create(vm, pattern, sizeof(pattern)-1, "dug", 3);
    assert(xjs_is_object(re));
    xjs_pin(vm, re);
    for (int i = 0; i < 64; ++i) {
        xjs_gc_collect(vm);
        assert(xjs_obj_set(vm, re, "lastIndex", xjs_i32(0)));
        XjsVal text = xjs_string(vm, "😀a", 5);
        XjsVal m = xjs_regexp_exec(vm, re, text);
        XjsVal pairs = xjs_obj_get(vm, m, "indices");
        XjsVal pair = xjs_obj_get(vm, xjs_obj_get(vm, pairs, "groups"), "capture");
        assert(xjs_is_array(pair) && xjs_as_i32(xjs_arr_get(vm, pair, 1)) == 2);
        assert(xjs_regexp_test(vm, re, text));
        assert(!xjs_regexp_test(vm, re, text));
        XjsVal tmp = xjs_regexp_create(vm, "([ab]+)", 7, "g", 1);
        assert(xjs_is_object(tmp));
        XjsStats st;
        xjs_stats(vm, &st);
        assert(st.live_bytes == ta.live_bytes && st.peak_bytes == ta.peak_bytes);
    }
    xjs_unpin(vm, re);
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks && ta.peak_bytes <= cfg.memory_limit);

    /* Each source fits the budget. Retaining the compiled programs cannot. */
    memset(&ta, 0, sizeof(ta));
    cfg = make_cfg(&ta, 1024 * 1024);
    vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    const char *src =
        "const pattern='(ab|cd)'.repeat(100);const held=[];"
        "for(let i=0;i<1000;i++)held.push(new RegExp(pattern,'du'));";
    assert(xjs_eval(vm, src, strlen(src), NULL) == XJS_ERR_OOM);
    XjsStats st;
    xjs_stats(vm, &st);
    assert(st.oom_triggered && st.peak_bytes <= cfg.memory_limit && st.peak_bytes == ta.peak_bytes);
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks);
    puts("[c_host_test] RegExp GC, UTF-16 C API and allocator cap passed.");
}

static void test_value_lifetimes(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    const char *digits = "-1234567890123456789012345678901234567890123456789";
    XjsVal big = xjs_to_bigint(vm, xjs_string(vm, digits, strlen(digits)));
    assert(xjs_is_bigint(big) && !xjs_is_number(big));
    xjs_pin(vm, big);
    const char *s = "{\"futureKey\":37}";
    XjsVal data = xjs_json_parse_val(vm, xjs_string(vm, s, strlen(s)));
    assert(xjs_set_global(vm, "data", data));
    for (int i = 0; i < 3; ++i) {
        xjs_gc_collect(vm);
        for (int j = 0; j < 1024; ++j) xjs_string(vm, "reuse", 5);
        size_t len = 0;
        const char *text = xjs_as_cstr(vm, xjs_to_string(vm, big), &len);
        assert(text && len == strlen(digits) && !memcmp(text, digits, len));
        assert(xjs_as_i32(xjs_obj_get(vm, data, "futureKey")) == 37);
        XjsVal result;
        const char *read = "data.futureKey + data['future'+'Key'];";
        assert(xjs_eval(vm, read, strlen(read), &result) == XJS_OK);
        assert(xjs_as_i32(result) == 74);
    }
    /* The last assignment expression is observable through xjs_eval. */
    const char *assign = "data.futureKey += 5;";
    XjsVal assigned;
    assert(xjs_eval(vm, assign, strlen(assign), &assigned) == XJS_OK);
    assert(xjs_as_i32(assigned) == 42);
    assert(xjs_as_i32(xjs_obj_get(vm, data, "futureKey")) == 42);
    xjs_unpin(vm, big);
    xjs_gc_collect(vm);
    XjsVal sparse = xjs_new_array(vm);
    assert(xjs_arr_set_len(vm, sparse, 4));
    assert(xjs_arr_set(vm, sparse, 2, xjs_undefined()));
    assert(xjs_is_undefined(xjs_arr_get(vm, sparse, 1)));
    assert(!xjs_obj_has_own(vm, sparse, xjs_i32(1)));
    assert(xjs_obj_has_own(vm, sparse, xjs_i32(2)));
    assert(xjs_obj_delete(vm, sparse, xjs_i32(2)));
    assert(!xjs_obj_has(vm, sparse, xjs_i32(2)));
    assert(xjs_arr_len(vm, sparse) == 4);
    xjs_pin(vm, sparse);
    assert(xjs_arr_set_len(vm, sparse, UINT32_MAX));
    assert(xjs_arr_set(vm, sparse, UINT32_MAX - 1, xjs_string(vm, "tail", 4)));
    assert(!xjs_arr_set(vm, sparse, UINT32_MAX, xjs_i32(9)));
    assert(!xjs_arr_push(vm, sparse, xjs_i32(9)));
    for (uint32_t i = 32; i != 0; i--)
        assert(xjs_arr_set(vm, sparse, i * 100000, xjs_i32((int32_t)i)));
    xjs_gc_collect(vm);
    size_t tail_size = 0;
    const char *tail = xjs_as_cstr(vm, xjs_arr_get(vm, sparse, UINT32_MAX - 1), &tail_size);
    assert(tail && tail_size == 4 && memcmp(tail, "tail", 4) == 0);
    assert(xjs_arr_set_len(vm, sparse, 100001));
    assert(xjs_arr_set_len(vm, sparse, UINT32_MAX));
    assert(xjs_as_i32(xjs_arr_get(vm, sparse, 100000)) == 1);
    assert(xjs_is_undefined(xjs_arr_get(vm, sparse, UINT32_MAX - 1)));
    xjs_unpin(vm, sparse);
    const char *too_big = "2n ** 1000000000n;";
    assert(xjs_eval(vm, too_big, strlen(too_big), NULL) == XJS_ERR_OOM);
    assert(ta.peak_bytes <= cfg.memory_limit);
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks);
}

typedef struct {
    XjsVm *vm;
    int calls;
} CompileInterrupt;

static int compile_during_loop(void *opaque) {
    CompileInterrupt *state = opaque;
    if (++state->calls == 1) {
        /* Force a code-buffer relocation while a backward jump is active. */
        char source[8192];
        for (size_t i = 0; i < sizeof(source); i += 2) {
            source[i] = '1';
            source[i + 1] = ';';
        }
        XjsVal compiled;
        assert(xjs_compile_script(state->vm, source, sizeof(source), &compiled) == XJS_OK);
    }
    return 0;
}

static XjsVal eval_ok(XjsVm *vm, const char *script) {
    XjsVal out;
    assert(xjs_eval(vm, script, strlen(script), &out) == XJS_OK);
    return out;
}

static void test_operand_lifetimes(void) {
    /* Reuse the same field shapes, cross inline storage, then interrupt
     * the run with a duplicate and a side-effecting computed key. */
    static const char script[] =
        "(function () {"
        "    let seen = 0;"
        "    const proto = {set b(x) { seen++; }};"
        "    function row(n) {"
        "        return {__proto__:proto,a:n,b:null,c:false,d:true,e:0,f:-1,g:n,h:2,"
        "                i:null,j:3,k:n,l:4,m:n,n:null,o:5,p:6,q:true,r:n,b:7,"
        "                [++seen === 3 ? \"q\" : \"s\"]:8,t:n};"
        "    }"
        "    let result;"
        "    for (let i = 0; i < 6; ++i) {"
        "        result = row(i);"
        "        if (result.b !== 7 || result.r !== i || result.t !== i ||"
        "            result.q !== (i === 2 ? 8 : true) || result.k !== i ||"
        "            result.j !== 3 || result.c !== false || result.d !== true) return -1;"
        "    }"
        "    if (seen !== 6 || Object.keys(result).join(\"\") !== \"abcdefghijklmnopqrst\") return -2;"
        "    let x = 4;"
        "    const target = {get n(){ x = 8; return 5; }};"
        "    if (x + target.n !== 9 || x !== 8) return -3;"
        "    let obj = {x:6, get fn() { obj = {x:0}; return function(v){ return this.x + v; }; }};"
        "    if (obj.fn((obj.x = 2, 4)) !== 10 || obj.x !== 2) return -4;"
        "    function add(a, b){return a + b;}"
        "    if (add(x, (x = 1)) !== 9 || x !== 1) return -5;"
        "    let key = {toString(){ seen++; return \"t\"; }};"
        "    result[key] += 1;"
        "    if (seen !== 7 || result.t !== 6 || typeof key !== \"object\") return -6;"
        "    function pick(cond, a, b) { let v = cond ? a : b; return (cond ? (v = v+1) : (v = v-2), v); }"
        "    if (pick(true, 8, 3) !== 9 || pick(false, 8, 3) !== 1) return -7;"
        "    let early;"
        "    try { early = later; let later = 42; } catch(e) { early = e.name; }"
        "    return early === \"ReferenceError\" ? 42 : -8;"
        "})();";
    uint8_t *bytes = NULL;
    size_t size = 0;
    assert(xjs_compile_bytecode(script, sizeof script - 1, &bytes, &size) == XJS_OK);
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    assert(xjs_as_i32(eval_ok(vm, script)) == 42);
    xjs_gc_collect(vm);
    XjsVal result;
    assert(xjs_load_bytecode_ex(vm, bytes, size, XJS_BYTECODE_ROM_DATA, &result) == XJS_OK);
    assert(xjs_as_i32(result) == 42);
    xjs_vm_destroy(vm);
    xjs_free_bytecode(bytes);
    assert(!ta.live_bytes && !ta.live_blocks);
}

static void test_bytecode_images(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    XjsVal key = xjs_intern_key(vm, "a\0b", 3);
    assert(xjs_is_string(key) && key != xjs_intern_key(vm, "a", 1));
    assert(xjs_intern_key(vm, "\xed\xa0\xbd\xed\xb8\x80", 6) ==
           xjs_intern_key(vm, "\xf0\x9f\x98\x80", 4));
    xjs_gc_collect(vm);
    size_t key_len = 0;
    const char *key_bytes = xjs_as_cstr(vm, key, &key_len);
    assert(key_bytes && key_len == 3 && !memcmp(key_bytes, "a\0b", 3));
    assert(key == xjs_intern_key(vm, "a\0b", 3));
    eval_ok(vm, "var seed = 14; function fromSource(x){return x + seed;}");
    const char *first =
        "let delta=3; var counter=0;"
        "function make(x){return function(y){return fromSource(x+y)+delta;};}"
        "var plus = make(5); function getTag(){return (x=>x)`alpha`;}"
        "var original=getTag(); ++counter;";
    const char *second =
        "function otherTag(){return (x=>x)`alpha`;}"
        "var data = {text:'compiled',value:plus(20)};"
        "original===getTag() && original!==otherTag() && data.text==='compiled' ? data.value : 0;";
    uint8_t *rom = NULL, *bytes = NULL;
    size_t len = 0, n = 0;
    assert(xjs_compile_bytecode("let =", 5, &bytes, &n) == XJS_ERR_SYNTAX && !bytes && !n);
    assert(xjs_compile_bytecode_for(vm, first, strlen(first), "init.js", &rom, &len) == XJS_OK);
    assert(len > 40 && !memcmp(rom, "XJB", 3) && !((uintptr_t)rom & 7));
    XjsVal entry, result;
    assert(xjs_link_bytecode(vm, rom, len, 2, &entry) == XJS_ERR_INVALID);
    assert(xjs_link_bytecode(vm, rom, len - 1, 0, &entry) == XJS_ERR_INVALID);
    assert(xjs_link_bytecode(vm, rom, 39, 0, &entry) == XJS_ERR_INVALID);
    uint8_t *broken = malloc(len);
    assert(broken);
    memcpy(broken, rom, len);
    memset(broken + 4, 0xff, 4); /* No such entry. */
    assert(xjs_load_bytecode(vm, broken, len, &result) == XJS_ERR_INVALID);
    memcpy(broken, rom, len);
    broken[40] = 255; /* Invalid opcode. */
    assert(xjs_load_bytecode(vm, broken, len, &result) == XJS_ERR_INVALID);
    free(broken);

    assert(xjs_link_bytecode(vm, rom, len, XJS_BYTECODE_ROM_DATA, &entry) == XJS_OK);
    const char *filename = NULL;
    assert(xjs_bytecode_view(vm, entry, &n, &filename) == rom && n == len);
    assert(!strcmp(filename, "init.js"));
    assert(xjs_is_undefined(xjs_get_global(vm, "counter")));
    xjs_gc_collect(vm);
    assert(xjs_eval_compiled(vm, entry, &result) == XJS_OK && xjs_as_i32(result) == 1);
    assert(xjs_compile_bytecode(second, strlen(second), &bytes, &n) == XJS_OK);
    assert(xjs_load_bytecode(vm, bytes, n, &result) == XJS_OK && xjs_as_i32(result) == 42);
    xjs_free_bytecode(bytes);
    xjs_gc_collect(vm);
    assert(xjs_as_i32(eval_ok(vm, "seed=15; data.value+plus(19)+counter;")) == 85);

    const char *misaligned = "counter++; function read(){return plus(19);} read();";
    assert(xjs_compile_bytecode(misaligned, strlen(misaligned), &bytes, &n) == XJS_OK);
    uint8_t *raw = malloc(n + 1);
    assert(raw);
    memcpy(raw + 1, bytes, n);
    xjs_free_bytecode(bytes);
    assert(xjs_link_bytecode(vm, raw + 1, n, XJS_BYTECODE_ROM_DATA, &entry) == XJS_OK);
    assert(xjs_bytecode_view(vm, entry, NULL, NULL) != raw + 1);
    free(raw);
    assert(xjs_eval_compiled(vm, entry, &result) == XJS_OK && xjs_as_i32(result) == 42);
    xjs_gc_collect(vm);
    assert(xjs_as_i32(eval_ok(vm, "read()+counter;")) == 44);
    assert(xjs_compile_bytecode("throw 9;", 8, &bytes, &n) == XJS_OK);
    assert(xjs_load_bytecode(vm, bytes, n, &result) == XJS_ERR_EXCEPTION);
    xjs_free_bytecode(bytes);
    assert(xjs_as_i32(xjs_get_exception(vm)) == 9);
    xjs_clear_exception(vm);
    assert(xjs_as_i32(eval_ok(vm, "plus(19);")) == 42);
    xjs_vm_destroy(vm);
    xjs_free_bytecode(rom);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    puts("[c_host_test] Independent XJB images, ROM, GC and eval passed.");
}

static void test_vm_frame_limits(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    assert(!xjs_vm_create_with_frames(&cfg, 0));
    assert(!xjs_vm_create_with_frames(&cfg, XJS_MAX_FRAMES + 1));
    assert(!ta.live_blocks && !ta.live_bytes);

    const uint32_t sizes[] = {16, XJS_DEFAULT_FRAMES, XJS_MAX_FRAMES};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        XjsVm *vm = sizes[i] == XJS_DEFAULT_FRAMES ? xjs_vm_create(&cfg)
            : xjs_vm_create_with_frames(&cfg, sizes[i]);
        assert(vm);
        xjs_set_jit_enabled(vm, false);
        eval_ok(vm, "function rec(n){return n <= 0 ? 1 : rec(n-1)+1;}");
        XjsVal ok = eval_ok(vm, sizes[i] == XJS_MAX_FRAMES ? "rec(4000)" : "rec(7)");
        assert(xjs_is_i32(ok) && xjs_as_i32(ok) == (sizes[i] == XJS_MAX_FRAMES ? 4001 : 8));
        XjsVal err = eval_ok(vm, "let caught = 0;"
            "try { rec(5000); } catch (e) { if(e instanceof RangeError) caught=1; } caught;");
        assert(xjs_is_i32(err) && xjs_as_i32(err) == 1);
        xjs_gc_collect(vm);
        assert(xjs_as_i32(eval_ok(vm, "rec(2)")) == 3);
        xjs_vm_destroy(vm);
        assert(!ta.live_blocks && !ta.live_bytes && ta.peak_bytes <= cfg.memory_limit);
    }
    cfg.memory_limit = 256 * 1024;
    assert(!xjs_vm_create_with_frames(&cfg, XJS_MAX_FRAMES));
    assert(!ta.live_blocks && !ta.live_bytes);
    puts("[c_host_test] Frame limits, stack overflow recovery and allocator accounting passed.");
}

static void test_guarded_jit(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    const bool native = xjs_jit_enabled(vm);
#ifdef XJS_NO_JIT
    assert(!native);
    xjs_set_jit_enabled(vm, true);
    xjs_arm32_enable_jit(vm);
    assert(!xjs_jit_enabled(vm));
#endif
    CompileInterrupt guard = {vm, 0};
    xjs_set_interrupt_handler(vm, compile_during_loop, &guard);
    const char *recursive =
        "function fib(n){return n<=1?n:fib(n-1)+fib(n-2);}"
        "fib(22);";
    assert(xjs_as_i32(eval_ok(vm, recursive)) == 17711);
    assert(guard.calls > 0);
    XjsJitStats global, closure, loops;
    xjs_jit_stats(vm, &global);
    assert(!native || (global.entries && global.poll_exits));
    const char *local =
        "(function(){function f(n){return n<=1?n:f(n-1)+f(n-2);} return f(22);})();";
    uint8_t *bytes;
    size_t n;
    XjsVal out;
    assert(xjs_compile_bytecode(local, strlen(local), &bytes, &n) == XJS_OK);
    assert(xjs_load_bytecode(vm, bytes, n, &out) == XJS_OK);
    xjs_free_bytecode(bytes);
    assert(xjs_as_i32(out) == 17711);
    xjs_jit_stats(vm, &closure);
    assert(!native || (closure.entries > global.entries && closure.poll_exits > global.poll_exits));

    unsigned ticks = 0;
    xjs_set_interrupt_handler(vm, keep_running, &ticks);
    const char *lcg =
        "(function(){let v=123;for(let i=0;i<50000;i++)"
        "v=(v*1103515245+12345)&0x7fffffff;return v;})();";
    assert(xjs_as_i32(eval_ok(vm, lcg)) == 1541376);
    xjs_jit_stats(vm, &loops);
    assert(ticks >= 12);
    assert(!native || loops.loops > closure.loops);
#if defined(__arm__) && defined(__linux__)
    assert(!native || (loops.poll_exits > closure.poll_exits && loops.bailouts == closure.bailouts));
#endif

    // Force early numeric guards to fail without replaying valueOf. A
    // numeric argument must be able to enter the same function again.
    ticks = 0;
    const char *objects =
        "var touches=0, box={valueOf(){touches++;return 7;}};"
        "function times3(x){return x*3;}"
        "function batch(x){let total=0; for(var k=0;k<512;k++){"
        "try{total+=times3(x);}catch(e){return -1;}}return total;}"
        "batch(box)+touches;";
    assert(xjs_as_i32(eval_ok(vm, objects)) == 512 * 22);
    XjsJitStats cold, hot;
    xjs_jit_stats(vm, &cold);
    assert(xjs_as_i32(eval_ok(vm, "batch(13);")) == 512 * 39);
    xjs_jit_stats(vm, &hot);
#if defined(__arm__) && defined(__linux__)
    if (native) {
        assert(cold.bailouts > loops.bailouts && cold.bailouts - loops.bailouts < 64);
        assert(hot.entries - cold.entries >= 512 && hot.bailouts == cold.bailouts);
    }
#endif
    assert(xjs_as_i32(eval_ok(vm, "batch(box)+touches;")) == 512 * 23);
    assert(xjs_as_i32(eval_ok(vm, "batch(23);")) == 512 * 69);
    assert(ticks > 0);

    const char *reenter = "(function(){let s=0;for(let i=0;i<16000;i++)s+=i&7;return s;})();";
    guard.calls = 0;
    xjs_set_interrupt_handler(vm, compile_during_loop, &guard);
    assert(xjs_as_i32(eval_ok(vm, reenter)) == 56000 && guard.calls >= 3);
    const char *branches[] = {
        "try { fib(24); } catch(e) { 0; }",
        "(function(){let i=0;do {i++;} while(i<100000);return i;})();",
        "(function(){let i=0;while(i<100000)i++;return i;})();",
        reenter
    };
    for (int mode = 0; mode < 2; mode++) {
        xjs_set_jit_enabled(vm, mode != 0);
        for (unsigned i = 0; i < 16; i++) {
            int stopped = 0;
            xjs_set_interrupt_handler(vm, stop_loop, &stopped);
            const char *script = branches[i % 4];
            assert(xjs_eval(vm, script, strlen(script), &out) == XJS_ERR_EXCEPTION);
            assert(stopped == 1 && xjs_has_exception(vm));
            xjs_clear_exception(vm);
            xjs_set_interrupt_handler(vm, NULL, NULL);
            xjs_gc_collect(vm);
            assert(xjs_as_i32(eval_ok(vm, "fib(10);")) == 55);
        }
    }
    assert(xjs_jit_enabled(vm) == native);
    assert(xjs_as_i32(eval_ok(vm, "var saved=fib; fib(20);"
        "fib=function(n){return n+1;}; saved(12);")) == 23);
    /* Distinct closures share a prototype, but must use different cells. */
    assert(xjs_as_i32(eval_ok(vm,
        "function pair(){let g; function f(n){return n<=1?n:g(n-1)+g(n-2);}"
        "g=f;return [f,function(h){g=h;}];}"
        "var aa=pair(),bb=pair(); aa[0](19);bb[0](19);"
        "aa[1](bb[0]);bb[1](fib);aa[0](4);")) == 8);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    puts("[c_host_test] Guarded loops, nested eval calls, interruption and reuse passed.");
}

static void test_typed_strides(void) {
    XjsVm *vm = xjs_vm_create(NULL);
    assert(vm);
    unsigned ticks = 0;
    const uint8_t kinds[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 13};
    for (int guarded = 0; guarded < 2; guarded++) {
        xjs_set_interrupt_handler(vm, guarded ? keep_running : NULL, &ticks);
        for (size_t i = 0; i < sizeof(kinds); i++) {
            /* Use a fresh loop per kind so a previous OSR bailout never
             * suppresses a later check. Also read the data in a separate loop. */
            XjsVal buf = xjs_new_typed_array(vm, kinds[i], 512);
            assert(xjs_is_typed_array(buf) && xjs_set_global(vm, "view", buf));
            XjsVal out = eval_ok(vm,
                "(function(){for(let i=0;i<512;i++)view[i]=i&63;"
                "let sum=0;for(let i=0;i<512;i++)sum+=view[i];return sum;})();");
            assert(xjs_is_number(out) && xjs_as_f64(out) == 16128);
            assert(xjs_as_f64(eval_ok(vm, "view[511]")) == 63);
        }
    }
    xjs_vm_destroy(vm);
    puts("[c_host_test] Typed array element widths with and without a watchdog passed.");
}

static void test_bitwise_numbers(void) {
    XjsVm *vm = xjs_vm_create(NULL);
    assert(vm);
    XjsVal fn = eval_ok(vm,
        "(function(a,b){let v=0;for(let i=0;i<1000;i++)v=a^b;return v;});");
    xjs_pin(vm, fn);
    /* Both sides must use ToInt32 after binary64 rounding, even above 2^53. */
    const struct { double x; int32_t expected; } cases[] = {
        {0.0, 0}, {-0.0, 0}, {10.99, 10}, {-10.99, -10},
        {2147483647.75, INT32_MAX}, {2147483648.0, INT32_MIN},
        {-2147483649.5, INT32_MAX}, {4294967295.0, -1}, {4294967303.75, 7},
        {0x1p51+13.5, 13}, {0x1p52+37, 37}, {-0x1p53-74, -74},
        {0x1p65+0x1p13, 8192}, {0x1p83+0x1p31, INT32_MIN}, {0x1p84, 0},
        {INFINITY, 0}, {-INFINITY, 0}, {NAN, 0}
    };
    for (unsigned i = 0; i < sizeof(cases)/sizeof(cases[0]); i++) {
        for (int side = 0; side < 2; side++) {
            XjsVal args[] = {xjs_i32(27), xjs_i32(27)}, result;
            args[side] = xjs_f64(cases[i].x);
            assert(xjs_call(vm, fn, xjs_undefined(), 2, args, &result) == XJS_OK);
            assert(xjs_is_i32(result) && xjs_as_i32(result) == (cases[i].expected ^ 27));
        }
    }
    xjs_unpin(vm, fn);
    xjs_vm_destroy(vm);
    puts("[c_host_test] ToInt32 at binary64 boundaries passed.");
}

typedef struct {
    uint16_t id;
    int writes, reads, reenter, throw_at;
    unsigned ticks;
} HotBinding;

/* A real native accessor may grow every heap and code table before it
 * returns. Check observable effects as well as the final script value. */
static XjsVal hot_binding(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *args) {
    HotBinding *b = data;
    assert(xjs_get_native_ptr(vm, self, b->id) == b);
    if (!argc) {
        assert(++b->reads == b->writes);
        return xjs_i32(b->reads);
    }
    char expected[32];
    int n = snprintf(expected, sizeof(expected), "%d%%", 11 + b->writes);
    size_t len = 0;
    const char *text = xjs_as_cstr(vm, args[0], &len);
    assert(argc == 1 && text && len == (size_t)n && !memcmp(expected, text, len));
    b->writes++;
    if (b->reenter && (b->writes == 33 || b->writes == 65 || b->writes == 81)) {
        /* Toggle the watchdog both ways while a native caller is active.
         * The third nested eval keeps the same mode, so it may compile
         * new native functions and move the caller's dispatch tables. */
        if (b->writes != 81)
            xjs_set_interrupt_handler(vm, b->writes == 33 ? keep_running : NULL, &b->ticks);
        xjs_gc_collect(vm);
        XjsVal v = eval_ok(vm, "(function(){let a=[];for(let i=0;i<420;i++)a.push({x:i});"
                               "let s=0;for(let i=0;i<420;i++)s+=a[i].x;return s;})();");
        assert(xjs_as_i32(v) == 87990);
        xjs_gc_collect(vm);
        assert(xjs_get_native_ptr(vm, self, b->id) == b);
    }
    if (b->writes == b->throw_at) xjs_throw(vm, xjs_i32(93));
    return xjs_undefined();
}

static void test_host_class_capacity(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    for (unsigned i = 1; i <= 65000; i++) {
        assert(xjs_register_host_class(vm, NULL, NULL, NULL) == i);
    }
    assert(!xjs_register_host_class(vm, NULL, NULL, NULL));
    assert(ta.peak_bytes <= cfg.memory_limit);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    puts("[c_host_test] Host class table growth and limit passed.");
}

static void test_mixed_loop_values(void) {
    /* Trigger each exceptional path only after the loop is hot. */
    static const struct {
        const char *src;
        double expected;
    } cases[] = {
        {"(function(){let n=0.25; for(let i=0;i<160;i++){n=n+1;} return n;})()", 160.25},
        {"(function(){let n=2147483570;for(let i=0;i<160;i++){n=n+1;} return n;})()", 2147483730.},
        {"(function(){let n=-2147483530;for(let i=0;i<160;i++){n=n-1;} return n;})()", -2147483690.},
        {"(function(){let n=123.5;for(let i=0;i<160;i++){n+=-3;} return n;})()", -356.5},
        {"(function(){let text='';let color='tomato';for(let i=0;i<160;i++){text=`fill:${color};`;}"
         "return text==='fill:tomato;'?1:0;})()", 1},
        {"(function(){let k=0, n='ok', t='';let v={toString(){k++;throw 42;}};"
         "try{for(let i=0;i<160;i++){if(i===89)n=v;t=`fill:${n}`;}}catch(e){return e*10+k;}return -1;})()", 421},
        {"(function(){let n=0;try{for(let i=0;i<160;i++){if(i===91)n=late;n++;}let late=1;}"
         "catch(e){if(e.name==='ReferenceError')return n;}return -1;})()", 91},
        {"(function(){let n=0;const c=3;try{for(let i=0;i<160;i++){n++;if(i===77)c=i;}}"
         "catch(e){if(e.name==='TypeError')return n+c;}return -1;})()", 81},
        {"(function(){let n=0.25;for(let i=0;i<160;i++){if(i===159)n='v';n=n+1;}return n==='v1'?1:0;})()", 1},
        {"(function(){let n=0.25;for(let i=0;i<160;i++){if(i===159)n=0/0;n=n+1;}return n!==n?1:0;})()", 1},
        {"(function(){let n=0.25;for(let i=0;i<160;i++){if(i===159)n=-0;n=n+0;}return 1/n===1/0?1:0;})()", 1}
    };
    for (int m = 0; m < 2; ++m) {
        TestAlloc ta = {0};
        XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
        XjsVm *vm = xjs_vm_create(&cfg);
        assert(vm);
        xjs_set_jit_enabled(vm, m != 0);
        unsigned polls = 0;
        xjs_set_interrupt_handler(vm, keep_running, &polls);
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            XjsJitStats before, after;
            xjs_jit_stats(vm, &before);
            XjsVal r = eval_ok(vm, cases[i].src);
            xjs_jit_stats(vm, &after);
#if defined(__arm__) && defined(__linux__)
            /* The first four loops include both signed overflow directions.
             * They must finish in one dispatch without an arithmetic exit. */
            if (xjs_jit_enabled(vm) && i < 4) {
                assert(after.loops == before.loops + 1 && after.bailouts == before.bailouts);
            }
#endif
            assert(xjs_as_f64(r) == cases[i].expected);
        }
        xjs_vm_destroy(vm);
        assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    }
    puts("[c_host_test] Hot numeric updates, template conversion, TDZ and const exceptions passed.");
}

static void test_mixed_host_loop(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    HotBinding binding = {0};
    binding.id = xjs_register_host_class(vm, NULL, NULL, NULL);
    assert(binding.id);
    XjsVal host = xjs_new_host_object(vm, binding.id, &binding);
    xjs_pin(vm, host);
    XjsVal proto = xjs_new_object(vm);
    assert(xjs_set_proto(vm, host, proto));
    XjsVal fn = xjs_new_native_function(vm, hot_binding, &binding);
    assert(xjs_obj_define_prop(vm, proto, xjs_string(vm, "text", 4),
                               XJS_PROP_ACCESSOR | XJS_PROP_CONFIGURABLE, xjs_undefined(), fn, fn));
    const char *src =
        "(function(){let offset=11;return function draw(dst,n){let sum=0;"
        "try{for(let i=0;i<n;i++){dst.text=(i+offset)+'%';sum+=dst.text;}}"
        "catch(e){return sum-e;}return sum+this.bias;};})();";
    uint8_t *rom = NULL;
    for (int mode = 0; mode < 2; ++mode) {
        xjs_set_jit_enabled(vm, mode != 0);
        size_t size = 0;
        XjsVal draw;
        if (mode) {
            XjsVal entry;
            assert(xjs_compile_bytecode(src, strlen(src), &rom, &size) == XJS_OK);
            assert(xjs_link_bytecode(vm, rom, size, XJS_BYTECODE_ROM_DATA, &entry) == XJS_OK);
            assert(xjs_eval_compiled(vm, entry, &draw) == XJS_OK);
        } else draw = eval_ok(vm, src);
        xjs_pin(vm, draw);
        for (int step = 0; step < 4; ++step) {
            binding.writes = binding.reads = 0;
            binding.reenter = step == 0;
            binding.throw_at = step == 2 ? 49 : -1;
            int interrupted = 0;
            if (step == 3) xjs_set_interrupt_handler(vm, stop_loop, &interrupted);
            XjsVal receiver = xjs_new_object(vm), out;
            assert(xjs_obj_set(vm, receiver, "bias", xjs_i32(7)));
            XjsVal args[] = {host, xjs_i32(step == 3 ? 10000 : 96)};
            XjsJitStats before, after;
            xjs_jit_stats(vm, &before);
            XjsStatus status = xjs_call(vm, draw, receiver, 2, args, &out);
            xjs_jit_stats(vm, &after);
            if (step == 3) {
                assert(status == XJS_ERR_EXCEPTION && interrupted == 1);
                assert(binding.writes > 0 && binding.writes < 10000 && binding.reads == binding.writes);
                xjs_clear_exception(vm);
                xjs_set_interrupt_handler(vm, NULL, NULL);
                continue;
            }
            assert(status == XJS_OK);
            assert(binding.writes == (step == 2 ? 49 : 96) && binding.reads == (step == 2 ? 48 : 96));
            assert(xjs_as_i32(out) == (step == 2 ? 48 * 49 / 2 - 93 : 96 * 97 / 2 + 7));
#if defined(__arm__) && defined(__linux__)
            if (xjs_jit_enabled(vm) && step == 1) assert(after.loops == before.loops + 1);
#endif
        }
        xjs_unpin(vm, draw);
    }
    xjs_unpin(vm, host);
    xjs_vm_destroy(vm);
    xjs_free_bytecode(rom);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    puts("[c_host_test] Host loop writes, GC, nested eval, watchdog changes and throw passed.");
}

typedef struct {
    uint8_t *image;
    size_t size;
    uint16_t class_id;
    int reads, calls;
} ImageBinding;

/* Grow both module tables from cached native reads and calls. The next
 * instruction must still use the original code and inline cache offsets. */
static XjsVal append_from_callback(XjsVm *vm, void *data, XjsVal self, int argc, const XjsVal *args) {
    ImageBinding *binding = data;
    assert(xjs_get_native_ptr(vm, self, binding->class_id) == binding);
    XjsVal out;
    if (argc == 0) {
        assert(xjs_load_bytecode_ex(vm, binding->image, binding->size,
                                    XJS_BYTECODE_ROM_DATA, &out) == XJS_OK);
        assert(xjs_is_i32(out) && xjs_as_i32(out) == 41);
        if (++binding->reads == 11) xjs_throw(vm, xjs_i32(7));
        return out;
    }
    assert(argc == 1 && xjs_is_i32(args[0]) && xjs_as_i32(args[0]) == 41);
    out = eval_ok(vm, "(function(){const a={x:6,y:7};return a.x*a.y;})();");
    assert(xjs_is_i32(out) && xjs_as_i32(out) == 42);
    if (++binding->calls == 17) xjs_throw(vm, xjs_i32(7));
    return out;
}

static void test_callback_images(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    ImageBinding b = {0};
    const char *inner = "(()=>{const pair={x:20,y:21};return pair.x+pair.y;})();";
    assert(xjs_compile_bytecode(inner, strlen(inner), &b.image, &b.size) == XJS_OK);
    b.class_id = xjs_register_host_class(vm, NULL, NULL, NULL);
    assert(b.class_id);
    XjsVal obj = xjs_new_host_object(vm, b.class_id, &b);
    assert(xjs_set_global(vm, "sink", obj));
    XjsVal proto = xjs_new_object(vm);
    assert(xjs_set_proto(vm, obj, proto));
    XjsVal fn = xjs_new_native_function(vm, append_from_callback, &b);
    assert(xjs_obj_set(vm, proto, "push", fn));
    assert(xjs_obj_define_prop(vm, proto, xjs_string(vm, "value", 5), XJS_PROP_ACCESSOR,
                               xjs_undefined(), fn, xjs_undefined()));
    const char *outer =
        "((o)=>{let n=0;for(let i=0;i<48;i++){try{n+=o.push(o.value);}"
        "catch(e){n-=e;}}return n;})(sink);";
    uint8_t *bytes = NULL;
    size_t size = 0;
    assert(xjs_compile_bytecode(outer, strlen(outer), &bytes, &size) == XJS_OK);
    for (int rom = 0; rom <= 1; ++rom) {
        XjsVal v;
        b.reads = b.calls = 0;
        if (rom)
            assert(xjs_load_bytecode_ex(vm, bytes, size, XJS_BYTECODE_ROM_DATA, &v) == XJS_OK);
        else
            v = eval_ok(vm, outer);
        assert(b.reads == 48 && b.calls == 47);
        assert(xjs_is_i32(v) && xjs_as_i32(v) == 46 * 42 - 14);
        xjs_gc_collect(vm);
    }
    xjs_vm_destroy(vm);
    xjs_free_bytecode(bytes);
    xjs_free_bytecode(b.image);
    assert(!ta.live_bytes && !ta.live_blocks && ta.peak_bytes <= cfg.memory_limit);
}

/* Converting operands may invoke a native valueOf which appends code
 * to the outer module. Resume at the following instruction even when the
 * converted values take the fast integer path. */
static XjsVal eval_during_conversion(XjsVm *vm, void *data, XjsVal receiver,
                                     int argc, const XjsVal *argv) {
    (void)receiver;
    (void)argv;
    assert(argc == 0);
    ++*(int *)data;
    char script[1027];
    for (size_t i = 0; i < 1024; i += 4) memcpy(script + i, "1+2;", 4);
    memcpy(script + 1024, "7;", 3);
    return eval_ok(vm, script);
}

static void test_coercion_reentry(void) {
    static const char *cases[] = {
        "v + 1", "v - 1", "v * 2", "v & 3", "v << 1", "v >> 1"
    };
    static const int expected[] = {8, 6, 14, 3, 14, 3};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        TestAlloc ta = {0};
        XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
        XjsVm *vm = xjs_vm_create(&cfg);
        assert(vm);
        int calls = 0;
        XjsVal native = xjs_new_native_function(vm, eval_during_conversion, &calls);
        assert(xjs_set_global(vm, "grow", native));
        char script[128];
        snprintf(script, sizeof(script), "(()=>{const v={valueOf:grow};return (%s)+33;})();", cases[i]);
        XjsVal result = eval_ok(vm, script);
        assert(calls == 1 && xjs_is_i32(result) && xjs_as_i32(result) == expected[i] + 33);
        xjs_vm_destroy(vm);
        assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    }
}

static void test_hot_reentry(void) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm != NULL);
    const char *src =
        "(function() {"
        "  const left = {x: 2, y: 0}, right = {y: 0, x: 3};"
        "  return function sum(n) {"
        "    let s = 0;"
        "    for (let i = 0; i < n; i++) s += (i & 1 ? left : right).x;"
        "    return s;"
        "  };"
        "})();";
    XjsVal fn, result, n = xjs_i32(10000);
    assert(xjs_eval(vm, src, strlen(src), &fn) == XJS_OK);
    xjs_pin(vm, fn);
    for (int i = 0; i < 3; i++) {
        assert(xjs_call(vm, fn, xjs_undefined(), 1, &n, &result) == XJS_OK);
        assert(xjs_as_i32(result) == 25000);
        /* Grow the module and its IC table between native entries. */
        const char *grow = "(function(){let p={a:1,b:2,c:3};return p.a+p.b+p.c;})();";
        assert(xjs_eval(vm, grow, strlen(grow), &result) == XJS_OK);
        assert(xjs_as_i32(result) == 6);
        xjs_gc_collect(vm);
    }
    int interrupted = 0;
    xjs_set_interrupt_handler(vm, stop_loop, &interrupted);
    assert(xjs_call(vm, fn, xjs_undefined(), 1, &n, &result) == XJS_ERR_EXCEPTION);
    assert(interrupted == 1);
    xjs_clear_exception(vm);
    xjs_set_interrupt_handler(vm, NULL, NULL);
    assert(xjs_call(vm, fn, xjs_undefined(), 1, &n, &result) == XJS_OK);
    assert(xjs_as_i32(result) == 25000);
    xjs_unpin(vm, fn);
    xjs_vm_destroy(vm);
    assert(ta.live_bytes == 0 && ta.live_blocks == 0);
    printf("[c_host_test] Repeated eval, GC and host interruption passed.\n");
}

/* The Test262 harness and its test are separate scripts in the same realm. */
static void test_persistent_declarations(bool interpreter) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    unsigned interrupts = 0;
    if (interpreter) {
        xjs_set_jit_enabled(vm, false);
        assert(!xjs_jit_enabled(vm));
        xjs_set_interrupt_handler(vm, keep_running, &interrupts);
    }
    xjs_install_stdlib(vm);
    XjsVal result;
    const char *first =
        "'use strict'; var early=readValue();"
        "function readValue(){return value();}"
        "function value(){return 1;} function value(){return 2;}"
        "readValue.tag={n:40}; early;";
    assert(xjs_eval(vm, first, strlen(first), &result) == XJS_OK);
    assert(xjs_is_i32(result) && xjs_as_i32(result) == 2);
    XjsVal read = xjs_get_global(vm, "readValue");
    assert(xjs_is_function(read));
    assert(xjs_strict_eq(vm, read, xjs_obj_get(vm, xjs_global_object(vm), "readValue")));
    xjs_gc_collect(vm);

    const char *second = "readValue.tag.n + readValue();";
    assert(xjs_eval(vm, second, strlen(second), &result) == XJS_OK);
    assert(xjs_is_i32(result) && xjs_as_i32(result) == 42);
    const char *third = "function value(){return 7;} readValue();";
    assert(xjs_eval(vm, third, strlen(third), &result) == XJS_OK);
    assert(xjs_is_i32(result) && xjs_as_i32(result) == 7);
    const char *fourth = "value=()=>11; readValue();";
    assert(xjs_eval(vm, fourth, strlen(fourth), &result) == XJS_OK);
    assert(xjs_is_i32(result) && xjs_as_i32(result) == 11);
    const char *globals =
        "globalThis.value=()=>6;let separate=2;globalThis.separate=10;"
        "readValue()+separate;";
    assert(xjs_eval(vm, globals, strlen(globals), &result) == XJS_OK);
    assert(xjs_as_i32(result) == 8);

    /* Each new Function can move the module's code, constant, prototype
     * and IC arrays while the surrounding bytecode is still executing. */
    const char *nested =
        "function growTable(){let obj={n:5};let total=0;"
        "for(let i=0;i<100;i++){let f=new Function('return '+i);total+=f()+obj.n;}"
        "return total;}growTable();";
    assert(xjs_eval(vm, nested, strlen(nested), &result) == XJS_OK);
    assert(xjs_as_i32(result) == 5450);

    /* A new accessor invalidates a previously hot own-property transition. */
    const char *warm =
        "var writes=0;function store(o){o.hotKey=1;return o.hotKey;}"
        "function batch(){let n=0;for(let i=0;i<100;i++)n+=store({});return n;}"
        "batch();";
    assert(xjs_eval(vm, warm, strlen(warm), &result) == XJS_OK);
    assert(xjs_as_i32(result) == 100);
    const char *shadow =
        "Object.defineProperty(Object.prototype,'hotKey',{configurable:true,"
        "get(){return 4},set(v){writes+=v}});batch()+writes;";
    assert(xjs_eval(vm, shadow, strlen(shadow), &result) == XJS_OK);
    assert(xjs_as_i32(result) == 500);
    const char *restore = "delete Object.prototype.hotKey;batch()+writes;";
    assert(xjs_eval(vm, restore, strlen(restore), &result) == XJS_OK);
    assert(xjs_as_i32(result) == 200);

    /* Check the resolved callable again after rebinding and after
     * conversion to an accessor. Each getter and valueOf runs once. */
    const char *intrinsics =
        "let calls=0;const root=Math.sqrt,isArray=Array.isArray,ops={norm:root};"
        "function total(v){let n=0;for(let i=0;i<120;i++)n+=ops.norm(v);return n;}"
        "function count(v){let n=0;for(let i=0;i<120;i++)if(Array.isArray(v))n++;return n;}"
        "let ok=total(9)===360&&count([])===120&&count({})===0;"
        "ops.norm=function(v){calls++;return v;};"
        "Array.isArray=function(){calls++;return false;};"
        "ok=ok&&total(9)===1080&&count([])===0&&calls===240;"
        "Object.defineProperty(ops,'norm',{configurable:true,get(){calls++;return root;}});"
        "Object.defineProperty(Array,'isArray',{configurable:true,get(){calls++;return isArray;}});"
        "ok=ok&&total(9)===360&&count([])===120&&calls===480;"
        "Object.defineProperty(ops,'norm',{configurable:true,writable:true,value:root});"
        "Object.defineProperty(Array,'isArray',{configurable:true,writable:true,value:isArray});"
        "ok&&total({valueOf(){calls++;return 16;}})===480&&count([])===120&&calls===600;";
    assert(xjs_eval(vm, intrinsics, strlen(intrinsics), &result) == XJS_OK);
    assert(xjs_is_bool(result) && xjs_as_bool(result));

    /* Proxy is installed by the optional host library. A missing
     * attribute must not inherit a trap's temporary register value. */
    const char *proxy_desc =
        "(function(){const log=[];"
        "const d=new Proxy({enumerable:true,value:41,writable:true},{"
        "has(t,k){log.push('?'+k);return k in t;},"
        "get(t,k){log.push('!'+k);return t[k];}});"
        "const o={};Object.defineProperty(o,'x',d);o.x++;"
        "const p=Object.getOwnPropertyDescriptor(o,'x');"
        "return o.x===42&&!p.configurable&&p.enumerable&&log.join(',')==="
        "'?enumerable,!enumerable,?configurable,?value,!value,?writable,!writable,?get,?set';})();";
    assert(xjs_eval(vm, proxy_desc, strlen(proxy_desc), &result) == XJS_OK);
    assert(xjs_is_bool(result) && xjs_as_bool(result));

    /* Inherited attributes are read in order even after an ordinary
     * descriptor shape has been used repeatedly. */
    const char *inherited =
        "var target={}; for(let i=0;i<64;i++)"
        "Object.defineProperty(target,'x',{configurable:true,value:i});"
        "Object.defineProperty(Object.prototype,'enumerable',{configurable:true,"
        "get(){this.value=41;return true;}});"
        "Object.defineProperty(target,'y',{value:0});delete Object.prototype.enumerable;"
        "target.y===41 && Object.keys(target).join(',')==='y';";
    assert(xjs_eval(vm, inherited, strlen(inherited), &result) == XJS_OK);
    assert(xjs_is_bool(result) && xjs_as_bool(result));

    const char *accumulate =
        "let acc=2147483600;for(let i=0;i<100;i++)acc+=i&7;acc;";
    assert(xjs_eval(vm, accumulate, strlen(accumulate), &result) == XJS_OK);
    assert(xjs_is_number(result) && xjs_as_f64(result) == 2147483942.0);

    CompileInterrupt state = {vm, 0};
    xjs_set_interrupt_handler(vm, compile_during_loop, &state);
    const char *loop = "var guarded={hits:0};for(let i=0;i<9000;i++)guarded.hits++;guarded.hits;";
    assert(xjs_eval(vm, loop, strlen(loop), &result) == XJS_OK);
    assert(state.calls >= 2 && xjs_as_i32(result) == 9000);
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks);
}

/* One fresh standard-library VM per case in tests/semantics.py. */
static int eval_script(const char *source, size_t size, bool bytecode) {
    TestAlloc ta = {0};
    XjsConfig cfg = make_cfg(&ta, 8 * 1024 * 1024);
    XjsVm *vm = xjs_vm_create(&cfg);
    assert(vm);
    xjs_install_stdlib(vm);
    XjsVal result;
    XjsStatus status = bytecode
        ? xjs_load_bytecode_ex(vm, (const uint8_t *)source, size, XJS_BYTECODE_ROM_DATA, &result)
        : xjs_eval(vm, source, size, &result);
    if (status == XJS_OK) status = xjs_drain_microtasks(vm);
    if (status == XJS_ERR_SYNTAX)
        fprintf(stderr, "SyntaxError %s\n", xjs_last_error_msg(vm));
    if (status == XJS_ERR_EXCEPTION) {
        XjsVal error = xjs_get_exception(vm);
        if (xjs_is_object(error)) {
            size_t n = 0;
            const char *name = xjs_as_cstr(vm, xjs_obj_get(vm, error, "name"), &n);
            if (name) fprintf(stderr, "Uncaught %.*s\n", (int)n, name);
        }
    }
    xjs_vm_destroy(vm);
    assert(!ta.live_bytes && !ta.live_blocks);
    return status;
}


int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--eval")) return eval_script(argv[2], strlen(argv[2]), false);
    if (argc == 3 && (!strcmp(argv[1], "--eval-file") || !strcmp(argv[1], "--eval-xjb"))) {
        size_t size;
        char *source = read_script(argv[2], &size);
        int status = eval_script(source, size, !strcmp(argv[1], "--eval-xjb"));
        free(source);
        return status;
    }
    if (argc == 2 && !strcmp(argv[1], "--stress")) {
        for (int mode = 0; mode < 2; ++mode) {
            for (int order = 0; order < 2; ++order) {
                test_graph_budget(order, mode, 32, false);
                test_graph_budget(order, mode, 32, true);
            }
        }
        return 0;
    }
    test_operand_lifetimes();
    test_bytecode_images();
    test_vm_frame_limits();
    test_guarded_jit();
    test_host_class_capacity();
    test_mixed_loop_values();
    test_mixed_host_loop();
    test_bitwise_numbers();
    test_typed_strides();
    if (argc == 2 && !strcmp(argv[1], "--bytecode-jit")) return 0;
    test_dom_cycle_gc_and_callbacks();
    test_pinned_host_cycles();
    test_zero_copy_typed_array_and_exceptions();
    test_atomic_waiters();
    test_tight_budget_oom_containment();
    test_host_async_event_loop();
    test_map_set_modern_es_gc_zero_leak();
    test_coercion_reentry();
    test_hot_reentry();
    test_callback_images();
    test_weak_target_order();
    test_weak_collections();
    test_gc_mark_oom();
    test_object_integrity();
    test_native_iterator_budget();
    test_object_churn();
    for (int interpreter = 0; interpreter <= 1; ++interpreter) {
        test_persistent_declarations(interpreter);
        test_graph_budget(true, interpreter, 4, false);
        test_graph_budget(false, interpreter, 4, false);
    }
    test_pin_churn();
    test_short_text_lifetime();
    test_pool_trim(false);
    test_pool_trim(true);
    test_argument_window();
    test_private_and_promise_lifetimes();
    test_suspended_lifetimes();
    test_regexp_budget();
    test_value_lifetimes();
    printf("[c_host_test] ALL PURE-C11 EMBEDDING TESTS PASSED!\n");
    return 0;
}
