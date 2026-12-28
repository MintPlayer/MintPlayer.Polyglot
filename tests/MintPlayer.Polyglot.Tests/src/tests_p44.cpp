// P44 (issues #101–#104, #106–#108) — the Mercator batch. PRD: docs/prd/issue-101-108-batch/.
// The values these fixes must produce at run time are pinned by conformance programs (int_cast_operands,
// match_statement_wildcard, interp_cross_namespace, meta_unqueried_attr); the checks here pin the emitted text and the
// checker's diagnostics.

#include "test_support.hpp"

#include "mintplayer/polyglot/emitter_base.hpp" // textIsReference (#104)

namespace {

void a1CastOperands() {
    // #108 (D1): a narrowing cast's operand is pasted into the TS wrapInt template as text, so an operand whose
    // top-level operator binds looser than the template's own (`&`, `|`, `^`, `??`) printed split:
    // `(i16)(f & 0xFFFF)` became `(f & 0xFFFF << 16 >> 16)`, which is `f & ((0xFFFF << 16) >> 16)`.
    const char* src =
        "fn i16And(f: i32): i16 => (i16)(f & 0xFFFF)\n"
        "fn u8Xor(f: i32): u8 => (u8)(f ^ 0x1FF)\n"
        "fn u32Coalesce(a: i32?, b: i32): u32 => (u32)(a ?? b)\n"
        "fn i32CoalesceU32(a: u32?, b: u32): i32 => (i32)(a ?? b)\n"
        "fn i16AndOr(a: i32, b: i32): i16 => (i16)(a & b | 3)\n"
        "fn i8Atom(f: i32): i8 => (i8)f\n"
        "fn i16Add(a: i32): i16 => (i16)(a + 1)\n"
        "fn i8Call(a: i32): i8 => (i8)i16Add(a)\n";
    EmitResult ts = compileStd(src, findTarget("typescript"));
    check(ts.ok, "P44 #108: the cast program compiles on TS" + (ts.ok ? std::string() : " (" + firstErr(ts) + ")"));
    check(has(ts.code, "((f & 0xFFFF) << 16 >> 16)") && !has(ts.code, "f & 0xFFFF << 16"),
          "P44 #108: TS keeps a bitwise operand whole under the i16 wrap");
    check(has(ts.code, "((f ^ 0x1FF) & 0xff)"), "P44 #108: TS keeps a `^` operand whole under the u8 mask");
    check(has(ts.code, "((a ?? b) >>> 0)") && !has(ts.code, "a ?? b >>> 0"),
          "P44 #108: TS keeps a `??` operand whole under the u32 wrap");
    check(has(ts.code, "((a ?? b) | 0)") && !has(ts.code, "a ?? b | 0"),
          "P44 #108: TS keeps a `??` operand whole under the i32 wrap (not in the issue's table)");
    check(has(ts.code, "((a & b | 3) << 16 >> 16)"), "P44 #108: TS keeps a nested bitwise operand whole");
    check(has(ts.code, "(f << 24 >> 24)"), "P44 #108: a name stays bare under the wrap (no new parentheses)");
    check(has(ts.code, "((a + 1 | 0) << 16 >> 16)") && !has(ts.code, "((a + 1 | 0))"),
          "P44 #108: an operand that already prints parenthesized gains no second pair");
    check(has(ts.code, "(i16Add(a) << 24 >> 24)"), "P44 #108: a call stays bare under the wrap");
    // The other three targets already parenthesize `$x` in their own templates; they need (and get) no change.
    for (const char* t : {"csharp", "python", "php"}) {
        EmitResult r = compileStd(src, findTarget(t));
        check(r.ok, "P44 #108: the cast program compiles on " + std::string(t) + (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
}

void a2MatchArms() {
    // #106 (D2): a statement match is a C# switch STATEMENT, where `case _:` names `_` (CS0103) instead of discarding.
    const char* src =
        "union Shape {\n  Circle(r: i32)\n  Rect(w: i32, h: i32)\n  Dot\n}\n"
        "fn plain(s: Shape) {\n  match s {\n    Circle(r) => print(r),\n    _ => print(-1),\n  }\n}\n"
        "fn guarded(s: Shape, big: bool) {\n  match s {\n    Rect(_, h) => print(h),\n    _ if big => print(100),\n"
        "    _ => print(0),\n  }\n}\n"
        "fn value(s: Shape): i32 => match s {\n  Circle(r) => r,\n  _ => 0\n}\n";
    EmitResult cs = compileStd(src, findTarget("csharp"));
    check(cs.ok, "P44 #106: the statement-match program compiles on C#" + (cs.ok ? std::string() : " (" + firstErr(cs) + ")"));
    check(!has(cs.code, "case _:") && !has(cs.code, "case _ when"), "P44 #106: no C# `case _` in a switch statement");
    check(has(cs.code, "default: "), "P44 #106: an unguarded wildcard arm of a statement match is `default:` on C#");
    check(has(cs.code, "case var _ when big: "), "P44 #106: a guarded wildcard arm is `case var _ when …:` on C#");
    check(has(cs.code, "case Rect(_, var h): "), "P44 #106: a nested wildcard stays `_` (a discard subpattern)");
    check(has(cs.code, "_ => 0"), "P44 #106: the switch EXPRESSION keeps its `_` discard arm");

    // D3: an arm after an unguarded catch-all can never run — C# rejects it, TS would skip it, and `default:` would
    // run it on C# alone. Refused on every target, in both forms. A guarded catch-all and a typed binding (a type
    // test) are not catch-alls.
    auto neverMatches = [](const std::string& diag) { return has(diag, "can never match: an earlier arm matches every value"); };
    check(neverMatches(typeErr("fn f(n: i32): i32 => match n {\n  _ => 0,\n  1 => 1\n}\n")),
          "P44 D3: an arm after `_` is refused (expression form)");
    check(neverMatches(typeErr("fn f(n: i32) {\n  match n {\n    x => print(x),\n    1 => print(1),\n  }\n}\n")),
          "P44 D3: an arm after a plain binding is refused (statement form)");
    check(typeErr("fn f(n: i32): i32 => match n {\n  _ if n > 0 => 0,\n  _ => 1\n}\n").empty(),
          "P44 D3: an arm after a GUARDED catch-all is fine");
    check(typeErr("class Shape { constructor() {} }\nclass Disk : Shape { constructor() { super() } }\n"
                  "fn f(s: Shape): i32 => match s {\n  d: Disk => 1,\n  _ => 0\n}\n").empty(),
          "P44 D3: a typed binding is a type test, not a catch-all");
}

void a3ForIterability() {
    // #107 (D4): `for` used to accept any type it could not find an element type for, and emit a native loop no
    // target agreed on. It now iterates only a range, a List, an array, an Iterable or an extern class with an indexer.
    auto refused = [](const std::string& src, const std::string& what) { return has(typeErr(src), "'" + what + "' is not iterable"); };
    const std::string set =
        "import { Set } from \"std.collections\"\nfn f(s: Set<string>): i32 {\n  var n = 0\n  for x in s {\n    n += 1\n  }\n"
        "  return n\n}\n";
    check(refused(set, "Set<string>") && has(typeErr(set), "'.toList()'"),
          "P44 #107: `for` over a std Set is refused, pointing at `.toList()`");
    check(refused("import { Queue } from \"std.collections\"\nfn f(q: Queue<i32>) {\n  for x in q {\n  }\n}\n", "Queue<i32>"),
          "P44 #107: `for` over a std Queue is refused");
    const std::string str = "fn f(s: string) {\n  for c in s {\n  }\n}\n";
    check(refused(str, "string") && has(typeErr(str), "'for i in 0..s.len()'") && has(typeErr(str), "'s.charAt(i)'"),
          "P44 #107: `for` over a string is refused (UTF-16 units on C#, code points on TS, nothing on PHP), pointing at an index loop");
    check(refused("fn f(n: i32) {\n  for c in n {\n  }\n}\n", "i32"), "P44 #107: `for` over a scalar is refused");
    check(refused("class Cells {\n  constructor() {}\n  operator fn get(i: i32): i32 => i\n}\nfn f(c: Cells) {\n  for x in c {\n  }\n}\n",
                  "Cells"),
          "P44 #107: `for` over a non-extern class with an indexer is refused (it emitted foreach over the object)");
    // The Map refusal (P40 B4) keeps its text.
    const std::string map = typeErr("fn f(m: Map<string, i32>) {\n  for k in m {\n  }\n}\n");
    check(has(map, "'Map<string, i32>' is not iterable") && has(map, "'.keys()' or '.values()'"),
          "P44 #107: the Map refusal and its snapshot hint are unchanged");
    // What every target iterates natively still passes.
    const std::string ok =
        "import { List, Set } from \"std.collections\"\nimport { Bytes } from \"std.binary\"\n"
        "fn gen(n: i32): Iterable<i32> {\n  var i = 0\n  while i < n {\n    yield i\n    i += 1\n  }\n}\n"
        "fn f(s: Set<string>, xs: i32[], b: Bytes, l: List<i32>, ml: List<i32>?): i32 {\n  var n = 0\n"
        "  for x in s.toList() {\n    n += 1\n  }\n  for x in xs {\n    n += x\n  }\n  for x in b {\n    n += (i32)x\n  }\n"
        "  for x in l {\n    n += x\n  }\n  for x in gen(3) {\n    n += x\n  }\n  for i in 0..3 {\n    n += i\n  }\n"
        "  if ml != null {\n    for x in ml {\n      n += x\n    }\n  }\n  return n\n}\n";
    check(typeErr(ok).empty(), "P44 #107: a range, a List, an array, an Iterable, Bytes and a snapshot still iterate (" +
                                   typeErr(ok) + ")");
}

LibConfig rootNamespace(const std::string& target, const std::string& ns) {
    LibConfig lib;
    lib.targetOptions = [target, ns](const std::string& t, const std::string&) {
        return t == target ? std::map<std::string, std::string>{{"namespace", ns}} : std::map<std::string, std::string>{};
    };
    return lib;
}

void a4InterpolationHoles() {
    // #101 (D5): a string hole that reads another folder's module (another namespace on C#, P43 D18) is qualified by
    // finishEmit after emission — `{global::App.Geo.ShapesModule.name(v)}` — and C# reads the first ':' of a hole as a
    // format specifier (CS0103 'global'). The hole guard now counts a declaration key as the qualifier it may become.
    MapModuleResolver geo({{"./geo/shapes", "fn name(v: i32): string => \"N${v}\"\nlet LABEL: string = \"L\"\n"}});
    const char* entry =
        "import { name, LABEL } from \"./geo/shapes\"\nfn here(v: i32): string => \"h${v}\"\n"
        "fn f(v: i32): string => \"x ${name(v)} ${LABEL} ${here(v)}\"\n";
    EmitResult cs = compile(entry, findTarget("csharp"), &geo, rootNamespace("csharp", "App"), "main.pg");
    check(cs.ok, "P44 #101: the cross-namespace interpolation compiles on C#" + (cs.ok ? std::string() : " (" + firstErr(cs) + ")"));
    check(has(cs.code, "{(global::App.Geo.ShapesModule.name(v))}") && has(cs.code, "{(global::App.Geo.ShapesModule.LABEL)}"),
          "P44 #101: a C# hole reading another namespace's function or value is parenthesized");
    check(!has(cs.code, "{global::"), "P44 #101: no C# hole starts with `global::`");
    // The same guard on a target whose holes are concatenation (PHP's qualifier `\` is not a ':') changes nothing there.
    for (const char* t : {"typescript", "python", "php"}) {
        EmitResult r = compile(entry, findTarget(t), &geo, std::string(t) == "php" ? rootNamespace(t, "App") : LibConfig{}, "main.pg");
        check(r.ok, "P44 #101: the cross-namespace interpolation compiles on " + std::string(t) + (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
}

void a5SourceRoot() {
    // #101, second point (D6): C#/PHP namespaces are relative to the source root, which was always the pgconfig's own
    // folder, so sources kept in `pg/` next to a csproj got a `Pg` segment. `"sourceRoot": "pg"` names the root.
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path base = (fs::temp_directory_path() / "p44-a5").lexically_normal();
    fs::remove_all(base, ec);
    auto config = [&](const std::string& name, const std::string& json) {
        fs::create_directories(base / name, ec);
        cli::writeFile(base / name / "pgconfig.json", json);
        return cli::loadPgConfig(base / name);
    };
    const cli::PgConfig set = config("set", "{ \"targets\": [\"csharp\"], \"sourceRoot\": \"pg\" }\n");
    check(set.found && set.errors.empty() && set.sourceRoot == "pg", "P44 #101: `sourceRoot` is a known pgconfig key");
    check(fs::path(cli::sourceRootOf(set)) == fs::weakly_canonical(base / "set" / "pg"),
          "P44 #101: the source root is the config-relative `sourceRoot` folder");
    const cli::PgConfig dflt = config("default", "{ \"targets\": [\"csharp\"] }\n");
    check(fs::path(cli::sourceRootOf(dflt)) == fs::weakly_canonical(base / "default"),
          "P44 #101: without `sourceRoot` the source root stays the pgconfig's folder");
    auto refusedWith = [](const cli::PgConfig& pc) {
        for (const auto& e : pc.errors) if (has(e, "\"sourceRoot\" must be a non-empty folder")) return true;
        return false;
    };
    check(refusedWith(config("blank", "{ \"targets\": [\"csharp\"], \"sourceRoot\": \"\" }\n")) &&
              refusedWith(config("number", "{ \"targets\": [\"csharp\"], \"sourceRoot\": 3 }\n")),
          "P44 #101: a blank or non-string `sourceRoot` is a config error");
    fs::remove_all(base, ec);

    // The Core side: a module under the root takes the folders below it; one outside it is refused, naming the key.
    LibConfig lib = rootNamespace("csharp", "Mercator.Cad");
    lib.sourceRoot = "/proj/pg";
    EmitResult inside = compile("fn f(): i32 => 1\n", findTarget("csharp"), nullptr, lib, "/proj/pg/io/dwg/reader.pg");
    check(inside.ok && has(inside.code, "namespace Mercator.Cad.Io.Dwg;") && !has(inside.code, ".Pg."),
          "P44 #101: under `sourceRoot` the namespace starts below it (" + firstErr(inside) + ")");
    MapModuleResolver tools({{"/proj/tools/gen", "fn one(): i32 => 1\n"}});
    EmitResult outside = compile("import { one } from \"/proj/tools/gen\"\nfn f(): i32 => one()\n", findTarget("csharp"),
                                 &tools, lib, "/proj/pg/app/main.pg");
    bool named = false;
    for (const auto& d : outside.diagnostics)
        if (has(d.message, "lies outside the source root") && has(d.message, "\"sourceRoot\"")) named = true;
    check(!outside.ok && named,
          "P44 #101: a module outside the source root is refused, naming `sourceRoot` (" + firstErr(outside) + ")");
}

void a6UnqueriedAttributeImports() {
    // #102 (D7): an attached Tier 2 attribute that no Meta query reads emits nothing in its own module (SPEC §9), but an
    // importer that names it to attach it kept the name: TS2305 (and Node failing to link the module), Python
    // ImportError. Its import is now dropped like any name with no runtime binding.
    MapModuleResolver res({
        {"./attrs", "attribute Queried(n: i32)\nattribute NeverQueried(n: i32)\n"},
        {"./model", "import { NeverQueried, Queried } from \"./attrs\"\nclass Thing {\n  [Queried(1)] var a: i32 = 0\n"
                    "  [NeverQueried(2)] var b: i32 = 0\n}\n"},
        {"./only", "import { NeverQueried } from \"./attrs\"\nclass Note {\n  [NeverQueried(9)] var text: string = \"n\"\n}\n"},
    });
    const char* entry =
        "import { Queried } from \"./attrs\"\nimport { Thing } from \"./model\"\nimport { Note } from \"./only\"\n"
        "union V {\n  Int(n: i32)\n}\n"
        "fn count(): i32 => Meta.members<Thing, Queried, V>().count\nfn note(): string => Note().text\n";
    for (const char* t : {"typescript", "python"}) {
        EmitResult r = compile(entry, findTarget(t), &res, LibConfig{{"io"}}, "main.pg");
        const std::string tag = std::string(t);
        check(r.ok, "P44 #102: the unqueried-attribute program compiles on " + tag + (r.ok ? "" : " (" + firstErr(r) + ")"));
        const std::string attrs = moduleCode(r, "attrs"), model = moduleCode(r, "model"), only = moduleCode(r, "only");
        check(has(attrs, "Queried") && !has(attrs, "NeverQueried"),
              "P44 #102: on " + tag + " the attribute module emits only the queried attribute");
        check(!has(model, "NeverQueried") && has(model, "Queried"),
              "P44 #102: on " + tag + " an importer drops the unqueried attribute from its import");
        check(!has(only, "NeverQueried") && !has(only, "attrs"),
              "P44 #102: on " + tag + " a module importing only the unqueried attribute has no import line from it");
    }
    for (const char* t : {"csharp", "php"}) {
        EmitResult r = compile(entry, findTarget(t), &res, LibConfig{{"io"}}, "main.pg");
        check(r.ok, "P44 #102: the unqueried-attribute program compiles on " + std::string(t) + (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
}

void b1WidenComparedReads() {
    // #104 (D8): tsc narrows a read compared with a literal and keeps that narrowing across a call that changes it, so
    // `if c.code == 100 { c.advance(); if c.code == 200 {…} }` was TS2367 on valid `.pg`. The language narrows no
    // such read (SPEC §4), so TS spells it `(c.code as number)`, which tsc does not narrow. A read nothing can change
    // (a `let` or record field of a stable receiver, a static `let`, a local or parameter no lambda assigns) stays
    // plain, and so does a compare with no literal or `null` on the other side.
    const char* src =
        "import \"std.strings\"\n"
        "import { List } from \"std.collections\"\n"
        "class Cursor {\n"
        "  var code: i32 = 0\n"
        "  let fixed: i32 = 7\n"
        "  var next: Cursor? = null\n"
        "  var items: List<i32> = []\n"
        "  static var hits: i32 = 0\n"
        "  static let ZERO: i32 = 0\n"
        "  let size: i32 {\n    get => this.items.count\n  }\n"
        "  fn isStart(): bool => this.code == 100\n"
        "}\n"
        "record Pt(x: i32)\n"
        "fn field(c: Cursor): bool => c.code == 100\n"
        "fn flipped(c: Cursor): bool => 100 != c.code\n"
        "fn nullTest(c: Cursor): bool => c.next != null\n"
        "fn count(c: Cursor): bool => c.items.count == 0\n"
        "fn prop(c: Cursor): bool => c.size == 0\n"
        "fn stat(): bool => Cursor.hits == 0\n"
        "fn elem(xs: List<i32>): bool => xs[0] == 3\n"
        "fn letField(c: Cursor): bool => c.fixed == 7\n"
        "fn rec(p: Pt): bool => p.x == 1\n"
        "fn staticLet(): bool => Cursor.ZERO == 0\n"
        "fn local(n: i32): bool => n == 100\n"
        "fn text(s: string): bool => s.len() == 0\n"
        "fn noLiteral(c: Cursor, d: Cursor): bool => c.code == d.code\n"
        "fn lambdaLocal(): i32 {\n  var code = 100\n  let adv: () => i32 = () => {\n    code = 200\n    return 0\n  }\n"
        "  if code == 100 {\n    adv()\n    if code == 200 { return 1 }\n  }\n  return 0\n}\n"
        "fn plainLocal(): i32 {\n  var n = 100\n  if n == 100 { n = 200 }\n  return n\n}\n";
    EmitResult ts = compileStd(src, findTarget("typescript"));
    check(ts.ok, "P44 #104: the narrowing program compiles on TS" + (ts.ok ? std::string() : " (" + firstErr(ts) + ")"));
    check(has(ts.code, "(c.code as number) === 100") && has(ts.code, "100 !== (c.code as number)"),
          "P44 #104: TS widens a `var` field compared with a literal, on either side");
    check(has(ts.code, "(this.code as number) === 100"), "P44 #104: TS widens `this`'s `var` field");
    check(has(ts.code, "(c.next as (Cursor | null)) !== null"), "P44 #104: TS widens a `var` field compared with null");
    check(has(ts.code, "(c.items.length as number) === 0"), "P44 #104: TS widens a std-bound read (List.count)");
    check(has(ts.code, "(c.size as number) === 0"), "P44 #104: TS widens a computed property");
    check(has(ts.code, "(Cursor.hits as number) === 0"), "P44 #104: TS widens a static `var`");
    // P45 D15 (#113): the checked read is no reference expression, so tsc cannot narrow it and nothing is widened.
    check(has(ts.code, "(xs[0] ?? __pgListOob()) === 3"), "P44 #104: a checked element read needs no widening on TS");
    check(has(ts.code, "(code as number) === 100") && has(ts.code, "(code as number) === 200"),
          "P44 #104: TS widens a local some lambda assigns (the maintainer's S3 row)");
    check(has(ts.code, "c.fixed === 7") && has(ts.code, "p.x === 1") && has(ts.code, "Cursor.ZERO === 0") &&
              has(ts.code, "n === 100") && has(ts.code, "s.length === 0") && has(ts.code, "c.code === d.code"),
          "P44 #104: TS leaves a stable read, and a compare with no literal, plain");
    check(!has(ts.code, "(n as number)") && !has(ts.code, "(c.fixed as") && !has(ts.code, "(s.length as"),
          "P44 #104: TS never widens a stable read");
    for (const char* t : {"csharp", "python", "php"}) {
        EmitResult r = compileStd(src, findTarget(t));
        check(r.ok && !has(r.code, " as number") && !has(r.code, "code as int"),
              "P44 #104: " + std::string(t) + " has no checker narrowing to defeat, so its compares stay plain" +
                  (r.ok ? std::string() : " (" + firstErr(r) + ")"));
    }

    // The lexical gate: only a reference a checker can narrow is widened; a call's result never is.
    for (const char* yes : {"a.b", "this.c?.d", "xs[0]", "x!.y", "a[\"]\"].b", "Cursor.hits", "code"})
        check(textIsReference(yes), std::string("P44 #104: '") + yes + "' is a reference");
    for (const char* no : {"f()", "a.b()", "true", "null", "5", "\"s\"", "a + b", "(a as T)", "new X().y", "a.b != c"})
        check(!textIsReference(no), std::string("P44 #104: '") + no + "' is not a reference");

    // The manifest key spells both placeholders, or the plugin does not load.
    const char* base = R"({"name":"x","assignmentOrder":"targetFirst","widenComparedRead":)";
    check(loadBackendSpec(std::string(base) + R"j("({0} as {type})"})j").ok &&
              !loadBackendSpec(std::string(base) + R"j("({0} as number)"})j").ok &&
              !loadBackendSpec(std::string(base) + R"j("({type})"})j").ok,
          "P44 #104: 'widenComparedRead' must spell both {0} and {type}");
    SpecLoadResult tsSpec = loadBackendSpec(std::string(base) + R"j("({0} as {type})"})j");
    check(tsSpec.ok && loadBackendSpec(backendSpecToJson(tsSpec.spec)).spec.widenComparedRead == "({0} as {type})",
          "P44 #104: 'widenComparedRead' round-trips through backendSpecToJson");
}

// ---- PR C (#103, D11–D15): one checked-unwrap helper per (module, V, case, strictness) ----------------------------
std::string diagText(const EmitResult& r) {
    std::string s;
    for (const auto& d : r.diagnostics) s += "; " + d.message;
    return s;
}
std::size_t occurrences(const std::string& s, const std::string& needle) {
    std::size_t n = 0;
    for (std::size_t i = s.find(needle); i != std::string::npos; i = s.find(needle, i + 1)) ++n;
    return n;
}
// Does an import line of `code` (TS `import …`, Python `from … import …`) name `name`?
bool importLineNames(const std::string& code, const std::string& name) {
    std::size_t start = 0;
    while (start < code.size()) {
        std::size_t end = code.find('\n', start);
        if (end == std::string::npos) end = code.size();
        const std::string line = code.substr(start, end - start);
        if ((line.rfind("import ", 0) == 0 || line.rfind("from ", 0) == 0) && line.find(name) != std::string::npos)
            return true;
        start = end + 1;
    }
    return false;
}
std::string pluginManifest(const char* target) {
    std::string m;
    cli::readFile(cli::executablePath().parent_path() / "plugins" / target / "polyglot-plugin.json", m);
    return m;
}
std::string replacedOnce(std::string s, const std::string& from, const std::string& to, bool& found) {
    const std::size_t at = s.find(from);
    found = at != std::string::npos;
    if (found) s.replace(at, from.size(), to);
    return s;
}

void c1MetaSetterHelpers() {
    // Every fit (meta_members_* covers the runtime): two strict i32 members and an enum share `Int`; a strict f64; a
    // nullable exact case; a nullable and a strict base-class case. Two `Meta` calls over one table.
    const std::string src =
        "import { List } from \"std.collections\"\n"
        "attribute Code(n: i32)\n"
        "enum Weight { Thin = 13, Thick = 50 }\n"
        "abstract class CadObject {\n  var handle: i32 = 0\n}\n"
        "class Layer : CadObject {\n  var name: string = \"0\"\n}\n"
        "union DxfValue {\n  Int(n: i32),\n  Real(f: f64),\n  Text(s: string?),\n  Obj(o: CadObject?),\n  Ref(r: CadObject)\n}\n"
        "class Line : CadObject {\n"
        "  [Code(70)] var flags: i32 = 0\n"
        "  [Code(71)] var more: i32 = 0\n"
        "  [Code(370)] var weight: Weight = Weight.Thin\n"
        "  [Code(39)] var thickness: f64 = 0.0\n"
        "  [Code(1)] var label: string? = null\n"
        "  [Code(8)] var layer: Layer? = null\n"
        "  [Code(6)] var style: Layer = Layer()\n"
        "}\n"
        "fn count(): i32 => Meta.members<Line, Code, DxfValue>().count\n"
        "fn again(): i32 => Meta.members<Line, Code, DxfValue>().count\n";
    const char* helpers[] = {"_pg_asInt(", "_pg_asReal(", "_pg_asNText(", "_pg_asNObj(", "_pg_asRef("};

    EmitResult ts = compile(src, findTarget("typescript"));
    check(ts.ok, "P44 #103: the helper table compiles on TS" + diagText(ts));
    for (const char* h : helpers)
        check(occurrences(ts.code, std::string("function ") + h) == 1,
              std::string("P44 #103 (D11): TS declares ") + h + "…) once for the module, whatever uses it" + "\n" + ts.code);
    check(!has(ts.code, "export function _pg_as"), "P44 #103 (D14): a helper is not exported on TS");
    check(has(ts.code, "_pg_asInt(_pg_v, \"Line.flags\")") && has(ts.code, "_pg_asInt(_pg_v, \"Line.more\")") &&
              has(ts.code, "_pg_asNText(_pg_v, \"Line.label\")") && has(ts.code, "_pg_asRef(_pg_v, \"Line.style\")"),
          "P44 #103 (D11): each setter calls its case's helper with its own \"Owner.member\"");
    check(has(ts.code, "\": the value is not a DxfValue.Int\"") && !has(ts.code, "\"Line.flags: the value is not"),
          "P44 #103 (D11): the case message is the helper's, completed by the setter's \"Owner.member\"");
    check(has(ts.code, "\"Line.style: the DxfValue.Ref payload is not a Layer\"") &&
              has(ts.code, "\"Line.layer: the DxfValue.Obj payload is not a Layer\""),
          "P44 #103 (D11): a base-class case keeps its downcast and its own message in the setter");

    EmitResult cs = compile(src, findTarget("csharp"));
    check(cs.ok && has(cs.code, "internal static int _pg_asInt(") && !has(cs.code, "public static int _pg_asInt("),
          "P44 #103 (D14): C# declares a helper `internal` (a module's classes are siblings)" + diagText(cs));
    EmitResult py = compile(src, findTarget("python"));
    check(py.ok && occurrences(py.code, "def _pg_asInt(") == 1 && occurrences(py.code, "def _pg_asNObj(") == 1,
          "P44 #103 (D14): Python declares each helper once, private by its leading underscore" + diagText(py));
    EmitResult php = compile(src, findTarget("php"));
    check(php.ok && occurrences(php.code, "function _pg_asInt(") == 1 && occurrences(php.code, "function _pg_asRef(") == 1,
          "P44 #103 (D14): PHP declares each helper once (public static: no narrower visibility reaches a sibling "
          "class)" + diagText(php));

    // Two modules each need the helper of one (union, case): each declares its own, a bare import of the other makes
    // the other's visible, and still each setter binds its own module's (D11); no import names a helper (D14); the
    // library's text is the same via the root and alone (R1).
    const std::string lib =
        "import { List } from \"std.collections\"\n"
        "attribute Code(n: i32)\n"
        "union Val {\n  Num(n: i32)\n}\n"
        "class Arc {\n  [Code(1)] var a: i32 = 0\n}\n"
        "fn arcCount(): i32 => Meta.members<Arc, Code, Val>().count\n";
    const std::string root =
        "import { List } from \"std.collections\"\nimport \"./lib\"\n"
        "class Box {\n  [Code(2)] var b: i32 = 0\n}\n"
        "fn main() {\n  print(arcCount() + Meta.members<Box, Code, Val>().count)\n}\n";
    MapModuleResolver res({{"./lib", lib}});
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        const std::string tn = t;
        EmitResult r = compile(root, findTarget(t), &res, LibConfig{{"io"}}, "root.pg");
        const std::string viaRoot = moduleCode(r, "lib");
        check(r.ok && has(r.code, "_pg_asNum(") && has(viaRoot, "_pg_asNum("),
              "P44 #103 (D11): two modules sharing a union each get the helper they use on " + tn + diagText(r));
        check(!importLineNames(r.code, "_pg_as"), "P44 #103 (D14): no import line names a helper on " + tn + "\n" + r.code);
        if (tn == "csharp") continue;
        EmitResult alone = compile(lib, findTarget(t), &res, LibConfig{{"io"}}, "./lib");
        check(alone.ok && viaRoot == alone.code,
              "P44 #103 (R1): lib's helpers make its text the same via the root and alone on " + tn + diagText(alone));
    }

    // D14: the manifest key — one of three values, round-tripped, required of a plugin, and "fact" must be read.
    const char* base = R"({"name":"x","assignmentOrder":"targetFirst","modulePrivate":)";
    check(loadBackendSpec(std::string(base) + R"("fact"})").ok && loadBackendSpec(std::string(base) + R"("public"})").ok &&
              !loadBackendSpec(std::string(base) + R"("private"})").ok,
          "P44 #103 (D14): 'modulePrivate' is \"fact\", \"underscore\" or \"public\"");
    SpecLoadResult spec = loadBackendSpec(std::string(base) + R"("underscore"})");
    check(spec.ok && loadBackendSpec(backendSpecToJson(spec.spec)).spec.modulePrivate == "underscore",
          "P44 #103 (D14): 'modulePrivate' round-trips through backendSpecToJson");
    const std::string tsManifest = pluginManifest("typescript");
    std::string err;
    check(validateBackend(tsManifest, err), "P44 #103 (D14): the in-box TS manifest validates: " + err);
    bool f1 = false, f2 = false;
    err.clear();
    check(!validateBackend(replacedOnce(tsManifest, "\"modulePrivate\": \"fact\",", "", f1), err) && f1 &&
              has(err, "spec.modulePrivate is missing"),
          "P44 #103 (D14): a plugin without 'modulePrivate' is refused at load: " + err);
    err.clear();
    bool f3 = false, f4 = false; // P45 D15 (#113): the same contract for the index check
    check(!validateBackend(replacedOnce(tsManifest, "\"indexCheck\": \"rule\",", "", f3), err) && f3 &&
              has(err, "spec.indexCheck is missing"),
          "P45 #113 (D15): a plugin without 'indexCheck' is refused at load: " + err);
    err.clear();
    check(!validateBackend(replacedOnce(tsManifest, "\"indexCheck\": \"rule\",", "\"indexCheck\": \"none\",", f4), err) &&
              f4 && has(err, "'indexCheck' must be"),
          "P45 #113 (D15): 'indexCheck' is \"native\" or \"rule\": " + err);
    err.clear();
    check(!validateBackend(replacedOnce(tsManifest, "\"decl.isModulePrivate\"", "\"decl.isPrelude\"", f2), err) && f2 &&
              has(err, "no rule reads 'decl.isModulePrivate'"),
          "P44 #103 (D14): \"fact\" with no rule reading the fact is refused at load: " + err);
}

} // namespace

void run_p44() {
    // ---- PR A, slice A1: a narrowing cast keeps its operand whole on TS (#108, D1) --------------------------------
    a1CastOperands();
    // ---- PR A, slice A2: wildcard arms of a C# switch statement; no arm after a catch-all (#106, D2, D3) ----------
    a2MatchArms();
    // ---- PR A, slice A3: `for` iterates only what every target iterates natively (#107, D4) -----------------------
    a3ForIterability();
    // ---- PR A, slice A4: a C# hole reading another namespace is parenthesized (#101, D5) --------------------------
    a4InterpolationHoles();
    // ---- PR A, slice A5: a `sourceRoot` pgconfig key for the namespace root (#101, D6) ----------------------------
    a5SourceRoot();
    // ---- PR A, slice A6: an unqueried attribute leaves its importers' imports (#102, D7) --------------------------
    a6UnqueriedAttributeImports();
    // ---- #104 (folded into PR A, #109): compared reads the TS checker must not narrow across a call (D8) ----------
    b1WidenComparedReads();
    // ---- PR C (#103): a `Meta` setter calls one module-private unwrap helper per union case (D11–D15) -------------
    c1MetaSetterHelpers();
}
