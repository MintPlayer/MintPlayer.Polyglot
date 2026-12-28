"""Apply P46's proposed manifest changes to a COPY of a released CLI, so the tests can be seen green before the work.

Usage: python patch_plugins.py <released cli dir> <new dir>
The PRD's decisions name the parts: D1 (typed helpers), D2 (round), D3 (generic C# helpers), D4 (std.io), D5 (unions).
D5 needs a new Core predicate for every union; a manifest can only recognise the prelude's Option, so that is what this
does, and a user-defined union stays red here.
"""
import json, pathlib, shutil, sys

src, dst = map(pathlib.Path, sys.argv[1:3])
shutil.copytree(src, dst, dirs_exist_ok=True)


def find(o, key):
    for v in ([o] if isinstance(o, dict) and key in o else []):
        return v
    for v in (o.values() if isinstance(o, dict) else o if isinstance(o, list) else []):
        r = find(v, key)
        if r is not None:
            return r


def edit(target, change):
    p = dst / "plugins" / target / "polyglot-plugin.json"
    j = json.loads(p.read_text(encoding="utf-8"))
    std = find(j, "std.math")
    change(j, find(j, "preludes")["preludes"], std["std.math"], std["std.io"])
    p.write_text(json.dumps(j, indent=2, ensure_ascii=False), encoding="utf-8", newline="\n")


TS = {
    "pgSign": """function __pgSign(a: number): number;
function __pgSign(a: bigint): bigint;
function __pgSign<T>(a: T): T;
function __pgSign(a: any): any {
    const o = typeof a === "bigint" ? 1n : 1;
    return a > a - a ? o : (a < a - a ? -o : a - a);
}
""",
    "pgAbs": """function __pgAbs(a: number): number;
function __pgAbs(a: bigint): bigint;
function __pgAbs<T>(a: T): T;
function __pgAbs(a: any): any {
    return a < a - a ? -a : a;
}
""",
    "pgClamp": """function __pgClamp(x: number, lo: number, hi: number): number;
function __pgClamp(x: bigint, lo: bigint, hi: bigint): bigint;
function __pgClamp<T>(x: T, lo: T, hi: T): T;
function __pgClamp(x: any, lo: any, hi: any): any {
    return x < lo ? lo : (x > hi ? hi : x);
}
""",
    "pgRound": """// to nearest, halfway to even, as .NET's Math.Round; an integer is its own
function __pgRound(x: number): number;
function __pgRound(x: bigint): bigint;
function __pgRound<T>(x: T): T;
function __pgRound(x: any): any {
    if (typeof x === "bigint") {
        return x;
    }
    const f = Math.floor(x);
    return x - f === 0.5 ? (f % 2 === 0 ? f : (f + 1 || -0)) : Math.round(x);
}
""",
    "pgFs": """// Node's fs without @types/node (a browser project has none). process.getBuiltinModule: Node 20.16 / 22.3 on
interface __pgFsApi {
    readFileSync(path: string, encoding: "utf8"): string;
    readFileSync(path: string): Uint8Array;
    writeFileSync(path: string, data: string | Uint8Array): void;
    appendFileSync(path: string, data: string): void;
    existsSync(path: string): boolean;
    unlinkSync(path: string): void;
}
function __pgFs(): __pgFsApi {
    const p = (globalThis as { process?: { getBuiltinModule?: (id: "fs") => unknown } }).process;
    if (!p?.getBuiltinModule) {
        throw new globalThis.Error("std.io: file access needs Node.js 20.16 or later");
    }
    return p.getBuiltinModule("fs") as __pgFsApi;
}
""",
}


def typescript(j, pre, math, io):
    pre.update(TS)
    pre["pgMinMax"] = pre["pgMinMax"].replace("<T extends number | bigint>(a: T, b: T): T;", "<T>(a: T, b: T): T;")
    for m, h, a in [("sign", "Sign", "$0"), ("abs", "Abs", "$0"), ("clamp", "Clamp", "$0, $1, $2"), ("round", "Round", "$0")]:
        math[f"Math.{m}"] = {"template": f"__pg{h}({a})", "requires": [f"pg{h}"]}
    for name, t in list(io.items()):
        if name != "print":
            io[name] = {"template": t.replace("globalThis.process.getBuiltinModule('fs')", "__pgFs()"), "requires": ["pgFs"]}
    tmpl = find(j, "Match")["Match"]["tmpl"]
    assert tmpl[0] == "(() => { const _m"
    tmpl[0:1] = ["(()", {"case": {"when": [[{"eq": ["node.type", "Option"]}, {"tmpl": [": ", {"type": "node.type"}]}]],
                                  "else": ""}}, " => { const _m"]


def branches(name, args, per_type, last):
    """One generic C# method: a typeof(T) test per type (constant for a value type, so the JIT keeps one branch)."""
    params = ", ".join(f"T {a}" for a in args)
    body = "".join(f"        if (typeof(T) == typeof({t})) return (T)(object)({t}){e};\n" for t, e in per_type)
    return f"    internal static T {name}<T>({params})\n    {{\n{body}        return {last};\n    }}\n"


def u(t, a):
    return f"({t})(object){a}!"


SIGNED = ["int", "long", "short", "sbyte"]
UNSIGNED = ["uint", "ulong", "ushort", "byte"]
FLOATS = ["double", "float"]
M = "global::System.Math"


def csharp(j, pre, math, io):
    both = lambda f: [(t, f"{M}.{f}({u(t, 'a')}, {u(t, 'b')})") for t in FLOATS + SIGNED + UNSIGNED]
    sign = [(t, f"({u(t, 'a')} > 0 ? 1 : {u(t, 'a')} < 0 ? -1 : {u(t, 'a')} - {u(t, 'a')})") for t in FLOATS + SIGNED]
    sign += [(t, f"({u(t, 'a')} > 0 ? 1 : 0)") for t in UNSIGNED]
    pre["pgMath"] = (
        "    // std.math over any numeric T, a user's type parameter included (P46 D3). typeof(T) is a constant for a value\n"
        "    // type, so the JIT keeps one branch and boxes nothing.\n"
        + branches("Min", "ab", both("Min"), "a") + branches("Max", "ab", both("Max"), "a")
        + branches("Abs", "a", [(t, f"{M}.Abs({u(t, 'a')})") for t in FLOATS + SIGNED], "a")
        + branches("Sign", "a", sign, "a")
        + branches("Round", "a", [("double", f"{M}.Round({u('double', 'a')})"),
                                  ("float", f"{M}.Round((double){u('float', 'a')})")], "a")
        + branches("Clamp", ["x", "lo", "hi"],
                   [(t, f"({u(t, 'x')} < {u(t, 'lo')} ? {u(t, 'lo')} : ({u(t, 'x')} > {u(t, 'hi')} ? {u(t, 'hi')} : {u(t, 'x')}))")
                    for t in FLOATS + SIGNED + UNSIGNED], "x"))
    for m, n in [("min", 2), ("max", 2), ("abs", 1), ("sign", 1), ("round", 1), ("clamp", 3)]:
        args = ", ".join(f"${i}" for i in range(n))
        math[f"Math.{m}"] = {"template": f"__PgRt.{m.capitalize()}<$T>({args})", "requires": ["pgMath"]}


def python(j, pre, math, io):
    old = "    return x if x - x != 0 else"
    assert old in pre["pgRound"]
    pre["pgRound"] = pre["pgRound"].replace(old, "    if isinstance(x, int):\n        return x\n" + old).replace(
        "isinstance", "__import__('builtins').isinstance").replace(", int)", ", __import__('builtins').int)")


def php(j, pre, math, io):
    old = "        if ($x == 0) {"
    assert pre["pgRound"].count(old) == 1
    pre["pgRound"] = pre["pgRound"].replace(old, "        if (is_int($x)) {\n            return $x;\n        }\n" + old)


for f in (typescript, csharp, python, php):
    edit(f.__name__, f)
