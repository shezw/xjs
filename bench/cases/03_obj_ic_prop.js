// XJS / QuickJS / Node(V8) shared benchmark 03: 2M x 6 object property IC hot loop
let p = { x: 0.0, y: 0.0, vx: 0.25, vy: 0.75 };
for (let i = 0; i < 2000000; i++) {
    p.x += p.vx;
    p.y += p.vy;
}
console.log(p.x + p.y);
