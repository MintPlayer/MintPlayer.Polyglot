// P42 (issue #83) slice 6, R6 (D13, D14): std.sequences, Set, Queue, and extension specialization. T6.12
// (docs/prd/issue-83-dwg-library/PLAN.md §T): a call on a concrete receiver takes the specialization for its exact
// type arguments (the element type is part of the emitted name), a generic receiver keeps its name alone, `T[]`
// receivers get the same operations as `List<T>`, std.sequences emits nothing a program does not reach, Set and
// Queue live in the std collections file (D21), and arithmetic on a type parameter is refused. The runtime
// behaviour is the conformance programs seq_*.pg, set_basic.pg, queue_basic.pg, extension_own_typeparam.pg and
// extension_specialization.pg; the refusals are tests/refusals/fixtures/set_key_f64.pg and typeparam_*.pg.

#include "test_support.hpp"

namespace {

std::string diagText(const EmitResult& r) {
    std::string s;
    for (const auto& d : r.diagnostics) s += "; " + d.message;
    return s;
}

// Calls on List<i32>, List<f64>, i32[] (specializations) and List<string>, string[] (generic operations).
const char* kUses =
    "import \"std.sequences\"\n"
    "fn total(xs: List<i32>): i32 => xs.sum()\n"
    "fn top(xs: List<f64>): f64 => xs.max()\n"
    "fn arr(xs: i32[]): i32 => xs.sum()\n"
    "fn shout(xs: List<string>): List<string> => xs.map((s) => s + \"!\")\n"
    "fn ask(xs: string[]): List<string> => xs.map((s) => s + \"?\")\n";

} // namespace

void run_p42_sequences() {
    // ---- C#: the specialization for the exact element type, the generic one by the receiver's name ----
    {
        EmitResult cs = compileStd(kUses, findTarget("csharp"));
        check(cs.ok, "P42 R6: std.sequences calls compile on C#" + diagText(cs));
        check(has(cs.code, "_pg_List_i32__sum(xs)") && has(cs.code, "_pg_List_f64__max(xs)") &&
                  has(cs.code, "_pg_Array_i32__sum(xs)"),
              "P42 slice 6: a call on List<i32>, List<f64> or i32[] takes the specialization for that element type");
        check(has(cs.code, "_pg_List__map") && has(cs.code, "_pg_Array__map"),
              "P42 slice 6: a generic extension is named by its receiver alone, List<T> and T[] apart (S2)");
        check(!has(cs.code, "_pg_List_i64__sum") && !has(cs.code, "_pg_List__sortWith") &&
                  !has(cs.code, "_pg_List_string__contains"),
              "P42 R6: C# carries only the std.sequences declarations the program reaches");
    }

    // ---- TS / Python: std.sequences is one shared file (D21); the entry imports what it calls ----
    {
        EmitResult ts = compileStd(kUses, findTarget("typescript"));
        const std::string seq = moduleCode(ts, "__polyglot_std_sequences");
        check(ts.ok && has(seq, "export function _pg_List_i32__sum(") && has(seq, "export function _pg_Array_f64__minOrNull("),
              "P42 D21: TS writes std.sequences once, whole, as __polyglot_std_sequences" + diagText(ts));
        check(has(ts.code, "from \"./__polyglot_std_sequences\"") && has(ts.code, "_pg_List_i32__sum(xs)") &&
                  !has(ts.code, "function _pg_List_i32__sum"),
              "P42 D21: the TS entry imports the specializations it calls and defines none");
        EmitResult py = compileStd(kUses, findTarget("python"));
        check(py.ok && has(moduleCode(py, "__polyglot_std_sequences"), "def _pg_List_i32__sum(self") &&
                  has(py.code, "from .__polyglot_std_sequences import"),
              "P42 D21: Python writes std.sequences once and imports from it" + diagText(py));
    }

    // ---- an unused std.sequences: nothing on C#, no import on TS ----
    {
        const char* unused = "import \"std.sequences\"\nfn f(xs: List<i32>): i32 => xs.count\n";
        EmitResult cs = compileStd(unused, findTarget("csharp"));
        check(cs.ok && !has(cs.code, "_pg_List") && !has(cs.code, "_pg_Array"),
              "P42 R6: a std.sequences nothing calls emits nothing on C#" + diagText(cs));
        EmitResult ts = compileStd(unused, findTarget("typescript"));
        check(ts.ok && !has(ts.code, "__polyglot_std_sequences"),
              "P42 R6: a TS entry that calls nothing from std.sequences imports nothing from it" + diagText(ts));
    }

    // ---- Set and Queue: .pg classes in the std collections file, imported where used (D21, S3) ----
    {
        EmitResult ts = compileStd("fn names(): List<string> {\n  let s = Set<string>()\n  s.add(\"a\")\n  return s.toList()\n}\n"
                                   "fn first(q: Queue<i32>): i32 => q.dequeue() ?? -1\n",
                                   findTarget("typescript"));
        const std::string col = moduleCode(ts, "__polyglot_std_collections");
        check(ts.ok && has(col, "export class Set<") && has(col, "export class Queue<"),
              "P42 R6 (D21): Set and Queue are written once, in __polyglot_std_collections" + diagText(ts));
        check(has(ts.code, "from \"./__polyglot_std_collections\"") && !has(ts.code, "class Set<") &&
                  !has(ts.code, "class Queue<"),
              "P42 R6 (D21): the entry imports Set and Queue and defines neither");
        // A file that uses neither imports neither, so it keeps the global `Set` (S3).
        EmitResult plain = compileStd("fn f(): i32 {\n  let m = Map<string, i32>()\n  m.set(\"a\", 1)\n  return m.count\n}\n",
                                      findTarget("typescript"));
        check(plain.ok && !has(plain.code, "__polyglot_std_collections"),
              "P42 R6 (S3): a TS file that uses neither Set nor Queue does not import the std collections file");
        // C# keeps them in the program, only when reached.
        EmitResult cs = compileStd("fn n(): i32 {\n  let q = Queue<string>()\n  q.enqueue(\"a\")\n  return q.count\n}\n",
                                   findTarget("csharp"));
        check(cs.ok && has(cs.code, "class Queue<") && !has(cs.code, "class Set<"),
              "P42 R6: C# carries Queue when the program reaches it, and not Set" + diagText(cs));
    }

    // ---- a user specialization beside a user generic extension of the same name ----
    {
        const char* spec =
            "extension fn List<T>.describe(): string => \"generic ${this.count}\"\n"
            "extension fn List<i32>.describe(): string => \"ints ${this.count}\"\n"
            "fn a(xs: List<i32>): string => xs.describe()\n"
            "fn b(xs: List<string>): string => xs.describe()\n";
        EmitResult ts = compileStd(spec, findTarget("typescript"));
        check(ts.ok && has(ts.code, "describe$List_i32(xs)") && has(ts.code, "function describe$List<"),
              "P42 slice 6: TS emits the specialization and the generic extension as two functions; the List<i32> "
              "call takes the specialization" + diagText(ts));
        EmitResult py = compileStd(spec, findTarget("python"));
        check(py.ok && has(py.code, "describe__List_i32(xs)") && has(py.code, "def describe__List(self"),
              "P42 slice 6: Python mangles the two the same way (`$` -> `__`)" + diagText(py));
        EmitResult dup = compileStd("extension fn List<i32>.twice(): i32 => 1\nextension fn List<i32>.twice(): i32 => 2\n",
                                    findTarget("csharp"));
        check(!dup.ok, "P42 slice 6: two specializations for one receiver spelling still collide");
        // PR #84 review: the spelling ident is not injective. `List<A_B>` and `List<A<B>>` are both `List_A_B`, so
        // their free names met: a duplicate function on TS, a silent rebinding on Python. Refused at the .pg line.
        const char* clash =
            "record B(x: i32)\nrecord A<T>(v: T)\nrecord A_B(y: i32)\n"
            "extension fn List<A_B>.describe(): string => \"flat\"\n"
            "extension fn List<A<B>>.describe(): string => \"nested\"\n";
        for (const char* t : {"typescript", "python"}) {
            EmitResult r = compileStd(clash, findTarget(t));
            check(!r.ok && has(diagText(r), "would both be emitted as the function 'describe$List_A_B'"),
                  std::string("P42 slice 6: two user specializations whose spellings meet as an identifier are refused "
                              "on ") + t + diagText(r));
        }
    }

    // ---- arithmetic and ordering on a type parameter are refused in sema ----
    {
        EmitResult add = compileStd("fn add<T: INumber>(a: T, b: T): T => a + b\n", findTarget("csharp"));
        check(!add.ok && has(firstErr(add), "'+' on the type parameter 'T' has no form that is faithful on every target"),
              "P42 slice 6: `T + T` is refused at the .pg line (it reached csc as CS0019 and TS unwrapped)");
        EmitResult less = compileStd("fn less<T>(a: T, b: T): bool => a < b\n", findTarget("typescript"));
        check(!less.ok && has(firstErr(less), "'<' on the type parameter 'T'"),
              "P42 slice 6: ordering on a type parameter is refused too");
        // PR #84 review: the unary operators and compound assignment took other paths and were not refused.
        EmitResult neg = compileStd("fn neg<T: INumber>(a: T): T => -a\n", findTarget("csharp"));
        check(!neg.ok && has(firstErr(neg), "unary '-' on the type parameter 'T'"),
              "P42 slice 6: unary '-' on a type parameter is refused (C# CS0023, TS unwrapped)" + diagText(neg));
        EmitResult bnot = compileStd("fn bnot<T: INumber>(a: T): T => ~a\n", findTarget("typescript"));
        check(!bnot.ok && has(firstErr(bnot), "unary '~' on the type parameter 'T'"),
              "P42 slice 6: unary '~' on a type parameter is refused" + diagText(bnot));
        EmitResult acc = compileStd("fn acc<T: INumber>(a: T, b: T): T {\n  var s = a\n  s += b\n  return s\n}\n",
                                    findTarget("python"));
        check(!acc.ok && has(firstErr(acc), "'+=' on the type parameter 'T'"),
              "P42 slice 6: compound assignment on a type parameter is refused like its binary operator" + diagText(acc));
        EmitResult hidden = compileStd("import \"std.sequences\"\n"
                                       "fn f(xs: List<i32>): List<i32> => xs.__pgSortRange(0, 1, (a, b) => a - b)\n",
                                       findTarget("csharp"));
        check(!hidden.ok && has(diagText(hidden), "reserved for the Polyglot std library"),
              "P42 R6: the sort's range helper is std-reserved, not callable from user code");
    }
}
