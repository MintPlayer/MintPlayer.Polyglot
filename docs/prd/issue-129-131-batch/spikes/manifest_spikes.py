"""P47 spikes S3-S6, on the RELEASED CLI with edited copies of its manifests. Nothing is compiled.

usage: python manifest_spikes.py <released cli dir> <work dir> <path of tsc's js file>

S3  importExtension as a manifest-only option (#130)
S4  which declaration kinds are imported by name but never exported (#131)
S5  two packages: derive from, match on and `instanceof` a class of a separately published library (#129)
S6  a library module that relies on its own pgconfig's ambient `lib` (#129)
"""
import json, pathlib, re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

CLI, WORK, TSC = pathlib.Path(sys.argv[1]).resolve(), pathlib.Path(sys.argv[2]).resolve(), sys.argv[3]


def run(args, cwd):
    p = subprocess.run([str(a) for a in args], cwd=cwd, capture_output=True, text=True, encoding="utf-8", timeout=60)
    return p.returncode, (p.stdout + p.stderr).strip()


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")


def patched_cli():
    dst = WORK / "cli"
    if not dst.exists():
        shutil.copytree(CLI, dst, ignore=shutil.ignore_patterns("*.zip"))
    f = dst / "plugins/typescript/polyglot-plugin.json"
    m = json.loads(f.read_text(encoding="utf-8"))
    m["options"] = {"importExtension": {"default": "none", "pattern": "^(none|js|ts)$", "scope": "closure"}}
    hits = 0

    def swap(n):  # every {"get": "item.path"} becomes a call of the one helper rule
        nonlocal hits
        if n == {"get": "item.path"}:
            hits += 1
            return {"call": "tsSpecifier"}
        if isinstance(n, dict):
            return {k: swap(v) for k, v in n.items()}
        return [swap(v) for v in n] if isinstance(n, list) else n

    m = swap(m)

    def rules(n):  # the object that holds the helper rules
        if isinstance(n, dict):
            if "tsExport" in n:
                return n
            for v in n.values():
                if (r := rules(v)) is not None:
                    return r
        return None

    rules(m)["tsSpecifier"] = {"tmpl": [{"get": "item.path"}, {"case": {"when": [
        [{"eq": ["option.importExtension", "js"]}, ".js"],
        [{"eq": ["option.importExtension", "ts"]}, ".ts"]], "else": ""}}]}
    f.write_text(json.dumps(m), encoding="utf-8")
    return dst / "polyglot.exe", hits


def build(exe, d, entry, target, *extra):
    return run([exe, "build", entry, "--target", target, "--out", d / "out" / target, *extra], d)


def imports(d, target="typescript"):
    ext = {"typescript": "*.ts", "python": "*.py"}[target]
    return sorted({l for f in (d / "out" / target).rglob(ext) for l in f.read_text(encoding="utf-8").splitlines()
                   if re.match(r"(import|from) ", l) and ("./" in l or "from ." in l)})


LIB = """import "std.collections"
import "std.io"
class Part {
  var ohm: f64 = 1.0
  open fn load(): f64 => this.ohm
}
fn find(p: Part): Option<Part> => Some(p)
fn names(): Set<string> {
  let s = Set<string>()
  s.add("r1")
  return s
}
"""


def s3(exe, hits):
    out = [f"item.path places replaced: {hits}"]
    for ext in ("none", "js", "ts"):
        d = WORK / f"s3-{ext}"
        write(d / "part.pg", LIB)
        write(d / "main.pg", 'import { Part, find } from "./part"\nimport "std.io"\nclass Bulb : Part {\n  override fn load(): f64 => 2.0\n}\n'
                             'fn main() {\n  print(match find(Bulb()) { Some(p) => p.load(), None => -1.0 })\n}\n')
        write(d / "package.json", '{"type":"module"}')
        code, log = build(exe, d, "main.pg", "typescript", "--target-option", f"typescript.importExtension={ext}")
        n, nlog = run(["node", "out/typescript/main.ts"], d)
        out += [f"{ext}: build {code}{' ' + log if code else ''}; node main.ts exit {n} {nlog.splitlines()[-1] if n == 0 else ''}"]
        out += ["    " + l for l in imports(d)]
    d = WORK / "s3-none"
    base = WORK / "s3-released"
    shutil.copytree(d, base, dirs_exist_ok=True, ignore=shutil.ignore_patterns("out"))
    build(CLI / "polyglot.exe", base, "main.pg", "typescript")
    same = len(list((d / "out/typescript").glob("*.ts"))) > 1 and all((base / "out/typescript" / f.name).read_bytes() == f.read_bytes() for f in (d / "out/typescript").glob("*.ts"))
    out += [f"default output byte-identical to the released CLI: {same}",
            "bad value: " + build(exe, d, "main.pg", "typescript", "--target-option", "typescript.importExtension=mjs")[1].splitlines()[-1]]
    return out


KINDS = {
    "extern class": ('extern class X {\n  type {\n    actual(typescript) extern("Float64Array")\n    actual(python) extern("list")\n  }\n'
                     '  constructor(n: i32) {\n    actual(typescript) extern("new Float64Array($0)")\n    actual(python) extern("[0.0] * $0")\n  }\n}\n',
                     'import { X } from "./lib"\nfn run(): X => X(3)\n'),
    "generic extern class": ('extern class X<T> {\n  type {\n    actual(typescript) extern("Array<$T0>")\n    actual(python) extern("list")\n  }\n'
                             '  constructor() {\n    actual(typescript) extern("[]")\n    actual(python) extern("[]")\n  }\n}\n',
                             'import { X } from "./lib"\nfn run(): i32 {\n  let x = X<i32>()\n  return 1\n}\n'),
    "bound extension": ('extension fn string.part(n: i32): string {\n  actual(typescript) extern("$this.substring($0)")\n  actual(python) extern("$this[$0:]")\n}\n',
                        'import { part } from "./lib"\nfn run(): string => "abc".part(1)\n'),
    "uncalled expect fn": ('expect fn x(): i32\nactual(csharp) fn x(): i32 => 1\nfn y(): i32 => 2\n',
                           'import { x, y } from "./lib"\nfn run(): i32 => y()\n'),
    "uncalled expect fn, bare import": ('expect fn x(): i32\nactual(csharp) fn x(): i32 => 1\nfn y(): i32 => 2\n',
                                        'import "./lib"\nfn run(): i32 => y()\n'),
    "extern class + function": ('extern class X {\n  type {\n    actual(typescript) extern("Float64Array")\n    actual(python) extern("list")\n  }\n'
                                '  constructor(n: i32) {\n    actual(typescript) extern("new Float64Array($0)")\n    actual(python) extern("[0.0] * $0")\n  }\n}\nfn y(): i32 => 2\n',
                                'import { X, y } from "./lib"\nfn run(): X => X(y())\n'),
}


def s4():
    out = []
    for name, (lib, use) in KINDS.items():
        d = WORK / ("s4-" + re.sub(r"\W+", "_", name))
        write(d / "lib.pg", lib)
        write(d / "use.pg", use)
        for target in ("typescript", "python"):
            code, log = build(CLI / "polyglot.exe", d, "use.pg", target)
            if code:
                out.append(f"{name} / {target}: BUILD {code} {log.splitlines()[-1][-200:]}")
                continue
            if target == "typescript":
                write(d / "package.json", '{"type":"module"}')
                f = d / "out/typescript/use.ts"
                f.write_text(re.sub(r'"(\./\w+)"', r'"\1.ts"', f.read_text(encoding="utf-8")), encoding="utf-8")
                n, nlog = run(["node", f], d)
            else:
                pkg = [p for p in (d / "out/python").rglob("use.py")][0]
                n, nlog = run([sys.executable, "-c", f"import sys; sys.path.insert(0, r'{pkg.parent.parent}'); import {pkg.parent.name}.use"], d)
            err = next((l for l in reversed(nlog.splitlines()) if "Error" in l), "")
            out.append(f"{name} / {target}: {'LEAKED' if n else 'ok'} {imports(d, target)} {err[:110]}")
    return out


def s5(exe):
    """The library is built and packed; the consumer's output has its own copy of part.ts deleted and its specifier rewritten,
    which is what the proposed feature would write."""
    d = WORK / "s5"
    write(d / "a/part.pg", LIB)
    write(d / "b/bulb.pg", 'import { Part, find, names } from "../a/part"\nimport "std.collections"\nclass Bulb : Part {\n  override fn load(): f64 => 2.0\n}\n'
                           'fn viaOption(): f64 => match find(Bulb()) { Some(p) => p.load(), None => -1.0 }\n'
                           'fn own(): Option<Part> => Some(Bulb())\n'
                           'fn has(): bool => names().has("r1")\nfn mine(): Set<string> => Set<string>()\n')
    log = []
    for pkg, entry in (("a", "part.pg"), ("b", "bulb.pg")):
        c, o = run([exe, "build", entry, "--target", "typescript", "--out", d / pkg / "gen", "--target-option", "typescript.importExtension=js"], d / pkg)
        log.append(f"build {pkg}: {c}" + (" " + o if c else ""))
    app, dep = d / "app", d / "solver"  # packed outside node_modules: tsc emits nothing imported from there
    shutil.rmtree(app, ignore_errors=True)
    for f in (d / "a/gen").glob("*.ts"):
        write(dep / "src" / f.name, f.read_text(encoding="utf-8"))
    write(dep / "src/index.ts", 'export * from "./part.js";\n')
    write(dep / "package.json", json.dumps({"name": "@x/solver", "type": "module", "exports": {
        ".": {"types": "./dist/index.d.ts", "default": "./dist/index.js"}, "./*": {"types": "./dist/*.d.ts", "default": "./dist/*.js"}}}))
    flags = ["--strict", "--target", "es2022", "--module", "nodenext", "--declaration"]
    c, o = run(["node", TSC, *flags, "--outDir", dep / "dist", dep / "src/index.ts"], dep)
    log.append(f"tsc library: {c} {o[:300]}")
    shutil.copytree(dep, app / "node_modules/@x/solver", ignore=shutil.ignore_patterns("src"))
    bulb = (d / "b/gen/bulb.ts").read_text(encoding="utf-8")
    write(app / "package.json", '{"type":"module"}')
    for f in (d / "b/gen").glob("__polyglot_*.ts"):
        write(app / "src" / f.name, f.read_text(encoding="utf-8"))
    for form, spec in (("root", "@x/solver"), ("subpath", "@x/solver/part")):
        write(app / f"src/{form}.ts", re.sub(r'"[^"]*part\.js"', f'"{spec}"', bulb))
    write(app / "src/test.ts", 'import { Part, find, names } from "@x/solver";\nimport { Part as P2 } from "@x/solver/part";\n'
                               'import { Bulb, viaOption, own, has, mine } from "./root.js";\nimport { Bulb as B2 } from "./subpath.js";\n'
                               'const o = own();\nconst theirs: ReturnType<typeof mine> = names();\n'
                               'console.log(JSON.stringify({ derived: new Bulb() instanceof Part, subpathSameClass: P2 === Part && new B2() instanceof Part,\n'
                               '  optionFromLibrary: viaOption(), optionTag: o.tag, setMethod: has(), setIsSameClass: theirs instanceof (mine().constructor as any) }));\n')
    c, o = run(["node", TSC, *flags, "--outDir", app / "dist", app / "src/test.ts"], app)
    log.append(f"tsc consumer: {c} {o[:400]}")
    c, o = run(["node", "dist/test.js"], app)
    log.append(f"node: {c} {o[-400:]}")
    return log


def s6():
    d = WORK / "s6"
    write(d / "a/pgconfig.json", '{"targets":["typescript"],"lib":["math"]}')
    write(d / "a/part.pg", "fn root(x: f64): f64 => Math.sqrt(x)\n")
    write(d / "b/pgconfig.json", '{"targets":["typescript"]}')
    write(d / "b/use.pg", 'import { root } from "../a/part"\nfn two(): f64 => root(4.0)\n')
    a = run([CLI / "polyglot.exe", "build", "part.pg", "--out", d / "a/out"], d / "a")
    b = run([CLI / "polyglot.exe", "build", "use.pg", "--out", d / "b/out"], d / "b")
    return [f"library alone: {a[0]}", f"consumer: {b[0]} {b[1].splitlines()[-1][-160:] if b[0] else ''}"]


exe, hits = patched_cli()
jobs = {"S3": lambda: s3(exe, hits), "S4": s4, "S5": lambda: s5(exe), "S6": s6}
with ThreadPoolExecutor(4) as pool:
    for name, fut in {k: pool.submit(v) for k, v in jobs.items()}.items():
        try:
            print(f"== {name}\n" + "\n".join(fut.result()))
        except Exception as e:
            print(f"== {name} FAILED {e!r}")
