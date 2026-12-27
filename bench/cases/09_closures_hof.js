// Modern JS Phase-1 Workload 09: Lexical Closures, Shared Mutable Upvalues & Arrow Higher-Order Functions
function makeCounter(start, step) {
    let cur = start;
    const inc = () => {
        cur += step;
        return cur;
    };
    const add = (delta) => {
        cur += delta;
        return cur;
    };
    return { inc, add };
}

function applyTwice(fn, x) {
    return fn(fn(x));
}

let c1 = makeCounter(10, 3);
let c2 = makeCounter(100, 7);
let acc = 0;
const mul2 = x => x * 2 + 1;
for (let i = 0; i < 100000; i++) {
    acc += c1.inc() + c2.add(1) + applyTwice(mul2, i & 15);
    if ((i & 1023) === 0) {
        c1 = makeCounter(i & 31, 3);
    }
}
console.log(acc);
