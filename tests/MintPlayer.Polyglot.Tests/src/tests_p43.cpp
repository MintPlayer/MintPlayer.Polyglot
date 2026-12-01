// P43 (issues #85, #86, #89–#99) — the issue batch. PRD: docs/prd/issue-85-99-batch/.
// The spike section prints what it observes (CI's unit leg log is where the spikes are read); the slice sections
// below it are ordinary pins.

#include "test_support.hpp"

#include "mintplayer/polyglot/parse_cache.hpp"

namespace {

// The first line where two texts differ, as "<a line> | <b line>" ("" when they are equal).
std::string firstDifference(const std::string& a, const std::string& b) {
    std::istringstream sa(a), sb(b);
    std::string la, lb;
    while (true) {
        const bool ga = static_cast<bool>(std::getline(sa, la));
        const bool gb = static_cast<bool>(std::getline(sb, lb));
        if (!ga && !gb) return "";
        if (!ga) la = "<end>";
        if (!gb) lb = "<end>";
        if (la != lb || !ga || !gb) return la + " | " + lb;
    }
}

void spikeS3LinkNamesAcrossRoots() {
    // S3 (ANALYSIS F, blocker 2): a shared module's names are decided per closure. Root B declares a generic
    // `show<T>` that also applies to its call of lib's `show(string)`, so C# mangles both into signature link
    // names in B's compile, and PHP mangles the name declared in two modules of B's closure. Root A sees only
    // lib's `show`. The CLI writes lib once, from the first root, so the other root's call sites must agree with
    // that text. This prints whether they do.
    const char* lib = "fn show(x: string): i32 => 1\nfn useShow(): i32 => show(\"lib\")\n";
    const char* rootA = "import { show } from \"./lib\"\nfn mainA() {\n  print(show(\"a\"))\n}\n";
    const char* rootB =
        "import { show, useShow } from \"./lib\"\nfn show<T>(x: T): i32 => 2\n"
        "fn mainB() {\n  print(show(\"b\") + useShow())\n}\n";
    MapModuleResolver res({{"./lib", lib}});
    for (const char* t : {"csharp", "php", "typescript", "python"}) {
        EmitResult a = compile(rootA, findTarget(t), &res, LibConfig{{"io"}}, "a.pg");
        EmitResult b = compile(rootB, findTarget(t), &res, LibConfig{{"io"}}, "b.pg");
        if (!a.ok || !b.ok) {
            std::cout << "SPIKE S3 " << t << ": compile failed (A ok=" << a.ok << ", B ok=" << b.ok << "): "
                      << (a.ok ? firstErr(b) : firstErr(a)) << "\n";
            continue;
        }
        const std::string viaA = moduleCode(a, "lib"), viaB = moduleCode(b, "lib");
        const std::string diff = firstDifference(viaA, viaB);
        std::cout << "SPIKE S3 " << t << ": lib via A " << (diff.empty() ? "==" : "!=") << " lib via B"
                  << (diff.empty() ? "" : "; first difference: " + diff) << "\n";
    }
}

void slice1MergedImports() {
    // #98: a second `import { … } from "./a"` statement used to be ignored by the scope check (the first statement
    // for a module decided alone), and its names were never validated.
    MapModuleResolver res({{"./a", "enum Kind { One = 0, Two = 1 }\nfn first(): Kind => Kind.One\n"}});
    const char* entry = "import { first } from \"./a\"\nimport { Kind } from \"./a\"\nfn second(): Kind => first()\n";
    for (const char* t : {"typescript", "csharp", "python", "php"}) {
        EmitResult r = compile(entry, findTarget(t), &res, LibConfig{}, "b.pg");
        check(r.ok, "P43 #98: a name listed in a second import statement of one module is visible on " +
                        std::string(t) + (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
    // One target import per module: the line naming `first` also names `Kind`.
    for (const char* t : {"typescript", "python"}) {
        EmitResult r = compile(entry, findTarget(t), &res, LibConfig{}, "b.pg");
        std::size_t both = 0, firstOnly = 0;
        std::istringstream s(r.code);
        for (std::string line; std::getline(s, line);)
            if (line.find("import") != std::string::npos && line.find("first") != std::string::npos)
                (line.find("Kind") != std::string::npos ? both : firstOnly) += 1;
        check(r.ok && both == 1 && firstOnly == 0,
              "P43 #98: the two statements become one " + std::string(t) + " import naming first and Kind");
    }
    // The second statement's names are validated like the first's.
    EmitResult bad = compile("import { first } from \"./a\"\nimport { nope } from \"./a\"\nfn g(): i32 => 1\n",
                             findTarget("typescript"), &res, LibConfig{}, "b.pg");
    check(!bad.ok && has(firstErr(bad), "has no export 'nope'"),
          "P43 #98: a bad name in a second import statement is reported (" + firstErr(bad) + ")");
    // A name no statement lists is still refused, with the hint naming the module.
    EmitResult missing = compile("import { first } from \"./a\"\nimport { first } from \"./a\"\nfn g(): Kind => first()\n",
                                 findTarget("typescript"), &res, LibConfig{}, "b.pg");
    check(!missing.ok && has(firstErr(missing), "'Kind' is declared in './a' but not imported"),
          "P43 #98: a name no statement lists is still refused (" + firstErr(missing) + ")");
}

void slice2CastsAndNames() {
    // #92: a cast to a named type over another cast parses as casts; `(f)(x)` stays a call of a function value.
    const char* chain = "enum Flags { None = 0, First = 1 }\nfn chained(x: i16): Flags => (Flags)(i32)(u16)x\n";
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        EmitResult r = compile(chain, findTarget(t));
        check(r.ok, "P43 #92: (Flags)(i32)(u16)x parses as three casts on " + std::string(t) +
                        (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
    EmitResult call = compile("let twice: (i32) => i32 = (x: i32) => x * 2\nfn g(): i32 => (twice)(4)\n",
                              findTarget("typescript"));
    check(call.ok && (has(call.code, "twice(4)") || has(call.code, "(twice)(4)")),
          "P43 #92: (twice)(4) stays a call of a function value (" + firstErr(call) + ")");
    // A keyword where a name binds is still refused, and the message says why.
    EmitResult param = compile("fn named(actual: i32): i32 => 1\n", findTarget("csharp"));
    check(!param.ok && has(firstErr(param), "expected a parameter name, but 'actual' is a reserved word"),
          "P43 #92: a reserved word as a parameter name says it is reserved (" + firstErr(param) + ")");
    // D6: a keyword is a name after `.` and as a member, field or enum-case name.
    const char* members =
        "enum Mode { In, Out, open }\n"
        "class Door {\n  var in: i32 = 0\n  fn with(n: i32): i32 => this.in + n\n}\n"
        "fn g(): i32 => Door().with(2)\nfn h(): bool => Mode.open == Mode.In\n";
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        EmitResult r = compile(members, findTarget(t));
        check(r.ok, "P43 D6: keywords as member and enum-case names compile on " + std::string(t) +
                        (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
    EmitResult py = compile(members, findTarget("python"));
    check(py.ok && has(py.code, "in_") && !has(py.code, "self.in "), "P43 D6: Python escapes a member named `in`");
    EmitResult cs = compile(members, findTarget("csharp"));
    check(cs.ok && has(cs.code, "@in"), "P43 D6: C# escapes a member named `in` as @in");
}

void slice3BindingsOnly() {
    // #99: an enum member named after a TS runtime global is not a binding; it is reached as `E.String`.
    EmitResult e = compile("enum GroupCodeValueType {\n  None = 0,\n  String = 1\n}\n"
                           "fn g(): bool => GroupCodeValueType.String == GroupCodeValueType.None\n",
                           findTarget("typescript"));
    check(e.ok, "P43 #99: an enum member named String compiles on TS (" + firstErr(e) + ")");
    EmitResult m = compile("class Box {\n  var Math: i32 = 1\n  fn String(): i32 => this.Math\n}\n"
                           "record P(Number: i32)\nfn g(): i32 => Box().String() + P(2).Number\n",
                           findTarget("typescript"));
    check(m.ok, "P43 #99: fields, methods and record fields named after TS globals compile (" + firstErr(m) + ")");
    EmitResult u = compile("union U {\n  String(n: i32)\n}\nfn g(): U => String(1)\n", findTarget("typescript"));
    check(u.ok, "P43 #99: a union case named String binds nothing on TS (cases are built inline)");
    // Bindings are still refused.
    EmitResult local = compile("fn f(): i32 {\n  let String = 1\n  return String\n}\n", findTarget("typescript"));
    check(!local.ok && has(firstErr(local), "'String' shadows a runtime global of target 'typescript'"),
          "P43 #99: a local named String is still refused on TS");
    EmitResult param = compile("fn f(Math: i32): i32 => Math\n", findTarget("typescript"));
    check(!param.ok && has(firstErr(param), "'Math' shadows a runtime global"),
          "P43 #99: a parameter named Math is still refused on TS");
    // The diagnostic points at the case, not at the enum (line 3 here, not line 1). `tag` is reserved by Python's
    // generated code, and the reserved-name check still covers members.
    EmitResult pos = compile("enum E {\n  A,\n  tag\n}\nfn g(): E => E.A\n", findTarget("python"));
    check(!pos.ok && !pos.diagnostics.empty() && pos.diagnostics[0].pos.line == 3,
          "P43 #99: a case's diagnostic is reported at the case's own line");
}

void slice4LiteralTyping() {
    // #89 shape 1: C# casts a narrow-int conditional as a whole (its natural type is int: CS0266).
    EmitResult s1 = compile("fn bitAsShort(c: bool): i16 => if c { 1i16 } else { 0i16 }\n", findTarget("csharp"));
    check(s1.ok && has(s1.code, "(short)((c ? 1 : 0))"),
          "P43 #89: C# casts an i16 conditional to short (" + firstErr(s1) + ")");
    // Unsuffixed literal arms take the slot's type, and the conditional is then the slot's type.
    EmitResult s1b = compile("fn bitAsByte(c: bool): u8 => if c { 1 } else { 0 }\n", findTarget("csharp"));
    check(s1b.ok && has(s1b.code, "(byte)((c ? 1 : 0))"), "P43 D1: unsuffixed arms into a u8 slot; C# casts to byte");
    EmitResult sw = compile("fn f(c: bool): u16 => match c { true => 65535, false => 0 }\n", findTarget("csharp"));
    check(sw.ok && has(sw.code, "(ushort)(c switch"), "P43 D2: C# casts a narrow-int switch expression as a whole");
    // `true` and `false` arms cover a bool, so C# gets no unreachable `_ => throw` arm (CS8510).
    check(sw.ok && !has(sw.code, "_ => throw"), "P43: an exhaustive bool match has no C# default arm");
    // #89 shape 2: an `if` of an i16 literal and an i16 local, as an argument.
    EmitResult s2 = compile("fn fromIndex(i: i16): i32 => (i32)i\n"
                            "fn g(color: i16): i32 => fromIndex(if color > 256i16 { 256i16 } else { color })\n",
                            findTarget("csharp"));
    check(s2.ok && has(s2.code, "fromIndex((short)((") && has(s2.code, " ? 256 : color))"),
          "P43 #89: an i16 conditional as an argument is cast to short (" + firstErr(s2) + ")");
    // A nullable conditional is never cast (C# target-types `c ? 1 : null`).
    EmitResult nul = compile("fn f(c: bool): i16? => if c { 1 } else { null }\n", findTarget("csharp"));
    check(nul.ok && !has(nul.code, "(short)("), "P43 D2: a nullable narrow conditional is not cast");
    // A plain literal into a narrow slot needs no suffix any more.
    EmitResult plain = compile("fn f(): i16 {\n  let x: i16 = 5\n  return x\n}\n", findTarget("csharp"));
    check(plain.ok, "P43 D1: `let x: i16 = 5` compiles (" + firstErr(plain) + ")");
    EmitResult over = compile("fn f(): u8? => 300\n", findTarget("csharp"));
    check(!over.ok && has(firstErr(over), "the integer literal 300 does not fit 'u8'"),
          "P43: a literal out of a nullable slot's range is refused (" + firstErr(over) + ")");
    // #97: the fallback of `??` on an i64? is an i64 literal on TS.
    EmitResult p97 = compile("fn pick(h: i64?): i64 => h ?? 0\nfn pickD(h: i64?): i64 => h ?? -1\n",
                             findTarget("typescript"));
    check(p97.ok && has(p97.code, "?? 0n") && !has(p97.code, "?? 0)") && !has(p97.code, "(-1 | 0)"),
          "P43 #97: TS spells the i64 fallbacks as bigint literals (" + firstErr(p97) + ")");
    EmitResult wider = compile("fn f(a: i16?, b: i32): i16 => a ?? b\n", findTarget("csharp"));
    check(!wider.ok && has(firstErr(wider), "cannot implicitly convert i32 to i16 ('??' fallback)"),
          "P43 #97: a fallback wider than the left side needs a cast (" + firstErr(wider) + ")");
    // Mixed widths widen losslessly; the slot judges the original arms (an f64 slot takes an i32 and a u32 arm).
    EmitResult mixed = compile("fn f(c: bool, a: i32, b: u32): f64 => if c { a } else { b }\n", findTarget("csharp"));
    check(mixed.ok, "P43 D1: a slot converts the original arms, not the i64 join (" + firstErr(mixed) + ")");
    EmitResult join = compile("fn f(c: bool, a: i32, b: i64): i64 {\n  let m = if c { a } else { b }\n  return m\n}\n",
                              findTarget("typescript"));
    check(join.ok && has(join.code, "BigInt(a)"), "P43 D1: a slot-less i32/i64 join widens the i32 arm (TS BigInt)");
    EmitResult none = compile("fn f(c: bool, a: i64, b: u64): bool {\n  let m = if c { a } else { b }\n  return m == m\n}\n",
                              findTarget("csharp"));
    check(!none.ok && has(firstErr(none), "have types 'i64' and 'u64', and no type holds both without loss"),
          "P43 D1: i64 and u64 arms have no common type (" + firstErr(none) + ")");
    // A slot-less list and match take the join; their literals become i64 literals.
    EmitResult lst = compile("fn f(big: i64): i64 {\n  let xs = [1, big]\n  return xs[0]\n}\n", findTarget("typescript"));
    check(lst.ok && has(lst.code, "[1n, big]"), "P43 D1: `[1, big]` is a List<i64> of i64 literals on TS");
}

bool anySpecError(const SpecLoadResult& r, const std::string& what) {
    for (const auto& e : r.errors) if (e.find(what) != std::string::npos) return true;
    return false;
}

void slice5ScopeLegalizer() {
    // #96: a nested `let` followed by an outer `let` of the same name is CS0136 on C#; the nested one is renamed.
    const char* later = "fn f(c: bool): i32 {\n  if c {\n    let x = 1\n    print(x)\n  }\n  let x = 2\n  return x\n}\n";
    EmitResult cs = compile(later, findTarget("csharp"), nullptr, LibConfig{{"io"}});
    check(cs.ok && has(cs.code, "x__cs0 = 1") && has(cs.code, "x__cs0)") && has(cs.code, "x = 2"),
          "P43 #96: C# renames a nested let that an enclosing later let reuses (" + firstErr(cs) + ")");
    // Every binder: a catch variable, a match arm's pattern variable, a `use` variable.
    const char* binders =
        "union S {\n  A(v: i32)\n  B(w: i32)\n}\n"
        "fn g(s: S): i32 {\n  let r = match s {\n    A(r) => r,\n    B(w) => w,\n  }\n"
        "  try {\n    print(r)\n  } catch (e: Error) {\n    print(e.message)\n  }\n  let e = 1\n  return r + e\n}\n";
    EmitResult cb = compile(binders, findTarget("csharp"), nullptr, LibConfig{{"io"}});
    check(cb.ok && has(cb.code, "r__cs") && has(cb.code, "e__cs"),
          "P43 #96: C# renames a match pattern variable and a catch variable that collide (" + firstErr(cb) + ")");
    // Code without a collision is byte-identical: nothing renamed. A lambda parameter may shadow (C# 8).
    const char* clean = "fn h(x: i32): i32 {\n  let g = (x: i32) => x + 1\n  for i in 0..3 {\n    print(i)\n  }\n"
                        "  for i in 0..2 {\n    print(i)\n  }\n  return g(x)\n}\n";
    EmitResult cc = compile(clean, findTarget("csharp"), nullptr, LibConfig{{"io"}});
    check(cc.ok && !has(cc.code, "__cs"), "P43 #96: no collision, no rename (sibling loops, a shadowing lambda param)");
    // Function-scoped targets: a true shadow would overwrite the live outer binding; sequential reuse stays.
    const char* shadow = "fn k(): i32 {\n  let x = 10\n  if x > 5 {\n    let x = 20\n    print(x)\n  }\n  return x\n}\n";
    for (const char* t : {"python", "php"}) {
        EmitResult r = compile(shadow, findTarget(t), nullptr, LibConfig{{"io"}});
        check(r.ok && has(r.code, "x__sh0") && !has(r.code, "__cs"),
              "P43 D4: " + std::string(t) + " renames a nested let that shadows a live one (" + firstErr(r) + ")");
        EmitResult s = compile(clean, findTarget(t), nullptr, LibConfig{{"io"}});
        check(s.ok && !has(s.code, "__sh"), "P43 D4: " + std::string(t) + " keeps sequential reuse as written");
    }
    EmitResult tsShadow = compile(shadow, findTarget("typescript"), nullptr, LibConfig{{"io"}});
    check(tsShadow.ok && !has(tsShadow.code, "__sh") && !has(tsShadow.code, "__cs"),
          "P43 D4: TS (lexical) renames nothing");
    // Escaping binders (every target): two sibling `use s` blocks are two declarations in one emitted block.
    const char* uses = "class R {\n  let id: i32\n  constructor(id: i32) {\n    this.id = id\n  }\n"
                       "  fn dispose() {\n    print(this.id)\n  }\n}\n"
                       "fn u(): i32 {\n  use s = R(1) {\n    print(s.id)\n  }\n  use s = R(2) {\n    print(s.id)\n  }\n"
                       "  return 0\n}\n";
    EmitResult tsUse = compile(uses, findTarget("typescript"), nullptr, LibConfig{{"io"}});
    check(tsUse.ok && has(tsUse.code, "s__sh0") && has(tsUse.code, "s__sh1"),
          "P43 D4: TS renames sibling `use` variables of one name (" + firstErr(tsUse) + ")");
    // Function-scoped targets: a local named like a module value would make the name local to the whole function.
    const char* global = "let limit = 10\nfn g(c: bool): i32 {\n  var r = limit\n  if c {\n    let limit = 3\n"
                         "    r = r + limit\n  }\n  return r\n}\n";
    for (const char* t : {"python", "php"}) {
        EmitResult r = compile(global, findTarget(t), nullptr, LibConfig{{"io"}});
        check(r.ok && has(r.code, "limit__sh0"),
              "P43 D4: " + std::string(t) + " renames a local that shadows a module value (" + firstErr(r) + ")");
    }
    // The manifest trait: the old boolean refuses at load and names its replacement; an unknown value refuses.
    SpecLoadResult old = loadBackendSpec(R"({"name":"t","assignmentOrder":"targetFirst","forbidsShadowedLocals":true})");
    check(!old.ok && anySpecError(old, "'forbidsShadowedLocals' was replaced by 'localScoping'"),
          "P43 D4: the old forbidsShadowedLocals key refuses at load");
    SpecLoadResult bogus = loadBackendSpec(R"({"name":"t","assignmentOrder":"targetFirst","localScoping":"block"})");
    check(!bogus.ok && anySpecError(bogus, "'localScoping' must be"), "P43 D4: an unknown localScoping refuses");
    SpecLoadResult fn = loadBackendSpec(R"({"name":"t","assignmentOrder":"targetFirst","localScoping":"function"})");
    check(fn.ok && fn.spec.localScoping == LocalScoping::Function, "P43 D4: localScoping loads");
}

void slice6ReferenceTypeParams() {
    // #93 (D9): a class bound or the `class` marker makes `T?` a native nullable; Map<string, T>.get is allowed.
    const std::string decls =
        "import { Map } from \"std.collections\"\n"
        "abstract class Named {\n  var name: string = \"\"\n}\n"
        "interface IStyle {\n  fn font(): string\n}\n"
        "class Registry<T: Named> {\n  private let byName: Map<string, T> = Map<string, T>()\n"
        "  fn get(key: string): T? => this.byName.get(key)\n}\n"
        "class Table<T: class & IStyle> {\n  private let rows: Map<string, T> = Map<string, T>()\n"
        "  fn find(key: string): T? => this.rows.get(key)\n}\n";
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        EmitResult r = compileStd(decls, findTarget(t));
        check(r.ok, "P43 D9: " + std::string(t) + " compiles a reference T's native `T?` (" + firstErr(r) + ")");
        check(!has(r.code, "Option<T> get(") && !has(r.code, "Option<T> find("),
              "P43 D9: " + std::string(t) + " keeps a reference T's `T?` native (" + firstErr(r) + ")");
    }
    EmitResult cs = compileStd(decls, findTarget("csharp"));
    check(cs.ok && has(cs.code, "public T? get(string key)") && has(cs.code, "public T? find(string key)") &&
              has(cs.code, "where T : Named") && has(cs.code, "where T : class, IStyle"),
          "P43 D9: C# spells the class bound, and the `class` marker first in its where-clause");
    EmitResult ts = compileStd(decls, findTarget("typescript"));
    check(ts.ok && has(ts.code, "T extends IStyle") && !has(ts.code, "extends class") && has(ts.code, "T | null"),
          "P43 D9: TS erases the marker and writes `T | null`");
    // An unconstrained or interface-only T still has no faithful native null: refused, and the fix is named.
    const std::string iface =
        "import { Map } from \"std.collections\"\ninterface IStyle {\n  fn font(): string\n}\n"
        "class Table<T: IStyle> {\n  private let rows: Map<string, T> = Map<string, T>()\n"
        "  fn has(key: string): bool => this.rows.get(key) != null\n}\n";
    EmitResult ir = compileStd(iface, findTarget("csharp"));
    check(!ir.ok && has(firstErr(ir), "'Map.get' yields 'T?' while 'T' may be a value type") &&
              has(firstErr(ir), "add the 'class' marker"),
          "P43 D9: an interface-only T is still refused, with the marker suggested (" + firstErr(ir) + ")");
    // A user-written `T?` of an interface-only T stays an Option (unchanged).
    EmitResult opt = compileStd("interface IStyle {\n  fn font(): string\n}\n"
                                "fn first<T: IStyle>(xs: List<T>): T? => if xs.count > 0 { xs[0] } else { null }\n",
                                findTarget("csharp"));
    check(opt.ok && has(opt.code, "Option<T>"), "P43 D9: an interface-only T's `T?` is still an Option (" + firstErr(opt) + ")");
    // The marker's own rules.
    auto err = [](const std::string& src) { return typeErr(src); }; // the first error ("" = it compiled)
    check(has(err("abstract class Named {\n  var name: string = \"\"\n}\nclass R<T: class & Named> {\n}\n"),
              "the 'class' marker on 'T' is redundant: its bound 'Named' is already a reference type"),
          "P43 D9: `class` beside a class bound is refused (C# CS0450)");
    check(has(err("class R<T: class & INumber> {\n}\n"), "'T' cannot be both 'class' and 'INumber'"),
          "P43 D9: `class` with INumber is refused");
    check(has(err("class R<T: class & class> {\n}\n"), "duplicate 'class' in the bounds of 'T'"),
          "P43 D9: a duplicate marker is refused");
    check(has(err("class Box<T: class> {\n}\nfn f(): i32 {\n  let b = Box<i32>()\n  return 0\n}\n"),
              "'i32' is a value type, but 'T: class' takes reference types only"),
          "P43 D9: a value-type argument for a `class` T is refused");
    check(has(err("class Box<T: class> {\n}\nfn f<U>(u: U): Box<U> => Box<U>()\n"),
              "the type parameter 'U' may be a value type"),
          "P43 D9: forwarding an unmarked type parameter to a `class` T is refused (C# CS0452)");
    const std::string marked = err("class Box<T: class> {\n}\nfn f<U: class>(u: U): Box<U> => Box<U>()\n");
    check(marked.empty(), "P43 D9: forwarding a marked type parameter is accepted (" + marked + ")");
    check(has(err("abstract class Named {\n  var name: string = \"\"\n}\nclass Layer : Named {\n}\n"
                  "class Reg<T: Named> {\n}\nfn f(): i32 {\n  let r = Reg<Layer?>()\n  return 0\n}\n"),
              "a nullable argument is refused, since 'T' is a reference type parameter"),
          "P43 D9: a nullable argument for a reference T is refused");
    // Inference: a native `T?` parameter binds T to the argument's non-null type.
    EmitResult inf = compileStd("abstract class Named {\n  var name: string = \"\"\n}\nclass Layer : Named {\n}\n"
                                "fn orElse<T: Named>(a: T?, b: T): T => a ?? b\n"
                                "fn g(m: Layer?): Layer => orElse(m, Layer())\n",
                                findTarget("csharp"));
    check(inf.ok, "P43 D9: `orElse(Layer?, Layer)` infers T = Layer, so its `T` result fits a `Layer` (" + firstErr(inf) + ")");
}

void slice7MembersThroughBounds() {
    // #94 (D10): `entry.name.toUpper()` with `entry: T` was typed Unknown, so the std binding never applied and C# got a
    // verbatim `.toUpper()` (CS1061) — the member is now read through T's bound and the chain binds.
    const std::string named = "abstract class Named {\n  var name: string = \"\"\n}\n";
    const std::string repro = "import \"std.strings\"\n" + named + "fn shout<T: Named>(entry: T): string => entry.name.toUpper()\n";
    auto withStrings = [](const std::string& src, const char* t) {
        return compile(src, findTarget(t), nullptr, LibConfig{{"io", "math", "collections", "strings"}});
    };
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        EmitResult r = withStrings(repro, t);
        check(r.ok, "P43 D10: " + std::string(t) + " reads a member through T's bound (" + firstErr(r) + ")");
    }
    check(has(withStrings(repro, "csharp").code, "entry.name.ToUpperInvariant()"),
          "P43 D10 (#94): C# binds `toUpper` on a member read through the bound");
    check(has(withStrings(repro, "typescript").code, "entry.name.toUpperCase()"),
          "P43 D10 (#94): TS binds `toUpper` on a member read through the bound");
    auto err = [](const std::string& src) { return typeErr(src); };
    // A method through an interface bound; a member on an unbounded or wrongly bounded T is an error.
    const std::string style = "interface IStyle {\n  fn font(): string\n}\n";
    check(err(style + "fn f<T: IStyle>(s: T): string => s.font()\n").empty(), "P43 D10: a method through an interface bound");
    check(has(err("fn f<T>(x: T): i32 => x.count\n"), "'T' is a type parameter with no bound, so it has no member 'count'"),
          "P43 D10: a member on an unbounded T is an error");
    check(has(err(style + "fn f<T: IStyle>(x: T): i32 => x.size\n"), "no bound of 'T' (IStyle) declares a member 'size'"),
          "P43 D10: a member no bound declares is an error");
    // Two interfaces that declare the member are ambiguous even with one signature (C# CS0121); a class bound wins.
    const std::string ab = "interface IA {\n  fn tag(): string\n}\ninterface IB {\n  fn tag(): string\n}\n";
    check(has(err(ab + "fn f<T: IA & IB>(x: T): string => x.tag()\n"), "'tag' is declared by both 'IA' and 'IB'"),
          "P43 D10: two interface bounds declaring the member are ambiguous");
    check(err("interface IA {\n  fn tag(): string\n}\ninterface IB : IA {\n}\n"
              "fn f<T: IA & IB>(x: T): string => x.tag()\n").empty(),
          "P43 D10: one declaration reached through two bounds is not ambiguous");
    const std::string tagged = ab + "open class Base {\n  fn tag(): i32 => 1\n}\n";
    const std::string classWins = err(tagged + "fn f<T: Base & IB>(x: T): i32 => x.tag()\n");
    check(classWins.empty(), "P43 D10: the class bound's member wins over an interface's (" + classWins + ")");
    // `&` is commutative: the class bound leads on every target (C# CS0406), and a second class bound is refused.
    EmitResult ord = compileStd(tagged + "fn f<T: IB & Base>(x: T): i32 => x.tag()\n", findTarget("csharp"));
    check(ord.ok && has(ord.code, "where T : Base, IB"), "P43 D10: C# writes the class bound first (" + firstErr(ord) + ")");
    check(has(err("open class A {\n}\nopen class B {\n}\nfn f<T: A & B>(x: T): i32 => 0\n"), "'T' has two class bounds, 'A' and 'B'"),
          "P43 D10: two class bounds are refused");
    // Operators and indexers through the class bound; the operand stays a T, the result is the bound's type.
    const std::string money =
        "class Money {\n  let cents: i32\n  constructor(c: i32) {\n    this.cents = c\n  }\n"
        "  operator fn plus(o: Money): Money => Money(this.cents + o.cents)\n"
        "  operator fn neg(): Money => Money(0 - this.cents)\n"
        "  operator fn get(i: i32): i32 => this.cents * i\n}\n";
    const std::string ops = money +
                            "fn total<T: Money>(a: T, b: T): Money => a + b\n"
                            "fn minus<T: Money>(a: T): Money => -a\n"
                            "fn at<T: Money>(a: T): i32 => a[3]\n";
    for (const char* t : {"csharp", "typescript", "python"}) { // PHP has no user arithmetic operators
        EmitResult r = compileStd(ops, findTarget(t));
        check(r.ok, "P43 D10: " + std::string(t) + " routes operators and an indexer through the class bound (" + firstErr(r) + ")");
    }
    EmitResult phpIx = compileStd("class Ledger {\n  operator fn get(i: i32): i32 => i * 2\n}\n"
                                  "fn at<T: Ledger>(l: T): i32 => l[3]\n", findTarget("php"));
    check(phpIx.ok, "P43 D10: php routes an indexer through the class bound (" + firstErr(phpIx) + ")");
    EmitResult ts = compileStd(ops, findTarget("typescript"));
    check(has(ts.code, "Money.plus(a, b)") && has(ts.code, "Money.neg(a)") && !has(ts.code, "T.plus") && has(ts.code, "a.get(3)"),
          "P43 D10: TS calls the bound's static operator, never `T.plus` (" + firstErr(ts) + ")");
    check(has(err(money + "fn f<T: Money>(a: T, b: T) {\n  var x = a\n  x += b\n}\n"),
              "'+=' on the type parameter 'T' is refused: 'Money.plus' returns a 'Money'"),
          "P43 D10: a compound operator into a T slot is refused (the result is the bound's type)");
    check(has(err("fn at<T>(g: T): i32 => g[0]\n"), "so it has no indexer ('operator fn get')"),
          "P43 D10: indexing an unbounded T is an error (it was indexed natively)");
    // T converts to its bound (or a base of it) and to nothing else.
    check(err(named + "class Layer : Named {\n}\nfn up<T: Layer>(x: T): Named => x\n").empty(),
          "P43 D10: T converts to a base of its bound");
    check(has(err(named + style + "fn bad<T: IStyle>(x: T): Named => x\n"),
              "no bound of 'T' is 'Named' or derives from it"),
          "P43 D10: T does not convert to a type unrelated to its bounds");
    check(has(err("fn bad<T>(x: T): i32 => x\n"), "the type parameter 'T' has no bound"),
          "P43 D10: an unbounded T does not convert to a concrete type");
    // The LSP follows the bound: go-to-definition on a member read and a method call through `x: T`.
    const char* lsp =
        "abstract class Named {\n"                                   // line 1
        "  var name: string = \"\"\n"                                // line 2
        "  fn greet(): string => this.name\n"                        // line 3
        "}\n"                                                        // line 4
        "fn nameOf<T: Named>(x: T): string => x.name + x.greet()\n"; // line 5: `name` at col 40, `greet` at 49
    AnalysisResult a = analyze(lsp, nullptr, LibConfig{{"io", "math"}});
    check(a.diagnostics.empty(), "P43 D10: the LSP program analyzes clean");
    const SymbolDef* fld = a.model.definitionAt(5, 40);
    check(fld && fld->name == "name" && fld->nameSpan.start.line == 2, "P43 D10: go-to-def on `x.name` through T's bound");
    const SymbolDef* meth = a.model.definitionAt(5, 49);
    check(meth && meth->name == "greet" && meth->nameSpan.start.line == 3, "P43 D10: go-to-def on `x.greet()` through T's bound");
}

// P43 D15: no declaration key (declkey.hpp) leaves the compiler — not in an emitted file, not in a diagnostic.
bool keyFree(const EmitResult& r) {
    auto clean = [](const std::string& s) { return s.find('\x01') == std::string::npos && s.find('\xFF') == std::string::npos; };
    bool ok = clean(r.code);
    for (const auto& m : r.modules) ok = ok && clean(m.code);
    for (const auto& d : r.diagnostics) ok = ok && clean(d.message);
    return ok;
}
bool anyErr(const EmitResult& r, const std::string& needle) {
    for (const auto& d : r.diagnostics)
        if (d.severity == Severity::Error && has(d.message, needle)) return true;
    return false;
}

void slice8ModuleScopedNames() {
    // #86 (D15): names are module-scoped — two modules may each declare `Shape` and `limit`, and each module's
    // references mean its own declarations.
    MapModuleResolver res({
        {"./a", "record Shape(w: i32)\nlet limit: i32 = 5\nfn makeA(): Shape => Shape(limit)\nfn areaA(s: Shape): i32 => s.w\n"},
        {"./b", "record Shape(r: i32)\nlet limit: i32 = 7\nfn makeB(): Shape => Shape(limit)\nfn areaB(s: Shape): i32 => s.r * 3\n"},
    });
    const char* entry = "import { makeA, areaA } from \"./a\"\nimport { makeB, areaB } from \"./b\"\n"
                        "fn total(): i32 => areaA(makeA()) + areaB(makeB())\n";
    for (const char* t : {"typescript", "python"}) {
        EmitResult r = compile(entry, findTarget(t), &res, LibConfig{}, "main.pg");
        check(r.ok && keyFree(r), "P43 D15: two modules each declaring Shape and limit compile on " + std::string(t) +
                                      (r.ok ? "" : " (" + firstErr(r) + ")"));
        const std::string a = moduleCode(r, "a"), b = moduleCode(r, "b");
        check(has(a, "Shape") && has(a, "limit") && has(a, "areaA") && has(b, "Shape") && has(b, "limit") &&
                  has(b, "areaB"),
              "P43 D15: each module prints its own Shape and limit on " + std::string(t));
    }
    // C# and PHP (D18): one folder is one namespace, so two modules there may not both declare `Shape` — refused before
    // emitting, naming both modules; their values are members of two module classes, so `limit` is fine.
    for (const char* t : {"csharp", "php"}) {
        EmitResult r = compile(entry, findTarget(t), &res, LibConfig{}, "main.pg");
        check(!r.ok && anyErr(r, "'Shape' is declared twice in the global namespace") && anyErr(r, "'./a'") &&
                  anyErr(r, "'./b'") && !anyErr(r, "'limit'") && keyFree(r),
              "P43 D15/D18: " + std::string(t) + " refuses two same-folder modules' Shape, not their values (" +
                  firstErr(r) + ")");
    }

    // D15 itself: a module may see only one declaration of a name.
    EmitResult own = compile("import { Shape } from \"./a\"\nrecord Shape(x: i32)\nfn f(): i32 => 1\n",
                             findTarget("typescript"), &res, LibConfig{}, "main.pg");
    check(!own.ok && anyErr(own, "'Shape' is declared in this module, and it is imported from") && keyFree(own),
          "P43 D15: a declaration beside an imported one of its name is refused (" + firstErr(own) + ")");
    EmitResult twice = compile("import { Shape } from \"./a\"\nimport { Shape } from \"./b\"\nfn f(s: Shape): i32 => 1\n",
                               findTarget("typescript"), &res, LibConfig{}, "main.pg");
    check(!twice.ok && anyErr(twice, "'Shape' is imported from both './a' and './b'"),
          "P43 D15: one name imported from two modules is refused at the second import (" + firstErr(twice) + ")");
    EmitResult bare = compile("import \"./a\"\nimport \"./b\"\nfn f(s: Shape): i32 => 1\n", findTarget("typescript"), &res,
                              LibConfig{}, "main.pg");
    check(!bare.ok && anyErr(bare, "'Shape' is ambiguous here"),
          "P43 D15: a name two whole-module imports both bring is refused where it is used (" + firstErr(bare) + ")");

    // A local still shadows a module value of its name; the module value is read where no local is in scope.
    const char* shadow = "let limit: i32 = 10\nfn f(): i32 {\n  let limit = 3\n  return limit\n}\nfn g(): i32 => limit + f()\n";
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        EmitResult r = compile(shadow, findTarget(t));
        check(r.ok && keyFree(r), "P43 D15: a local shadowing a module value compiles on " + std::string(t) +
                                      (r.ok ? "" : " (" + firstErr(r) + ")"));
    }

    // A bare arm name is a case of the scrutinee's union — its own module's, though another module has one too.
    MapModuleResolver boxes({{"./box", "union Box {\n  Vacant\n  Held(n: i32)\n}\nfn boxed(): Box => Held(2)\n"
                                       "fn unbox(b: Box): i32 => match b { Vacant => 0, Held(n) => n }\n"}});
    const char* slots = "import { boxed, unbox } from \"./box\"\nunion Slot {\n  Vacant\n  Held(v: i32)\n}\n"
                        "fn value(s: Slot): i32 => match s { Vacant => 0, Held(v) => v }\n"
                        "fn both(): i32 => value(Held(1)) + unbox(boxed())\n";
    for (const char* t : {"typescript", "python"}) {
        EmitResult r = compile(slots, findTarget(t), &boxes, LibConfig{}, "main.pg");
        check(r.ok && keyFree(r), "P43 D15: two modules' unions with the same case names compile on " + std::string(t) +
                                      (r.ok ? "" : " (" + firstErr(r) + ")"));
    }

    // The language server shows source names: a definition's name and span carry no key.
    AnalysisResult an = analyze("import { makeA } from \"./a\"\nrecord Shape(q: i32)\nfn f(): Shape => Shape(1)\n", &res,
                                LibConfig{}, "main.pg");
    const SymbolDef* def = an.model.definitionAt(3, 18);
    check(an.diagnostics.empty() && def && def->name == "Shape" && def->nameSpan.length == 5 &&
              def->nameSpan.start.line == 2,
          "P43 D15: go-to-def on the entry's own Shape lands on its declaration, by its source name");
}

void slice9UnionCasesAcrossModules() {
    // #95 (D7): the issue's three spellings each compile — the union imported alone, the case imported by name, and
    // the case qualified by its union (also a payload-free one).
    MapModuleResolver shapes({{"./shapes", "union Shape {\n  Circle(radius: f64)\n  Square(side: f64)\n  Dot\n}\n"
                                           "fn localCircle(radius: f64): Shape => Circle(radius)\n"}});
    const char* variants[] = {
        "import { Shape } from \"./shapes\"\nfn makeCircle(radius: f64): Shape => Circle(radius)\n",
        "import { Shape, Circle } from \"./shapes\"\nfn makeCircle(radius: f64): Shape => Circle(radius)\n",
        "import { Shape } from \"./shapes\"\nfn makeSquare(side: f64): Shape => Shape.Square(side)\nfn dot(): Shape => Shape.Dot\n",
    };
    for (const char* t : {"csharp", "typescript", "python", "php"})
        for (std::size_t i = 0; i < 3; ++i) {
            EmitResult r = compile(variants[i], findTarget(t), &shapes, LibConfig{}, "main.pg");
            check(r.ok && keyFree(r), "P43 #95: variant " + std::to_string(i + 1) + " builds a case of an imported union on " +
                                          std::string(t) + (r.ok ? "" : " (" + firstErr(r) + ")"));
        }
    // Qualified arms, for a union and for an enum.
    const char* arms = "import { Shape } from \"./shapes\"\n"
                       "fn size(s: Shape): f64 => match s { Shape.Circle(r) => r * r, Shape.Square(a) => a * a, Shape.Dot => 0.0 }\n"
                       "enum Mode { In, Out }\nfn flip(m: Mode): i32 => match m { Mode.In => 1, Mode.Out => 2 }\n";
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        EmitResult r = compile(arms, findTarget(t), &shapes, LibConfig{}, "main.pg");
        check(r.ok && keyFree(r), "P43 #95: qualified union and enum arms compile on " + std::string(t) +
                                      (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
    EmitResult fmt = format("fn f(s: Shape): i32 => match s { Shape.Circle(r) => 1, Shape.Dot => 2 }\n");
    check(fmt.ok && has(fmt.code, "Shape.Circle(r) =>") && has(fmt.code, "Shape.Dot =>") && !has(fmt.code, "Shape.Dot()"),
          "P43 #95: the formatter keeps qualified arms as written");

    // Two unions this module sees share a case name: bare is an error naming the qualified forms; qualified works.
    MapModuleResolver two({{"./shapes", "union Shape {\n  Circle(radius: f64)\n  Dot\n}\n"},
                           {"./icons", "union Icon {\n  Circle(size: i32)\n}\n"}});
    const char* head = "import { Shape } from \"./shapes\"\nimport { Icon } from \"./icons\"\n";
    EmitResult amb = compile(std::string(head) + "fn c(): Shape => Circle(1.0)\n", findTarget("typescript"), &two,
                             LibConfig{}, "main.pg");
    check(!amb.ok && anyErr(amb, "'Circle' is a case of more than one union this module sees — write it qualified") &&
              anyErr(amb, "`Shape.Circle`") && anyErr(amb, "`Icon.Circle`"),
          "P43 #95: a bare case two visible unions share asks for the qualified form (" + firstErr(amb) + ")");
    const std::string both = std::string(head) + "fn c(): Shape => Shape.Circle(1.0)\nfn i(): Icon => Icon.Circle(2)\n"
                                                 "fn r(s: Shape): f64 => match s { Shape.Circle(x) => x, Shape.Dot => 0.0 }\n";
    for (const char* t : {"typescript", "python"}) {
        EmitResult r = compile(both, findTarget(t), &two, LibConfig{}, "main.pg");
        check(r.ok && keyFree(r), "P43 #95: two unions' Circle cases, qualified, compile on " + std::string(t) +
                                      (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
    // An arm names a case of the matched value's own union.
    EmitResult wrong = compile(std::string(head) + "fn r(s: Shape): f64 => match s { Icon.Circle(x) => 1.0, _ => 0.0 }\n",
                               findTarget("typescript"), &two, LibConfig{}, "main.pg");
    check(!wrong.ok && anyErr(wrong, "this arm names a case of 'Icon', but the matched value is a 'Shape'"),
          "P43 #95: a qualified arm of another union is refused (" + firstErr(wrong) + ")");
    EmitResult stray = compile("union A {\n  X\n  Y\n}\nunion B {\n  Z(n: i32)\n}\n"
                               "fn f(a: A): i32 => match a { Z(n) => n, _ => 0 }\n", findTarget("typescript"));
    check(!stray.ok && anyErr(stray, "'Z' is not a case of 'A'"),
          "P43 #95: a constructor arm of another union is refused (" + firstErr(stray) + ")");

    // An import that names only a case leaves no EMPTY import line where a case has no binding (TS, Python). (A line
    // naming the union's type, which the lowered code may spell, is a real import.)
    for (const char* t : {"typescript", "python"}) {
        EmitResult r = compile("import { Circle } from \"./shapes\"\nfn c(): bool {\n  let s = Circle(1.0)\n  return true\n}\n",
                               findTarget(t), &shapes, LibConfig{}, "main.pg");
        bool empty = false;
        std::istringstream lines(r.code);
        for (std::string line; std::getline(lines, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == ';')) line.pop_back();
            if (!has(line, "shapes")) continue;
            if (has(line, "{}") || has(line, "{ }") || (line.size() >= 6 && line.compare(line.size() - 6, 6, "import") == 0) ||
                line.rfind("import \"", 0) == 0 || line.rfind("import '", 0) == 0)
                empty = true;
        }
        check(r.ok && !empty, "P43 #95: importing only a case emits no empty import line on " + std::string(t) +
                                  (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
}

void slice10DirectoryNamespaces() {
    // D18: on C# and PHP the directory is the namespace (the root option + the folders, PascalCased) and the file is
    // the class (`shapes.pg` -> ShapesModule) holding the module's functions and values.
    auto rooted = [](const std::string& target, const std::string& ns) {
        LibConfig lib;
        lib.targetOptions = [target, ns](const std::string& t, const std::string&) {
            return t == target ? std::map<std::string, std::string>{{"namespace", ns}} : std::map<std::string, std::string>{};
        };
        return lib;
    };
    MapModuleResolver geo({{"./geo/shapes", "record Point(x: i32, y: i32)\nfn origin(): Point => Point(0, 0)\nlet UNIT: i32 = 1\n"}});
    const char* entry = "import { Point, origin, UNIT } from \"./geo/shapes\"\n"
                        "fn g(p: Point): i32 => p.x\nfn f(): i32 => g(origin()) + UNIT\n";
    EmitResult cs = compile(entry, findTarget("csharp"), &geo, rooted("csharp", "App"), "main.pg");
    const std::string csGeo = moduleCode(cs, "shapes");
    check(cs.ok && keyFree(cs) && has(cs.code, "namespace App;") && has(cs.code, "static partial class MainModule") &&
              has(cs.code, "global::App.Geo.ShapesModule.origin()") && has(cs.code, "int g(global::App.Geo.Point p)") &&
              has(cs.code, "global::App.Geo.ShapesModule.UNIT") && !has(cs.code, "using static"),
          "P43 D18: C# names another folder's module class and type fully qualified (" + firstErr(cs) + ")");
    check(has(csGeo, "namespace App.Geo;") && has(csGeo, "static partial class ShapesModule") && has(csGeo, "record Point(") &&
              has(csGeo, "ShapesModule") && !has(csGeo, "global::App.Geo."),
          "P43 D18: C# puts a module in its folder's namespace, its functions and values in <Stem>Module, unqualified at home");
    EmitResult csBare = compile(entry, findTarget("csharp"), &geo, LibConfig{}, "main.pg");
    check(csBare.ok && !has(csBare.code, "namespace ") && has(moduleCode(csBare, "shapes"), "namespace Geo;") &&
              has(csBare.code, "global::Geo.ShapesModule.origin()"),
          "P43 D18: without a root namespace the entry stays global and the folder is the whole namespace");

    EmitResult php = compile(entry, findTarget("php"), &geo, rooted("php", "App"), "main.pg");
    const std::string phpGeo = moduleCode(php, "shapes");
    check(php.ok && keyFree(php) && has(php.code, "namespace App;") && has(php.code, "final class MainModule") &&
              has(php.code, "\\App\\Geo\\ShapesModule::origin()") && has(php.code, "\\App\\Geo\\ShapesModule::$UNIT") &&
              !has(php.code, "global $"),
          "P43 D18: PHP names another folder's module class fully qualified (" + firstErr(php) + ")");
    check(has(phpGeo, "namespace App\\Geo;") && has(phpGeo, "final class ShapesModule") &&
              has(phpGeo, "public static function origin(") && has(phpGeo, "public static $UNIT;") &&
              has(phpGeo, "ShapesModule::$UNIT = 1;"),
          "P43 D18: PHP's module class holds static functions and properties, initialised after the class");

    // #91's repro: a class method reads a `let` imported from a module in the same folder. C# emitted the bare name,
    // with no `using static` in the reading file (CS0103); every target now names the module's class.
    MapModuleResolver names({{"./names", "let greeting: string = \"hello\"\n"}});
    const char* greeter = "import { greeting } from \"./names\"\n"
                          "class Greeter {\n  constructor() {\n  }\n\n  fn greet(): string => greeting\n}\n";
    EmitResult csGreet = compile(greeter, findTarget("csharp"), &names, LibConfig{}, "greeter.pg");
    check(csGreet.ok && has(csGreet.code, "class Greeter") && has(csGreet.code, "NamesModule.greeting") &&
              !has(csGreet.code, "=> greeting;") && !has(csGreet.code, "using static"),
          "P43 #91: C# reads an imported let inside a class through its module class (" + firstErr(csGreet) + ")");
    EmitResult phpGreet = compile(greeter, findTarget("php"), &names, LibConfig{}, "greeter.pg");
    check(phpGreet.ok && has(phpGreet.code, "NamesModule::$greeting") && !has(phpGreet.code, "global $"),
          "P43 #91: PHP reads it through its module class too (" + firstErr(phpGreet) + ")");

    // Folder names: `my-geo` -> MyGeo, `geo.core` -> Geo\Core; a folder that is no identifier is refused.
    MapModuleResolver named({{"./my-geo/a", "fn one(): i32 => 1\n"}, {"./geo.core/b", "fn two(): i32 => 2\n"}});
    EmitResult nm = compile("import { one } from \"./my-geo/a\"\nimport { two } from \"./geo.core/b\"\nfn f(): i32 => one() + two()\n",
                            findTarget("csharp"), &named, LibConfig{}, "main.pg");
    check(nm.ok && has(nm.code, "global::MyGeo.AModule.one()") && has(nm.code, "global::Geo.Core.BModule.two()"),
          "P43 D18: folders PascalCase at '-'/'_' and a dotted folder gives several segments (" + firstErr(nm) + ")");
    // A leading digit gets a `_`, as Visual Studio maps a folder to a namespace: `3d` -> `_3d`, `01_intro.pg` ->
    // `_01IntroModule`. A name that is still no identifier is refused.
    MapModuleResolver digit({{"./3d/01_intro", "fn one(): i32 => 1\n"}, {"./a+b/c", "fn two(): i32 => 2\n"}});
    EmitResult csDigit = compile("import { one } from \"./3d/01_intro\"\nfn f(): i32 => one()\n", findTarget("csharp"),
                                 &digit, LibConfig{}, "main.pg");
    check(csDigit.ok && has(csDigit.code, "global::_3d._01IntroModule.one()") &&
              has(moduleCode(csDigit, "01_intro"), "namespace _3d;"),
          "P43 D18: C# prefixes a digit-led folder and file name with `_` (" + firstErr(csDigit) + ")");
    EmitResult phpDigit = compile("import { one } from \"./3d/01_intro\"\nfn f(): i32 => one()\n", findTarget("php"),
                                  &digit, LibConfig{}, "main.pg");
    check(phpDigit.ok && has(phpDigit.code, "\\_3d\\_01IntroModule::one()"),
          "P43 D18: PHP prefixes them too (" + firstErr(phpDigit) + ")");
    for (const char* t : {"csharp", "php"}) {
        EmitResult r = compile("import { two } from \"./a+b/c\"\nfn f(): i32 => two()\n", findTarget(t), &digit, LibConfig{}, "main.pg");
        check(!r.ok && anyErr(r, "gives the namespace segment 'A+b', which is not an identifier"),
              "P43 D18: a folder that is no identifier is refused on " + std::string(t) + " (" + firstErr(r) + ")");
    }
    // Past ASCII, the manifest's `identifierCharacters`: C# takes Unicode letters (ECMA-334 6.4.3), PHP any byte >= 0x80.
    {
        const std::string jp = "\xE6\x97\xA5";                // 日 (Lo)
        const std::string gr = "gr\xC3\xB6\xC3\x9F" "e";      // größe
        const std::string smile = "\xF0\x9F\x98\x80";         // 😀 (So: a symbol, not a letter)
        MapModuleResolver uni({{"./" + gr + "/" + jp, "fn one(): i32 => 1\n"}, {"./" + smile, "fn two(): i32 => 2\n"}});
        const std::string useJp = "import { one } from \"./" + gr + "/" + jp + "\"\nfn f(): i32 => one()\n";
        const std::string useSmile = "import { two } from \"./" + smile + "\"\nfn f(): i32 => two()\n";
        EmitResult csJp = compile(useJp, findTarget("csharp"), &uni, LibConfig{}, "main.pg");
        check(csJp.ok && has(csJp.code, "global::Gr\xC3\xB6\xC3\x9F" "e." + jp + "Module.one()"),
              "P43 D18: C# accepts a namespace and class spelled from non-ASCII letters (" + firstErr(csJp) + ")");
        EmitResult phpJp = compile(useJp, findTarget("php"), &uni, LibConfig{}, "main.pg");
        check(phpJp.ok && has(phpJp.code, "\\Gr\xC3\xB6\xC3\x9F" "e\\" + jp + "Module::one()"),
              "P43 D18: PHP accepts them too (" + firstErr(phpJp) + ")");
        EmitResult csSmile = compile(useSmile, findTarget("csharp"), &uni, LibConfig{}, "main.pg");
        check(!csSmile.ok && anyErr(csSmile, "would get the class '" + smile + "Module'") &&
                  anyErr(csSmile, "which is not an identifier"),
              "P43 D18: C# refuses a class spelled from a symbol (" + firstErr(csSmile) + ")");
        EmitResult phpSmile = compile(useSmile, findTarget("php"), &uni, LibConfig{}, "main.pg");
        check(phpSmile.ok && has(phpSmile.code, smile + "Module::two()"),
              "P43 D18: PHP's identifier rule takes any byte from 0x80 up (" + firstErr(phpSmile) + ")");
    }

    // One folder, one namespace: two modules there may not both declare `Point` (PHP folds case); two folders may.
    const char* pair = "import { Point } from \"./geo/a\"\nimport { mk } from \"./geo/b\"\nfn f(p: Point): i32 => mk()\n";
    MapModuleResolver same({{"./geo/a", "record Point(x: i32)\n"}, {"./geo/b", "record Point(y: i32)\nfn mk(): i32 => 1\n"}});
    MapModuleResolver folded({{"./geo/a", "record Point(x: i32)\n"}, {"./geo/b", "record POINT(y: i32)\nfn mk(): i32 => 1\n"}});
    for (const char* t : {"csharp", "php"}) {
        EmitResult r = compile(pair, findTarget(t), &same, LibConfig{}, "main.pg");
        check(!r.ok && anyErr(r, "is declared twice in"),
              "P43 D18: two modules of one folder declaring `Point` are refused on " + std::string(t) + " (" + firstErr(r) + ")");
    }
    EmitResult foldCs = compile(pair, findTarget("csharp"), &folded, LibConfig{}, "main.pg");
    EmitResult foldPhp = compile(pair, findTarget("php"), &folded, LibConfig{}, "main.pg");
    check(foldCs.ok && !foldPhp.ok && anyErr(foldPhp, "is declared twice in"),
          "P43 D18: `Point` and `POINT` share a PHP namespace (class names fold case), not a C# one");
    MapModuleResolver apart({{"./geo/a", "record Point(x: i32)\n"}, {"./ui/b", "record Point(y: i32)\nfn mk(): i32 => 1\n"}});
    const char* apartSrc = "import { Point } from \"./geo/a\"\nimport { mk } from \"./ui/b\"\nfn f(p: Point): i32 => mk()\n";
    for (const char* t : {"csharp", "php"}) {
        EmitResult r = compile(apartSrc, findTarget(t), &apart, LibConfig{}, "main.pg");
        check(r.ok && keyFree(r), "P43 D18: two folders may each declare `Point` on " + std::string(t) + " (" + firstErr(r) + ")");
    }

    // C#: a type spelled like a child folder's namespace would be hidden by it.
    const char* hidden = "import { origin } from \"./geo/shapes\"\nrecord Geo(x: i32)\nfn f(): i32 => origin().x\n";
    EmitResult hideCs = compile(hidden, findTarget("csharp"), &geo, LibConfig{}, "main.pg");
    EmitResult hidePhp = compile(hidden, findTarget("php"), &geo, LibConfig{}, "main.pg");
    check(!hideCs.ok && anyErr(hideCs, "has the name of the namespace 'Geo'") && hidePhp.ok,
          "P43 D18: on C# a type named like a child namespace is refused; PHP has no such hiding (" + firstErr(hideCs) + ")");

    // The source root: a module outside it is refused; an entry below it gets the folder namespace, and the prelude
    // (root namespace) moves to a file of its own.
    LibConfig rootedLib;
    rootedLib.sourceRoot = "/proj";
    MapModuleResolver none({{"/elsewhere/x", "fn one(): i32 => 1\n"}});
    EmitResult outside = compile("import { one } from \"/elsewhere/x\"\nfn f(): i32 => one()\n", findTarget("csharp"), &none,
                                 rootedLib, "/proj/app/main.pg");
    check(!outside.ok && anyErr(outside, "lies outside the source root"),
          "P43 D18: a module outside the source root is refused (" + firstErr(outside) + ")");
    LibConfig deep;
    deep.sourceRoot = "/proj";
    EmitResult below = compile("fn find(): Option<i32> => Some(1)\n", findTarget("csharp"), nullptr, deep, "/proj/app/main.pg");
    const std::string prelude = moduleCode(below, "__polyglot_prelude");
    check(below.ok && has(below.code, "namespace App;") && has(below.code, "static partial class MainModule") &&
              !has(below.code, "record Option") && has(prelude, "Option<T>") && !has(prelude, "namespace "),
          "P43 D18: an entry below the root sits in its folder's namespace; the prelude keeps the root's (" +
              firstErr(below) + ")");
}

void slice11SharedDir() {
    // D11 (#90): one copy of each std file per target per build, in a folder the CONFIG names (S5's rule).
    namespace fs = std::filesystem;
    const fs::path proj = (fs::temp_directory_path() / "p43-s11" / "proj").lexically_normal();
    const fs::path fallback = proj / "fallback";
    auto cfg = [&](std::vector<cli::IncludeRule> rules, std::string shared = {}) {
        cli::PgConfig pc;
        pc.found = true;
        pc.dir = proj;
        pc.include = std::move(rules);
        pc.sharedOutput = std::move(shared);
        return pc;
    };
    auto rule = [](std::string pattern, std::vector<std::string> targets, std::string output) {
        cli::IncludeRule r;
        r.pattern = std::move(pattern);
        r.targets = std::move(targets);
        r.output = std::move(output);
        return r;
    };
    auto shared = [&](const cli::PgConfig& pc, const std::string& t, bool flagRouted = false) {
        return cli::sharedDirFor(pc, flagRouted, t, fallback).lexically_normal();
    };
    check(shared(cfg({rule("*.pg", {"typescript"}, "../web/gen/%(Filename)")}), "typescript") ==
              (proj / "../web/gen").lexically_normal(),
          "P43 D11: the shared dir is the template's literal folder before its first placeholder");
    check(shared(cfg({rule("**/*.pg", {}, "gen/%(TargetLanguage)/%(RecursiveDir)%(Filename)")}), "php") ==
              (proj / "gen/php").lexically_normal(),
          "P43 D11: %(TargetLanguage) belongs to the leading part; %(RecursiveDir) ends it");
    check(shared(cfg({rule("a/*.pg", {"typescript"}, "gen/a/%(Filename)"), rule("b/*.pg", {"typescript"}, "gen/b/%(Filename)")}),
                 "typescript") == (proj / "gen").lexically_normal(),
          "P43 D11: several rules share their common folder");
    check(shared(cfg({rule("*.pg", {"typescript"}, "%(Filename)")}), "typescript") == proj.lexically_normal(),
          "P43 D11: an empty leading part is the config folder");
    check(shared(cfg({rule("*.pg", {"csharp"}, "cs/%(Filename)")}), "typescript") == fallback.lexically_normal(),
          "P43 D11: another target's rule does not count; no rule for the target = the fallback folder");
    check(shared(cfg({rule("*.pg", {"typescript"}, "gen/%(Filename)")}, "shared/%(TargetLanguage)"), "typescript") ==
              (proj / "shared/typescript").lexically_normal(),
          "P43 D11: `sharedOutput` overrides the derived folder");
    check(shared(cfg({rule("*.pg", {"typescript"}, "gen/%(Filename)")}), "typescript", true) == fallback.lexically_normal(),
          "P43 D11: an explicit --target+--out routes everything, std files included, to --out");
}

void slice13ParseCacheBounds() {
    // #86 (D14(a)): the language server bounds the process-wide parse cache — a deleted or closed file's entry is
    // evicted, and the cache is pruned to the modules the open documents still reach.
    clearParseCache();
    DiagnosticBag d;
    CompilationUnit u1, u2;
    parseCached("k1", "fn a(): i32 => 1\n", 1, d, u1);
    parseCached("k2", "fn b(): i32 => 2\n", 2, d, u2);
    check(parseCacheStats().entries == 2, "P43 slice 13: two parses are cached");
    check(evictParseCache("k1") && !evictParseCache("k1") && parseCacheStats().entries == 1,
          "P43 slice 13: evictParseCache drops one entry, once");
    parseCached("k1", "fn a(): i32 => 1\n", 1, d, u1);
    check(pruneParseCache({"k2"}) == 1 && parseCacheStats().entries == 1, "P43 slice 13: pruneParseCache keeps the live keys");
    check(pruneParseCache({}) == 1 && parseCacheStats().entries == 0, "P43 slice 13: an empty live set empties the cache");
    clearParseCache();
}

const char* const kAllTargets[] = {"csharp", "typescript", "python", "php"};

void slice14ModuleLocalOutput() {
    // Rule R1 (PLAN slice 14): a module's text depends only on the module and what it imports — never on which root
    // reaches it, or on what the root calls. Each pair below reaches `lib` from two roots that use it differently.
    struct Case {
        const char* what;
        const char* lib;
        const char* rootA;
        const char* rootB;
    };
    const Case cases[] = {
        // S1: two of lib's overloads one call could both apply to — C# link names decided by lib alone
        {"overlapping overloads",
         "fn show(x: string): i32 => 1\nfn show<T>(x: T): i32 => 2\nfn plain(): i32 => 3\n",
         "import { plain } from \"./lib\"\nfn main() {\n  print(plain())\n}\n",
         "import { show } from \"./lib\"\nfn main() {\n  print(show(\"b\"))\n}\n"},
        // L1/S9: an extension the root declares too (its own `i32.twice`) — lib's free name stays lib's
        {"an extension declared twice",
         "extension fn i32.twice(): i32 => this * 2\nfn four(): i32 => 2.twice()\n",
         "import { four } from \"./lib\"\nfn main() {\n  print(four())\n}\n",
         "import { four } from \"./lib\"\nextension fn i32.twice(): i32 => this + this\nfn main() {\n"
         "  print(four() + 3.twice())\n}\n"},
    };
    for (const Case& c : cases) {
        MapModuleResolver res({{"./lib", c.lib}});
        for (const char* t : kAllTargets) {
            EmitResult a = compile(c.rootA, findTarget(t), &res, LibConfig{{"io"}}, "a.pg");
            EmitResult b = compile(c.rootB, findTarget(t), &res, LibConfig{{"io"}}, "b.pg");
            if (!a.ok || !b.ok) {
                check(false, std::string("P43 slice 14 (R1, ") + c.what + "): both roots compile on " + t + " (" +
                                 (a.ok ? firstErr(b) : firstErr(a)) + ")");
                continue;
            }
            const std::string diff = firstDifference(moduleCode(a, "lib"), moduleCode(b, "lib"));
            check(diff.empty(), std::string("P43 slice 14 (R1, ") + c.what + "): lib's text is the same from both roots on " +
                                    t + (diff.empty() ? "" : "; first difference: " + diff));
        }
    }

    // R2: an importer that names two modules' `twice` imports one of them under an alias (TS and Python bind import
    // names in one file scope; Python used to rebind the first silently).
    MapModuleResolver two({{"./m1", "fn twice(x: i32): i32 => x * 2\n"},
                           {"./m2", "fn twice(x: string): string => x + x\n"}});
    const char* both = "import { twice } from \"./m1\"\nimport { twice } from \"./m2\"\n"
                       "fn main() {\n  print(twice(2))\n  print(twice(\"a\"))\n}\n";
    for (const char* t : kAllTargets) {
        EmitResult r = compile(both, findTarget(t), &two, LibConfig{{"io"}}, "main.pg");
        check(r.ok, std::string("P43 slice 14 (R2): two modules' `twice` imported side by side compile on ") + t +
                        (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
    {
        EmitResult ts = compile(both, findTarget("typescript"), &two, LibConfig{{"io"}}, "main.pg");
        const bool tsAlias = ts.ok && ts.code.find(" as twice$") != std::string::npos;
        check(tsAlias, "P43 slice 14 (R2): TypeScript imports the second `twice` under an alias" +
                           (tsAlias ? std::string() : "\n" + ts.code));
        EmitResult py = compile(both, findTarget("python"), &two, LibConfig{{"io"}}, "main.pg");
        const bool pyAlias = py.ok && py.code.find(" as twice__") != std::string::npos;
        check(pyAlias, "P43 slice 14 (R2): Python imports the second `twice` under an alias" +
                           (pyAlias ? std::string() : "\n" + py.code));
    }

    // 14b (R3): the core types are in scope in every module, so an imported module redeclaring one is refused too —
    // not only the file the build started at.
    MapModuleResolver core({{"./errs", "class Error {\n  var v: i32 = 1\n}\nfn one(): i32 => 1\n"}});
    EmitResult r = compile("import { one } from \"./errs\"\nfn main() {\n  print(one())\n}\n", findTarget("typescript"),
                           &core, LibConfig{{"io"}}, "main.pg");
    check(!r.ok && firstErr(r).find("redeclares the std core type 'Error'") != std::string::npos,
          "P43 slice 14b: a module redeclaring a core type is refused like the entry (" + firstErr(r) + ")");
}

// The files one root's result holds, by basename (a `produced` one as "<produced>"), plus its own file as "".
std::map<std::string, std::string> filesOf(const EmitResult& r) {
    std::map<std::string, std::string> out{{"", r.code}};
    for (const auto& m : r.modules)
        if (!m.sharedPrelude) out[m.basename] = m.produced ? std::string("<produced>") : m.code;
    return out;
}

void slice14CompileMany() {
    // D14(c): compileMany = one link, check and lowering for several roots, every module file emitted once — and
    // each root's result exactly what compiling it alone gives (a module an earlier root produced comes back
    // `produced`).
    MapModuleResolver res({{"./geo", "record Point(x: i32, y: i32)\nfn spanOf(p: Point): i32 => p.x + p.y\n"},
                           {"./util", "import { Point, spanOf } from \"./geo\"\nfn twiceSpan(p: Point): i32 => spanOf(p) * 2\n"}});
    const std::vector<RootSource> roots = {
        {"a.pg", "import { Point, spanOf } from \"./geo\"\nfn main() {\n  print(spanOf(Point(1, 2)))\n}\n"},
        {"b.pg", "import { Point } from \"./geo\"\nimport { twiceSpan } from \"./util\"\nfn main() {\n"
                 "  print(twiceSpan(Point(3, 4)))\n}\n"},
        {"c.pg", "fn main() {\n  print(7)\n}\n"}, // imports no module: compiled alone
    };
    for (const char* t : kAllTargets) {
        LibConfig lib{{"io"}};
        lib.sharedPrelude = true; // what the CLI's multi-input build sets
        const std::vector<EmitResult> many = compileMany(roots, findTarget(t), &res, lib);
        if (many.size() != roots.size()) {
            check(false, std::string("P43 slice 14 (D14c): compileMany shares one compile on ") + t);
            continue;
        }
        check(!many[0].compileAlone && !many[1].compileAlone && many[2].compileAlone,
              std::string("P43 slice 14 (D14c): a root importing no module is compiled alone on ") + t);
        std::set<std::string> producedOnce;
        for (std::size_t i = 0; i < 2; ++i) {
            const EmitResult alone = compile(roots[i].source, findTarget(t), &res, lib, roots[i].path);
            check(alone.ok && many[i].ok, std::string("P43 slice 14 (D14c): root ") + roots[i].path + " compiles on " + t +
                                              (alone.ok ? "" : " (" + firstErr(alone) + ")"));
            if (!alone.ok || !many[i].ok) continue;
            const auto got = filesOf(many[i]);
            const auto want = filesOf(alone);
            for (const auto& [base, code] : want) {
                auto g = got.find(base);
                if (g == got.end()) {
                    check(false, std::string("P43 slice 14 (D14c): ") + roots[i].path + " lists '" + base + "' on " + t);
                    continue;
                }
                if (g->second == "<produced>") { // an earlier root emitted it: the same text, written once
                    check(producedOnce.count(base) != 0, std::string("P43 slice 14 (D14c): '") + base +
                                                             "' was emitted by an earlier root on " + t);
                    continue;
                }
                producedOnce.insert(base);
                const std::string diff = firstDifference(g->second, code);
                check(diff.empty(), std::string("P43 slice 14 (D14c): ") + roots[i].path + "'s file '" + base +
                                        "' is byte-identical to its own compile on " + t +
                                        (diff.empty() ? "" : "; first difference: " + diff));
            }
            check(got.size() == want.size(), std::string("P43 slice 14 (D14c): ") + roots[i].path +
                                                 " lists the files of its own compile on " + t);
            std::vector<std::string> wantReach = alone.preludeReach.names, gotReach = many[i].preludeReach.names;
            std::sort(wantReach.begin(), wantReach.end());
            std::sort(gotReach.begin(), gotReach.end());
            check(wantReach == gotReach && alone.preludeReach.stdModules == many[i].preludeReach.stdModules,
                  std::string("P43 slice 14 (D14c): ") + roots[i].path + " reports its own prelude reach on " + t);
        }
    }
    // L3 (the build-level exception to R1): an attribute record is materialized when ANY root queries it. Root b
    // only constructs a Line, root a queries Line's Code attributes; b comes first, so b's result emits the shared
    // module — which must hold `Code` for a's query (compiled alone, b would have emitted it without).
    {
        MapModuleResolver attrs({{"./m", "attribute Code(n: i32)\nunion DxfValue {\n  Int(n: i32),\n  Real(f: f64)\n}\n"
                                         "class Line {\n  [Code(70)] var flags: i32 = 4\n}\n"}});
        const std::vector<RootSource> pair = {
            {"b.pg", "import { Line } from \"./m\"\nfn main() {\n  print(Line().flags)\n}\n"},
            {"a.pg", "import { Line, Code, DxfValue } from \"./m\"\nfn main() {\n"
                     "  print(Meta.members<Line, Code, DxfValue>().count)\n}\n"},
        };
        LibConfig l{{"io"}};
        l.sharedPrelude = true;
        const std::vector<EmitResult> got = compileMany(pair, findTarget("typescript"), &attrs, l);
        const std::string m = got.size() == 2 && got[0].ok ? moduleCode(got[0], "m") : std::string();
        const bool holds = m.find("class Code") != std::string::npos;
        check(holds, "P43 slice 14 (L3): the shared module emitted for a non-querying root holds the record another "
                     "root's query constructs" +
                         (holds ? std::string() : got.size() == 2 ? "\n" + m : std::string(" (no shared compile)")));
    }

    // An error anywhere: no sharing (empty), so the host compiles each root alone and reports exactly.
    const std::vector<RootSource> broken = {
        {"a.pg", "import { spanOf } from \"./geo\"\nfn main() {\n  print(spanOf(1))\n}\n"},
        {"b.pg", "import { twiceSpan } from \"./util\"\nfn main() {\n  print(1)\n}\n"},
    };
    LibConfig lib{{"io"}};
    lib.sharedPrelude = true;
    check(compileMany(broken, findTarget("typescript"), &res, lib).empty(),
          "P43 slice 14 (D14c): an error in one root leaves the roots to compile alone");
}

} // namespace

void run_p43() {
    // ---- Spikes (PLAN slice 0): printed, never asserted -------------------------------------------------------
    spikeS3LinkNamesAcrossRoots();

    // ---- Slice 1: merged import statements (#98) ------------------------------------------------------------------
    slice1MergedImports();
    // ---- Slice 2: casts over casts, reserved words, keywords as member names (#92, D6) ---------------------------
    slice2CastsAndNames();
    // ---- Slice 3: runtime globals checked against bindings only (#99, D5) ----------------------------------------
    slice3BindingsOnly();
    // ---- Slice 4: contextual literal typing, C# narrow conditionals (#89, #97, D1, D2) ---------------------------
    slice4LiteralTyping();
    // ---- Slice 5: the scope legalizer, every binder, per target scoping (#96, D4) ---------------------------------
    slice5ScopeLegalizer();
    // ---- Slice 6: reference type parameters — the `class` marker and a native `T?` (#93, D9) ----------------------
    slice6ReferenceTypeParams();
    // ---- Slice 7: members, operators and indexers through a bounded T (#94, D10) ---------------------------------
    slice7MembersThroughBounds();
    // ---- Slice 8: module-scoped names by identity — declaration keys (#86, D15) ----------------------------------
    slice8ModuleScopedNames();
    // ---- Slice 9: union cases across modules, bare or qualified (#95, D7) ----------------------------------------
    slice9UnionCasesAcrossModules();
    // ---- Slice 10: C#/PHP directory = namespace, file = class (#86, D18) -------------------------------------------
    slice10DirectoryNamespaces();
    // ---- Slice 11: the shared directory from the config (#90, D11) ------------------------------------------------
    slice11SharedDir();
    // ---- Slice 13: the LSP loop's parse-cache bounds (#86, D14(a)); the loop itself: tests/lsp/run-lsp.ps1 -------
    slice13ParseCacheBounds();
    // ---- Slice 14: module-local output (R1, R2) and one compile for several roots (#86, D14(c), D16) --------------
    slice14ModuleLocalOutput();
    slice14CompileMany();
}
