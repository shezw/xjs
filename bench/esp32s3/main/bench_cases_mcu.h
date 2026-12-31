/*
 * XJS Engine
 * bench/esp32s3/main/bench_cases_mcu.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_ESP32S3_BENCH_CASES_MCU_H
#define XJS_ESP32S3_BENCH_CASES_MCU_H

typedef struct {
    const char *name;
    const char *expected;
    const char *source;
} JsScriptCase;

/*
 * 15-case MCU-scaled JS workload suite mirroring bench/cases/01..15.js.
 * Sized for 240 MHz Xtensa LX7 so each case runs in ~10..250 ms and fits inside
 * ESP32-S3's 512 KB internal SRAM (< 305 KiB peak per VM) even without PSRAM.
 */
static const JsScriptCase k_mcu_cases[] = {
    {"01_tight_loop_500k", "1750000",
     "let s = 0;\n"
     "for (let i = 0; i < 500000; i++) {\n"
     "    s += (i & 7);\n"
     "}\n"
     "console.log(s);\n"},

    {"02_fib26", "121393",
     "function fib(n) {\n"
     "    if (n < 2) return n;\n"
     "    return fib(n - 1) + fib(n - 2);\n"
     "}\n"
     "console.log(fib(26));\n"},

    {"03_obj_ic_prop_100k", "100000",
     "let p = { x: 0.0, y: 0.0, vx: 0.25, vy: 0.75 };\n"
     "for (let i = 0; i < 100000; i++) {\n"
     "    p.x += p.vx;\n"
     "    p.y += p.vy;\n"
     "}\n"
     "console.log(p.x + p.y);\n"},

    {"04_sieve2k_x16", "4848",
     "let total = 0;\n"
     "for (let r = 0; r < 16; r++) {\n"
     "    const N = 2000;\n"
     "    let flags = [];\n"
     "    for (let i = 0; i < N; i++) flags.push(1);\n"
     "    let count = 0;\n"
     "    for (let i = 2; i < N; i++) {\n"
     "        if (flags[i]) {\n"
     "            count++;\n"
     "            for (let j = i * i; j < N; j += i) flags[j] = 0;\n"
     "        }\n"
     "    }\n"
     "    total += count;\n"
     "}\n"
     "console.log(total);\n"},

    {"05_physics_f64_40k", "-308262",
     "let a = { x: 1.0, y: 2.0, vx: 0.01, vy: -0.02, m: 1.5 };\n"
     "let b = { x: -1.5, y: 0.5, vx: -0.01, vy: 0.01, m: 2.0 };\n"
     "let dt = 0.001;\n"
     "for (let i = 0; i < 40000; i++) {\n"
     "    let dx = a.x - b.x;\n"
     "    let dy = a.y - b.y;\n"
     "    let d2 = dx * dx + dy * dy + 0.01;\n"
     "    let inv = dt / (d2 * Math.sqrt(d2));\n"
     "    a.vx -= dx * b.m * inv;\n"
     "    a.vy -= dy * b.m * inv;\n"
     "    b.vx += dx * a.m * inv;\n"
     "    b.vy += dy * a.m * inv;\n"
     "    a.x += a.vx * dt;\n"
     "    a.y += a.vy * dt;\n"
     "    b.x += b.vx * dt;\n"
     "    b.y += b.vy * dt;\n"
     "}\n"
     "console.log(((a.x + b.y) * 1000000) | 0);\n"},

    {"06_aster_vdom_40x15", "1200",
     "function run() {\n"
     "    function h(type, props, children) {\n"
     "        return { type, props, children, key: props ? props.key : 0 };\n"
     "    }\n"
     "    function makeTree(n, salt) {\n"
     "        const rows = new Array(n);\n"
     "        for (let i = 0; i < n; i++) {\n"
     "            rows[i] = h('div', { key: i, className: (i & 1) ? 'odd' : 'even', idx: i + salt }, [\n"
     "                h('span', { key: 1 }, 'item-' + (i + salt)),\n"
     "                h('button', { key: 2, disabled: (i % 7 === 0) }, 'act')\n"
     "            ]);\n"
     "        }\n"
     "        return h('section', { id: 'root' }, rows);\n"
     "    }\n"
     "    function diff(a, b) {\n"
     "        if (typeof a === 'string' || typeof b === 'string') return a === b ? 0 : 1;\n"
     "        let patches = (a.type !== b.type ? 1 : 0);\n"
     "        if (a.props && b.props) {\n"
     "            if (a.props.className !== b.props.className) patches++;\n"
     "            if (a.props.idx !== b.props.idx) patches++;\n"
     "            if (a.props.disabled !== b.props.disabled) patches++;\n"
     "        }\n"
     "        const ac = a.children, bc = b.children;\n"
     "        if (Array.isArray(ac) && Array.isArray(bc)) {\n"
     "            const len = ac.length < bc.length ? ac.length : bc.length;\n"
     "            for (let i = 0; i < len; i++) patches += diff(ac[i], bc[i]);\n"
     "        } else if (ac !== bc) patches++;\n"
     "        return patches;\n"
     "    }\n"
     "    let total = 0;\n"
     "    let prev = makeTree(40, 0);\n"
     "    for (let r = 1; r <= 15; r++) {\n"
     "        const next = makeTree(40, r);\n"
     "        total += diff(prev, next);\n"
     "        prev = next;\n"
     "    }\n"
     "    return total;\n"
     "}\n"
     "console.log(run());\n"},

    {"07_aster_json_32x10", "69470",
     "function run() {\n"
     "    const items = [];\n"
     "    for (let i = 0; i < 32; i++) {\n"
     "        items.push({\n"
     "            id: 30000 + i,\n"
     "            title: 'Issue #' + i + ' reconciler scheduling latency check',\n"
     "            state: i % 3 ? 'open' : 'closed',\n"
     "            labels: ['bug', 'perf', 'desktop-' + (i % 5)],\n"
     "            user: { login: 'dev' + (i % 50), id: 1000 + i },\n"
     "            comments: i % 17,\n"
     "            body: 'Reproduction steps for case ' + i\n"
     "        });\n"
     "    }\n"
     "    const raw = JSON.stringify({ repo: 'facebook/react', total: items.length, items });\n"
     "    let sum = 0;\n"
     "    for (let k = 0; k < 10; k++) {\n"
     "        const parsed = JSON.parse(raw);\n"
     "        for (let i = 0; i < parsed.items.length; i++) sum += parsed.items[i].comments;\n"
     "        sum += JSON.stringify(parsed).length;\n"
     "    }\n"
     "    return sum;\n"
     "}\n"
     "console.log(run());\n"},

    {"08_aster_numeric_20k", "2765159",
     "function run() {\n"
     "    let acc = 0.0;\n"
     "    for (let i = 0; i < 20000; i++) {\n"
     "        const x = (i & 1023) * 0.5 + 1.25;\n"
     "        const y = (i >> 10) * 0.75 + 0.5;\n"
     "        const m00 = 0.9961947, m01 = -0.0871557, m10 = 0.0871557, m11 = 0.9961947;\n"
     "        const tx = m00 * x + m01 * y + 12.5;\n"
     "        const ty = m10 * x + m11 * y + 8.25;\n"
     "        acc += (tx * 0.5 + ty * 0.25) - (i & 7);\n"
     "    }\n"
     "    return Math.round(acc);\n"
     "}\n"
     "console.log(run());\n"},

    {"09_closures_hof_15k", "137204333",
     "function makeCounter(start, step) {\n"
     "    let cur = start;\n"
     "    const inc = () => { cur += step; return cur; };\n"
     "    const add = (delta) => { cur += delta; return cur; };\n"
     "    return { inc, add };\n"
     "}\n"
     "function applyTwice(fn, x) { return fn(fn(x)); }\n"
     "let c1 = makeCounter(10, 3);\n"
     "let c2 = makeCounter(100, 7);\n"
     "let acc = 0;\n"
     "const mul2 = x => x * 2 + 1;\n"
     "for (let i = 0; i < 15000; i++) {\n"
     "    acc += c1.inc() + c2.add(1) + applyTwice(mul2, i & 15);\n"
     "    if ((i & 1023) === 0) c1 = makeCounter(i & 31, 3);\n"
     "}\n"
     "console.log(acc);\n"},

    {"10_class_dom_120x25", "4500000",
     "class Node {\n"
     "    constructor(id) { this.id = id; this.dirty = 1; }\n"
     "    area() { return 0; }\n"
     "}\n"
     "class BoxElement extends Node {\n"
     "    constructor(id, w, h) { super(id); this.w = w; this.h = h; }\n"
     "    area() { return this.w * this.h; }\n"
     "    resize(dw, dh) { this.w += dw; this.h += dh; }\n"
     "}\n"
     "class CanvasBox extends BoxElement {\n"
     "    constructor(id, w, h, dpr) { super(id, w, h); this.dpr = dpr; }\n"
     "    area() { return super.area() * this.dpr * this.dpr; }\n"
     "}\n"
     "const boxes = [];\n"
     "for (let i = 0; i < 120; i++) {\n"
     "    boxes.push(new CanvasBox(i, (i & 31) + 4, (i & 15) + 4, 2));\n"
     "}\n"
     "let total = 0;\n"
     "for (let r = 0; r < 25; r++) {\n"
     "    for (let i = 0; i < boxes.length; i++) {\n"
     "        const b = boxes[i];\n"
     "        b.resize(1, 0);\n"
     "        total += b.area();\n"
     "    }\n"
     "}\n"
     "const okInst = (boxes[0] instanceof CanvasBox) && (boxes[0] instanceof BoxElement) && (boxes[0] instanceof Node);\n"
     "console.log(okInst ? total : -1);\n"},

    {"11_try_catch_2k", "56000",
     "function validate(v, depth) {\n"
     "    if (depth > 0) return validate(v, depth - 1);\n"
     "    if (v < 0) throw new RangeError('negative');\n"
     "    if (v === 0) throw TypeError('zero');\n"
     "    return v * 3;\n"
     "}\n"
     "let okCount = 0, rangeCount = 0, typeCount = 0, sum = 0;\n"
     "for (let i = 0; i < 2000; i++) {\n"
     "    const mode = i % 5;\n"
     "    try {\n"
     "        const val = mode === 0 ? -1 : (mode === 1 ? 0 : mode);\n"
     "        sum += validate(val, 4);\n"
     "        okCount++;\n"
     "    } catch (e) {\n"
     "        if (e instanceof RangeError && e instanceof Error && e.message === 'negative') {\n"
     "            rangeCount++;\n"
     "        } else if (e instanceof TypeError && e instanceof Error && e.message === 'zero') {\n"
     "            typeCount++;\n"
     "        }\n"
     "    }\n"
     "}\n"
     "console.log(sum + okCount + rangeCount * 10 + typeCount * 100);\n"},

    {"12_typed_array_dsp_2k", "1766174",
     "const PIXELS = 2048;\n"
     "const rgba = new Uint8Array(PIXELS * 4);\n"
     "let checksum = 0;\n"
     "for (let pass = 0; pass < 8; pass++) {\n"
     "    for (let i = 0; i < PIXELS; i++) {\n"
     "        const o = i * 4;\n"
     "        rgba[o] = (i + pass) & 255;\n"
     "        rgba[o + 1] = (i >> 4) & 255;\n"
     "        rgba[o + 2] = (i >> 8) & 255;\n"
     "        rgba[o + 3] = 255;\n"
     "    }\n"
     "    for (let i = 0; i < PIXELS; i++) {\n"
     "        const o = i * 4;\n"
     "        const luma = (rgba[o] * 77 + rgba[o + 1] * 150 + rgba[o + 2] * 29) >> 8;\n"
     "        rgba[o] = luma;\n"
     "        checksum += luma;\n"
     "    }\n"
     "}\n"
     "const samples = new Float32Array(2048);\n"
     "for (let i = 0; i < samples.length; i++) samples[i] = (i & 255) * 0.25;\n"
     "let energy = 0.0;\n"
     "for (let pass = 0; pass < 8; pass++) {\n"
     "    for (let i = 1; i < samples.length - 1; i++) {\n"
     "        energy += samples[i - 1] * 0.25 + samples[i] * 0.5 + samples[i + 1] * 0.25;\n"
     "    }\n"
     "}\n"
     "console.log(checksum + Math.round(energy) + rgba.byteLength);\n"},

    {"13_array_str_hof_100", "88345",
     "const csv = 'alpha,beta,gamma,delta,epsilon,zeta,eta,theta,iota,kappa';\n"
     "let acc = 0;\n"
     "for (let r = 0; r < 100; r++) {\n"
     "    const parts = csv.split(',');\n"
     "    const filtered = parts.filter(s => s.includes('a') && !s.startsWith('g'));\n"
     "    const lens = filtered.map(s => s.length + s.charCodeAt(0));\n"
     "    acc += lens.reduce((a, b) => a + b, 0);\n"
     "    if (r === 0) {\n"
     "        const joined = filtered.join('|');\n"
     "        if (joined.endsWith('kappa') && joined.slice(0, 5) === 'alpha') acc += joined.length;\n"
     "    }\n"
     "}\n"
     "const cfg = Object.freeze({ mode: 'aster', tier: 2, flags: 7 });\n"
     "try { cfg.tier = 999; } catch (e) {}\n"
     "const keys = Object.keys(cfg);\n"
     "console.log(acc + cfg.tier * 100 + keys.length);\n"},

    {"14_async_promise_500", "1,2,3,4,5,7,6|1069",
     "class AsyncService {\n"
     "  constructor(factor) { this.factor = factor; }\n"
     "  async compute(x) {\n"
     "    const a = await Promise.resolve(x * this.factor);\n"
     "    const b = await new Promise((resolve) => { resolve(a + 7); });\n"
     "    return b;\n"
     "  }\n"
     "  async mightFail(flag) {\n"
     "    try {\n"
     "      const v = await new Promise((resolve, reject) => {\n"
     "        if (flag) throw new Error('boom_sync');\n"
     "        reject('boom_async');\n"
     "      });\n"
     "      return v;\n"
     "    } catch (e) {\n"
     "      if (typeof e === 'object') return e.message === 'boom_sync' ? 100 : -1;\n"
     "      return e === 'boom_async' ? 200 : -2;\n"
     "    }\n"
     "  }\n"
     "}\n"
     "async function runAll() {\n"
     "  const order = [];\n"
     "  order.push('1');\n"
     "  Promise.resolve().then(() => order.push('3'));\n"
     "  Promise.resolve('4').then(v => { order.push(v); return Promise.resolve('6'); }).then(v => { order.push(v); });\n"
     "  order.push('2');\n"
     "  await Promise.resolve();\n"
     "  order.push('5');\n"
     "  await Promise.resolve();\n"
     "  order.push('7');\n"
     "  const svc = new AsyncService(3);\n"
     "  const c1 = await svc.compute(10);\n"
     "  const f1 = await svc.mightFail(true);\n"
     "  const f2 = await svc.mightFail(false);\n"
     "  let finRan = 0;\n"
     "  const finVal = await Promise.resolve(55).finally(() => { finRan += 1; }).then(v => v + finRan);\n"
     "  const allRes = await Promise.all([Promise.resolve(10), 20, svc.compute(5)]);\n"
     "  const raceRes = await Promise.race([new Promise(() => {}), Promise.resolve(88)]);\n"
     "  const caught = await Promise.reject(9).catch(e => e * 4);\n"
     "  const step = async (n) => { const x = await Promise.resolve(n); return x + 1; };\n"
     "  let acc = 0;\n"
     "  for (let i = 0; i < 500; i++) acc = await step(acc);\n"
     "  const total = c1 + f1 + f2 + finVal + allRes[0] + allRes[1] + allRes[2] + raceRes + caught + acc;\n"
     "  console.log(order.join(',') + '|' + total);\n"
     "}\n"
     "const __done = runAll();\n"},

    {"15_es_collections_500", "aster:9090/n=5|9105|7|20|500|374250|498|62439|64|2016|383",
     "function aggregate(scale = 2, ...items) {\n"
     "  let total = 0;\n"
     "  for (const x of items) total += x * scale;\n"
     "  return total;\n"
     "}\n"
     "const baseCfg = { host: 'aster', port: 8080, retry: null };\n"
     "const merged = { ...baseCfg, port: 9090, tls: true };\n"
     "const { host, port: p, retry = 3, missing = 7 } = merged;\n"
     "const optVal = (baseCfg.retry ?? 10) + (baseCfg.nested?.deep?.val ?? 5) + (merged?.port ?? 0);\n"
     "const [head, second = 99, ...tail] = [11, undefined, 22, 33, 44];\n"
     "const combined = [head, ...tail, second];\n"
     "const tag = `${host}:${p}/${`n=${combined.length}`}`;\n"
     "const cache = new Map();\n"
     "for (let i = 0; i < 500; i++) cache.set('k' + (i & 511), i * 3);\n"
     "let mapHits = 0, mapSum = 0;\n"
     "for (let i = 0; i < 500; i++) {\n"
     "  const key = 'k' + (i & 511);\n"
     "  if (cache.has(key)) { mapHits += 1; mapSum += cache.get(key); }\n"
     "}\n"
     "cache.delete('k0');\n"
     "cache.delete('k1');\n"
     "let iterSum = 0;\n"
     "for (const [k, v] of cache) {\n"
     "  if (k.startsWith('k')) iterSum += (v & 255);\n"
     "}\n"
     "const uniq = new Set([10, 20, 20, 30, 10, 40]);\n"
     "for (let i = 0; i < 200; i++) uniq.add(i & 63);\n"
     "let setSum = 0;\n"
     "for (const v of uniq) setSum += v;\n"
     "let charSum = 0;\n"
     "for (const ch of 'ASTER') charSum += ch.charCodeAt(0);\n"
     "const agg = aggregate(undefined, 1, 2, 3, 4);\n"
     "console.log(`${tag}|${optVal}|${retry + missing}|${agg}|${mapHits}|${mapSum}|${cache.size}|${iterSum}|${uniq.size}|${setSum}|${charSum}`);\n"},
};

typedef struct {
    const char *name;
    int iterations;
    int expected;
    const char *source;
} HotCallCase;

#define MCU_BENCH(setup, body) "(function(){" setup "return function bench(n){" body "};})();"
#define MCU_SUM(expr) "let s=0;for(let i=0;i<limit;i++){s+=" expr ";}return s;"
#define MCU_READ(cond) MCU_BENCH("let a=[];for(let i=0;i<256;i++){if(" cond ")" \
                                 "{a[i]={x:i,y:i+1};}else{a[i]={y:i+1,x:i};}}", \
                                 "const limit=n;" MCU_SUM("a[i&255].x"))

/*
 * 10-case warm function call suite mirroring bench/hot_paths.c (10x scaled for 240 MHz MCU).
 */
static const HotCallCase k_mcu_hot_paths[] = {
    {"parameter bound", 100000, 350000,
     MCU_BENCH("", "let s=0;for(let i=0;i<n;i++){s+=i&7;}return s;")},
    {"constant bound", 100000, 350000,
     MCU_BENCH("", "const limit=n;" MCU_SUM("i&7"))},
    {"local recursion", 22, 17711,
     MCU_BENCH("", "function fib(x){if(x<2)return x;return fib(x-1)+fib(x-2);}return fib(n);")},
    {"eight calls", 10000, 1273080,
     MCU_BENCH("", "const limit=n;function f0(x){return x&255;}"
                   "function f1(x){return f0(x);}function f2(x){return f1(x);}"
                   "function f3(x){return f2(x);}function f4(x){return f3(x);}"
                   "function f5(x){return f4(x);}function f6(x){return f5(x);}"
                   "function f7(x){return f6(x);}" MCU_SUM("f7(i)"))},
    {"one shape", 25000, 3180108, MCU_READ("true")},
    {"alternating", 25000, 3180108, MCU_READ("i&1")},
    {"grouped", 25000, 3180108, MCU_READ("i<128")},
    {"eight fields deep", 25000, 787020,
     MCU_BENCH("let a=[];for(let i=0;i<64;i++){"
               "a[i]={next:{next:{next:{next:{next:{next:{next:{x:i,y:i+1}}}}}}}};}",
               "const limit=n;" MCU_SUM("a[i&63].next.next.next.next.next.next.next.x"))},
    {"reuse object", 15000, 1957096,
     MCU_BENCH("", "const limit=n;let p={x:0,y:0};let s=0;for(let i=0;i<limit;i++){"
                   "p.x=i&255;p.y=i&7;s+=p.x+p.y;}return s;")},
    {"allocate objects", 15000, 1957096,
     MCU_BENCH("", "const limit=n;let s=0;for(let i=0;i<limit;i++){"
                   "let p={x:i&255,y:i&7};s+=p.x+p.y;}return s;")},
};

#endif /* XJS_ESP32S3_BENCH_CASES_MCU_H */
