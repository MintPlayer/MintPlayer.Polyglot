// Runs the stress program built from stress.py on all four targets and writes <dir>/<target>.out.
// Usage: node stress-run.mjs <dir>   (after `python stress.py gen <dir>` and one `polyglot build` per target into out_<target>)
import { spawnSync } from "node:child_process";
import { readFileSync, readdirSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";

const dir = resolve(process.argv[2]);
const ts = join(dir, "out_typescript");
for (const f of readdirSync(ts)) {
  const p = join(ts, f);
  writeFileSync(p, readFileSync(p, "utf8").replace(/from "(\.\/[^".]+)"/g, 'from "$1.ts"'));
}
const cs = join(dir, "out_csharp");
writeFileSync(join(cs, "p.csproj"), `<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><OutputType>Exe</OutputType>` +
  `<TargetFramework>net10.0</TargetFramework><Nullable>enable</Nullable><ImplicitUsings>enable</ImplicitUsings></PropertyGroup></Project>`);
const runs = {
  csharp: ["dotnet", ["run", "-v", "q", "--nologo"], cs],
  typescript: ["node", ["--experimental-strip-types", "--no-warnings", "stress.ts"], ts],
  python: ["python", ["-m", "out_python.stress"], dir],
  php: ["php", ["stress.php"], join(dir, "out_php")],
};
for (const [target, [cmd, args, cwd]] of Object.entries(runs)) {
  const t = Date.now();
  const r = spawnSync(cmd, args, { cwd, encoding: "utf8", maxBuffer: 1 << 28 });
  writeFileSync(join(dir, `${target}.out`), r.stdout);
  console.log(`${target}: exit ${r.status}, ${Date.now() - t} ms${r.status ? " " + (r.stdout + r.stderr).slice(-300) : ""}`);
}
