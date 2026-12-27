// Aster Real Workload 06: Virtual DOM Tree Construction & Diff (from Aster/tests/desktop_jsc_eval.c)
function run() {
    function h(type, props, children) {
        return { type, props, children, key: props ? props.key : 0 };
    }
    function makeTree(n, salt) {
        const rows = new Array(n);
        for (let i = 0; i < n; i++) {
            rows[i] = h('div', { key: i, className: (i & 1) ? 'odd' : 'even', idx: i + salt }, [
                h('span', { key: 1 }, 'item-' + (i + salt)),
                h('button', { key: 2, disabled: (i % 7 === 0) }, 'act')
            ]);
        }
        return h('section', { id: 'root' }, rows);
    }
    function diff(a, b) {
        if (typeof a === 'string' || typeof b === 'string') return a === b ? 0 : 1;
        let patches = (a.type !== b.type ? 1 : 0);
        if (a.props && b.props) {
            if (a.props.className !== b.props.className) patches++;
            if (a.props.idx !== b.props.idx) patches++;
            if (a.props.disabled !== b.props.disabled) patches++;
        }
        const ac = a.children, bc = b.children;
        if (Array.isArray(ac) && Array.isArray(bc)) {
            const len = ac.length < bc.length ? ac.length : bc.length;
            for (let i = 0; i < len; i++) patches += diff(ac[i], bc[i]);
        } else if (ac !== bc) patches++;
        return patches;
    }
    let total = 0;
    let prev = makeTree(4000, 0);
    for (let r = 1; r <= 5; r++) {
        const next = makeTree(4000, r);
        total += diff(prev, next);
        prev = next;
    }
    return total;
}
console.log(run());
