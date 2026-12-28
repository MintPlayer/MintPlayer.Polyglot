// P45 (issues #112, #111, #74 F1): the same result on every target. PRD: docs/prd/issue-112-111-74-batch/.
// The run-time values are pinned by conformance programs (cast_f32_rounds, math_min_max_special, math_round_modes,
// math_compare_products, list_members, hash_map, money_rounding); the checks here pin the emitted text and the
// checker's diagnostics.

#include "test_support.hpp"

namespace {

const char* const kTargets[] = {"csharp", "typescript", "python", "php"};

void compilesEverywhere(const char* src, const std::string& what) {
    for (const char* t : kTargets) {
        EmitResult r = compileStd(src, findTarget(t));
        check(r.ok, "P45 " + what + " compiles on " + t + (r.ok ? std::string() : " (" + firstErr(r) + ")"));
    }
}

void a1ExplicitF32Cast() {
    // #112 (D1): a cast the author wrote rounds; one the compiler inserted, and f32 arithmetic, print as before.
    const char* src =
        "fn fromF64(x: f64): f32 => (f32)x\n"
        "fn fromArithmetic(a: f32, b: f32): f32 => (f32)(a / b)\n";
    EmitResult ts = compileStd(src, findTarget("typescript"));
    check(ts.ok && has(ts.code, "Math.fround(x)"), "P45 #112: TS rounds an explicit (f32) cast of an f64");
    check(ts.ok && has(ts.code, "Math.fround(a / b)"),
          "P45 #112: TS rounds an (f32) cast of an f32 (relaxed arithmetic holds a double)");
    EmitResult py = compileStd(src, findTarget("python"));
    check(py.ok && has(allCode(py), "def _pg_f32(") && has(py.code, "_pg_f32(x)"),
          "P45 #112: Python rounds through _pg_f32 and brings the helper along");
    EmitResult php = compileStd(src, findTarget("php"));
    check(php.ok && has(allCode(php), "pack('g'"), "P45 #112: PHP rounds through pack('g')");
    EmitResult cs = compileStd(src, findTarget("csharp"));
    check(cs.ok && has(cs.code, "(float)"), "P45 #112: C# keeps its native cast");

    // D2: i64 and u64 round once. Going through a double first gives a wrong value for 9007199791611905.
    EmitResult wide = compileStd("fn w(x: i64): f32 => (f32)x\nfn u(x: u64): f32 => (f32)x\n", findTarget("typescript"));
    check(wide.ok && has(allCode(wide), "Math.fround(") && !has(wide.code, "Math.fround(Number(x))"),
          "P45 #112: TS does not round an i64 or a u64 twice");

    const char* plain = "fn mul(a: f32, b: f32): f32 => a * b + a\nfn widen(a: f32): f64 => (f64)a\n";
    for (const char* t : {"typescript", "python", "php"}) {
        EmitResult r = compileStd(plain, findTarget(t));
        check(r.ok && !has(r.code, "fround") && !has(r.code, "_pg_f32") && !has(r.code, "pack("),
              std::string("P45 #112: f32 arithmetic without a cast stays relaxed on ") + t);
    }
}

void a2MinMax() {
    // #111 item 5 (D3): no closure per call on TS.
    const char* src =
        "fn lo(a: f64, b: f64): f64 => Math.min(a, b)\n"
        "fn hi(a: i32, b: i32): i32 => Math.max(a, b)\n"
        "fn wide(a: i64, b: i64): i64 => Math.min(a, b)\n";
    EmitResult ts = compileStd(src, findTarget("typescript"));
    check(ts.ok, "P45 #111.5: the min/max program compiles on TS");
    check(!has(ts.code, "((a, b) =>"), "P45 #111.5: TS emits no lambda per Math.min / Math.max call");
}

void a3RoundingAndProducts() {
    compilesEverywhere(
        "fn r(x: f64): f64 => Math.roundHalfAwayFromZero(x)\n"
        "fn side(a: i64, b: i64, c: i64, d: i64): i32 => Math.compareProducts(a, b, c, d)\n",
        "#111.4/#111.6: Math.roundHalfAwayFromZero and Math.compareProducts");
}

void b1ListMembers() {
    // #111 items 2 and 3 (D5, D6). Every member in one program: a missing manifest arm refuses only where it is used.
    compilesEverywhere(
        "fn f(xs: List<i32>): i32 {\n"
        "  xs.insert(0, 1)\n  xs.addAll(xs)\n  xs.removeRange(0, 1)\n  xs.removeAt(0)\n"
        "  let filled = List.filled(3, 0)\n"
        "  return xs.removeLast() + filled.count\n}\n",
        "#111.2/#111.3: every new List member");
    check(has(typeErr("fn f(xs: List<i32>) {\n  xs.insert(\"a\", 1)\n}\n"), "string"),
          "P45 #111.2: List.insert checks its index type");
    EmitResult ts = compileStd("fn f(xs: List<i32>) {\n  xs.addAll([1])\n  xs.removeAll((x) => x == 1)\n}\n",
                               findTarget("typescript"));
    check(ts.ok && !has(allCode(ts), "(..."),
          "P45 #111.2: no TS List member spreads a list into call arguments (a large list overflows the stack)");
}

void b2HashMap() {
    // #111 item 1 (D7): no order, so nothing that would show one.
    const char* ok =
        "fn f(): i32? {\n  let m = HashMap<string, i32>()\n  m.set(\"a\", 1)\n  m.remove(\"a\")\n  m.clear()\n"
        "  return if m.has(\"a\") { m.get(\"a\") } else { m.count }\n}\n";
    compilesEverywhere(ok, "#111.1: HashMap");
    EmitResult cs = compileStd(ok, findTarget("csharp"));
    check(cs.ok && has(cs.code, "Generic.Dictionary<string, int>") && !has(cs.code, "OrderedDictionary"),
          "P45 #111.1: HashMap is Dictionary<K, V> on C#, whose Remove is O(1)");
    check(has(typeErr("fn f(m: HashMap<string, i32>): i32 => m.keys().count\n"), "keys"),
          "P45 #111.1: HashMap has no keys() (its order differs per target)");
    check(has(typeErr("fn f(m: HashMap<string, i32>) {\n  for x in m {\n    print(1)\n  }\n}\n"), "is not iterable"),
          "P45 #111.1: `for` over a HashMap is refused");
    check(has(typeErr("record P(x: i32)\nfn f(m: HashMap<P, i32>): i32 => m.count\n"), "IMapKey"),
          "P45 #111.1: HashMap takes the same keys as Map");
}

void b5ExpressionBodies() {
    // #117 (D17): the `=>` after a parenthesized return type is the body's, unless a body follows the function type.
    const std::string one = "(a: i32): ";
    for (const char* form : {"(i32, i32) => (a + 1, a)", "(i32, i32) => (a, a)", "((i32, i32)) => (a + 1, a)",
                             "(i32) => (a + 1)", "(i32, List<List<i32>>) => (a, [[a]])"}) {
        check(typeErr("fn f" + one + form + "\n").empty(), std::string("P45 #117: a function: ") + form);
        check(typeErr("class C {\n  constructor() {}\n  fn f" + one + form + "\n}\n").empty(),
              std::string("P45 #117: a method: ") + form);
        check(typeErr("extension fn i32.f" + one + form + "\n").empty(), std::string("P45 #117: an extension: ") + form);
    }
    check(typeErr("fn f(): (i32) => i32 => (a) => a + 1\nfn g(): i32 => f()(1)\n").empty(),
          "P45 #117: an expression body may still return a function");
    check(typeErr("fn f(): (i32) => i32 {\n  return (a) => a + 1\n}\n").empty(),
          "P45 #117: a block body may still return a function");
    check(typeErr("interface I {\n  fn f(): (i32) => i32\n  fn g(): i32\n}\n").empty(),
          "P45 #117: an interface member without a body may return a function type");
    check(typeErr("abstract class A {\n  constructor() {}\n  abstract fn f(): (i32) => i32\n  fn g(): i32 => 1\n}\n").empty(),
          "P45 #117: an abstract method without a body may return a function type");
}

void c1Money() {
    // #74 F1 (D8, D9): an enum and functions in a std module, on every target.
    compilesEverywhere(
        "import { Rounding, divRound, mulDivRound, allocate } from \"std.money\"\n"
        "fn half(a: i64): i64 => divRound(a, 2i64, Rounding.HalfEven)\n"
        "fn vat(a: i64): i64 => mulDivRound(a, 21i64, 100i64, Rounding.HalfAwayFromZero)\n"
        "fn split(a: i64): List<i64> => allocate(a, [1i64, 1i64, 1i64])\n",
        "#74 F1: std.money");
    // D14: the Fixed type, with its static parse and named methods.
    compilesEverywhere(
        "import { Fixed, Rounding } from \"std.money\"\n"
        "fn vat(price: string): string => Fixed.parse(price, 2).times(Fixed(21i64, 2), 2, Rounding.HalfEven).toText()\n"
        "fn total(a: Fixed, b: Fixed): Fixed => a.plus(b).rescale(3, Rounding.HalfEven)\n",
        "#74 F1: std.money Fixed");
}

// #111 (D13): the 128-bit literal arithmetic the compiler does itself, and what each target prints for a literal.
void d1Int128() {
    UInt128 v;
    check(parseUInt128("170141183460469231731687303715884105727i128", v) && v.hi == 0x7FFFFFFFFFFFFFFFull && v.lo == ~0ull,
          "#111: 2^127 - 1 parses into its halves");
    check(decimalText(v) == "170141183460469231731687303715884105727", "#111: and prints back");
    check(parseUInt128("0x1_0000_0000_0000_0000", v) && v.hi == 1 && v.lo == 0, "#111: a hex literal with underscores");
    check(literalFitsI128("170141183460469231731687303715884105727") && !literalFitsI128("170141183460469231731687303715884105728") &&
              !parseUInt128("340282366920938463463374607431768211456", v),
          "#111: 2^127 does not fit an i128, and 2^128 does not fit 128 bits");
    const std::string src = "let a: i128 = 5\nlet b: i128 = 18446744073709551616\nfn f(x: i128, y: i64): i128 => x * y + a - b\n";
    EmitResult cs = compileStd(src, findTarget("csharp")), ts = compileStd(src, findTarget("typescript")),
               py = compileStd(src, findTarget("python")), php = compileStd(src, findTarget("php"));
    check(cs.ok && has(cs.code, "((global::System.Int128)5)") && has(cs.code, "new global::System.Int128(1UL, 0UL)") &&
              has(cs.code, "__PgRt.Mul128("),
          "#111: C# spells an i128 literal by its halves above 64 bits and multiplies checked");
    check(ts.ok && has(ts.code, "18446744073709551616n") && has(ts.code, "__pgCk128("), "#111: TS holds an i128 as a bigint");
    check(py.ok && has(py.code, "18446744073709551616") && has(py.code, "_pg_ck128("), "#111: Python checks the range");
    check(php.ok && has(php.code, "'18446744073709551616'") && has(php.code, "__pg_x128_mul("),
          "#111: PHP holds a large i128 as decimal text");
    const std::string big = "import { Math } from \"std.math\"\nfn f(a: i64, b: i64): i53 => (i53)Math.bigMul(a, b)\n";
    EmitResult mcs = compileStd(big, findTarget("csharp")), mphp = compileStd(big, findTarget("php"));
    check(mcs.ok && has(mcs.code, "_pg_Math__bigMul(a, b)"), "#111: a std static with an expression body is called as its free function");
    check(mphp.ok && has(mphp.code, "__pg_ck53("), "#111: PHP range-checks an i128 cast to i53");
    // #121: a literal beside a wider operand is a literal of that type, never a converted i32.
    const std::string beside = "fn f(x: i64, y: i128): bool => x == 9007199254740993 && y < 170141183460469231731687303715884105727\n";
    EmitResult bcs = compileStd(beside, findTarget("csharp")), bts = compileStd(beside, findTarget("typescript"));
    check(bts.ok && has(bts.code, "x === 9007199254740993n") && !has(bts.code, "BigInt(9"),
          "#121: TS spells a literal beside an i64 as a bigint, not as a rounded number in BigInt()");
    check(bcs.ok && has(bcs.code, "x == 9007199254740993L") && has(bcs.code, "new global::System.Int128(9223372036854775807UL, 18446744073709551615UL)"),
          "#121: C# spells a literal beside an i128 by its halves");
    EmitResult none = compileStd("fn f(x: i64): i64 => x + 1\n", findTarget("csharp"));
    check(none.ok && !has(none.code, "Int128"), "#111: a program without an i128 does not need .NET 7's Int128");
}

} // namespace

void run_p45() {
    std::cout << "\n[P45 #112 explicit f32 casts]\n";
    a1ExplicitF32Cast();
    std::cout << "\n[P45 #111 min/max]\n";
    a2MinMax();
    std::cout << "\n[P45 #111 rounding and products]\n";
    a3RoundingAndProducts();
    std::cout << "\n[P45 #111 List members]\n";
    b1ListMembers();
    std::cout << "\n[P45 #111 HashMap]\n";
    b2HashMap();
    std::cout << "\n[P45 #117 expression bodies]\n";
    b5ExpressionBodies();
    std::cout << "\n[P45 #74 std.money]\n";
    c1Money();
    d1Int128();
}
