// P43 (issues #85, #86, #89–#99) — the issue batch. PRD: docs/prd/issue-85-99-batch/.
// The spike section prints what it observes (CI's unit leg log is where the spikes are read); the slice sections
// below it are ordinary pins.

#include "test_support.hpp"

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
}
