// P46 (issues #122-#126): the generated TypeScript type-checks. PRD: docs/prd/issue-122-124-batch/.
// The types themselves are checked by tsc (tests/library) and the run-time values by conformance programs
// (math_generic, match_builds_union). The checks here pin the emitted text, so a red run names the cause.

#include "test_support.hpp"

namespace {

void a1StdIo() {
    // #123 (D4): the file functions carry their own types; `print` lives in the same file.
    EmitResult r = compileStd("fn main() { print(1) }\n", findTarget("typescript"));
    const std::string io = moduleCode(r, "__polyglot_std_io");
    check(r.ok && !io.empty(), "P46 #123: a printing program has a std.io file on TS");
    check(!has(io, "globalThis.process"), "P46 #123: std.io does not read globalThis.process untyped");
    check(has(io, "function __pgFs()"), "P46 #123: std.io reaches Node's fs through one typed helper");
}

void a2TypedMath() {
    // #122 (D1): no `any` at a call, and a type parameter is accepted.
    const char* src =
        "import { Math } from \"std.math\"\n"
        "fn product(a: i64, b: i64): i64 => Math.sign(a) * Math.sign(b)\n"
        "fn within<T: INumber>(a: T, lo: T, hi: T): T => Math.clamp(a, lo, hi)\n"
        "fn size<T: INumber>(a: T): T => Math.abs(a)\n";
    EmitResult r = compileStd(src, findTarget("typescript"));
    check(r.ok && has(r.code, "__pgSign(a) * __pgSign(b)"), "P46 #122: TS calls a typed helper for Math.sign");
    check(r.ok && !has(r.code, "(a: any): any =>"), "P46 #122: no Math call is typed any");
    check(r.ok && has(r.code, "__pgClamp(a, lo, hi)") && has(r.code, "__pgAbs(a)"),
          "P46 #122: clamp and abs are helpers too, so they accept a type parameter");
}

void a3GenericCSharp() {
    // D2, D3: System.Math has no generic form, and Round(long) is ambiguous between double and decimal (CS0121).
    const char* src =
        "import { Math } from \"std.math\"\n"
        "fn whole(x: i64): i64 => Math.round(x)\n"
        "fn single(x: f32): f32 => Math.round(x)\n"
        "fn nearest<T: INumber>(x: T): T => Math.round(x)\n"
        "fn low<T: INumber>(a: T, b: T): T => Math.min(a, b)\n";
    EmitResult r = compileStd(src, findTarget("csharp"));
    check(r.ok && has(r.code, "__PgRt.Round<long>(x)") && has(r.code, "__PgRt.Round<float>(x)"),
          "P46 #125: C# calls a generic helper with the argument's own type");
    check(r.ok && has(r.code, "__PgRt.Round<T>(x)") && has(r.code, "__PgRt.Min<T>(a, b)"),
          "P46 #125: C# passes a type parameter through");
    check(r.ok && !has(allCode(r), "INumber<"), "P46 #125: no .NET 7 INumber<T> is needed");
}

void b1MatchBuildsUnion() {
    // D5, D6: a lambda whose body is a match that builds a generic union, with no declared result type.
    const char* src =
        "import { List } from \"std.collections\"\n"
        "import \"std.strings\"\n"
        "union Maybe<T> { Just(value: T), Nothing }\n"
        "fn both<T, U>(x: T, f: (T) => Maybe<U>): List<Maybe<U>> => [f(x), f(x)]\n"
        "fn pick(x: i32): i32 {\n"
        "  var n = 0\n"
        "  for m in both(x, (y) => match y { 2 => Just(\"two\"), _ => Nothing }) {\n"
        "    n += match m { Just(v) => v.len(), Nothing => 0 }\n"
        "  }\n"
        "  return n\n"
        "}\n";
    EmitResult cs = compileStd(src, findTarget("csharp"));
    check(cs.ok && has(cs.code, "new Nothing<string>()") && !has(cs.code, "new Nothing<T>()"),
          "P46 #126: C# gives a payload-free case the match's type argument");
    EmitResult ts = compileStd(src, findTarget("typescript"));
    check(ts.ok && has(ts.code, "((): Maybe<string> =>"), "P46 #126: TS states the result type of a match that builds a union");
    EmitResult plain = compileStd("fn f(x: i32): i32 => match x { 1 => 2, _ => 3 }\n", findTarget("typescript"));
    check(plain.ok && has(plain.code, "(() => { const _m"), "P46 #126: a match with a plain result prints as before");
}

} // namespace

void run_p46() {
    std::cout << "\n[P46 #123 std.io without Node types]\n";
    a1StdIo();
    std::cout << "\n[P46 #122 typed std.math helpers]\n";
    a2TypedMath();
    std::cout << "\n[P46 #125 generic std.math on C#]\n";
    a3GenericCSharp();
    std::cout << "\n[P46 #126 a match that builds a union]\n";
    b1MatchBuildsUnion();
}
