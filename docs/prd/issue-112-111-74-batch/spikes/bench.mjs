const MAX = 9007199254740991;
function ck(x) { if (!(x >= -MAX && x <= MAX)) throw new Error("overflow"); return x + 0; }
const nested = (cx, cy) => ck(ck(ck(cx + 33554432) * 67108864) + ck(cy + 33554432));
const outer = (cx, cy) => ck((cx + 33554432) * 67108864 + (cy + 33554432));
const raw = (cx, cy) => (cx + 33554432) * 67108864 + (cy + 33554432);
const viaF = (cx, cy) => ck(Math.trunc((cx + 33554432.0) * 67108864.0 + (cy + 33554432.0)));
const modMin = (a, b) => (a <= b ? a : b);
function two(a, b) { return [a + b, a - b]; }
class V { constructor(s, d) { this.s = s; this.d = d; } }
function rec(a, b) { return new V(a + b, a - b); }
let S0 = 0, S1 = 0;
function slot(a, b) { S0 = a + b; S1 = a - b; }

const N = 1 << 14, M = N - 1;
const A = new Float64Array(N), B = new Float64Array(N);
for (let i = 0; i < N; i++) { A[i] = ((i * 7919) % 2003) - 1000; B[i] = ((i * 104729) % 1999) - 1000; }
const R = 2e7;
const map = new Map();
for (let i = 0; i < N; i += 2) map.set(raw(A[i], B[i]), i);

const loops = {
  nested() { let s = 0; for (let i = 0; i < R; i++) s += nested(A[i & M], B[i & M]); return s; },
  outer() { let s = 0; for (let i = 0; i < R; i++) s += outer(A[i & M], B[i & M]); return s; },
  raw() { let s = 0; for (let i = 0; i < R; i++) s += raw(A[i & M], B[i & M]); return s; },
  viaF() { let s = 0; for (let i = 0; i < R; i++) s += viaF(A[i & M], B[i & M]); return s; },
  nestedMap() { let s = 0; for (let i = 0; i < R; i++) s += map.get(nested(A[i & M], B[i & M])) ?? 1; return s; },
  rawMap() { let s = 0; for (let i = 0; i < R; i++) s += map.get(raw(A[i & M], B[i & M])) ?? 1; return s; },
  minLambda() { let s = 0; for (let i = 0; i < R; i++) s += ((a, b) => (a <= b ? a : b))(A[i & M], B[i & M]); return s; },
  minModule() { let s = 0; for (let i = 0; i < R; i++) s += modMin(A[i & M], B[i & M]); return s; },
  minTernary() { let s = 0; for (let i = 0; i < R; i++) { const a = A[i & M], b = B[i & M]; s += a <= b ? a : b; } return s; },
  minNative() { let s = 0; for (let i = 0; i < R; i++) s += Math.min(A[i & M], B[i & M]); return s; },
  tuple() { let s = 0; for (let i = 0; i < R; i++) { const [p, q] = two(A[i & M], B[i & M]); s += p * q; } return s; },
  record() { let s = 0; for (let i = 0; i < R; i++) { const v = rec(A[i & M], B[i & M]); s += v.s * v.d; } return s; },
  slots() { let s = 0; for (let i = 0; i < R; i++) { slot(A[i & M], B[i & M]); const p = S0, q = S1; s += p * q; } return s; },
};
const f = loops[process.argv[2]];
let sink = 0; const times = [];
for (let r = 0; r < 9; r++) { const t = performance.now(); sink += f(); times.push((performance.now() - t) * 1e6 / R); }
const w = times.slice(2).sort((a, b) => a - b);
console.log(process.argv[2].padEnd(11), "median", w[3].toFixed(2), "min", w[0].toFixed(2), "max", w[6].toFixed(2), "ns/op", sink === 0.5 ? "!" : "");
