"""Spike: what does the library leg report on 0.11.0, and what does it cost?

Emits TypeScript for every conformance program with the given CLI, then runs tsc once per config (node, DOM).
Usage: python sweep.py <cli> <repo> <tsc.js> <work dir>
"""
import collections, json, pathlib, re, shutil, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor

cli, repo, tsc, work = sys.argv[1], pathlib.Path(sys.argv[2]), sys.argv[3], pathlib.Path(sys.argv[4])
progs = repo / "tests/conformance/programs"
out = work / "out"
if out.exists():
    shutil.rmtree(out)
out.mkdir(parents=True)
IO = re.compile(r"\b(readText|writeText|appendText|fileExists|deleteFile|readBytes|writeBytes)\b")

jobs = []
for p in sorted(progs.glob("*.pg")):
    jobs.append((p.stem, [str(p)], [p]))
for d in sorted(x for x in progs.iterdir() if x.is_dir()):
    if (d / "entry.pg").exists():
        jobs.append((d.name, [str(d / "entry.pg"), "--root", str(d)], list(d.rglob("*.pg"))))


def emit(job):
    name, args, srcs = job
    t = out / name
    t.mkdir()
    r = subprocess.run([cli, "build", *args, "--lib", "io", "--target", "typescript", "--out", str(t)],
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    usesio = any(IO.search(s.read_text(encoding="utf-8")) for s in srcs)
    return name, r.returncode, (r.stdout + r.stderr)[:300], usesio


t0 = time.time()
with ThreadPoolExecutor(6) as ex:
    res = list(ex.map(emit, jobs))
print(f"emit: {len(res)} programs in {time.time() - t0:.1f} s")
for n, rc, msg, _ in res:
    if rc:
        print("  EMIT FAILED", n, msg)

(out / "env.d.ts").write_text("declare const console: { log(...args: any[]): void };\n"
                              "declare var process: { getBuiltinModule(id: string): any };\n")
base = dict(strict=True, noImplicitOverride=True, noPropertyAccessFromIndexSignature=True, noImplicitReturns=True,
            noFallthroughCasesInSwitch=True, isolatedModules=True, target="ES2022", moduleResolution="bundler",
            module="esnext", skipLibCheck=True, types=[], noEmit=True)
legs = {
    "node": (["ES2022"], ["**/*.ts"]),
    "dom": (["ES2022", "DOM"], [f"{n}/**/*.ts" for n, rc, _, io in res if not rc and not io]),
}
for leg, (lib, inc) in legs.items():
    cfg = out / f"tsconfig.{leg}.json"
    cfg.write_text(json.dumps({"compilerOptions": {**base, "lib": lib}, "include": inc}))
    t0 = time.time()
    r = subprocess.run(["node", tsc, "-p", str(cfg), "--pretty", "false"], capture_output=True, text=True, encoding="utf-8")
    (work / f"tsc-{leg}.log").write_text(r.stdout, encoding="utf-8")
    errs = re.findall(r"^(\S+?)\((\d+),\d+\): error (TS\d+): (.*)$", r.stdout, re.M)
    print(f"tsc {leg}: exit {r.returncode}, {len(errs)} errors, {time.time() - t0:.1f} s")
    for (f, code), n in collections.Counter((e[0].split("/")[-1], e[2]) for e in errs).most_common(25):
        print(f"  {n:4} {code} {f}")
