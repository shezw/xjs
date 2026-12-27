// Intermediate ES Module importing from `./math.mjs` & re-exporting
import { PI, add } from "./math.mjs";

export { PI as HALF_TURN } from "./math.mjs";

const secretScale = 10; // module-private, must NOT leak or collide!

export function scaledSum(a, b) {
  return add(a, b) * secretScale;
}

export async function asyncCircleScore(r) {
  const v = await Promise.resolve(r * r * PI);
  return Math.round(v * 100);
}
