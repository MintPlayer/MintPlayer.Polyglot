// P42 (issue #83) slice 5, R4 (D11): `super.m(…)`, `super.p` and `super.p = v`, and the open/override computed
// properties they need. T4.11 (docs/prd/issue-83-dwg-library/PLAN.md §T): the per-target spellings of a base call,
// a base read and a base write (C# `base.`, TS `super.`, Python the two-argument `super(C, self)` and
// `super(C, C).p.fset(self, v)`, PHP `parent::`), the property modifiers, and the compound write a target without
// native compound assignment expands. The runtime behaviour is the conformance programs super_*.pg; the
// refusals are tests/refusals/fixtures/super_*.pg and property_override_*.pg.

#include "test_support.hpp"

namespace {

// A base with an open method and an open read-write property; an override of each that reaches the base.
const char* kReadWrite =
    "open class Entity {\n"
    "  var stored: i32 = 0\n"
    "  open fn describe(n: i32): string => \"e${n}\"\n"
    "  open var flags: i32 {\n"
    "    get => this.stored\n"
    "    set(v) { this.stored = v }\n"
    "  }\n"
    "}\n"
    "class Line : Entity {\n"
    "  override fn describe(n: i32): string => super.describe(n + 1) + \"!\"\n"
    "  override var flags: i32 {\n"
    "    get => super.flags | 4\n"
    "    set(v) { super.flags = v }\n"
    "  }\n"
    "  fn bump() {\n"
    "    super.flags += 10\n"
    "  }\n"
    "}\n";

// The same without a setter, for PHP (no property setters).
const char* kReadOnly =
    "open class Entity {\n"
    "  var stored: i32 = 0\n"
    "  open fn describe(n: i32): string => \"e${n}\"\n"
    "  open var flags: i32 {\n"
    "    get => this.stored\n"
    "  }\n"
    "}\n"
    "class Line : Entity {\n"
    "  override fn describe(n: i32): string => super.describe(n + 1) + \"!\"\n"
    "  override var flags: i32 {\n"
    "    get => super.flags | 4\n"
    "  }\n"
    "}\n"
    "class Plain : Entity {\n"
    "  fn hello(): i32 => 1\n"
    "}\n"
    "fn readPlain(p: Plain): i32 => p.flags\n";

std::string diagText(const EmitResult& r) {
    std::string s;
    for (const auto& d : r.diagnostics) s += "; " + d.message;
    return s;
}

} // namespace

void run_p42_super() {
    // ---- C#: `base.`, native compound assignment, virtual/override on the property ----
    {
        EmitResult cs = compileStd(kReadWrite, findTarget("csharp"));
        check(cs.ok, "P42 R4: super call/read/write compiles on C#" + diagText(cs));
        check(has(cs.code, "base.describe(n + 1)"), "P42 R4: C# spells a base call `base.m(…)`");
        check(has(cs.code, "base.flags | 4"), "P42 R4: C# spells a base read `base.p`");
        check(has(cs.code, "base.flags = v;"), "P42 R4: C# spells a base write `base.p = v;`");
        check(has(cs.code, "base.flags += 10;"), "P42 R4: C# keeps the compound base write native (`base.p += 10;`)");
        check(has(cs.code, "public virtual int flags") && has(cs.code, "public override int flags"),
              "P42 slice 5: C# marks the open property `virtual` and its override `override`");
        check(has(cs.code, "public virtual string describe(") && has(cs.code, "public override string describe("),
              "P42 R4: the method modifiers are unchanged");
    }

    // ---- TS: `super.`, compound expanded, `override` on both accessors (noImplicitOverride) ----
    {
        EmitResult ts = compileStd(kReadWrite, findTarget("typescript"));
        check(ts.ok, "P42 R4: super call/read/write compiles on TS" + diagText(ts));
        check(has(ts.code, "super.describe(") && has(ts.code, "super.flags | 4"),
              "P42 R4: TS spells a base call and a base read through `super.`");
        check(has(ts.code, "super.flags = v;"), "P42 R4: TS spells a base write `super.p = v;`");
        check(!has(ts.code, "super.flags +=") && has(ts.code, "super.flags + 10"),
              "P42 R4: TS expands the compound base write through the base getter");
        check(has(ts.code, "override get flags()") && has(ts.code, "override set flags("),
              "P42 slice 5: TS marks both accessors of the override `override`");
        check(!has(ts.code, "override get stored"), "P42 slice 5: a plain field gets no `override`");
    }

    // ---- Python: the two-argument super, the property's fset for a write ----
    {
        EmitResult py = compileStd(kReadWrite, findTarget("python"));
        check(py.ok, "P42 R4: super call/read/write compiles on Python" + diagText(py));
        check(has(py.code, "super(Line, self).describe("), "P42 R4: Python spells a base call `super(C, self).m(…)`");
        check(has(py.code, "super(Line, self).flags | 4"), "P42 R4: Python spells a base read `super(C, self).p`");
        check(has(py.code, "super(Line, Line).flags.fset(self, v)"),
              "P42 R4: Python spells a base write through the base property's setter (S6)");
        check(has(py.code, "super(Line, self).flags + 10") && !has(py.code, "super(Line, self).flags +="),
              "P42 R4: Python expands the compound base write into a read and a setter call");
        check(!has(py.code, "super()."), "P42 R4: Python never emits the zero-argument super() (S6)");
    }

    // ---- PHP: parent::, the getter method, and an inherited property read on a subclass receiver ----
    {
        EmitResult php = compileStd(kReadOnly, findTarget("php"));
        check(php.ok, "P42 R4: super call/read compiles on PHP" + diagText(php));
        check(has(php.code, "parent::describe("), "P42 R4: PHP spells a base call `parent::m(…)`");
        check(has(php.code, "parent::flags()"), "P42 R4: PHP reads a base property through its getter method");
        check(has(php.code, "$p->flags()"),
              "P42 slice 5: PHP reads a property inherited up the chain through the getter method, not a field");

        EmitResult refused = compileStd(kReadWrite, findTarget("php"));
        check(!refused.ok, "P42 R4: PHP refuses the program with a property setter (its existing gate)");
    }

    // ---- the IR: `super` is the receiver only, never a value; the Core compares no target name ----
    {
        EmitResult bare = compileStd("open class A {\n  fn g(): i32 => 1\n}\nclass B : A {\n  fn f(): i32 {\n"
                                     "    let s = super\n    return 1\n  }\n}\n",
                                     findTarget("csharp"));
        check(!bare.ok && has(diagText(bare), "'super' is not a value"), "P42 R4: a bare `super` is refused in sema");
    }
}
