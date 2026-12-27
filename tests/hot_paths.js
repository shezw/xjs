// Run with the CLI, the bytecode-only runtime, and QuickJS. An early exit or
// a failed check must never produce the final success line.
function check(label, actual, expected) {
    if (actual !== expected) {
        console.log(label, actual, expected);
        throw new Error(label);
    }
}

function count(n, changeAt, next) {
    let total = 0;
    for (let i = 0; i < n; i++) {
        if (i === changeAt) { n = next; continue; }
        total++;
    }
    return total;
}
check('limit shrinks', count(500, 150, 1), 150);
check('limit grows', count(200, 120, 500), 499);
check('fractional limit', count(3.5, -1, 0), 4);
check('string limit', count('10', -1, 0), 10);
check('type change after warmup', count(500, 125, '129'), 128);
check('empty', count(0, -1, 0), 0);
function viaClosure(n) {
    function stop() { n = 0; }
    let count = 0;
    for (let i = 0; i < n; ++i) {
        count++;
        if (i === 64) stop();
    }
    return count;
}
check('captured limit', viaClosure(400), 65);
function loopBindings(n) {
    let callbacks = [];
    for (let i = 0; i < n; i++) callbacks[i] = () => i;
    return callbacks[0]() + callbacks[23]() + callbacks[n - 1]();
}
check('per-iteration binding', loopBindings(100), 122);
let jumps = 0;
outer: for (let i = 0; i < 100; i++) {
    for (let j = 0; j < 200; j++) {
        if (j === i) continue outer;
        jumps++;
    }
}
check('labeled continue', jumps, 4950);
function overflow(n) {
    let count = 0;
    for (let i = 2147483600; i < n; i++) {
        count++;
        if (count > 100) break;
    }
    return count;
}
check('integer overflow', overflow(2147483649), 49);

function capture(seed) {
    let offset = seed;
    function inner(i) { return i + offset; }
    function outer(i) { return inner(i); }
    let sum = 0;
    for (let i = 0; i < 1000; i++) {
        offset = i & 1;
        sum += outer(i);
    }
    check('open captures', sum, 500000);
    return outer;
}
const closed = capture(3);
check('closed captures', closed(41), 42);
function recursive(seed) {
    return function recurse(n) { return n < 1 ? seed : recurse(n - 1) + 1; };
}
const recur = recursive(17);
check('recursive closure', recur(80), 97);
const selfRef = function named() { return () => named; };
check('captured function identity', selfRef()() === selfRef, true);
const shadow = function named(named) { return named + 1; };
check('shadowed function name', shadow(9), 10);

function counter() {
    let value = 0;
    return () => ++value;
}
const increment = counter();
function addAfterCall(fn, y) { return fn() + y; }
function wrapper(fn, y) { return addAfterCall(fn, y); }
for (let i = 0; i < 200; i++) wrapper(increment, 1);
check('bailout after write', wrapper(increment, 'x'), '201x');
check('single increment', increment(), 202);

function read(xs, n) {
    let total = 0;
    for (let i = 0; i < n; i++) total += xs[i & 255].x;
    return total;
}
const xs = new Array(256);
for (let i = 0; i < 256; i++) xs[i] = {x: 1, y: 7};
check('one shape', read(xs, 1024), 1024);
for (let i = 128; i < 256; i++) xs[i] = {y: 7, x: 2};
check('late second shape', read(xs, 1024), 1536);
for (let i = 0; i < 256; i++) xs[i] = i & 1 ? {x: 1, y: 7} : {y: 7, x: 2};
check('alternating shapes', read(xs, 1024), 1536);
xs[20] = {z: -1, y: 7, x: 8};
check('third shape', read(xs, 1024), 1560);
xs[20].x = 4;
check('slot mutation', read(xs, 1024), 1544);
check('array length', xs.length, 256);
check('non-numeric array argument', new Array('abc')[0], 'abc');
function badLength(n) {
    try { return new Array(n).length; }
    catch (e) { return e instanceof RangeError; }
}
check('negative length', badLength(-1), true);
check('fractional length', badLength(1.5), true);
console.log('hot paths passed');
