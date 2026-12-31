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

// Exercise the counted-loop back edge after the interpreter has warmed
// the site. The second update can overflow after the first has committed.
function sumWords(first, n) {
    let prev = 0;
    for (let i = 0; i < n; i++) {
        prev += i & 7;
        first += prev;
    }
    return first + '/' + prev;
}
check('checked additions', sumWords(0, 80), '10920/280');
check('overflow after update', sumWords(2147482000, 80), '2147492920/280');
check('late string accumulator', sumWords('s', 4), 's0136/6');
function subtractWords(n) {
    let value = -2147483600;
    for (let i = 0; i < n; i++) value -= 2;
    return value;
}
check('underflow', subtractWords(101), -2147483802);

function couple(a, b) {
    for (let i = 0; i < 128; i++) {
        a.x += b.x;
        b.x -= 0.25;
    }
    return a.x + '/' + b.x;
}
check('two receivers', couple({x: 1}, {x: 32}), '2065/0');
const same = {x: 0.25};
check('aliased receivers', couple(same, same), '0.25/0.25');
check('new layout', couple({y: 1, x: 1}, {x: 32}), '2065/0');
let accessCount = 0;
const sink = {
    get x() { accessCount++; return 1; },
    set x(v) { accessCount++; }
};
check('getter and setter', couple(sink, {x: 32}), '1/0');
check('observable writes', accessCount, 257);
function advance(p, delta) {
    for (let i = 0; i < 96; i++) {
        p.x += delta;
        p.y = p.x * delta;
    }
}
const point = {x: 0, y: 0};
advance(point, 0.25);
check('read updated field', point.y, 6);
point.x = 0;
advance(point, -0);
check('preserve negative zero', 1 / point.y, -1 / 0);
advance(point, 0 / 0);
check('canonical NaN', point.x !== point.x && point.y !== point.y, true);
const text = {x: 'x', y: 0};
advance(text, 1);
check('non-number field', text.x.length, 97);

// A temporary can hold the old field or accumulator across a write.
function snapshot(p, step, n) {
    let sum = 1;
    for (let i = 0; i < n; i++) {
        const x = p.x, oldSum = sum;
        p.x += step;
        sum += step;
        p.y = x + oldSum;
    }
    return p.x + '/' + p.y + '/' + sum;
}
check('copies before store', snapshot({x: 2, y: 0}, 0.25, 128), '34/66.5/33');
check('fractional bound', snapshot({x: 2, y: 0}, 0.25, 3.25), '3/4.5/2');
check('empty loop', snapshot({x: 2, y: 0}, 0.25, 0), '2/0/1');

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
// Each frame captures four locals out of register order. Over 256 remain
// open at once. A later call reuses both the pool and the stack slots.
function manyCaptures(n) {
    let a = n + 1, b = n + 2, c = n + 3, d = n + 4;
    const f = () => d * 1000 + b * 100 + c * 10 + a;
    if (n === 0) return f;
    const deepest = manyCaptures(n - 1);
    a = 999; b = 998; c = 997; d = 996;
    return deepest;
}
const deepest = manyCaptures(80);
check('324 open captures', deepest(), 4231);
check('364 open captures', manyCaptures(90)(), 4231);
check('closed captures after stack reuse', deepest(), 4231);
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

// A chained read can forward the previous value to the next guard. A miss
// must still resume with the intermediate receiver in the VM register.
function deepRead(rows, n) {
    let total = 0;
    for (let i = 0; i < n; i++) total += rows[i & 1].next.child.data.x;
    return total;
}
const rows = [{next: {child: {data: {x: 1}}}}, {next: {child: {data: {x: 3}}}}];
check('deep read', deepRead(rows, 2048), 4096);
rows[1].next = {pad: 0, child: {data: {x: 5}}};
check('deep second shape', deepRead(rows, 2048), 6144);
rows[1].next = {a: 0, b: 1, child: {data: {x: 7}}};
check('deep third shape bailout', deepRead(rows, 2048), 8192);

// Grow the object pool several times, retaining all the results through GC.
function keepObjects(n) {
    const items = new Array(n);
    for (let i = 0; i < n; i++) items[i] = {x: i, y: i + 1};
    let total = 0;
    for (let i = 0; i < n; i++) total += items[i].x;
    return total;
}
check('grow live pool', keepObjects(5000), 12497500);
check('closed captures after collection', deepest(), 4231);

// "135" and "140" collide in the parser's 128-entry short string table.
const encoded = '["135","135","140","135","","","line\\nbreak"]';
const parsed = JSON.parse(encoded);
check('JSON collision and escape roundtrip', JSON.stringify(parsed), encoded);
const map = new Map();
map.set(parsed[0], 1);
map.set(parsed[2], 2);
map.set('135', 3);
check('shared and local keys', map.size, 2);
check('dynamic key', map.get('1' + 40), 2);
function addOne(x) { return x + 1; }
function appendOne(x) { x += 1; return x; }
function incrementOne(x) { return ++x; }
function subtractOne(x) { return x - 1; }
let numericSum = 0;
for (let i = 0; i < 500; i++) {
    numericSum += addOne(i) + appendOne(i) + incrementOne(i) + subtractOne(i);
}
check('integer warmup', numericSum, 500000);
check('string plus immediate', addOne('abc'), 'abc1');
check('string plus equals', appendOne('abc'), 'abc1');
check('numeric increment', incrementOne('9'), 10);
check('numeric subtraction', subtractOne('2'), 1);
check('reclaimed string slots', keepObjects(6000), 17997000);
check('cached hash after collection', map.get(JSON.parse('["135"]')[0]), 3);
check('preserved strings after collection', JSON.stringify(parsed), encoded);
console.log('hot paths passed');
