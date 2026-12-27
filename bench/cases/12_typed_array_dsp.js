// Phase-2 Workload 12: TypedArray Pixel Alpha Blend (Uint8Array) & DSP Filter (Float32Array) — Aster Canvas/Audio
const PIXELS = 65536; // 256x256 RGBA = 262,144 bytes
const rgba = new Uint8Array(PIXELS * 4);
for (let i = 0; i < PIXELS; i++) {
    const o = i * 4;
    rgba[o] = i & 255;
    rgba[o + 1] = (i >> 4) & 255;
    rgba[o + 2] = (i >> 8) & 255;
    rgba[o + 3] = 255;
}
let checksum = 0;
for (let i = 0; i < PIXELS; i++) {
    const o = i * 4;
    const r = rgba[o];
    const g = rgba[o + 1];
    const b = rgba[o + 2];
    const luma = (r * 77 + g * 150 + b * 29) >> 8;
    rgba[o] = luma;
    checksum += luma;
}

const samples = new Float32Array(16384);
for (let i = 0; i < samples.length; i++) {
    samples[i] = (i & 255) * 0.25;
}
let energy = 0.0;
for (let i = 1; i < samples.length - 1; i++) {
    const y = samples[i - 1] * 0.25 + samples[i] * 0.5 + samples[i + 1] * 0.25;
    energy += y;
}
console.log(checksum + Math.round(energy) + rgba.byteLength);
