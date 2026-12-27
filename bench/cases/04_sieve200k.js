// XJS / QuickJS / Node(V8) shared benchmark 04: Sieve of Eratosthenes up to 200,000
const N = 200000;
let flags = [];
for (let i = 0; i < N; i++) {
    flags.push(1);
}
let count = 0;
for (let i = 2; i < N; i++) {
    if (flags[i]) {
        count++;
        for (let j = i * i; j < N; j += i) {
            flags[j] = 0;
        }
    }
}
console.log(count);
