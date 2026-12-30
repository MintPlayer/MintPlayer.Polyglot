// The npm side of Polyglot libraries, as a user has it (P47, issue #129): only npm, node and tsc, no .NET.
//   1. scripts/pack-npm.mjs packs the CLI of this machine and the std package; npm installs them.
//   2. Two libraries, the second extends the first one's class; each is built, compiled by tsc, packed and installed.
//   3. An app uses both: `Option` and `Set` cross the boundaries, `instanceof` holds, and nothing of a library is generated again.
// Usage: node tests/npm/run-npm.mjs --cli <polyglot binary, with plugins/ beside it> [--work <dir>]     (needs `npm ci`)
import { spawnSync } from "node:child_process";
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const repo = resolve(dirname(fileURLToPath(import.meta.url)), "../..");
const arg = (n) => { const i = process.argv.indexOf(n); return i < 0 ? undefined : process.argv[i + 1]; };
if (!arg("--cli")) { console.error("run-npm: --cli <polyglot binary> is needed"); process.exit(2); }
const cli = resolve(arg("--cli"));
const work = arg("--work") ? resolve(arg("--work")) : mkdtempSync(join(tmpdir(), "polyglot-npm-"));
const windows = process.platform === "win32", version = "0.0.0-dev";

let failures = 0;
const check = (ok, name, log = "") => {
    console.log(`[${ok ? "PASS" : "FAIL"}] ${name}`);
    if (!ok) { failures++; if (log) console.log(log.split("\n").slice(0, 30).join("\n")); }
    return ok;
};
const run = (exe, args, cwd) => {
    const shell = windows && (exe === "npm" || exe === "npx"); // .cmd files
    const r = spawnSync(exe, args, { cwd, encoding: "utf8", shell });
    return { rc: r.status, out: `${r.error ?? ""}${r.stdout ?? ""}${r.stderr ?? ""}` };
};
const put = (file, text) => { mkdirSync(dirname(file), { recursive: true }); writeFileSync(file, typeof text === "string" ? text : JSON.stringify(text, null, 2)); };
const finish = () => {
    if (!arg("--work")) rmSync(work, { recursive: true, force: true });
    console.log(failures ? `\nnpm gate: ${failures} check(s) FAILED.` : "\nnpm gate: all checks passed.");
    process.exit(failures ? 1 : 0);
};

// 1. the packages of a release, for this machine only
const os = windows ? "win" : process.platform === "darwin" ? "osx" : "linux";
const stage = join(work, "staging", `${os}-${process.arch}`);
mkdirSync(stage, { recursive: true });
cpSync(cli, join(stage, windows ? "polyglot.exe" : "polyglot"));
cpSync(join(dirname(cli), "plugins"), join(stage, "plugins"), { recursive: true });
const dist = join(work, "dist");
let r = run(process.execPath, [join(repo, "scripts/pack-npm.mjs"), "--staging", join(work, "staging"), "--version", version, "--out", dist], work);
if (!check(r.rc === 0, "the CLI, launcher and std packages are laid out", r.out)) finish();
const packages = readdirSync(dist);
r = run("npm", ["pack", ...packages.map((p) => `./dist/${p}`), "--pack-destination", work], work);
if (!check(r.rc === 0 && packages.length === 3, `npm packs them (${packages.join(", ")})`, r.out)) finish();

const root = join(work, "repo");
put(join(root, "package.json"), { name: "pg-gate", private: true });
const install = (files) => run("npm", ["install", "--no-audit", "--no-fund", "--ignore-scripts", ...files], root);
const tarballs = (dir) => readdirSync(dir).filter((f) => f.endsWith(".tgz")).map((f) => join(dir, f));
r = install(tarballs(work));
if (!check(r.rc === 0, "npm installs them, without install scripts", r.out)) finish();
r = run("npx", ["--no-install", "polyglot", "--version"], root);
check(r.rc === 0 && /\d+\.\d+\.\d+/.test(r.out), `npx polyglot runs the native CLI (${r.out.trim()})`, r.out);
r = run("npx", ["--no-install", "polyglot", "build", "nothing.pg"], root);
check(r.rc !== 0 && r.rc !== null, `the launcher passes the exit code on (${r.rc})`, r.out);

// 2 + 3. libraries and an app
const tsc = join(repo, "node_modules/typescript/bin/tsc");
const project = (name, library, sources, extra = {}) => {
    const dir = join(root, name);
    const config = { targets: ["typescript"], include: [{ pattern: "*.pg", output: "src/%(Filename)" }], targetOptions: { typescript: { importExtension: "js" } } };
    if (library) config.library = { name: library, packages: { typescript: library } };
    put(join(dir, "pgconfig.json"), config);
    put(join(dir, "package.json"), {
        name: library ?? name, version: "1.2.3", type: "module", files: ["dist", "polyglot"],
        exports: { "./*": { types: "./dist/*.d.ts", default: "./dist/*.js" } }, ...extra,
    });
    put(join(dir, "tsconfig.json"), {
        compilerOptions: { strict: true, target: "es2022", lib: ["es2022", "dom"], types: [], module: "nodenext", declaration: true, rootDir: "src", outDir: "dist" }, include: ["src"],
    });
    for (const [file, text] of Object.entries(sources)) put(join(dir, file), text);
    let b = run("npx", ["--no-install", "polyglot", "build"], dir);
    check(b.rc === 0, `${name}: polyglot build`, b.out);
    b = run(process.execPath, [tsc, "-p", dir], dir);
    check(b.rc === 0, `${name}: tsc --strict accepts the output`, b.out);
    if (library) {
        // `pack` refuses a package.json whose `exports` does not cover the modules (P47 D15)
        const manifest = readFileSync(join(dir, "package.json"), "utf8");
        put(join(dir, "package.json"), { ...JSON.parse(manifest), exports: { ".": "./dist/index.js" } });
        b = run("npx", ["--no-install", "polyglot", "pack", "--version", "1.2.3"], dir);
        check(b.rc === 1 && b.out.includes("does not cover the module"), `${name}: pack refuses a module that npm would hide`, b.out);
        put(join(dir, "package.json"), manifest);
        b = run("npx", ["--no-install", "polyglot", "pack", "--version", "1.2.3"], dir);
        check(b.rc === 0, `${name}: polyglot pack`, b.out);
        b = run("npm", ["pack", "--pack-destination", dir], dir);
        const p = b.rc === 0 ? install(tarballs(dir)) : b;
        check(p.rc === 0, `${name}: npm pack and install`, p.out);
    }
    return dir;
};
const std = { "@mintplayer/polyglot-std": version };
project("acme", "@pggate/acme", {
    "part.pg": 'import "std.collections"\nclass Part {\n  open fn load(): Option<f64> => Some(1.5)\n  fn tags(): Set<string> {\n    let s = Set<string>()\n    s.add("part")\n    return s\n  }\n}\n',
}, { peerDependencies: std });
project("spice", "@pggate/spice", {
    "bulb.pg": 'import { Part } from "@pggate/acme/part"\nclass Bulb : Part {\n  override fn load(): Option<f64> => Some(2.5)\n}\n',
}, { peerDependencies: { ...std, "@pggate/acme": "1.2.3" } });
const app = project("app", null, {
    "main.pg": 'import "std.collections"\nimport { Part } from "@pggate/acme/part"\nimport { Bulb } from "@pggate/spice/bulb"\nfn total(p: Part): f64 => match p.load() {\n  Some(x) => x,\n  None => 0.0,\n}\n' +
        "fn describe(): f64 => total(Bulb()) + total(Part())\nfn labels(p: Part): Set<string> => p.tags()\n",
    "run.mjs": 'import { describe, total, labels } from "./dist/main.js";\nimport { Part } from "@pggate/acme/part";\nimport { Bulb } from "@pggate/spice/bulb";\n' +
        "const b = new Bulb();\nconsole.log(describe(), total(b), b instanceof Part, labels(b).count);\n",
});
r = run(process.execPath, ["run.mjs"], app);
check(r.rc === 0 && r.out.trim() === "4 2.5 true 1", `the app runs with both libraries (prints '${r.out.trim().split("\n")[0]}')`, r.out);
const generated = existsSync(join(app, "src")) ? readdirSync(join(app, "src")).map((f) => basename(f)) : [];
check(generated.sort().join() === "__polyglot_std_collections.ts,main.ts", `the app generates its own std functions and no library module (${generated.join(", ")})`);
const main = existsSync(join(app, "src/main.ts")) ? readFileSync(join(app, "src/main.ts"), "utf8") : "";
check(main.includes('from "@pggate/acme/part"') && main.includes('from "@mintplayer/polyglot-std/collections"'), "the app imports the installed packages", main);
finish();
