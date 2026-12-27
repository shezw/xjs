// Phase-2 Workload 11: Deep Stack Unwinding try/catch/throw & Builtin Error/TypeError/RangeError Hierarchy
function validate(v, depth) {
    if (depth > 0) return validate(v, depth - 1);
    if (v < 0) throw new RangeError('negative');
    if (v === 0) throw TypeError('zero');
    return v * 3;
}

let okCount = 0, rangeCount = 0, typeCount = 0, sum = 0;
for (let i = 0; i < 20000; i++) {
    const mode = i % 5;
    try {
        const val = mode === 0 ? -1 : (mode === 1 ? 0 : mode);
        sum += validate(val, 4);
        okCount++;
    } catch (e) {
        if (e instanceof RangeError && e instanceof Error && e.message === 'negative') {
            rangeCount++;
        } else if (e instanceof TypeError && e instanceof Error && e.message === 'zero') {
            typeCount++;
        }
    }
}
console.log(sum + okCount + rangeCount * 10 + typeCount * 100);
