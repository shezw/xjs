// XJS / QuickJS / Node(V8) shared benchmark 01: 10M tight integer loop
let s = 0;
for (let i = 0; i < 10000000; i++) {
    s += (i & 7);
}
console.log(s);
