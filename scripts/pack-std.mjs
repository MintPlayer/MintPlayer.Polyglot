// Lays out the shared std package for Python (P47 D19, issue #129): the metadata in std-packages/ plus the sources that the
// CLI generates. (npm: scripts/pack-npm.mjs. NuGet: src/MintPlayer.Polyglot.Std. PHP: scripts/php-std.mjs.)
//
// Usage: node scripts/pack-std.mjs --cli <polyglot binary> --version <v> --out <new dir>
//   <out>/python   a project for `python -m build`
import { spawnSync } from "node:child_process";
import { cpSync, existsSync, readFileSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const repo = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const args = {};
for (let i = 2; i < process.argv.length; i += 2) args[process.argv[i].replace(/^--/, "")] = process.argv[i + 1];
const fail = (m) => { console.error(`pack-std: ${m}`); process.exit(1); };
if (!args.cli || !args.version || !args.out) fail("--cli, --version and --out are needed");
const out = resolve(args.out);
if (existsSync(out)) fail(`'${out}' exists; name a new folder`);

const generate = (target, dir) => {
    const r = spawnSync(resolve(args.cli), ["std-package", "--target", target, "--out", dir], { encoding: "utf8" });
    if (r.status !== 0) fail(`std-package --target ${target}: ${r.error ?? ""}${r.stdout}${r.stderr}`);
};
cpSync(join(repo, "std-packages", "python"), join(out, "python"), { recursive: true });
cpSync(join(repo, "LICENSE"), join(out, "python", "LICENSE"));
generate("python", join(out, "python", "mintplayer_polyglot_std"));

const toml = join(out, "python", "pyproject.toml"), text = readFileSync(toml, "utf8"), line = 'version = "0.0.0-dev"';
if (text.split(line).length !== 2) fail(`${toml} has no single '${line}'`);
writeFileSync(toml, text.replace(line, `version = "${args.version}"`));
console.log(`pack-std: the Python std package, version ${args.version}, in ${out}`);
