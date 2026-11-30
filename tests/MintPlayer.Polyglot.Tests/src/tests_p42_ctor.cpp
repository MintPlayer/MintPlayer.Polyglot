// P42 (issue #83) slice 1, D12: one constructor per class. Lowering used to concatenate every constructor's
// parameters and body into a single `init` (a silent miscompile); sema now refuses the second constructor, and a
// class keeps exactly the one it declares. Tests T5.5 and T5.6 (docs/prd/issue-83-dwg-library/PLAN.md §T).

#include "test_support.hpp"

namespace {

// Lex, parse, check and lower one bare program (no std lib) for C#; `errors` receives the check's verdict.
ir::Module lowerBare(const std::string& src, bool& errors) {
    DiagnosticBag d;
    auto unit = parse(lex(src, d, 1), d);
    mintplayer::polyglot::check(unit, d);
    errors = d.hasErrors();
    return lower(unit, "csharp");
}

const ir::Class* classNamed(const ir::Module& m, const std::string& name) {
    for (const auto& c : m.classes) if (c.name == name) return &c;
    return nullptr;
}

} // namespace

void run_p42_ctor() {
    // ---- T5.5: the diagnostic names both lines; one constructor lowers to exactly its own parameter list ----
    {
        const std::string two =
            "class P {\n"                    // 1
            "  var x: i32\n"                 // 2
            "  constructor() {\n"            // 3
            "    this.x = 0\n"
            "  }\n"
            "  constructor(x: i32) {\n"      // 6
            "    this.x = x\n"
            "  }\n"
            "}\n";
        EmitResult r = compileStd(two, findTarget("csharp"));
        check(!r.ok, "P42 D12: a class with two constructors does not compile");
        bool named = false;
        for (const auto& d : r.diagnostics)
            if (has(d.message, "a class has at most one constructor (line 3); use default parameters, or a named "
                               "`static fn` factory") && d.pos.line == 6)
                named = true;
        check(named, "P42 D12: the second constructor is refused at its own line, naming the first one's line");

        const std::string rec = "record R(x: i32) {\n  constructor(a: i32) {\n  }\n  constructor() {\n  }\n}\n";
        check(has(typeErr(rec), "a class has at most one constructor (line 2)"),
              "P42 D12: a record with two constructors is refused the same way");

        const std::string one =
            "class Q {\n"
            "  var x: i32\n"
            "  var y: i32\n"
            "  constructor(x: i32, y: i32 = 9) {\n"
            "    this.x = x\n"
            "    this.y = y\n"
            "  }\n"
            "}\n"
            "fn main() {\n  let q = Q(1)\n}\n";
        bool errors = true;
        ir::Module m = lowerBare(one, errors);
        check(!errors, "P42 D12: a one-constructor class with a default parameter type-checks");
        const ir::Class* q = classNamed(m, "Q");
        check(q && q->hasInit && q->initParams.size() == 2 && q->initParams[0].name == "x" &&
                  q->initParams[1].name == "y" && !q->initParams[0].defaultValue && q->initParams[1].defaultValue,
              "P42 D12: the constructor lowers to exactly its own parameters (x, y = 9), in order");
        check(q && q->initBody.size() == 2, "P42 D12: ... and exactly its own body (two statements)");
    }

    // ---- T5.6: a subclass without a constructor still runs its base's (no regression) ----------------------
    {
        const std::string inherit =
            "open class A {\n"
            "  var x: i32\n"
            "  constructor() {\n"
            "    this.x = 5\n"
            "  }\n"
            "}\n"
            "class B : A {\n"
            "  fn twice(): i32 => this.x * 2\n"
            "}\n"
            "fn main() {\n  let b = B()\n}\n";
        bool errors = true;
        ir::Module m = lowerBare(inherit, errors);
        check(!errors, "P42 D12: a subclass without a constructor type-checks");
        const ir::Class* b = classNamed(m, "B");
        check(b && !b->hasInit && b->baseHasInit,
              "P42 D12: the constructor-less subclass declares none and chains to its base's");
        for (const char* t : {"csharp", "typescript", "python", "php"}) {
            EmitResult r = compileStd(inherit, findTarget(t));
            check(r.ok, std::string("P42 D12: the constructor-less subclass compiles on ") + t);
        }
    }
}
