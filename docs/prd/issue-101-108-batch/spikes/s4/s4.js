// S4 (#103): rewrite dxfmaps.ts into the option-1, option-2 and option-3 shapes, minify each with esbuild (types
// stripped, no bundling) and report raw, minified and gzipped bytes. Setters of a shape the script does not know are
// left alone, so every saving is a lower bound.
const fs = require("fs");
const zlib = require("zlib");
const esbuild = require(process.argv[3]);
const src = fs.readFileSync(process.argv[2], "utf8");

const esc = (s) => s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
const MATCH = (c) =>
  String.raw`\(\(\) => \{ const _m = _pg_v; if \(_m\.tag === "${c}"\) \{ const _pg_x = _m\.value; return _pg_x; \} return null; throw new globalThis\.Error\("non-exhaustive match"\); \}\)\(\)`;
const OK = (c) =>
  String.raw`\(\(\) => \{ const _m = _pg_v; if \(_m\.tag === "${c}"\) \{ return true; \} return false; throw new globalThis\.Error\("non-exhaustive match"\); \}\)\(\)`;
const HEAD = String.raw`^\((_pg_o: [\w<>]+), (_pg_v: (\w+))\) => \{ `;
const reStrict = new RegExp(HEAD + String.raw`const _pg_r: \(([^)]*) \| null\) = ` + MATCH("(\\w+)") +
  String.raw`; if \(_pg_r === null\) \{\s+throw new Error\("([^"]*)"\); \} (_pg_o(?:\.\w+)+) = _pg_r; \}$`);
const reNullable = new RegExp(HEAD + String.raw`const _pg_ok = ` + OK("(\\w+)") +
  String.raw`; if \(!_pg_ok\) \{\s+throw new Error\("([^"]*)"\); \} (_pg_o(?:\.\w+)+) = ` + MATCH("\\w+") + String.raw`; \}$`);
const reDowncast = new RegExp(HEAD + String.raw`const _pg_ok = ` + OK("(\\w+)") +
  String.raw`; if \(!_pg_ok\) \{\s+throw new Error\("([^"]*)"\); \} const _pg_r: \(([^)]*) \| null\) = ` + MATCH("\\w+") +
  String.raw`; const _pg_d = \(_pg_r instanceof (\w+) \? _pg_r : null\); if \(_pg_r !== null && _pg_d === null\) \{\s+throw new Error\("([^"]*)"\); \} (_pg_o(?:\.\w+)+) = _pg_d; \}$`);

// Find every setter by brace matching from its parameter list.
function setters(text) {
  const out = [];
  const re = /\(_pg_o: [\w<>]+, _pg_v: \w+\) => \{/g;
  let m;
  while ((m = re.exec(text))) {
    let i = m.index + m[0].length, d = 1;
    while (d > 0) { const c = text[i++]; if (c === "{") d++; else if (c === "}") d--; }
    out.push([m.index, i]);
  }
  return out;
}

function rewrite(text, fn) {
  let out = "", last = 0;
  const stats = { strict: 0, nullable: 0, downcast: 0, other: 0 };
  for (const [a, b] of setters(text)) {
    const r = fn(text.slice(a, b), stats);
    out += text.slice(last, a) + r;
    last = b;
  }
  return { text: out + text.slice(last), stats };
}

// The message is "<at>: the value is not a <Union>.<Case>"; a per-case helper appends the suffix itself.
const atOf = (msg, u, c) => {
  const suffix = `: the value is not a ${u}.${c}`;
  return msg.endsWith(suffix) ? msg.slice(0, -suffix.length) : null;
};

// Option 1: a generic unwrap helper, emitted once; only the strict shape uses it (a nullable payload stays inline).
const opt1 = rewrite(src, (s, st) => {
  const m = s.match(reStrict);
  if (!m) { st.other++; return s; }
  st.strict++;
  const match = s.slice(s.indexOf("(() =>"), s.indexOf("; if (_pg_r === null)"));
  return `(${m[1]}, ${m[2]}) => { ${m[7]} = __pgMetaUnwrap(${match}, "${m[6]}"); }`;
});
opt1.text += `\nfunction __pgMetaUnwrap<P>(r: P | null, msg: string): P { if (r === null) { throw new Error(msg); } return r; }\n`;

// Option 2: one helper per (union, case, strictness) in the using module; a downcast goes through one generic helper.
const helpers = new Map();
const opt2 = rewrite(src, (s, st) => {
  let m;
  if ((m = s.match(reStrict))) {
    const [, o, v, u, p, c, msg, f] = m;
    const at = atOf(msg, u, c);
    if (at === null) { st.other++; return s; }
    st.strict++;
    helpers.set(`_pg_as${c}`, `function _pg_as${c}(v: ${u}, at: string): ${p} { if (v.tag === "${c}") { const x = v.value; if (x !== null) { return x; } } throw new Error(at + ": the value is not a ${u}.${c}"); }`);
    return `(${o}, ${v}) => { ${f} = _pg_as${c}(_pg_v, "${at}"); }`;
  }
  if ((m = s.match(reNullable))) {
    const [, o, v, u, c, msg, f] = m;
    const at = atOf(msg, u, c);
    if (at === null) { st.other++; return s; }
    st.nullable++;
    helpers.set(`_pg_as${c}N`, `function _pg_as${c}N(v: ${u}, at: string) { if (v.tag === "${c}") { return v.value; } throw new Error(at + ": the value is not a ${u}.${c}"); }`);
    return `(${o}, ${v}) => { ${f} = _pg_as${c}N(_pg_v, "${at}"); }`;
  }
  if ((m = s.match(reDowncast))) {
    const [, o, v, u, c, msg, , k, msg2, f] = m;
    const at = atOf(msg, u, c);
    if (at === null) { st.other++; return s; }
    st.downcast++;
    helpers.set(`_pg_as${c}N`, `function _pg_as${c}N(v: ${u}, at: string) { if (v.tag === "${c}") { return v.value; } throw new Error(at + ": the value is not a ${u}.${c}"); }`);
    helpers.set("_pg_down", `function _pg_down<T>(r: unknown, k: abstract new (...a: any[]) => T, msg: string): T | null { if (r === null || r instanceof k) { return r as T | null; } throw new Error(msg); }`);
    return `(${o}, ${v}) => { ${f} = _pg_down(_pg_as${c}N(_pg_v, "${at}"), ${k}, "${msg2}"); }`;
  }
  st.other++;
  return s;
});
opt2.text += "\n" + [...helpers.values()].join("\n") + "\n";

// Option 3: cosmetics only — the dead throw after a wildcard-covered match, and the stray indent before a throw.
const opt3 = {
  text: src
    .replace(/ (return (?:null|false);) throw new globalThis\.Error\("non-exhaustive match"\);/g, " $1")
    .replace(/\{\s{2,}throw new Error/g, "{ throw new Error"),
  stats: {},
};

const size = (t) => {
  const min = esbuild.transformSync(t, { loader: "ts", minify: true, format: "esm" }).code;
  return { raw: Buffer.byteLength(t), min: Buffer.byteLength(min), gz: zlib.gzipSync(min, { level: 9 }).length };
};
const base = size(src);
const rows = [["0.10.10 (PR A) as emitted", base, {}], ["option 1: generic unwrap", size(opt1.text), opt1.stats],
  ["option 2: per-case helpers", size(opt2.text), opt2.stats], ["option 3: cosmetics only", size(opt3.text), {}]];
const pct = (a, b) => (((b - a) / b) * 100).toFixed(1) + " %";
console.log("| Variant | Raw | Minified | Saved (minified) | Gzipped | Saved (gzipped) | Setters rewritten |");
console.log("|---|---|---|---|---|---|---|");
for (const [name, s, st] of rows)
  console.log(`| ${name} | ${s.raw} | ${s.min} | ${pct(s.min, base.min)} | ${s.gz} | ${pct(s.gz, base.gz)} | ${JSON.stringify(st)} |`);
fs.writeFileSync(process.argv[2].replace(/\.ts$/, ".opt2.ts"), opt2.text);
fs.writeFileSync(process.argv[2].replace(/\.ts$/, ".opt1.ts"), opt1.text);
