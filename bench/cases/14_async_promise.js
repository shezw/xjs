// Phase 3A Benchmark & Semantics Test: Promise + async/await + Microtask Queue
// Verifies FIFO microtask ordering, Promise chaining/all/race/finally, async class methods,
// try/catch/finally across await boundaries, and 10,000 async/await microtask throughput.

class AsyncService {
  constructor(factor) {
    this.factor = factor;
  }

  async compute(x) {
    const a = await Promise.resolve(x * this.factor);
    const b = await new Promise((resolve, reject) => {
      resolve(a + 7);
    });
    return b;
  }

  async mightFail(flag) {
    try {
      const v = await new Promise((resolve, reject) => {
        if (flag) {
          throw new Error("boom_sync");
        }
        reject("boom_async");
      });
      return v;
    } catch (e) {
      if (typeof e === "object") {
        return e.message === "boom_sync" ? 100 : -1;
      }
      return e === "boom_async" ? 200 : -2;
    }
  }
}

async function runAll() {
  const order = [];
  order.push("1");
  Promise.resolve().then(() => order.push("3"));
  Promise.resolve("4").then(v => {
    order.push(v);
    return Promise.resolve("6");
  }).then(v => {
    order.push(v);
  });
  order.push("2");
  await Promise.resolve();
  order.push("5");
  await Promise.resolve();
  order.push("7");

  const svc = new AsyncService(3);
  const c1 = await svc.compute(10); // 10*3 + 7 = 37
  const f1 = await svc.mightFail(true);  // 100
  const f2 = await svc.mightFail(false); // 200

  let finRan = 0;
  const finVal = await Promise.resolve(55)
    .finally(() => { finRan += 1; })
    .then(v => v + finRan); // 56

  const allRes = await Promise.all([
    Promise.resolve(10),
    20,
    svc.compute(5) // 22
  ]); // [10, 20, 22] -> sum 52

  const raceRes = await Promise.race([
    new Promise((res, rej) => {}),
    Promise.resolve(88)
  ]); // 88

  const caught = await Promise.reject(9).catch(e => e * 4); // 36

  // Async arrow closure + microtask throughput loop (5,000 async/await hops)
  const step = async (n) => {
    const x = await Promise.resolve(n);
    return x + 1;
  };
  let acc = 0;
  for (let i = 0; i < 5000; i++) {
    acc = await step(acc);
  }

  const total = c1 + f1 + f2 + finVal + allRes[0] + allRes[1] + allRes[2] + raceRes + caught + acc;
  console.log(order.join(",") + "|" + total);
}

const __done = runAll();
