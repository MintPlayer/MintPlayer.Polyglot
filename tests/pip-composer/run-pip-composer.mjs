// Polyglot libraries through pip and Composer, as their users have them (P47, issue #129). The same two libraries and app as
// tests/npm: the second library extends the first one's class, `Option` and `Set` cross the boundaries, a class stays one
// class, and nothing of a library is generated again.
// Usage: node tests/pip-composer/run-pip-composer.mjs --cli <polyglot binary> [--only python|php] [--work <dir>]
// Needs python 3.10+ with venv (and the network, for setuptools), and php 8.2+ with composer.
import { spawn } from "node:child_process";
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const repo = resolve(dirname(fileURLToPath(import.meta.url)), "../..");
const arg = (n) => { const i = process.argv.indexOf(n); return i < 0 ? undefined : process.argv[i + 1]; };
if (!arg("--cli")) { console.error("run-pip-composer: --cli <polyglot binary> is needed"); process.exit(2); }
const cli = resolve(arg("--cli")), only = arg("--only");
const work = arg("--work") ? resolve(arg("--work")) : mkdtempSync(join(tmpdir(), "polyglot-pip-composer-"));
const windows = process.platform === "win32";

const run = (exe, args, cwd, env = {}) => new Promise((done) => {
    const p = spawn(exe, args, { cwd, env: { ...process.env, ...env }, shell: windows && exe === "composer" });
    let out = "";
    p.stdout.on("data", (d) => (out += d));
    p.stderr.on("data", (d) => (out += d));
    p.on("error", (e) => done({ rc: -1, out: String(e) }));
    p.on("close", (rc) => done({ rc, out }));
});
const put = (file, text) => { mkdirSync(dirname(file), { recursive: true }); writeFileSync(file, typeof text === "string" ? text : JSON.stringify(text, null, 2)); };
const read = (file) => (existsSync(file) ? readFileSync(file, "utf8") : "");

const part = 'import "std.collections"\nclass Part {\n  open fn load(): Option<f64> => Some(1.5)\n  fn tags(): Set<string> {\n    let s = Set<string>()\n    s.add("part")\n    return s\n  }\n}\n';
const bulb = 'import { Part } from "@pggate/acme/part"\nclass Bulb : Part {\n  override fn load(): Option<f64> => Some(2.5)\n}\n';
const main = 'import "std.collections"\nimport { Part } from "@pggate/acme/part"\nimport { Bulb } from "@pggate/spice/bulb"\nfn total(p: Part): f64 => match p.load() {\n  Some(x) => x,\n  None => 0.0,\n}\n' +
    "fn tagCount(p: Part): i32 {\n  let s: Set<string> = p.tags()\n  return s.count\n}\n";

// Each ecosystem collects its own results; they run side by side and print in a fixed order.
const suite = async (name, body) => {
    const lines = [];
    let failures = 0;
    const check = (ok, what, log = "") => {
        lines.push(`[${ok ? "PASS" : "FAIL"}] ${name}: ${what}`);
        if (!ok) { failures++; lines.push(...log.split("\n").slice(-30)); throw new Error("stop"); } // the rest builds on it
    };
    try { await body(check); } catch (e) { if (e.message !== "stop") { failures++; lines.push(`[FAIL] ${name}: ${e.stack}`); } }
    return { lines, failures };
};
const config = (target, name, pkg, output, options) => ({
    targets: [target], include: [{ pattern: "*.pg", output }],
    ...(name ? { library: { name, packages: { [target]: pkg } } } : {}), ...(options ? { targetOptions: { [target]: options } } : {}),
});

const python = (check) => (async () => {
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
    check(files === "__init__.py,__polyglot_std_collections.py,main.py", `the app generates its own std functions and no library module (${files})`);
})();

const php = (check) => (async () => {
    const base = join(work, "php");
    // One Composer project whose packages come from folders, copied as an install from Packagist would be. The std package is
    // this repository: its composer.json and the folder that it names (the .pg file stands for those in tests/ and docs/).
    const std = join(work, "std", "php");
    cpSync(join(repo, "composer.json"), join(std, "composer.json"));
    cpSync(join(repo, "std-packages/php/src"), join(std, "std-packages/php/src"), { recursive: true });
    put(join(std, "tests/broken.pg"), "fn broken(): i32 => nothing\n");
    const packages = [["mintplayer/polyglot-std", "1.0.0", std]];
    const install = async () => {
        put(join(base, "composer.json"), {
            // CI's ubuntu-22.04 image has PHP 8.1, which also runs the conformance suite; the packages ask for 8.2, the floor
            // in the README. So Composer resolves as if it were 8.2.
            config: { platform: { php: "8.2.0" }, "platform-check": false },
            require: Object.fromEntries(packages.map(([n, v]) => [n, v])),
            repositories: [...packages.map(([n, v, url]) => ({ type: "path", url: url.replaceAll("\\", "/"), options: { symlink: false, versions: { [n]: v } } })), { "packagist.org": false }],
        });
        return run("composer", ["update", "--no-interaction", "--no-progress"], base, { COMPOSER_ALLOW_SUPERUSER: "1" });
    };
    let r = await install();
    check(r.rc === 0, "Composer installs the std package", r.out);
    const library = async (dir, name, pkg, ns, file, text, needs) => {
        const at = join(base, dir);
        put(join(at, "pgconfig.json"), config("php", name, pkg, "src/%(Filename)", { namespace: ns }));
        put(join(at, file), text);
        put(join(at, "composer.json"), { name: pkg, require: needs, autoload: { classmap: ["src/"] } });
        let b = await run(cli, ["build"], at);
        check(b.rc === 0, `${dir}: polyglot build`, b.out);
        b = await run(cli, ["pack", "--version", "1.2.3"], at);
        check(b.rc === 0, `${dir}: polyglot pack`, b.out);
        packages.push([pkg, "1.2.3", at]);
        b = await install();
        check(b.rc === 0, `${dir}: Composer install`, b.out);
    };
    await library("acme", "@pggate/acme", "pggate/acme", "Acme", "part.pg", part, { "mintplayer/polyglot-std": "^1.0" });
    await library("spice", "@pggate/spice", "pggate/spice", "Spice", "bulb.pg", bulb, { "mintplayer/polyglot-std": "^1.0", "pggate/acme": "^1.2" });
    // a project in Composer's own folder does not take the .pg files under vendor/ for its own
    put(join(base, "pgconfig.json"), { targets: ["php"], include: [{ pattern: "**/*.pg", output: "out/%(Filename)" }], targetOptions: { php: { namespace: "Root" } } });
    put(join(base, "own.pg"), "fn own(): i32 => 1\n");
    r = await run(cli, ["build"], base);
    check(r.rc === 0 && readdirSync(join(base, "out")).join() === "own.php", "a project does not build the .pg files under vendor/", r.out);
    rmSync(join(base, "pgconfig.json"));
    const app = join(base, "app");
    put(join(app, "pgconfig.json"), config("php", null, null, "gen/%(Filename)", { namespace: "App" }));
    put(join(app, "main.pg"), main);
    r = await run(cli, ["build"], app);
    check(r.rc === 0, "app: polyglot build", r.out);
    put(join(app, "run.php"), "<?php\nerror_reporting(E_ALL);\nrequire __DIR__ . '/../vendor/autoload.php';\nrequire __DIR__ . '/gen/main.php';\n$b = new \\Spice\\Bulb();\n" +
        "echo \\App\\MainModule::total($b) + \\App\\MainModule::total(new \\Acme\\Part()), ' ', \\App\\MainModule::total($b), ' ', $b instanceof \\Acme\\Part ? 'true' : 'false', ' ', \\App\\MainModule::tagCount($b);\n");
    r = await run("php", ["run.php"], app);
    check(r.rc === 0 && r.out.trim() === "4 2.5 true 1", `the app runs with both libraries, loaded by Composer (prints '${r.out.trim().split("\n").pop()}')`, r.out + read(join(app, "gen/main.php")).slice(-1500));
    const files = readdirSync(join(app, "gen")).sort().join();
    check(files === "__polyglot_std_collections.php,main.php", `the app generates its own std functions and no library module (${files})`);
})();

const std = await run(process.execPath, [join(repo, "scripts/pack-std.mjs"), "--cli", cli, "--version", "0.0.0-dev", "--out", join(work, "std")], work);
let failures = std.rc === 0 ? 0 : 1;
console.log(`[${std.rc === 0 ? "PASS" : "FAIL"}] the std packages are laid out${std.rc === 0 ? "" : "\n" + std.out}`);
if (!failures) {
    const wanted = Object.entries({ python, php }).filter(([n]) => !only || n === only);
    for (const s of await Promise.all(wanted.map(([n, body]) => suite(n, body)))) {
        console.log(s.lines.join("\n"));
        failures += s.failures;
    }
}
if (!arg("--work")) rmSync(work, { recursive: true, force: true });
console.log(failures ? `\npip/Composer gate: ${failures} check(s) FAILED.` : "\npip/Composer gate: all checks passed.");
process.exit(failures ? 1 : 0);
