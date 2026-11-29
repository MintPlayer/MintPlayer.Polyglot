const N = 1_000_000;
function t(name, f) { const s = process.hrtime.bigint(); const r = f(); const ms = Number(process.hrtime.bigint() - s) / 1e6; console.log(name.padEnd(34), ms.toFixed(0).padStart(6), 'ms'); return r; }
console.log('node', process.version, 'v8', process.versions.v8);
// Map: insert then lookup. Keys are spread (stride) so they are beyond smi range for number too.
const STRIDE = 4294967311; // > 2^32
for (const rep of [1, 2]) {
  console.log('-- rep', rep);
  { const m = new Map(); t('Map<number> insert', () => { for (let i = 0; i < N; i++) m.set(i * STRIDE % 9007199254740991, i); });
    t('Map<number> lookup', () => { let s = 0; for (let i = 0; i < N; i++) s += m.get(i * STRIDE % 9007199254740991); return s; }); }
  { const m = new Map(); t('Map<number small> insert', () => { for (let i = 0; i < N; i++) m.set(i, i); });
    t('Map<number small> lookup', () => { let s = 0; for (let i = 0; i < N; i++) s += m.get(i); return s; }); }
  { const m = new Map(); const B = BigInt(STRIDE), M = 9007199254740991n; t('Map<bigint> insert', () => { for (let i = 0; i < N; i++) m.set(BigInt(i) * B % M, i); });
    t('Map<bigint> lookup', () => { let s = 0; for (let i = 0; i < N; i++) s += m.get(BigInt(i) * B % M); return s; }); }
  { const m = new Map(); t('Map<hi:lo string> insert', () => { for (let i = 0; i < N; i++) { const v = i * STRIDE % 9007199254740991; m.set((v / 4294967296 | 0) + ':' + (v >>> 0), i); } });
    t('Map<hi:lo string> lookup', () => { let s = 0; for (let i = 0; i < N; i++) { const v = i * STRIDE % 9007199254740991; s += m.get((v / 4294967296 | 0) + ':' + (v >>> 0)); } return s; }); }
  { const m = new Map(); t('Map<Map hi->lo> insert', () => { for (let i = 0; i < N; i++) { const v = i * STRIDE % 9007199254740991; const hi = v / 4294967296 | 0, lo = v >>> 0; let x = m.get(hi); if (!x) { x = new Map(); m.set(hi, x); } x.set(lo, i); } });
    t('Map<Map hi->lo> lookup', () => { let s = 0; for (let i = 0; i < N; i++) { const v = i * STRIDE % 9007199254740991; s += m.get(v / 4294967296 | 0).get(v >>> 0); } return s; }); }
}
const A = 100_000_000;
console.log('-- addition (x100M... ' + A + ' iters)');
for (let rep = 0; rep < 2; rep++) {
  t('number add', () => { let s = 0; for (let i = 0; i < A; i++) s = (s + i) % 9007199254740991; return s; });
  t('bigint add (no wrap)', () => { let s = 0n; for (let i = 0; i < A / 10; i++) s = s + 3n; return s; });
  t('bigint add asIntN(64)', () => { let s = 0n; for (let i = 0; i < A / 10; i++) s = BigInt.asIntN(64, s + 3n); return s; });
  t('number add 1M (as asked)', () => { let s = 0; for (let i = 0; i < 1e6; i++) s += i; return s; });
  t('bigint add 1M (as asked)', () => { let s = 0n; for (let i = 0; i < 1e6; i++) s += BigInt(i); return s; });
  t('bigint add 1M asIntN', () => { let s = 0n; for (let i = 0; i < 1e6; i++) s = BigInt.asIntN(64, s + BigInt(i)); return s; });
}
