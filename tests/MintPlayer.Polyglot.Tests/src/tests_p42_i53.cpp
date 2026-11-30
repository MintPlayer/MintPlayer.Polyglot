// P42 (issue #83) slice 7, R7 (D15): i53, the checked integer type. T7.7 and T7.8 (docs/prd/issue-83-dwg-library/
// PLAN.md §T): the widening and narrowing rules, i53 as an IMapKey, the anti-silent-drop contract for the manifests'
// `checkInt` entries, the emitted text of the checks (a TS golden among them), and the text of u64 constants above
// 2^63 on C#/TS/Python, which the four-target programs avoid because of PHP's published caveat. The runtime
// behaviour is the conformance programs i53_arith.pg, i53_casts.pg, i53_text.pg, i53_map_keys.pg and u64_exact.pg;
// the refusal is tests/refusals/fixtures/i53_bitwise.pg.

#include "test_support.hpp"

namespace {

std::string diagText(const EmitResult& r) {
    std::string s;
    for (const auto& d : r.diagnostics) s += "; " + d.message;
    return s;
}

std::string manifestOf(const char* target) {
    std::string m;
    cli::readFile(cli::executablePath().parent_path() / "plugins" / target / "polyglot-plugin.json", m);
    return m;
}

std::string replaceOnce(std::string s, const std::string& from, const std::string& to, bool& found) {
    const std::size_t at = s.find(from);
    found = at != std::string::npos;
    if (found) s.replace(at, from.size(), to);
    return s;
}

// The manifest with its whole `"checkInt": { … },` block cut out (the block's single entry holds no "},").
std::string withoutCheckInt(std::string m, bool& found) {
    const std::size_t at = m.find("\"checkInt\": {");
    const std::size_t end = at == std::string::npos ? at : m.find("},", at);
    found = end != std::string::npos;
    if (found) m.erase(at, end + 2 - at);
    return m;
}

// The arithmetic a handle-sized program does: every operator, a compound, a negation and the casts into i53.
const char* kArith =
    "fn add(a: i53, b: i53): i53 => a + b\n"
    "fn mul(a: i53, b: i53): i53 => a * b\n"
    "fn div(a: i53, b: i53): i53 => a / b\n"
    "fn rem(a: i53, b: i53): i53 => a % b\n"
    "fn neg(a: i53): i53 => -a\n"
    "fn lit(): i53 => -5\n"
    "fn acc(a: i53, d: i53): i53 {\n"
    "  var h = a\n"
    "  h += d\n"
    "  h /= d\n"
    "  return h\n"
    "}\n"
    "fn fromF(v: f64): i53 => (i53)v\n"
    "fn fromL(v: i64): i53 => (i53)v\n"
    "fn fromU(v: u64): i53 => (i53)v\n"
    "fn fromI(v: i32): i53 => v\n";

} // namespace

void run_p42_i53() {
    // ---- T7.7: widening and narrowing -------------------------------------------------------------------------
    {
        check(typeErr("fn f(a: i32): i53 => a\n").empty() && typeErr("fn f(a: u32): i53 => a\n").empty() &&
                  typeErr("fn f(a: i8): i53 => a\n").empty() && typeErr("fn f(a: u16): i53 => a\n").empty(),
              "P42 R7: i8..i32 and u8..u32 widen to i53 implicitly");
        check(typeErr("fn f(a: i53): i64 => a\n").empty(), "P42 R7: i53 widens to i64 implicitly");
        check(typeErr("fn f(a: i53): f64 => a\n").empty(),
              "P42 R7: i53 widens to f64 implicitly (53 bits fit the f64 significand exactly)");
        check(!typeErr("fn f(a: i64): i53 => a\n").empty() && !typeErr("fn f(a: u64): i53 => a\n").empty() &&
                  !typeErr("fn f(a: f64): i53 => a\n").empty(),
              "P42 R7: i64, u64 and f64 narrow to i53 only by an explicit (checked) cast");
        check(!typeErr("fn f(a: i53): i32 => a\n").empty() && !typeErr("fn f(a: i53): u64 => a\n").empty() &&
                  !typeErr("fn f(a: i53): f32 => a\n").empty(),
              "P42 R7: i53 narrows to i32, changes sign to u64 and rounds to f32 only explicitly");
        check(typeErr("fn f(a: i64, b: u64, c: f64): i53 => (i53)a + (i53)b + (i53)c\n").empty(),
              "P42 R7: the explicit casts into i53 compile");
        check(typeErr("fn f(): i53 {\n  let x: i53 = 9007199254740991\n  let y: i53 = -9007199254740991\n"
                      "  return x + y\n}\n").empty(),
              "P42 R7: an unsuffixed literal at either edge of the i53 range is an i53");
        check(has(typeErr("fn f(): i53 {\n  let x: i53 = 9007199254740992\n  return x\n}\n"), "does not fit 'i53'") &&
                  has(typeErr("fn f(): i53 {\n  let x: i53 = -9007199254740992\n  return x\n}\n"), "does not fit 'i53'"),
              "P42 R7: a literal one past either edge of the i53 range is refused");
    }

    // ---- T7.6 (unit side): bit operators refused, with the cast hint ---------------------------------------
    {
        const std::string hint = "cast to 'i64' or 'u64' for bit operations";
        check(has(typeErr("fn f(a: i53): i53 => a & 255\n"), hint) && has(typeErr("fn f(a: i53): i53 => a << 2\n"), hint) &&
                  has(typeErr("fn f(a: i53): i53 => ~a\n"), hint) &&
                  has(typeErr("fn f(a: i53): i53 {\n  var x = a\n  x |= 1\n  return x\n}\n"), hint),
              "P42 R7: '&', '<<', unary '~' and '|=' on i53 are refused, naming the cast to i64/u64");
        check(typeErr("fn f(a: i53): i64 => (i64)a & 255i64\n").empty(), "P42 R7: the bit operator after the cast compiles");
    }

    // ---- T7.7: i53 is an IMapKey -------------------------------------------------------------------------------
    {
        check(typeErr("import { Map, Set } from \"std.collections\"\n"
                      "fn f(): i32 {\n  let m = Map<i53, string>()\n  let s = Set<i53>()\n  return m.count + s.count\n}\n")
                  .empty(),
              "P42 R7: Map<i53, V> and Set<i53> satisfy the IMapKey bound");
    }

    // ---- T7.7: every manifest declares checkInt for i53 (anti-silent-drop) -----------------------------------
    {
        for (const char* t : {"csharp", "typescript", "python", "php"}) {
            const std::string m = manifestOf(t);
            std::string err;
            check(validateBackend(m, err), std::string("P42 R7: the in-box ") + t + " manifest validates: " + err);
            bool found = false;
            const std::string none = withoutCheckInt(m, found);
            err.clear();
            check(found && !validateBackend(none, err) &&
                      has(err, "spec.checkInt has no entry for the checked integer type 'i53'"),
                  std::string("P42 R7: ") + t + " without a checkInt entry for i53 is refused at load: " + err);
        }
        const std::string ts = manifestOf("typescript");
        bool f1 = false, f2 = false, f3 = false;
        std::string err;
        check(!validateBackend(replaceOnce(ts, "\"template\": \"__pgCk53($x)\"", "\"template\": \"__pgCk53(x)\"", f1), err) &&
                  f1 && has(err, "string holding '$x'"),
              "P42 R7: a checkInt template without $x is refused: " + err);
        err.clear();
        check(!validateBackend(replaceOnce(ts, "\"requires\": [\"pgCk53\"] }", "\"requires\": [\"pgNope\"] }", f2), err) &&
                  f2 && has(err, "requires names 'pgNope', which is not a declared prelude"),
              "P42 R7: a checkInt requires naming an undeclared prelude is refused: " + err);
        err.clear();
        check(!validateBackend(replaceOnce(ts, "\"wrapInt\": {", "\"wrapInt\": {\n      \"i53\": \"($x)\",", f3), err) &&
                  f3 && has(err, "has both a wrapInt row and a checkInt entry"),
              "P42 R7: a checked type with a wrapInt row is refused: " + err);
    }

    // ---- T7.7: the emitted checks, TS golden first --------------------------------------------------------------
    {
        EmitResult ts = compileStd(kArith, findTarget("typescript"));
        check(ts.ok, "P42 R7: the i53 arithmetic compiles on TS" + diagText(ts));
        check(has(ts.code, "add(a: number, b: number): number") && has(ts.code, "__pgCk53(a + b)"),
              "P42 R7 (golden): an i53 is a TS number, and its '+' is checked with __pgCk53(a + b)");
        check(has(ts.code, "__pgCk53(a * b)") && has(ts.code, "__pgCk53(Math.trunc(a / b))") && has(ts.code, "__pgCk53(a % b)"),
              "P42 R7: TS checks '*', truncates '/' and normalizes '%' through the same check");
        check(has(ts.code, "__pgCk53(-a)") && has(ts.code, "-5") && !has(ts.code, "__pgCk53(-5)"),
              "P42 R7: TS negation goes through the check (a -0 becomes 0), a nonzero negated literal does not");
        check(has(ts.code, "h = __pgCk53(h + d);") && has(ts.code, "h = __pgCk53(Math.trunc(h / d));"),
              "P42 R7: a compound i53 op is expanded on TS so the check applies");
        check(has(ts.code, "__pgCk53(Math.trunc(v))") && has(ts.code, "__pgCk53(Number(v))") && !has(ts.code, "__pgCk53(v)"),
              "P42 R7: TS casts into i53 check a float (truncated) and a bigint, and widen an i32 unchecked");
        check(has(allCode(ts), "function __pgCk53(x: number): number {") &&
                  has(allCode(ts), "throw new globalThis.Error(\"Arithmetic operation resulted in an overflow.\");") &&
                  has(allCode(ts), "return x + 0;"),
              "P42 R7: the TS check is a range compare that throws .NET's overflow text and turns -0 into 0");

        EmitResult cs = compileStd(kArith, findTarget("csharp"));
        const std::string csAll = allCode(cs);
        check(cs.ok && has(cs.code, "__PgRt.Ck53(a + b)") && has(cs.code, "__PgRt.Mul53(a, b)"),
              "P42 R7: C# checks '+' and computes '*' checked (a long product can wrap back into range)" + diagText(cs));
        check(has(cs.code, "a / b;") && has(cs.code, "a % b;") && has(cs.code, "-a;") && !has(cs.code, "Ck53(a / b)") &&
                  !has(cs.code, "Ck53(-a)"),
              "P42 R7: C# leaves '/', '%' and negation unchecked: none can leave the range");
        check(has(cs.code, "h = __PgRt.Ck53(h + d);") && has(cs.code, "h /= d;"),
              "P42 R7: a C# compound expands where the check applies and stays native where it does not");
        check(has(cs.code, "__PgRt.Ck53F(v)") && has(cs.code, "__PgRt.Ck53(v)") && has(cs.code, "__PgRt.Ck53U(v)"),
              "P42 R7: C# casts from f64, i64 and u64 into i53 are checked");
        check(has(csAll, "internal static long Mul53(long a, long b) => Ck53(checked(a * b));"),
              "P42 R7: only the product itself is checked on C#, so the operands' own arithmetic keeps its wrap");

        EmitResult py = compileStd(kArith, findTarget("python"));
        check(py.ok && has(py.code, "_pg_ck53(a + b)") && has(py.code, "_pg_ck53(a * b)") &&
                  has(py.code, "_pg_ck53(_pg_idiv(a, b))") && has(py.code, "_pg_ck53f(v)"),
              "P42 R7: Python checks the arbitrary-precision result and a float cast" + diagText(py));
        EmitResult php = compileStd(kArith, findTarget("php"));
        check(php.ok && has(php.code, "__pg_ck53($a + $b)") && has(php.code, "__pg_ck53($a * $b)") &&
                  has(php.code, "__pg_ck53f($v)") && has(php.code, "__pg_ck53u($v)"),
              "P42 R7: PHP checks the result (a product PHP turned into a float included) and the casts" + diagText(php));

        EmitResult none = compileStd("fn add(a: i64, b: i64): i64 => a + b\n", findTarget("typescript"));
        check(none.ok && !has(allCode(none), "__pgCk53"), "P42 R7: a program without i53 carries no check prelude");
    }

    // ---- (u64) of a negative integer keeps the bits (found while building slice 7) --------------------------
    {
        const char* src = "fn f(a: i32): u64 => (u64)a\nfn g(a: i53): u64 => (u64)a\n";
        EmitResult ts = compileStd(src, findTarget("typescript"));
        check(ts.ok && has(ts.code, "BigInt.asUintN(64, BigInt(a))"),
              "P42 R7: TS (u64) of a negative i32/i53 is its two's complement, not a negative bigint" + diagText(ts));
        EmitResult py = compileStd(src, findTarget("python"));
        check(py.ok && has(py.code, "((a) & 0xffffffffffffffff)"),
              "P42 R7: Python (u64) of a negative int masks to 64 bits" + diagText(py));
    }

    // ---- T7.8: u64 constants above 2^63 (C#/TS/Python), which the four-target programs avoid -----------------
    {
        const char* src =
            "fn step(crc: u64, b: u8): u64 {\n"
            "  let poly: u64 = 0xC96C5795D7870F42u64\n"
            "  let top: u64 = 18446744073709551615u64\n"
            "  return ((crc ^ (u64)b) * poly) & top\n"
            "}\n";
        EmitResult cs = compileStd(src, findTarget("csharp"));
        check(cs.ok && has(cs.code, "0xC96C5795D7870F42UL") && has(cs.code, "18446744073709551615UL"),
              "P42 R7 T7.8: C# spells u64 constants above 2^63 as ulong literals" + diagText(cs));
        EmitResult ts = compileStd(src, findTarget("typescript"));
        check(ts.ok && has(ts.code, "0xC96C5795D7870F42n") && has(ts.code, "18446744073709551615n") &&
                  has(ts.code, "BigInt.asUintN(64, "),
              "P42 R7 T7.8: TS spells them as exact bigint literals and wraps the product" + diagText(ts));
        EmitResult py = compileStd(src, findTarget("python"));
        check(py.ok && has(py.code, "0xC96C5795D7870F42") && has(py.code, "18446744073709551615") &&
                  has(py.code, "& 0xffffffffffffffff)"),
              "P42 R7 T7.8: Python keeps them as exact ints and masks the product" + diagText(py));
    }
}
