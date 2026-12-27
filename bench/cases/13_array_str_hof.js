// Phase-2 Workload 13: Modern Array HOF (map/filter/reduce/join), String methods & Object.keys/freeze
const csv = 'alpha,beta,gamma,delta,epsilon,zeta,eta,theta,iota,kappa';
let acc = 0;
for (let r = 0; r < 1000; r++) {
    const parts = csv.split(',');
    const filtered = parts.filter(s => s.includes('a') && !s.startsWith('g'));
    const lens = filtered.map(s => s.length + s.charCodeAt(0));
    acc += lens.reduce((a, b) => a + b, 0);
    if (r === 0) {
        const joined = filtered.join('|');
        if (joined.endsWith('kappa') && joined.slice(0, 5) === 'alpha') {
            acc += joined.length;
        }
    }
}
const cfg = Object.freeze({ mode: 'aster', tier: 2, flags: 7 });
try { cfg.tier = 999; } catch (e) {}
const keys = Object.keys(cfg);
console.log(acc + cfg.tier * 100 + keys.length);
