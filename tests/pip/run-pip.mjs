// Polyglot libraries through pip, as their users have them (P47, issue #129). The same two libraries and app as
// tests/npm: the second library extends the first one's class, `Option` and `Set` cross the boundaries, a class stays one
// class, and nothing of a library is generated again.
// Usage: node tests/pip/run-pip.mjs --cli <polyglot binary> [--work <dir>]
// Needs python 3.10+ with venv, and the network for setuptools.
import { spawn } from "node:child_process";
import { mkdirSync, mkdtempSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const repo = resolve(dirname(fileURLToPath(import.meta.url)), "../..");
const arg = (n) => { const i = process.argv.indexOf(n); return i < 0 ? undefined : process.argv[i + 1]; };
if (!arg("--cli")) { console.error("run-pip: --cli <polyglot binary> is needed"); process.exit(2); }
const cli = resolve(arg("--cli"));
const work = arg("--work") ? resolve(arg("--work")) : mkdtempSync(join(tmpdir(), "polyglot-pip-"));
const windows = process.platform === "win32";

const run = (exe, args, cwd, env = {}) => new Promise((done) => {
    const p = spawn(exe, args, { cwd, env: { ...process.env, ...env } });
    let out = "";
    p.stdout.on("data", (d) => (out += d));
    p.stderr.on("data", (d) => (out += d));
    p.on("error", (e) => done({ rc: -1, out: String(e) }));
    p.on("close", (rc) => done({ rc, out }));
});
const put = (file, text) => { mkdirSync(dirname(file), { recursive: true }); writeFileSync(file, typeof text === "string" ? text : JSON.stringify(text, null, 2)); };

const part = 'import "std.collections"\nclass Part {\n  open fn load(): Option<f64> => Some(1.5)\n  fn tags(): Set<string> {\n    let s = Set<string>()\n    s.add("part")\n    return s\n  }\n}\n';
const bulb = 'import { Part } from "@pggate/acme/part"\nclass Bulb : Part {\n  override fn load(): Option<f64> => Some(2.5)\n}\n';
const main = 'import "std.collections"\nimport { Part } from "@pggate/acme/part"\nimport { Bulb } from "@pggate/spice/bulb"\nfn total(p: Part): f64 => match p.load() {\n  Some(x) => x,\n  None => 0.0,\n}\n' +
    "fn tagCount(p: Part): i32 {\n  let s: Set<string> = p.tags()\n  return s.count\n}\n";

const check = (ok, what, log = "") => {
    console.log(`[${ok ? "PASS" : "FAIL"}] ${what}`);
    if (!ok) { console.log(log.split("\n").slice(-30).join("\n")); throw new Error("stop"); } // the rest builds on it
};
const config = (target, name, pkg, output, options) => ({
    targets: [target], include: [{ pattern: "*.pg", output }],
    ...(name ? { library: { name, packages: { [target]: pkg } } } : {}), ...(options ? { targetOptions: { [target]: options } } : {}),
});

const python = async () => {
    const base = join(work, "py"), venv = join(base, "env"), env = { VIRTUAL_ENV: venv, PIP_DISABLE_PIP_VERSION_CHECK: "1" };
    mkdirSync(base, { recursive: true });
    let r = await run(windows ? "python" : "python3", ["-m", "venv", venv], base);
    check(r.rc === 0, "a virtual environment", r.out);
    const py = join(venv, windows ? "Scripts/python.exe" : "bin/python");
    const pip = (dir) => run(py, ["-m", "pip", "install", "--quiet", dir], base, env);
    r = await pip(join(work, "std", "python"));
    check(r.rc === 0, "pip installs the std package", r.out);
    const library = async (dir, name, pkg, file, text, needs) => {
        const at = join(base, dir);
        put(join(at, "pgconfig.json"), config("python", name, pkg, `${pkg}/%(Filename)`));
        put(join(at, file), text);
        put(join(at, "pyproject.toml"), `[build-system]\nrequires = ["setuptools>=77"]\nbuild-backend = "setuptools.build_meta"\n[project]\nname = "${pkg}"\nversion = "1.2.3"\n` +
            `dependencies = ${JSON.stringify(needs)}\n[tool.setuptools]\npackages = ["${pkg}"]\n[tool.setuptools.package-data]\n${pkg} = ["polyglot/**/*"]\n`);
        let b = await run(cli, ["build"], at, env);
        check(b.rc === 0, `${dir}: polyglot build`, b.out);
        b = await run(cli, ["pack", "--version", "1.2.3", "--out", join(at, pkg, "polyglot")], at, env);
        check(b.rc === 0, `${dir}: polyglot pack`, b.out);
        b = await pip(at);
        check(b.rc === 0, `${dir}: pip install`, b.out);
    };
    await library("acme", "@pggate/acme", "pggate_acme", "part.pg", part, ["mintplayer-polyglot-std"]);
    await library("spice", "@pggate/spice", "pggate_spice", "bulb.pg", bulb, ["mintplayer-polyglot-std", "pggate_acme"]);
    const app = join(base, "app");
    put(join(app, "pgconfig.json"), config("python", null, null, "gen/%(Filename)"));
    put(join(app, "main.pg"), main);
    r = await run(cli, ["build"], app, env);
    check(r.rc === 0, "app: polyglot build", r.out);
    put(join(app, "run.py"), "from gen.main import total, tagCount\nfrom pggate_acme.part import Part\nfrom pggate_spice.bulb import Bulb\nb = Bulb()\nprint(total(b) + total(Part()), total(b), isinstance(b, Part), tagCount(b))\n");
    r = await run(py, ["run.py"], app, env);
    check(r.rc === 0 && r.out.trim() === "4.0 2.5 True 1", `the app runs with both libraries (prints '${r.out.trim().split("\n").pop()}')`, r.out);
    const files = readdirSync(join(app, "gen")).filter((f) => f.endsWith(".py")).sort().join();
    check(files === "__init__.py,main.py", `the app generates no library module and no std file (${files})`);
};

const std = await run(process.execPath, [join(repo, "scripts/pack-std.mjs"), "--cli", cli, "--version", "0.0.0-dev", "--out", join(work, "std")], work);
let failed = false;
try {
    check(std.rc === 0, "the std package is laid out", std.out);
    await python();
} catch (e) {
    failed = true;
    if (e.message !== "stop") console.log(`[FAIL] ${e.stack}`);
}
if (!arg("--work")) rmSync(work, { recursive: true, force: true });
console.log(failed ? "\npip gate: FAILED." : "\npip gate: all checks passed.");
process.exit(failed ? 1 : 0);
