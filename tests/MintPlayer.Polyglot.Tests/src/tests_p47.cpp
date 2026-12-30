// P47 (issues #129-#131): Polyglot libraries. PRD: docs/prd/issue-129-131-batch/.
// How Node and Python load the output is checked by a conformance program (import_unexported), the CLI smoke and
// tests/library. The checks here pin the import lines, so a red run names the cause.

#include "test_support.hpp"

namespace {

// #131 (D1): an import names only what its module emits on the target.
void a1UnexportedImports() {
    const std::string externClass =
        "extern class Numbers {\n  type {\n    actual(csharp) extern(\"double[]\")\n    actual(typescript) extern(\"Float64Array\")\n"
        "    actual(python) extern(\"list\")\n    actual(php) extern(\"array\")\n  }\n  constructor(n: i32) {\n"
        "    actual(csharp) extern(\"new double[$0]\")\n    actual(typescript) extern(\"new Float64Array($0)\")\n"
        "    actual(python) extern(\"([0.0] * $0)\")\n    actual(php) extern(\"array_fill(0, $0, 0.0)\")\n  }\n}\n";
    MapModuleResolver res({
        {"./numbers", externClass},
        {"./mixed", externClass + "fn three(): i32 => 3\nunion Shape {\n  Circle(r: i32)\n  Dot\n}\n"},
        {"./text", "extension fn string.after(n: i32): string {\n  actual(csharp) extern(\"$this.Substring($0)\")\n"
                   "  actual(typescript) extern(\"$this.substring($0)\")\n  actual(python) extern(\"$this[$0:]\")\n"
                   "  actual(php) extern(\"substr($this, $0)\")\n}\n"},
        {"./caps", "expect fn onlySharp(): i32\nactual(csharp) fn onlySharp(): i32 => 1\nfn two(): i32 => 2\n"},
    });
    struct Case { const char* what; const char* src; const char* gone; const char* module; const char* kept; };
    const Case cases[] = {
        {"an extern class", "import { Numbers } from \"./numbers\"\nfn make(): Numbers => Numbers(3)\n", "import { Numbers", "numbers", nullptr},
        {"a bound extension", "import { after } from \"./text\"\nfn cut(): string => \"abc\".after(1)\n", "import { after", "text", nullptr},
        {"an extern class beside a function", "import { Numbers, three } from \"./mixed\"\nfn make(): Numbers => Numbers(three())\n",
         "Numbers,", "mixed", "three"},
        {"an expect fn without an actual", "import { onlySharp, two } from \"./caps\"\nfn f(): i32 => two()\n", "onlySharp", "caps", "two"},
    };
    for (const char* t : {"typescript", "python"}) {
        for (const Case& c : cases) {
            EmitResult r = compile(c.src, findTarget(t), &res);
            const std::string tag = std::string("P47 #131: ") + c.what + " on " + t;
            check(r.ok, tag + " compiles" + (r.ok ? "" : " (" + firstErr(r) + ")"));
            check(!has(r.code, c.gone), tag + ": the name is not imported");
            const std::string line = std::string(t) == "python" ? std::string(".") + c.module + " import" : std::string("\"./") + c.module + "\"";
            check(has(r.code, line) == (c.kept != nullptr), tag + (c.kept ? ": the import of the other name stays" : ": the empty import is dropped"));
            if (c.kept) check(has(r.code, c.kept), tag + ": the emitted name is still imported");
        }
        // Every kind a module does emit stays importable: the filter must not eat a union, whose cases it knows too.
        EmitResult u = compile("import { Shape, Circle, three } from \"./mixed\"\nfn f(): Shape => Circle(three())\n", findTarget(t), &res);
        check(u.ok && has(u.code, "three"), std::string("P47 #131: a union and its case import as before on ") + t);
    }
    // A bare import names every name of the module, so it had the same leak on TS.
    EmitResult bare = compile("import \"./caps\"\nfn f(): i32 => two()\n", findTarget("typescript"), &res);
    check(bare.ok && has(bare.code, "import { two } from \"./caps\";"), "P47 #131: a bare import on TS leaves out an expect fn without an actual");
    for (const char* t : {"csharp", "php"}) {
        EmitResult r = compile(cases[2].src, findTarget(t), &res);
        check(r.ok, std::string("P47 #131: the mixed program compiles on ") + t + (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
}

} // namespace

void run_p47() {
    std::cout << "\n[P47 #131 imports name only what a module emits]\n";
    a1UnexportedImports();
}
