// P44 (issues #101–#104, #106–#108) — the Mercator batch. PRD: docs/prd/issue-101-108-batch/.
// The values these fixes must produce at run time are pinned by conformance programs (int_cast_operands,
// match_statement_wildcard, interp_cross_namespace, meta_unqueried_attr); the checks here pin the emitted text and the
// checker's diagnostics.

#include "test_support.hpp"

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

} // namespace

void run_p44() {
    // ---- PR A, slice A1: a narrowing cast keeps its operand whole on TS (#108, D1) --------------------------------
    a1CastOperands();
    // ---- PR A, slice A2: wildcard arms of a C# switch statement; no arm after a catch-all (#106, D2, D3) ----------
    a2MatchArms();
}
