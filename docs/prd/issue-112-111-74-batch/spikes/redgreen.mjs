// Red/green evidence without a compiler build. Runs each new conformance program on all four targets with a RELEASED CLI:
//   red      the program as committed (expected to fail on 0.10.11)
//   polyfill the same program with the new std members replaced by the spike modules in ./polyfill
// Usage: node redgreen.mjs <polyglot.exe> <work dir> red|polyfill [program...]
// It prints one line per program and target: PASS, or the first line that differs from <program>.expected.
import { execFileSync, spawnSync } from "node:child_process";
import { cpSync, existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const programs = resolve(here, "../../../../tests/conformance/programs");
const [cli, work, mode, ...only] = process.argv.slice(2);
const all = ["cast_f32_rounds", "math_min_max_special", "math_round_modes", "math_compare_products", "list_members",
  "hash_map", "money_rounding"];

const importOf = {
  money_rounding: s => s.replace('"std.money"', '"./money"'),
  math_round_modes: s => s.replaceAll("Math.roundHalfAwayFromZero", "roundHalfAwayFromZero")
    .replace('import { Math } from "std.math"', 'import { Math } from "std.math"\nimport { roundHalfAwayFromZero } from "./mathx"'),
  math_compare_products: s => s.replaceAll("Math.compareProducts", "compareProducts")
    .replace('import { Math } from "std.math"', 'import { compareProducts } from "./mathx"'),
  list_members: s => s.replaceAll("List.filled(", "filledList(").replaceAll(".removeAt(", ".removeAtChecked(")
    .replace('import "std.sequences"', 'import "std.sequences"\nimport "./collx"\nimport { filledList } from "./collx"'),
  hash_map: s => s.replaceAll("HashMap", "Map").replace("wide.clear()", "for k in wide.keys() { wide.remove(k) }"),
};

const run = (cmd, args, cwd) => {
  const r = spawnSync(cmd, args, { cwd, encoding: "utf8", maxBuffer: 1 << 26 });
  return { ok: r.status === 0, out: (r.stdout ?? "").replaceAll("\r\n", "\n"), err: (r.stderr ?? "") + (r.error ?? "") };
};
const firstLine = s => s.trim().split(/\r?\n/).slice(0, 2).join(" / ").slice(0, 200);

function execute(target, out, name) {
  if (target === "typescript") for (const f of readdirSync(out, { recursive: true }).filter(f => f.endsWith(".ts"))) {
    // Node needs the extension; run-conformance.ps1 rewrites the same way.
    const p = join(out, f);
    writeFileSync(p, readFileSync(p, "utf8").replace(/from "(\.\.?\/[^"]+)"/g, 'from "$1.ts"'));
  }
  if (target === "typescript") return run("node", ["--experimental-strip-types", "--no-warnings", `${name}.ts`], out);
  if (target === "php") return run("php", [`${name}.php`], out);
  if (target === "python") {
    const pkg = existsSync(join(out, "__init__.py"));
    return pkg ? run("python", ["-m", `${out.split(/[\\/]/).pop()}.${name}`], dirname(out)) : run("python", [`${name}.py`], out);
  }
  writeFileSync(join(out, "p.csproj"), `<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><OutputType>Exe</OutputType>` +
    `<TargetFramework>net10.0</TargetFramework><Nullable>enable</Nullable><InvariantGlobalization>true</InvariantGlobalization>` +
    `<ImplicitUsings>enable</ImplicitUsings></PropertyGroup></Project>`);
  return run("dotnet", ["run", "-v", "q", "--nologo"], out);
}

let failed = 0;
for (const name of only.length ? only : all) {
  const src = readFileSync(join(programs, `${name}.pg`), "utf8").replaceAll("\r\n", "\n");
  const golden = join(programs, `${name}.expected`);
  const expected = existsSync(golden) ? readFileSync(golden, "utf8").replaceAll("\r\n", "\n").trimEnd().split("\n") : null;
  const dir = join(resolve(work), mode, name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  for (const f of readdirSync(join(here, "polyfill"))) if (mode === "polyfill") cpSync(join(here, "polyfill", f), join(dir, f));
  writeFileSync(join(dir, `${name}.pg`), mode === "polyfill" && importOf[name] ? importOf[name](src) : src);
  for (const target of ["csharp", "typescript", "python", "php"]) {
    const out = join(dir, `out_${target}`);
    const b = run(cli, ["build", join(dir, `${name}.pg`), "--target", target, "--lib", "io", "--out", out, "--root", dir], dir);
    let verdict;
    if (!b.ok) verdict = `BUILD  ${firstLine(b.err.split("\n").filter(l => l.includes("error")).join("\n") || b.err || b.out)}`;
    else {
      const r = execute(target, out, name);
      writeFileSync(join(dir, `${target}.out`), r.out);
      const got = r.out.trimEnd().split("\n");
      if (!expected) verdict = r.ok ? "RAN    (no .expected yet)" : `CRASH  ${firstLine(r.err)}`;
      else {
        const i = expected.findIndex((e, k) => e !== got[k]);
        const count = expected.filter((e, k) => e !== got[k]).length;
        verdict = i < 0 && got.length === expected.length && r.ok ? "PASS"
          : `DIFF   ${count}/${expected.length} lines; first: line ${i + 1} expected ${expected[i]}, got ${got[i]}` + (r.ok ? "" : ` (crashed: ${firstLine(r.err.split("\n").filter(l => /error/i.test(l)).join("\n"))})`);
      }
    }
    if (verdict !== "PASS") failed++;
    console.log(`${name.padEnd(24)} ${target.padEnd(11)} ${verdict}`);
  }
}
console.log(`${failed} not passing`);
