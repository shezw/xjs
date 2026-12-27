// Aster Real Workload 08: 2D Affine Transform Numeric Kernel (from Aster/tests/desktop_jsc_eval.c)
function run() {
    let acc = 0.0;
    for (let i = 0; i < 200000; i++) {
        const x = (i & 1023) * 0.5 + 1.25;
        const y = (i >> 10) * 0.75 + 0.5;
        const m00 = 0.9961947, m01 = -0.0871557, m10 = 0.0871557, m11 = 0.9961947;
        const tx = m00 * x + m01 * y + 12.5;
        const ty = m10 * x + m11 * y + 8.25;
        acc += (tx * 0.5 + ty * 0.25) - (i & 7);
    }
    return Math.round(acc);
}
console.log(run());
