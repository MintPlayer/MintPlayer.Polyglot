const MAX = 9007199254740991;
function fail() { throw new Error("overflow"); }
function ckPlus(x) { if (!(x >= -MAX && x <= MAX)) throw new Error("overflow"); return x + 0; }
function ckNoPlus(x) { if (!(x >= -MAX && x <= MAX)) fail(); return x; }
const N = 1 << 14, M = N - 1;
const A = new Float64Array(N), B = new Float64Array(N);
for (let i = 0; i < N; i++) { A[i] = ((i * 7919) % 2003) - 1000; B[i] = ((i * 104729) % 1999) - 1000; }
const R = 2e7;
const map = new Map();
for (let i = 0; i < N; i += 2) map.set((A[i] + 33554432) * 67108864 + (B[i] + 33554432), i);
const n1 = (cx, cy) => ckPlus(ckPlus(ckPlus(cx + 33554432) * 67108864) + ckPlus(cy + 33554432));
const n2 = (cx, cy) => ckNoPlus(ckNoPlus(ckNoPlus(cx + 33554432) * 67108864) + ckNoPlus(cy + 33554432));
const raw = (cx, cy) => (cx + 33554432) * 67108864 + (cy + 33554432);
const loops = {
  sumNested() { let s = 0; for (let i = 0; i < R; i++) s += n1(A[i & M], B[i & M]); return s; },
  sumNoPlus() { let s = 0; for (let i = 0; i < R; i++) s += n2(A[i & M], B[i & M]); return s; },
  mapNested() { let s = 0; for (let i = 0; i < R; i++) s += map.get(n1(A[i & M], B[i & M])) ?? 1; return s; },
  mapNoPlus() { let s = 0; for (let i = 0; i < R; i++) s += map.get(n2(A[i & M], B[i & M])) ?? 1; return s; },
  mapRaw() { let s = 0; for (let i = 0; i < R; i++) s += map.get(raw(A[i & M], B[i & M])) ?? 1; return s; },
};
const f = loops[process.argv[2]];
let sink = 0; const times = [];
for (let r = 0; r < 9; r++) { const t = performance.now(); sink += f(); times.push((performance.now() - t) * 1e6 / R); }
const w = times.slice(2).sort((a, b) => a - b);
console.log(process.argv[2].padEnd(11), "median", w[3].toFixed(2), "min", w[0].toFixed(2), "max", w[6].toFixed(2), "ns/op", sink === 0.5 ? "!" : "");
