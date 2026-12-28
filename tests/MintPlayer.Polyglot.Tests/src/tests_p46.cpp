// P46 (issues #122-#126): the generated TypeScript type-checks. PRD: docs/prd/issue-122-124-batch/.
// The types themselves are checked by tsc (tests/library) and the run-time values by conformance programs
// (math_generic, match_builds_union). The checks here pin the emitted text, so a red run names the cause.

#include <algorithm>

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
    check(ts.ok && has(ts.code, "{ tag: \"Nothing\" } as { tag: \"Nothing\" }"),
          "P46 #126: TS keeps the arms' object types apart, so U is not inferred as string | undefined");
    EmitResult plain = compileStd("fn f(): Option<i32> => None\n", findTarget("typescript"));
    check(plain.ok && has(plain.code, "{ tag: \"None\" as const }"), "P46 #126: a case outside an arm prints as before");
    // The same for an `if`, whichever branch comes first, and for a union of two parameters fixed by different arms.
    EmitResult cond = compileStd(
        "import { List } from \"std.collections\"\n"
        "import \"std.sequences\"\n"
        "union Maybe<T> { Just(value: T), Nothing }\n"
        "union Either<L, R> { Left(l: L), Right(r: R) }\n"
        "fn a(xs: List<i32>): i32 => xs.map((x) => if x > 1 { Nothing } else { Just(\"a\") }).count\n"
        "fn b(xs: List<i32>): i32 => xs.map((x) => if x > 1 { Left(x) } else { Right(\"a\") }).count\n",
        findTarget("csharp"));
    check(cond.ok && has(cond.code, "(Maybe<string>)(") && has(cond.code, "(Either<int, string>)("),
          "P46 #126: C# states the union, because two case types have no common type to infer from");
    check(cond.ok && has(cond.code, "new Nothing<string>()"), "P46 #126: an if whose first branch is payload-free");
    check(cond.ok && has(cond.code, "new Left<int, string>(") && has(cond.code, "new Right<int, string>("),
          "P46 #126: each arm fixes the type argument it knows");
}

void c1StringMembers() {
    // #127: a property on a string was emitted verbatim.
    check(has(typeErr("fn f(s: string): i32 => s.bogus\n"), "type 'string' has no member 'bogus'"),
          "P46 #127: an unknown property on a string is refused");
    check(has(typeErr("fn f(s: string): i32 => s.length\n"), "call 'len()', from \"std.strings\""),
          "P46 #127: s.length names len()");
    check(has(typeErr("fn f(b: bool): i32 => b.size\n"), "type 'bool' has no member 'size'"),
          "P46 #127: so is one on a bool");
}

void d1ListStd() {
    const std::vector<std::string> mods = Compiler::stdModules();
    auto listed = [&](const char* m) { return std::find(mods.begin(), mods.end(), m) != mods.end(); };
    check(listed("std.io") && listed("std.math") && listed("std.encoding.cp1252") && !listed("std.core"),
          "P46 #122: the std module list has the hand-written and the generated modules, not the prelude");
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
    std::cout << "\n[P46 #127 properties on a string]\n";
    c1StringMembers();
    std::cout << "\n[P46 std module list]\n";
    d1ListStd();
}
