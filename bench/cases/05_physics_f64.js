// XJS / QuickJS / Node(V8) shared benchmark 05: 1M f64 2-body physics integration
let a = { x: 1.0, y: 2.0, vx: 0.01, vy: -0.02, m: 1.5 };
let b = { x: -1.5, y: 0.5, vx: -0.01, vy: 0.01, m: 2.0 };
let dt = 0.001;
for (let i = 0; i < 1000000; i++) {
    let dx = a.x - b.x;
    let dy = a.y - b.y;
    let d2 = dx * dx + dy * dy + 0.01;
    let inv = dt / (d2 * Math.sqrt(d2));
    a.vx -= dx * b.m * inv;
    a.vy -= dy * b.m * inv;
    b.vx += dx * a.m * inv;
    b.vy += dy * a.m * inv;
    a.x += a.vx * dt;
    a.y += a.vy * dt;
    b.x += b.vx * dt;
    b.y += b.vy * dt;
}
console.log(((a.x + b.y) * 1000000) | 0);
