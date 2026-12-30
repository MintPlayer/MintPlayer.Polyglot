// The public surface of the shared std package, per language (P47 D21, issue #129). Libraries built with different Polyglot versions
// share one copy of the package at run time, so a release may add to it, and never remove or change what an earlier one had.
//
// std-packages/surface/<target>.txt lists every declaration that generated code can refer to, one per line, with its file and class.
// A changed signature is a removed line and a new one.
//
// Usage: node scripts/std-surface.mjs --cli <polyglot binary>            # regenerate the lists after a change to the std
//        node scripts/std-surface.mjs --cli <polyglot binary> --verify   # CI: the lists match the compiler, and hold every line
//                                                                        # of the last release's
// It sees names and signatures, not behaviour: that is the reviewer's part.
import { spawnSync } from "node:child_process";
import { mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync, existsSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const repo = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const at = process.argv.indexOf("--cli");
if (at < 0 || !process.argv[at + 1]) { console.error("std-surface: --cli <polyglot binary> is needed"); process.exit(2); }
const cli = resolve(process.argv[at + 1]);

// A line of generated code -> its declaration, or null. `depth` is the indentation in steps of four.
const signature = (s) => s.replace(/\s*(=>.*|\{.*|:\s*$|;\s*$)$/, "").trim();
const isPublic = (name) => !/^_{1,2}pg(_|[A-Z])/.test(name) || /^_pg_[A-Za-z0-9]+__[A-Za-z]/.test(name); // `_pg_List__sortWith` is a std function; the rest is a file's own helper
const languages = {
    csharp: {
        options: ["--target-option", "csharp.access=public"],
        type: (l) => /^public .*\b(class|record|enum|interface|struct) (\w+)/.exec(l)?.[2],
        member: (l) => /^    public /.test(l),
        // an enum's and a record's own line holds its members
        text: (l) => (/\b(enum|record)\b/.test(l) ? l.replace(/;\s*$/, "").trim() : signature(l)),
    },
    typescript: {
        options: [],
        type: (l) => /^export (?:abstract )?(?:class|enum|interface) (\w+)/.exec(l)?.[1],
        member: (l) => /^    (?!private |#|\/\/|\}|\{)[A-Za-z_].*[;{,]\s*$/.test(l),
        top: (l) => { const m = /^export (?:async )?(?:function\*?|const|let|type) (\w+)/.exec(l); return m && isPublic(m[1]); },
        text: (l) => (/^export (type|enum)/.test(l) ? l.trim() : l.replace(/\s*[{;,]\s*$/, "").trim()), // a type in it may hold braces
    },
    python: {
        options: [],
        type: (l) => /^class (\w+)/.exec(l)?.[1],
        member: (l) => /^    (async )?def (?!_pg)/.test(l) || /^    [A-Za-z_]\w* = /.test(l),
        top: (l) => { const m = /^(?:async )?def (\w+)/.exec(l); return m && isPublic(m[1]); },
        text: (l) => signature(l),
    },
    php: {
        options: [],
        type: (l) => /^ {0,4}(?:abstract |final |readonly )*(?:class|enum|interface) (\w+)/.exec(l)?.[1],
        member: (l) => /^ {4,8}(abstract |final )*(public|const) /.test(l),
        text: (l) => signature(l),
    },
};

const surface = (target) => {
    const dir = mkdtempSync(join(tmpdir(), `polyglot-surface-${target}-`));
    try {
        const lang = languages[target];
        const r = spawnSync(cli, ["std-package", "--target", target, "--out", dir, ...lang.options], { encoding: "utf8" });
        if (r.status !== 0) throw new Error(`std-package --target ${target}: ${r.error ?? ""}${r.stdout}${r.stderr}`);
        const lines = new Set();
        for (const f of readdirSync(dir).sort()) {
            const file = f.replace(/\.\w+$/, "");
            let type = null;
            for (const l of readFileSync(join(dir, f), "utf8").split(/\r?\n/)) {
                const name = lang.type(l);
                if (name) { type = isPublic(name) ? name : null; if (type) lines.add(`${file}: ${lang.text(l)}`); }
                else if (lang.top?.(l)) { type = null; lines.add(`${file}: ${lang.text(l)}`); }
                else if (type && lang.member(l)) lines.add(`${file}: ${type}: ${lang.text(l)}`);
                else if (/^[^\s{})\]#/]/.test(l)) type = null; // another top-level statement: the type has ended
            }
        }
        return [...lines].sort();
    } finally { rmSync(dir, { recursive: true, force: true }); }
};

const git = (...args) => spawnSync("git", args, { cwd: repo, encoding: "utf8" });
const lastRelease = () => { // the newest v* tag; CI's checkout has no tags, so ask the remote
    const r = git("ls-remote", "--tags", "--refs", "--sort=-v:refname", "origin", "v*");
    if (r.status !== 0) throw new Error(`git ls-remote: ${r.stderr}`);
    const tag = r.stdout.split("\n").map((l) => l.split("refs/tags/")[1]).find((t) => t && !t.includes("-"));
    if (!tag) return null;
    const f = git("fetch", "--quiet", "--depth=1", "origin", `refs/tags/${tag}:refs/tags/${tag}`);
    if (f.status !== 0 && git("rev-parse", "-q", "--verify", `refs/tags/${tag}`).status !== 0) throw new Error(`git fetch ${tag}: ${f.stderr}`);
    return tag;
};

const verify = process.argv.includes("--verify"), folder = join(repo, "std-packages", "surface");
const tag = verify ? lastRelease() : null;
let failed = false;
mkdirSync(folder, { recursive: true });
for (const target of Object.keys(languages)) {
    const now = surface(target), path = join(folder, `${target}.txt`);
    if (!verify) { writeFileSync(path, now.join("\n") + "\n"); console.log(`std-surface: ${target}, ${now.length} declarations`); continue; }
    const fail = (m, list) => { failed = true; console.log(`[FAIL] ${target}: ${m}`); for (const l of list.slice(0, 20)) console.log(`    ${l}`); if (list.length > 20) console.log(`    … and ${list.length - 20} more`); };
    const committed = existsSync(path) ? readFileSync(path, "utf8").split(/\r?\n/).filter(Boolean) : [];
    const changed = [...now.filter((l) => !committed.includes(l)).map((l) => `+ ${l}`), ...committed.filter((l) => !now.includes(l)).map((l) => `- ${l}`)];
    if (changed.length) fail("std-packages/surface is out of date; run: node scripts/std-surface.mjs --cli <polyglot>", changed);
    const before = tag ? git("show", `${tag}:std-packages/surface/${target}.txt`) : null;
    if (before?.status === 0) {
        const gone = before.stdout.split(/\r?\n/).filter((l) => l && !now.includes(l));
        if (gone.length) fail(`the std package lost what ${tag} has, so a library built with ${tag} would break; keep the old declaration beside the new one`, gone);
        else console.log(`[PASS] ${target}: the std package still has everything of ${tag} (${now.length} declarations)`);
    } else console.log(`[PASS] ${target}: ${now.length} declarations; ${tag ?? "no release"} has no std package to compare with`);
}
process.exit(failed ? 1 : 0);
