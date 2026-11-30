// S7 (P42 slice 0): runs in Node (`node s7.js`) and in a browser Worker (the source is posted into a Blob
// Worker; the lines come back with postMessage).
// (a) Mercator's handle pattern (ACadSharp DwgStreamReaderBase.cs:985-1001): per entity, assemble its own
//     handle from up to 8 bytes as h*256+b and Map.set it; then decode two references (code + offset bytes),
//     apply +1 / -1 / +off / -off, and Map.get the result. 1M entities. Keys are DENSE handles 1..N, with 1 in
//     997 above 2^30 (past V8's small-integer range) and 1 in 99,991 above 2^40.
//     Variants: unchecked number, checked number (Number.isSafeInteger after each op), checked number (range
//     compare after each op), bigint, bigint + BigInt.asUintN(64) after each op (faithful u64).
// (b) A byte loop through a checked b[i]: raw loop and BinaryReader-shaped readU8, as plain, inline compare,
//     helper call, and read-then-test-undefined; plus a write loop, plain vs checked helper.
// Every case runs >= 200 ms (repeated) and its result goes into a sink that is printed.
'use strict';
function run(log) {
  const now = () => performance.now();
  let sink = 0;
  // At least 5 timed runs and >= 200 ms in total; reports the median run (GC makes single runs noisy).
  function t(name, f) {
    f(); // warm-up
    const times = []; let total = 0, r;
    while (times.length < 5 || total < 200) {
      const s = now(); r = f(); const d = now() - s;
      times.push(d); total += d;
      sink = (sink + Number(typeof r === 'bigint' ? r & 0xffffn : r)) % 1000003;
    }
    times.sort((x, y) => x - y);
    const med = times[times.length >> 1];
    log(name.padEnd(44) + med.toFixed(1).padStart(8) + ' ms median  (min ' + times[0].toFixed(1) +
        ', max ' + times[times.length - 1].toFixed(1) + ', x' + times.length + ')');
    return med;
  }
  const env = typeof process !== 'undefined' && process.versions
    ? 'node ' + process.version + ' v8 ' + process.versions.v8
    : (typeof navigator !== 'undefined' ? navigator.userAgent : 'unknown');
  log('env: ' + env);

  // ---------- (a) data: a deterministic byte stream
  const N = 1_000_000;
  let seed = 12345;
  const rnd = () => (seed = (Math.imul(seed, 1103515245) + 12345) >>> 0) / 4294967296;
  const own = new Array(N);
  for (let i = 0; i < N; i++)
    own[i] = i % 99991 === 7 ? 2 ** 40 + i : i % 997 === 3 ? 2 ** 30 + i * 3 : i + 1;
  const bytes = [];
  const put = (v) => { // [len][len bytes, big-endian]
    const bs = []; let x = v;
    while (x > 0) { bs.unshift(x % 256); x = Math.floor(x / 256); }
    bytes.push(bs.length, ...bs);
  };
  for (let i = 0; i < N; i++) {
    put(own[i]);
    for (let k = 0; k < 2; k++) {
      // a reference relative to this entity's own handle: code 6 (+1), 8 (-1), 10 (+off), 12 (-off)
      const target = own[Math.floor(rnd() * N)];
      const h = own[i];
      let code, off;
      if (target === h + 1) { code = 6; off = 0; }
      else if (target === h - 1) { code = 8; off = 0; }
      else if (target > h) { code = 10; off = target - h; }
      else { code = 12; off = h - target; }
      bytes.push(code); put(off);
    }
  }
  const buf = Uint8Array.from(bytes);
  log('(a) stream: ' + buf.length + ' bytes, ' + N + ' entities, 3 handles + 1 set + 2 gets each');
  const MAX = 9007199254740991;
  const oob = () => new RangeError('i53 overflow');

  t('(a) number, unchecked', () => {
    const m = new Map(); let p = 0, hits = 0;
    for (let i = 0; i < N; i++) {
      let n = buf[p++], h = 0;
      while (n-- > 0) h = h * 256 + buf[p++];
      m.set(h, i);
      for (let k = 0; k < 2; k++) {
        const code = buf[p++]; let c = buf[p++], off = 0;
        while (c-- > 0) off = off * 256 + buf[p++];
        const r = code === 6 ? h + 1 : code === 8 ? h - 1 : code === 10 ? h + off : h - off;
        if (m.get(r) !== undefined) hits++;
      }
    }
    return hits + m.size;
  });
  t('(a) number, checked isSafeInteger', () => {
    const m = new Map(); let p = 0, hits = 0;
    for (let i = 0; i < N; i++) {
      let n = buf[p++], h = 0;
      while (n-- > 0) { h = h * 256 + buf[p++]; if (!Number.isSafeInteger(h)) throw oob(); }
      m.set(h, i);
      for (let k = 0; k < 2; k++) {
        const code = buf[p++]; let c = buf[p++], off = 0;
        while (c-- > 0) { off = off * 256 + buf[p++]; if (!Number.isSafeInteger(off)) throw oob(); }
        const r = code === 6 ? h + 1 : code === 8 ? h - 1 : code === 10 ? h + off : h - off;
        if (!Number.isSafeInteger(r)) throw oob();
        if (m.get(r) !== undefined) hits++;
      }
    }
    return hits + m.size;
  });
  t('(a) number, checked range compare', () => {
    const m = new Map(); let p = 0, hits = 0;
    for (let i = 0; i < N; i++) {
      let n = buf[p++], h = 0;
      while (n-- > 0) { h = h * 256 + buf[p++]; if (h > MAX || h < -MAX) throw oob(); }
      m.set(h, i);
      for (let k = 0; k < 2; k++) {
        const code = buf[p++]; let c = buf[p++], off = 0;
        while (c-- > 0) { off = off * 256 + buf[p++]; if (off > MAX || off < -MAX) throw oob(); }
        const r = code === 6 ? h + 1 : code === 8 ? h - 1 : code === 10 ? h + off : h - off;
        if (r > MAX || r < -MAX) throw oob();
        if (m.get(r) !== undefined) hits++;
      }
    }
    return hits + m.size;
  });
  t('(a) bigint', () => {
    const m = new Map(); let p = 0, hits = 0;
    for (let i = 0; i < N; i++) {
      let n = buf[p++], h = 0n;
      while (n-- > 0) h = h * 256n + BigInt(buf[p++]);
      m.set(h, i);
      for (let k = 0; k < 2; k++) {
        const code = buf[p++]; let c = buf[p++], off = 0n;
        while (c-- > 0) off = off * 256n + BigInt(buf[p++]);
        const r = code === 6 ? h + 1n : code === 8 ? h - 1n : code === 10 ? h + off : h - off;
        if (m.get(r) !== undefined) hits++;
      }
    }
    return hits + m.size;
  });
  t('(a) bigint + asUintN(64) (faithful u64)', () => {
    const m = new Map(); let p = 0, hits = 0;
    for (let i = 0; i < N; i++) {
      let n = buf[p++], h = 0n;
      while (n-- > 0) h = BigInt.asUintN(64, h * 256n + BigInt(buf[p++]));
      m.set(h, i);
      for (let k = 0; k < 2; k++) {
        const code = buf[p++]; let c = buf[p++], off = 0n;
        while (c-- > 0) off = BigInt.asUintN(64, off * 256n + BigInt(buf[p++]));
        const r = BigInt.asUintN(64, code === 6 ? h + 1n : code === 8 ? h - 1n : code === 10 ? h + off : h - off);
        if (m.get(r) !== undefined) hits++;
      }
    }
    return hits + m.size;
  });

  // ---------- (b) byte loops
  const L = 16 * 1024 * 1024;
  const b = new Uint8Array(L);
  for (let i = 0; i < L; i++) b[i] = (Math.imul(i, 2654435761) >>> 24);
  log('(b) buffer: ' + L + ' bytes');
  const oobI = (i) => new RangeError('index ' + i + ' out of range');
  function at(a, i) { if ((i >>> 0) >= a.length) throw oobI(i); return a[i]; }
  function atPut(a, i, v) { if ((i >>> 0) >= a.length) throw oobI(i); a[i] = v; }

  t('(b) raw loop, plain b[i]', () => { let s = 0; for (let i = 0; i < L; i++) s = (s + b[i]) | 0; return s; });
  t('(b) raw loop, inline compare', () => {
    let s = 0;
    for (let i = 0; i < L; i++) { if ((i >>> 0) >= b.length) throw oobI(i); s = (s + b[i]) | 0; }
    return s;
  });
  t('(b) raw loop, helper at(b, i)', () => { let s = 0; for (let i = 0; i < L; i++) s = (s + at(b, i)) | 0; return s; });

  class R0 { constructor(a) { this.a = a; this.pos = 0; } readU8() { return this.a[this.pos++]; } }
  class R1 { constructor(a) { this.a = a; this.pos = 0; }
    readU8() { const i = this.pos; if ((i >>> 0) >= this.a.length) throw oobI(i); this.pos = i + 1; return this.a[i]; } }
  class R2 { constructor(a) { this.a = a; this.pos = 0; } readU8() { return at(this.a, this.pos++); } }
  class R3 { constructor(a) { this.a = a; this.pos = 0; }
    readU8() { const v = this.a[this.pos++]; if (v === undefined) throw oobI(this.pos - 1); return v; } }
  for (const [name, R] of [['plain', R0], ['inline compare', R1], ['helper at()', R2], ['read, test undefined', R3]])
    t('(b) reader.readU8, ' + name, () => { const r = new R(b); let s = 0; for (let i = 0; i < L; i++) s = (s + r.readU8()) | 0; return s; });

  const w = new Uint8Array(L);
  t('(b) write loop, plain w[i] = v', () => { for (let i = 0; i < L; i++) w[i] = i & 255; return w[L - 1]; });
  t('(b) write loop, helper atPut', () => { for (let i = 0; i < L; i++) atPut(w, i, i & 255); return w[L - 1]; });

  // correctness: the checked forms throw where the plain ones read undefined / drop the write
  let msgs = [];
  try { at(b, L); } catch (e) { msgs.push('at(b, L) throws ' + e.constructor.name); }
  try { at(b, -1); } catch (e) { msgs.push('at(b, -1) throws ' + e.constructor.name); }
  msgs.push('plain b[L] = ' + b[L] + ', plain b[-1] = ' + b[-1]);
  log(msgs.join('; '));
  log('sink ' + sink);
}
if (typeof process !== 'undefined' && process.versions && process.versions.node) run(console.log);
else { const lines = []; run((s) => lines.push(s)); postMessage(lines.join('\n')); }
