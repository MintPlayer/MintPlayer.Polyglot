// S3 (#104): count, for the record, the compares in Mercator's emitted TS that D8 would widen. Read only.
// A text heuristic, so an upper bound: it cannot tell a `var` field from a `let` field.
const fs = require("fs");
const path = require("path");
const dir = process.argv[2];
const member = String.raw`(?:this|[A-Za-z_$][\w$]*)(?:\??\.[A-Za-z_$][\w$]*|\[[^\]\n]+\])+`;
const literal = String.raw`(?:-?(?:0x[0-9A-Fa-f]+|\d+(?:\.\d+)?)n?|"(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*'|true|false|null|undefined)`;
const enumCase = String.raw`[A-Z][\w$]*\.[A-Z][\w$]*`;
const reLit = new RegExp(String.raw`(${member})\s*(===|!==)\s*(${literal})(?![\w$.\[(])`, "g");
const reLitRev = new RegExp(String.raw`(${literal})\s*(===|!==)\s*(${member})(?![\w$.\[(])`, "g");
const reEnum = new RegExp(String.raw`(${member})\s*(===|!==)\s*(${enumCase})(?![\w$.\[(])`, "g");
const reSwitch = new RegExp(String.raw`switch\s*\(\s*(${member})\s*\)`, "g");
const counts = { number: 0, string: 0, bool: 0, null: 0, bigint: 0, reversed: 0, enumCase: 0, switch: 0, length: 0 };
let files = 0, filesHit = 0;
const examples = {};
const walk=(d)=>fs.readdirSync(d,{withFileTypes:true}).flatMap(e=>e.isDirectory()?walk(p.join(d,e.name)):[p.join(d,e.name)]);
const p=path;
for (const full of walk(dir).filter((f) => f.endsWith(".ts") && !path.basename(f).startsWith("__polyglot_std"))) { const f=path.relative(dir,full);
  files++;
  const text = fs.readFileSync(full, "utf8");
  let hit = false;
  for (const m of text.matchAll(reLit)) {
    hit = true;
    const lit = m[3];
    // `.length` is a getter and `.tag` a union discriminant: neither is a `var` field, so D8 leaves them plain.
    if (/\.length$/.test(m[1])) { counts.length++; continue; }
    if (/\.tag$/.test(m[1])) { counts.tag = (counts.tag || 0) + 1; continue; }
    const kind = /^(null|undefined)$/.test(lit) ? "null" : /^(true|false)$/.test(lit) ? "bool"
      : /^["']/.test(lit) ? "string" : /n$/.test(lit) ? "bigint" : "number";
    counts[kind]++;
    if (!examples[kind]) examples[kind] = `${f}: ${m[0]}`;
  }
  for (const m of text.matchAll(reLitRev)) { hit = true; counts.reversed++; if (!examples.reversed) examples.reversed = `${f}: ${m[0]}`; }
  for (const m of text.matchAll(reEnum)) { counts.enumCase++; if (!examples.enumCase) examples.enumCase = `${f}: ${m[0]}`; }
  for (const m of text.matchAll(reSwitch)) { hit = true; counts.switch++; if (!examples.switch) examples.switch = `${f}: ${m[0]}`; }
  if (hit) filesHit++;
}
console.log(JSON.stringify({ files, filesHit, counts, examples }, null, 1));
