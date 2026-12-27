// Aster Real Workload 07: Complex Nested JSON.stringify & JSON.parse (from Aster/tests/desktop_jsc_eval.c)
function run() {
    const items = [];
    for (let i = 0; i < 3000; i++) {
        items.push({
            id: 30000 + i,
            title: 'Issue #' + i + ' reconciler scheduling latency check',
            state: i % 3 ? 'open' : 'closed',
            labels: ['bug', 'perf', 'desktop-' + (i % 5)],
            user: { login: 'dev' + (i % 50), id: 1000 + i },
            comments: i % 17,
            body: 'Reproduction steps for case ' + i
        });
    }
    const raw = JSON.stringify({ repo: 'facebook/react', total: items.length, items });
    let sum = 0;
    for (let k = 0; k < 5; k++) {
        const parsed = JSON.parse(raw);
        for (let i = 0; i < parsed.items.length; i++) sum += parsed.items[i].comments;
        sum += JSON.stringify(parsed).length;
    }
    return sum;
}
console.log(run());
