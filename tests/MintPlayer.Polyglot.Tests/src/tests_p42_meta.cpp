// P42 (issue #83) slice 4, R3: `Meta.members<T, A, V>()` and `Meta.memberGroups<T, A, V, C>()` desugar at transpile
// time into a list literal of `std.meta` objects: one MetaMember per member of T carrying A, its getter and setter
// lambdas matched to the case of V that carries the member's type. T3.12 (docs/prd/issue-83-dwg-library/PLAN.md §T):
// the goldens of the desugared table, P41 G1 byte-identity of a module that builds one, no output for an attribute
// nobody queries, the interface-member gate, and std.meta written once. The runtime behaviour is the conformance
// programs meta_members_*.pg; the refusals are tests/refusals/fixtures/meta_member*.pg.

#include "test_support.hpp"

namespace {

const char* kLine =
    "import { List } from \"std.collections\"\n"
    "attribute Code(n: i32)\n"
    "union DxfValue {\n  Int(n: i32),\n  Real(f: f64)\n}\n"
    "class Line {\n"
    "  [Code(70)] var flags: i32 = 4\n"
    "  [Code(39)] let thickness: f64 = 0.25\n"
    "}\n";

std::size_t stdMetaFiles(const EmitResult& r, std::size_t* classCopies) {
    std::size_t n = 0;
    *classCopies = has(r.code, "class MetaMember") ? 1 : 0;
    for (const auto& m : r.modules) {
        if (m.stdModule && m.basename == "__polyglot_std_meta") ++n;
        if (has(m.code, "class MetaMember")) ++*classCopies;
    }
    return n;
}

std::string diagText(const EmitResult& r) {
    std::string s;
    for (const auto& d : r.diagnostics) s += "; " + d.message;
    return s;
}

} // namespace

void run_p42_meta() {
    // ---- T3.12: the goldens of the desugared table, C# and TS ----
    {
        const std::string src = std::string(kLine) +
                                "fn count(): i32 => Meta.members<Line, Code, DxfValue>().count\n";
        EmitResult cs = compile(src, findTarget("csharp"));
        check(cs.ok, "P42 R3: a Meta.members table compiles on C#" + diagText(cs));
        check(has(cs.code, "new MetaMember<Line, Code, DxfValue>(") && has(cs.code, "(\"flags\", new Code(70)") &&
                  has(cs.code, "(\"thickness\", new Code(39)"),
              "P42 R3: C# builds each entry as a MetaMember with its name and the attribute's inline construction");
        // P44 #103 (D11): the case test is the module's one `_pg_as<Case>` helper; the setter passes "Owner.member".
        check(has(cs.code, "_pg_o.flags") && has(cs.code, "_pg_asInt(_pg_v, \"Line.flags\")") &&
                  has(cs.code, "\": the value is not a DxfValue.Int\""),
              "P42 R3: C# reads the member in the getter and names the wrong case in the setter's throw");
        check(!has(cs.code, "\"Line.thickness: the value is not"),
              "P42 R3: a `let` member gets no setter (C#)");
        check(has(cs.code, "class MetaMember<"), "P42 R3: C# keeps std.meta's classes in the entry");
        check(!has(cs.code, "Meta.members"), "P42 R3: no Meta runtime surface reaches the C# output");

        EmitResult ts = compile(src, findTarget("typescript"));
        check(ts.ok, "P42 R3: a Meta.members table compiles on TS" + diagText(ts));
        check(has(ts.code, "new MetaMember") && has(ts.code, "\"flags\", new Code(70)") &&
                  has(ts.code, "\"thickness\", new Code(39)") && has(ts.code, "_pg_o.flags") &&
                  has(ts.code, "_pg_asInt(_pg_v, \"Line.flags\")") && has(ts.code, "\": the value is not a DxfValue.Int\""),
              "P42 R3: TS builds the same entries, getter and setter text");
        check(has(ts.code, "from \"./__polyglot_std_meta\"") && !has(ts.code, "class MetaMember"),
              "P42 R3: TS imports MetaMember from the std.meta file instead of defining it");
    }

    // ---- memberGroups: one MetaGroup per class level, the level's C or null ----
    {
        const char* src =
            "import { List } from \"std.collections\"\n"
            "attribute Code(n: i32)\nattribute SubClass(name: string)\n"
            "union DxfValue {\n  Int(n: i32)\n}\n"
            "open class Base {\n  [Code(5)] var handle: i32 = 0\n}\n"
            "[SubClass(\"AcDbLine\")]\nclass Line : Base {\n  [Code(70)] var flags: i32 = 0\n}\n"
            "fn levels(): i32 => Meta.memberGroups<Line, Code, DxfValue, SubClass>().count\n";
        EmitResult cs = compile(src, findTarget("csharp"));
        const std::size_t base = cs.code.find("new MetaGroup<Line, Code, DxfValue, SubClass>(\"Base\", ");
        const std::size_t line = cs.code.find("new MetaGroup<Line, Code, DxfValue, SubClass>(\"Line\", ");
        check(cs.ok && base != std::string::npos && line != std::string::npos && base < line &&
                  has(cs.code, "new SubClass(\"AcDbLine\")") && has(cs.code, "(\"handle\", new Code(5)"),
              "P42 R3: memberGroups lists Base then Line on C#, with Line's SubClass and Base's own member" +
                  diagText(cs));
    }

    // ---- P41 G1: a module that builds a table has the same bytes whatever root reaches it ----
    // Root A builds no table of its own; root B builds one over another class. lib's text is identical via A and
    // via B on every target, and on the per-file-prelude targets equal to lib compiled alone (C# keeps std.meta in
    // the entry, so lib alone carries it and the comparison is A against B there).
    {
        const std::string lib = std::string(kLine) +
                                "fn lineTable(): List<i32> {\n"
                                "  var codes: List<i32> = []\n"
                                "  for m in Meta.members<Line, Code, DxfValue>() {\n    codes.add(m.attr.n)\n  }\n"
                                "  return codes\n}\n";
        const char* rootA = "import { lineTable } from \"./lib\"\nfn main() {\n  print(lineTable().count)\n}\n";
        const char* rootB =
            "import { List } from \"std.collections\"\nimport { lineTable } from \"./lib\"\n"
            "attribute Tag(n: i32)\nunion Val {\n  Num(n: i32)\n}\n"
            "class Arc {\n  [Tag(1)] var a: i32 = 0\n  [Tag(2)] var b: i32 = 0\n}\n"
            "fn main() {\n  print(lineTable().count + Meta.members<Arc, Tag, Val>().count)\n}\n";
        MapModuleResolver res({{"./lib", lib}});
        for (const char* t : {"csharp", "typescript", "python", "php"}) {
            const std::string ts = t;
            EmitResult a = compile(rootA, findTarget(t), &res, LibConfig{{"io"}}, "a.pg");
            EmitResult b = compile(rootB, findTarget(t), &res, LibConfig{{"io"}}, "b.pg");
            const std::string viaA = moduleCode(a, "lib"), viaB = moduleCode(b, "lib");
            check(a.ok && b.ok && !viaA.empty() && viaA == viaB,
                  "P42 R3 / P41 G1: lib's table is byte-identical via root A and root B on " + ts + diagText(a) +
                      diagText(b));
            if (ts == "csharp") continue;
            EmitResult alone = compile(lib, findTarget(t), &res, LibConfig{{"io"}}, "./lib");
            check(alone.ok && viaA == alone.code,
                  "P42 R3 / P41 G1: lib via a root equals lib compiled alone on " + ts + diagText(alone));
        }
    }

    // ---- std.meta is written once on TS, however many files build a table ----
    {
        MapModuleResolver res({{"./lib", std::string(kLine) +
                                             "fn n(): i32 => Meta.members<Line, Code, DxfValue>().count\n"}});
        EmitResult r = compile("import { List } from \"std.collections\"\nimport { n } from \"./lib\"\n"
                               "attribute Tag(n: i32)\nunion Val {\n  Num(n: i32)\n}\n"
                               "class Arc {\n  [Tag(1)] var a: i32 = 0\n}\n"
                               "fn total(): i32 => n() + Meta.members<Arc, Tag, Val>().count\n",
                               findTarget("typescript"), &res, LibConfig{}, "main.pg");
        std::size_t copies = 0;
        const std::size_t files = stdMetaFiles(r, &copies);
        check(r.ok && files == 1 && copies == 1,
              "P42 R3: two TS files building tables share one __polyglot_std_meta, the only class MetaMember" +
                  diagText(r));
        check(has(moduleCode(r, "lib"), "from \"./__polyglot_std_meta\"") && has(r.code, "from \"./__polyglot_std_meta\""),
              "P42 R3: both TS files import the std.meta file");
    }

    // ---- an explicit std.meta import is not linked twice, and lets the user spell the table's type ----
    {
        const std::string src = std::string("import { MetaMember } from \"std.meta\"\n") + kLine +
                                "fn table(): List<MetaMember<Line, Code, DxfValue>> => Meta.members<Line, Code, DxfValue>()\n";
        for (const char* t : {"csharp", "typescript"}) {
            EmitResult r = compile(src, findTarget(t));
            check(r.ok, std::string("P42 R3: an explicit std.meta import and a spelled table type compile on ") + t +
                            diagText(r));
        }
    }

    // ---- P37 regression: an attribute nobody queries still emits nothing ----
    // Only A is materialized: a second attribute on the same members, never asked for, leaves no trace.
    {
        const char* src =
            "import { List } from \"std.collections\"\n"
            "attribute Code(n: i32)\nattribute Remark(text: string)\n"
            "union DxfValue {\n  Int(n: i32)\n}\n"
            "class Line {\n  [Code(70)] [Remark(\"bit flags\")] var flags: i32 = 0\n}\n"
            "fn count(): i32 => Meta.members<Line, Code, DxfValue>().count\n";
        for (const char* t : {"csharp", "typescript"}) {
            EmitResult r = compile(src, findTarget(t));
            check(r.ok && has(r.code, "new Code(70)") && !has(r.code, "Remark") && !has(r.code, "bit flags"),
                  std::string("P42 R3: the unqueried attribute Remark emits nothing beside the table on ") + t +
                      diagText(r));
        }
    }

    // ---- an interface-typed member: its setter's `as I` needs runtime interface identity ----
    // The member `pen: Named` fits the `Tag(t: Tagged)` case as a subtype, so the setter tests the payload with
    // `as Named`. TS erases interfaces: the capability pass refuses it there, by name. A `let` member has no
    // setter and needs no test, so TS takes it.
    {
        const char* head =
            "import { List } from \"std.collections\"\n"
            "attribute Code(n: i32)\n"
            "interface Tagged {}\ninterface Named : Tagged {}\n"
            "class Pen : Named { constructor() {} }\n"
            "union DxfValue {\n  Int(n: i32),\n  Tag(t: Tagged)\n}\n";
        const std::string settable = std::string(head) + "class Line {\n  [Code(1)] var pen: Named = Pen()\n}\n"
                                     "fn count(): i32 => Meta.members<Line, Code, DxfValue>().count\n";
        EmitResult cs = compile(settable, findTarget("csharp"));
        check(cs.ok && has(cs.code, "as Named") &&
                  has(cs.code, "\"Line.pen: the DxfValue.Tag payload is not a Named\""),
              "P42 R3: C# tests an interface-typed member's payload with `as Named`" + diagText(cs));
        EmitResult ts = compile(settable, findTarget("typescript"));
        bool gated = false;
        for (const auto& d : ts.diagnostics) gated = gated || has(d.message, "interfaces:runtimeIdentity");
        check(!ts.ok && gated, "P42 R3: TS refuses a settable interface-typed member by interfaces:runtimeIdentity");
        const std::string readOnly = std::string(head) + "class Line {\n  [Code(1)] let pen: Named = Pen()\n}\n"
                                     "fn count(): i32 => Meta.members<Line, Code, DxfValue>().count\n";
        EmitResult tsRead = compile(readOnly, findTarget("typescript"));
        check(tsRead.ok, "P42 R3: TS takes a read-only interface-typed member (no setter, no test)" + diagText(tsRead));
    }
}
