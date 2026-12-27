// Phase 4A Benchmark & Semantics Test: Modern ES Syntax + Native Map & Set Collections
// Tests template literals, ??, ?., destructuring, spread, default/rest params, for..of,
// and high-volume Map/Set hashing + insertion-order iteration.

function aggregate(scale = 2, ...items) {
  let total = 0;
  for (const x of items) {
    total += x * scale;
  }
  return total;
}

const baseCfg = { host: "aster", port: 8080, retry: null };
const merged = { ...baseCfg, port: 9090, tls: true };
const { host, port: p, retry = 3, missing = 7 } = merged;
const optVal = (baseCfg.retry ?? 10) + (baseCfg.nested?.deep?.val ?? 5) + (merged?.port ?? 0);

const [head, second = 99, ...tail] = [11, undefined, 22, 33, 44];
const combined = [head, ...tail, second];
const tag = `${host}:${p}/${`n=${combined.length}`}`;

// High-volume Map & Set workload (20,000 lookups/inserts + insertion-order for..of + delete)
const cache = new Map();
for (let i = 0; i < 4000; i++) {
  cache.set("k" + (i & 1023), i * 3);
}
let mapHits = 0;
let mapSum = 0;
for (let i = 0; i < 4000; i++) {
  const key = "k" + (i & 1023);
  if (cache.has(key)) {
    mapHits += 1;
    mapSum += cache.get(key);
  }
}
cache.delete("k0");
cache.delete("k1");
let iterSum = 0;
for (const [k, v] of cache) {
  if (k.startsWith("k")) iterSum += (v & 255);
}

const uniq = new Set([10, 20, 20, 30, 10, 40]);
for (let i = 0; i < 500; i++) {
  uniq.add(i & 63);
}
let setSum = 0;
for (const v of uniq) {
  setSum += v;
}

let charSum = 0;
for (const ch of "ASTER") {
  charSum += ch.charCodeAt(0);
}

const agg = aggregate(undefined, 1, 2, 3, 4);
console.log(`${tag}|${optVal}|${retry + missing}|${agg}|${mapHits}|${mapSum}|${cache.size}|${iterSum}|${uniq.size}|${setSum}|${charSum}`);
