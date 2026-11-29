// P42 (issue #83) slice 1, D22: an enum is i32 underneath. Casts in both directions and both spellings, the
// same-enum bitwise operators (an integer operator on every target, never a user-operator call), the sema
// desugars `isDefined`/`hasFlag`, the cast-position parse rule, and negative literal patterns. Test T10.6
// (docs/prd/issue-83-dwg-library/PLAN.md §T) plus the parser and diagnostic edges the conformance programs
// cannot reach.

#include "test_support.hpp"

#include <cctype>

void run_p42_enums() {
    const std::string flags =
        "enum Flags { A = 1, B = 2, C = 4 }\n"
        "fn both(a: Flags, b: Flags): Flags => a | b\n"
        "fn flip(a: Flags): Flags => ~a\n"
        "fn toInt(e: Flags): i32 => (i32)e\n"
        "fn fromInt(n: i32): Flags => (Flags)n\n"
        "fn fromCall(k: i32): Flags => Flags(k)\n"
        "fn wide(e: Flags): i64 => (i64)e\n"
        "fn fromWide(w: i64): Flags => (Flags)w\n"
        "fn known(n: i32): bool => Flags.isDefined(n)\n"
        "fn hasB(e: Flags): bool => e.hasFlag(Flags.B)\n";

    // ---- T10.6: TS spells an enum's `|`/`~` natively; C# spells both casts; a width change goes through i32 ----
    {
        EmitResult ts = compileStd(flags, findTarget("typescript"));
        check(ts.ok && has(ts.code, "a | b") && has(ts.code, "~a"),
              "P42 D22: TS spells an enum's `|` and `~` as its native integer operators");
        // Every `Flags.` left is a case read (`Flags.B` in hasB); a routed operator would be a lowercase member.
        bool onlyCases = ts.ok;
        for (std::size_t at = ts.code.find("Flags."); at != std::string::npos; at = ts.code.find("Flags.", at + 1))
            if (at + 6 >= ts.code.size() || !std::isupper(static_cast<unsigned char>(ts.code[at + 6]))) onlyCases = false;
        check(onlyCases, "P42 D22: TS no longer routes an enum operator through the user-operator table (`Flags.bor(...)`)");
        EmitResult cs = compileStd(flags, findTarget("csharp"));
        check(cs.ok && has(cs.code, "(int)(e)") && has(cs.code, "(Flags)(n)") && has(cs.code, "(Flags)(k)"),
              "P42 D22: C# spells `(i32)e`, `(Flags)n` and the call spelling `Flags(k)` as casts");
        check(cs.ok && has(cs.code, "(long)((int)(e))") && has(cs.code, "(Flags)((int)(w))"),
              "P42 D22: an enum cast that changes width goes through i32 (every target truncates where C# does)");
        check(cs.ok && has(cs.code, "n switch { 1 => true, 2 => true, 4 => true, _ => false }"),
              "P42 D22: `Flags.isDefined(n)` desugars to a match over the declared values");
        check(cs.ok && has(cs.code, "(e & Flags.B) == Flags.B"), "P42 D22: `e.hasFlag(f)` desugars to `(e & f) == f`");
        for (const char* t : {"python", "php"}) {
            EmitResult r = compileStd(flags, findTarget(t));
            check(r.ok, std::string("P42 D22: the enum operator/cast program compiles on ") + t);
        }
    }

    // ---- explicit values: i32 only; negatives allowed; an alias does not repeat in isDefined ----
    {
        check(has(typeErr("enum Big { X = 3000000000 }\n"),
                  "the value 3000000000 of 'Big.X' does not fit i32 — an enum is i32 underneath"),
              "P42 D22: an explicit enum value outside i32 is refused");
        check(has(typeErr("enum Edge { A = 2147483647, B }\n"), "the value 2147483648 of 'Edge.B' does not fit i32"),
              "P42 D22: an auto-incremented value past i32 is refused too");
        const std::string neg = "enum T { Cold = -10, Mild, Warm = -9 }\nfn k(n: i32): bool => T.isDefined(n)\n"
                                "fn m(t: T): i32 => match t {\n  Cold => 1,\n  Mild => 2,\n}\n";
        EmitResult cs = compileStd(neg, findTarget("csharp"));
        check(cs.ok && has(cs.code, "n switch { -10 => true, -9 => true, _ => false }"),
              "P42 D22: negative enum values parse, continue by one, and an alias appears once in isDefined");
        check(cs.ok, "P42 D22: an arm for one name of a value covers its alias (`Warm` needs no arm of its own)");
        check(has(typeErr("enum T { Cold = -10, Mild, Warm = -9 }\nfn m(t: T): i32 => match t {\n  Cold => 1,\n"
                          "  Mild => 2,\n  Warm => 3,\n}\n"),
                  "the arm 'Warm' can never match: 'Warm' has the value -9 of 'Mild', matched by an earlier arm"),
              "P42 D22: an arm for an alias of an already-matched value is refused (C# CS8510)");
        check(has(typeErr("enum C { R, G }\nfn m(c: C): i32 => match c {\n  R => 1,\n  G => 2,\n  R => 3,\n}\n"),
                  "the arm 'R' can never match: an earlier arm matches 'R'"),
              "P42 D22: a repeated enum arm is refused");
    }

    // ---- the cast-position parse rule (C#'s, minus `(` and `!`) ----
    {
        check(typeErr("fn twice(x: i32): i32 => x * 2\nfn f(): i32 => (twice)(4)\n").empty(),
              "P42 D22: `(f)(x)` stays a call (P40 r5)");
        check(typeErr("fn g(x: i32?): i32 => (x)!\n").empty(), "P42 D22: `(x)!` stays a null assertion");
        check(typeErr("fn foo() {}\nfn h(n: i32): i32 {\n  let a = (n)\n  foo()\n  return a\n}\n").empty(),
              "P42 D22: an operand on the NEXT line never makes `(n)` a cast");
        check(has(typeErr("fn k(n: i32, m: i32): i32 => (n)m\n"), "'n' is a value, not a type"),
              "P42 D22: a value name in cast position is an error, never a silent juxtaposition");
        check(has(typeErr("class Box {\n  var v: i32\n  constructor() {\n    this.v = 1\n  }\n}\n"
                          "fn c(x: i32): Box => (Box)x\n"),
                  "cannot cast to class 'Box'; use 'as'"),
              "P42 D22: a cast to a class points at `as`");
        check(has(typeErr("enum A { X }\nenum B { Y }\nfn e(a: A): B => (B)a\n"), "'(B)((i32)x)'"),
              "P42 D22: enum-to-enum suggests a spelling that parses as a cast");
        check(has(typeErr("enum A { X }\nfn v(): i32 {\n  let c = A\n  return 0\n}\n"), "'A' is an enum type, not a value"),
              "P42 D22: an enum type name used as a value is an error");
    }

    // ---- negative literal patterns ----
    {
        const std::string ints = "fn s(n: i32): i32 => match n {\n  -1 => 10,\n  0 => 20,\n  _ => 30,\n}\n";
        EmitResult cs = compileStd(ints, findTarget("csharp"));
        check(cs.ok && has(cs.code, "-1 => 10"), "P42 D22: `-1 =>` is a literal pattern");
        for (const char* t : {"typescript", "python", "php"}) {
            EmitResult r = compileStd(ints, findTarget(t));
            check(r.ok, std::string("P42 D22: a negative literal pattern compiles on ") + t);
        }
    }

    // ---- the enum surface: hasFlag/isDefined only; operators need the same enum ----
    {
        const std::string head = "enum F { A = 1, B = 2 }\nfn pick(): F => F.A\n";
        check(has(typeErr(head + "fn h(e: F): bool => e.hasFlag(pick())\n"), "hoist this expression into a local first"),
              "P42 D22: hasFlag reads its flag twice, so a call argument is refused");
        check(has(typeErr(head + "fn h(): F => F.C\n"), "enum 'F' has no case 'C'"),
              "P42 D22: an undeclared enum case is an error (it used to emit a read of a missing member)");
        check(has(typeErr(head + "fn h(e: F): i32 => e.count()\n"), "enum 'F' has no method 'count'"),
              "P42 D22: an enum value offers hasFlag only");
        check(has(typeErr(head + "fn h(): F => F.parse(1)\n"), "enum 'F' has no static method 'parse'"),
              "P42 D22: an enum type offers isDefined only");
        check(has(typeErr(head + "fn h(e: F): F => e + F.B\n"), "'+' is not defined on enum 'F'; convert it with '(i32)'"),
              "P42 D22: arithmetic on an enum needs an explicit (i32)");
        check(has(typeErr(head + "fn h(e: F): F => -e\n"), "unary '-' is not defined on enum 'F'"),
              "P42 D22: unary minus on an enum needs an explicit (i32)");
        check(typeErr(head + "fn h(e: F): bool => e < F.B && e != F.A\n").empty(),
              "P42 D22: two values of one enum compare");
    }

    // ---- the .pg printer keeps a named-type cast a cast ----
    // `(F)(~x)` would re-parse as the call `F(~x)`; the cast operand is a unary_expr, so it prints bare.
    {
        const std::string src = "enum F { A = 1, B = 2 }\nfn h(x: F): F => (F)~x\nfn k(n: i32): i32 => (i32)-n\n";
        DiagnosticBag d;
        auto unit = parse(lex(src, d, 1), d);
        const std::string once = printSource(unit);
        DiagnosticBag d2;
        auto again = parse(lex(once, d2, 1), d2);
        check(!d.hasErrors() && !d2.hasErrors(), "P42 D22: the printed cast re-parses");
        check(has(once, "(F)~x") && has(once, "(i32)-n"), "P42 D22: a unary cast operand prints without parentheses");
        check(printSource(again) == once, "P42 D22: printing a cast is a fixed point");
    }
}
