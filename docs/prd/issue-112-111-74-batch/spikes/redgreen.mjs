// Red/green evidence without a compiler build. Runs each new conformance program on all four targets with a RELEASED CLI:
//   red      the program as committed (expected to fail on 0.10.11)
//   polyfill the same program with the new std members replaced by the spike modules in ./polyfill
// Usage: node redgreen.mjs <polyglot.exe> <work dir> red|polyfill [program...]
// It prints one line per program and target: PASS, or the first line that differs from <program>.expected.
// Every program/target pair has its own folder, so the pairs run side by side (at most JOBS at once).
import { spawn } from "node:child_process";
import { cpSync, existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { availableParallelism } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const programs = resolve(here, "../../../../tests/conformance/programs");
const [cli, work, mode, ...only] = process.argv.slice(2);
const JOBS = Math.max(1, Math.min(6, Math.floor(availableParallelism() / 2)));
const all = ["cast_f32_rounds", "math_min_max_special", "math_round_modes", "math_compare_products", "list_members",
  "hash_map", "money_rounding"];

const polyfilled = {
  money_rounding: s => s.replace('"std.money"', '"./money"'),
  money_fixed: s => s.replace('import { Fixed, Rounding } from "std.money"',
    'import { Fixed } from "./fixed"\nimport { Rounding } from "./money"'),
  math_round_modes: s => s.replaceAll("Math.roundHalfAwayFromZero", "roundHalfAwayFromZero")
    .replace('import { Math } from "std.math"', 'import { Math } from "std.math"\nimport { roundHalfAwayFromZero } from "./mathx"'),
  math_compare_products: s => s.replaceAll("Math.compareProducts", "compareProducts")
    .replace('import { Math } from "std.math"', 'import { compareProducts } from "./mathx"'),
  list_members: s => s.replaceAll("List.filled(", "filledList(").replaceAll(".removeAt(", ".removeAtChecked(")
    .replace('import "std.sequences"', 'import "std.sequences"\nimport "./collx"\nimport { filledList } from "./collx"'),
  hash_map: s => s.replaceAll("HashMap", "Map").replace("wide.clear()", "for k in wide.keys() { wide.remove(k) }"),
};

const run = (cmd, args, cwd) => new Promise(done => {
  const p = spawn(cmd, args, { cwd });
  let out = "", err = "";
  p.stdout.setEncoding("utf8").on("data", d => { out += d; });
  p.stderr.setEncoding("utf8").on("data", d => { err += d; });
  p.on("error", e => done({ ok: false, out, err: err + e }));
  p.on("close", code => done({ ok: code === 0, out: out.replaceAll("\r\n", "\n"), err }));
});
const firstLine = s => s.trim().split(/\r?\n/).slice(0, 2).join(" / ").slice(0, 200);

function execute(target, out, name) {
  if (target === "typescript") {
    for (const f of readdirSync(out, { recursive: true }).filter(f => f.endsWith(".ts"))) {
      // Node needs the extension; run-conformance.ps1 rewrites the same way.
      const p = join(out, f);
      writeFileSync(p, readFileSync(p, "utf8").replace(/from "(\.\.?\/[^"]+)"/g, 'from "$1.ts"'));
    }
    return run("node", ["--experimental-strip-types", "--no-warnings", `${name}.ts`], out);
  }
  if (target === "php") return run("php", [`${name}.php`], out);
  if (target === "python") return run("python", ["-m", `out_python.${name}`], dirname(out));
  writeFileSync(join(out, "p.csproj"), `<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><OutputType>Exe</OutputType>` +
    `<TargetFramework>net10.0</TargetFramework><Nullable>enable</Nullable><InvariantGlobalization>true</InvariantGlobalization>` +
    `<ImplicitUsings>enable</ImplicitUsings></PropertyGroup></Project>`);
  return run("dotnet", ["run", "-v", "q", "--nologo"], out);
}

async function verdictOf(name, target) {
  const src = readFileSync(join(programs, `${name}.pg`), "utf8").replaceAll("\r\n", "\n");
  const golden = join(programs, `${name}.expected`);
  const expected = existsSync(golden) ? readFileSync(golden, "utf8").replaceAll("\r\n", "\n").trimEnd().split("\n") : null;
  const dir = join(resolve(work), mode, name, target);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  if (mode === "polyfill") for (const f of readdirSync(join(here, "polyfill"))) cpSync(join(here, "polyfill", f), join(dir, f));
  writeFileSync(join(dir, `${name}.pg`), mode === "polyfill" && polyfilled[name] ? polyfilled[name](src) : src);
  const out = join(dir, `out_${target}`);
  const b = await run(cli, ["build", join(dir, `${name}.pg`), "--target", target, "--lib", "io", "--out", out, "--root", dir], dir);
  if (!b.ok) return `BUILD  ${firstLine(b.err.split("\n").filter(l => l.includes("error")).join("\n") || b.err || b.out)}`;
  const r = await execute(target, out, name);
  writeFileSync(join(dir, "stdout.txt"), r.out);
  const got = r.out.trimEnd().split("\n");
  if (!expected) return r.ok ? "RAN    (no .expected yet)" : `CRASH  ${firstLine(r.err)}`;
  const wrong = expected.map((e, k) => k).filter(k => expected[k] !== got[k]);
  if (!wrong.length && got.length === expected.length && r.ok) return "PASS";
  const crash = r.ok ? "" : ` (crashed: ${firstLine(r.err.split("\n").filter(l => /error/i.test(l)).join("\n"))})`;
  return wrong.length
    ? `DIFF   ${wrong.length}/${expected.length} lines; first: line ${wrong[0] + 1} expected ${expected[wrong[0]]}, got ${got[wrong[0]]}${crash}`
    : `DIFF   ${got.length} lines instead of ${expected.length}${crash}`;
}

const pairs = (only.length ? only : all).flatMap(n => ["csharp", "typescript", "python", "php"].map(t => [n, t]));
const verdicts = new Array(pairs.length);
let next = 0;
await Promise.all(Array.from({ length: JOBS }, async () => {
  while (next < pairs.length) {
    const i = next++;
    verdicts[i] = await verdictOf(...pairs[i]);
  }
}));
pairs.forEach(([n, t], i) => console.log(`${n.padEnd(24)} ${t.padEnd(11)} ${verdicts[i]}`));
console.log(`${verdicts.filter(v => v !== "PASS").length} of ${pairs.length} not passing`);
