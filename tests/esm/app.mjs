// Entry ES Module: tests default import, named import + alias, namespace import, diamond dedup & async export
import dbl, { add as sum2, Accumulator, getEvalCount } from "./math.mjs";
import * as geom from "./geom.mjs";

const secretScale = 999; // same local name as in geom.mjs -> verifies strict module scope isolation!

async function main() {
  const acc = new Accumulator(5);
  acc.push(1, 2, 3, 4); // 15
  const score = await geom.asyncCircleScore(2); // round(4 * 3.14159 * 100) = 1257
  const res = `${dbl(7)}|${sum2(10)}|${acc.value}|${geom.scaledSum(3, 4)}|${Math.round(geom.HALF_TURN * 100)}|${score}|${getEvalCount()}|${secretScale}`;
  console.log(res);
}

main();
