// Diamond-shared ES Module leaf: verifies single evaluation & isolated module scope
let evalCount = 0;
evalCount += 1;

export const PI = 3.14159;
export function add(a, b = 1) {
  return a + b;
}
export function getEvalCount() {
  return evalCount;
}
export class Accumulator {
  constructor(init = 0) {
    this.value = init;
  }
  push(...nums) {
    for (const n of nums) this.value += n;
    return this.value;
  }
}
export default function doubleVal(x) {
  return x * 2;
}
