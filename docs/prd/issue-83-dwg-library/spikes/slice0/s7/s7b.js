// S7b (P42 slice 2 review): the TS Bytes.get / Bytes.set shapes EXACTLY as the compiler emits them, in Node
// (`node s7b.js`) and in a browser dedicated Worker (page-b.html). S7's helper rows shared one `at()` between the
// raw loop and a reader class; here every shape is its own module-level function or inline expression,
// monomorphic on Uint8Array, throwing through globalThis.Error with .NET's text — the emitted prelude verbatim.
//   get, simple operands  -> ((i >>> 0) < b.length ? b[i] : __pgByteOob())          (the `simple` template)
//   get, other operands   -> __pgByteAt(b, i)                                         (the helper template)
//   set, simple operands  -> (w[i] = v, (i >>> 0) < w.length || __pgByteOob())        (the `simple` template)
//   set, other operands   -> __pgByteSet(w, i, v)                                     (the helper template)
// Plus the statement-shaped inline compare the review named, for the write loop that S7 never measured.
'use strict';
function __pgByteOob() {
  throw new globalThis.Error("Index was outside the bounds of the array.");
}
function __pgByteAt(b, i) {
  if (i >= 0 && i < b.length) {
    return b[i];
  }
  throw new globalThis.Error("Index was outside the bounds of the array.");
}
function __pgByteSet(b, i, v) {
  if (i >= 0 && i < b.length) {
    b[i] = v;
    return;
  }
  throw new globalThis.Error("Index was outside the bounds of the array.");
}
function run(log) {
  const now = () => performance.now();
  let sink = 0;
  function t(name, f) {
    f(); f(); // warm-up
    const times = []; let total = 0, r;
    while (times.length < 7 || total < 300) {
      const s = now(); r = f(); const d = now() - s;
      times.push(d); total += d;
      sink = (sink + Number(r)) % 1000003;
    }
    times.sort((x, y) => x - y);
    const med = times[times.length >> 1];
    log(name.padEnd(46) + med.toFixed(1).padStart(8) + ' ms median  (min ' + times[0].toFixed(1) +
        ', max ' + times[times.length - 1].toFixed(1) + ', x' + times.length + ')');
  }
  const env = typeof process !== 'undefined' && process.versions
    ? 'node ' + process.version + ' v8 ' + process.versions.v8
    : (typeof navigator !== 'undefined' ? navigator.userAgent + '  (dedicated Worker)' : 'unknown');
  log('env: ' + env);
  const L = 16 * 1024 * 1024;
  const b = new Uint8Array(L);
  for (let i = 0; i < L; i++) b[i] = (Math.imul(i, 2654435761) >>> 24);
  log('buffer: ' + L + ' bytes');

  t('raw loop, plain b[i]', () => { let s = 0; for (let i = 0; i < L; i++) s = (s + b[i]) | 0; return s; });
  t('raw loop, emitted simple (inline compare)', () => {
    let s = 0; for (let i = 0; i < L; i++) s = (s + ((i >>> 0) < b.length ? b[i] : __pgByteOob())) | 0; return s; });
  t('raw loop, emitted helper __pgByteAt', () => {
    let s = 0; for (let i = 0; i < L; i++) s = (s + __pgByteAt(b, i)) | 0; return s; });

  class R0 { constructor(d) { this.data = d; this.position = 0; }
    readU8() { const p = this.position; this.position = p + 1; return this.data[p]; } }
  class R1 { constructor(d) { this.data = d; this.position = 0; }
    readU8() { const p = this.position; this.position = p + 1;
      return ((p >>> 0) < this.data.length ? this.data[p] : __pgByteOob()); } }
  class R2 { constructor(d) { this.data = d; this.position = 0; }
    readU8() { const p = this.position; this.position = p + 1; return __pgByteAt(this.data, p); } }
  for (const [name, R] of [['plain', R0], ['emitted simple', R1], ['emitted helper', R2]])
    t('reader.readU8, ' + name, () => { const r = new R(b); let s = 0; for (let i = 0; i < L; i++) s = (s + r.readU8()) | 0; return s; });

  const w = new Uint8Array(L);
  t('write loop, plain w[i] = v', () => { for (let i = 0; i < L; i++) w[i] = i & 255; return w[L - 1]; });
  t('write loop, emitted simple (store, compare)', () => {
    for (let i = 0; i < L; i++) { const v = i & 255; (w[i] = v, (i >>> 0) < w.length || __pgByteOob()); } return w[L - 1]; });
  t('write loop, statement inline compare', () => {
    for (let i = 0; i < L; i++) { const v = i & 255; if ((i >>> 0) >= w.length) __pgByteOob(); w[i] = v; } return w[L - 1]; });
  t('write loop, emitted helper __pgByteSet', () => {
    for (let i = 0; i < L; i++) __pgByteSet(w, i, i & 255); return w[L - 1]; });

  const msgs = [];
  const probe = (label, f) => { try { f(); msgs.push(label + ' no throw'); } catch (e) { msgs.push(label + ' throws "' + e.message + '"'); } };
  probe('simple get b[L]', () => ((L >>> 0) < b.length ? b[L] : __pgByteOob()));
  probe('simple get b[-1]', () => (((-1) >>> 0) < b.length ? b[-1] : __pgByteOob()));
  probe('simple set w[L]', () => (w[L] = 1, (L >>> 0) < w.length || __pgByteOob()));
  probe('simple set w[-1]', () => (w[-1] = 1, ((-1) >>> 0) < w.length || __pgByteOob()));
  msgs.push('after the OOB sets: w[-1] = ' + w[-1] + ', own "-1" key: ' + Object.prototype.hasOwnProperty.call(w, '-1'));
  log(msgs.join('; '));
  log('sink ' + sink);
}
if (typeof process !== 'undefined' && process.versions && process.versions.node) run(console.log);
else { const lines = []; run((s) => lines.push(s)); postMessage(lines.join('\n')); }
