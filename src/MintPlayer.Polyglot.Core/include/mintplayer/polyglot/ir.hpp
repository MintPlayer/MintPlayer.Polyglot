#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "mintplayer/polyglot/ast.hpp" // SourcePos, TypeRef

// The high-level, typed, tree-shaped IR (PRD §4.2). This is the contract the backends consume — produced
// from the AST by the lowering pass (lower.hpp) after semantic analysis. It is deliberately NOT SSA and
// NOT a lowest-common-denominator form: it keeps loops, names and structure so backends can emit readable
// code, and it carries resolved decisions the parser/AST don't (every expression's type; whether a call is
// the `print` intrinsic; whether a function is the program entry point). Sugar is desugared into a small
// set of core nodes here so each backend handles fewer shapes.
//
// Nodes are a tagged class hierarchy: a `kind` discriminator for fast dispatch, with each concrete node
// holding exactly its own fields. Consumers switch on `kind` and static_cast. The IR widens with the
// surface in P5 (records/classes/match/...); this is the MVP-subset core.

namespace mintplayer::polyglot::ir {

using Type = TypeRef; // the IR reuses the resolved semantic type

// The `originModule` sentinel for embedded std/core/lib declarations — the PRELUDE. Every declaration kind
// carries `originModule`; templates read the fact as `decl.isPrelude` (P40 §0), and the reachability pass
// (reachability.hpp) prunes prelude declarations that nothing reaches.
inline constexpr const char kPreludeOrigin[] = "<prelude>";
inline bool isPreludeOrigin(const std::string& origin) { return origin == kPreludeOrigin; }

// P42 D21: on a per-file-prelude target (manifest `preludePerFile`), a non-core std module's declarations leave
// the prelude for a shared output file of their own, and carry the module's logical name (`std.io`,
// `std.encoding.cp932`) as their origin. A user module's origin is a canonical path, so it never matches.
inline bool isStdOrigin(const std::string& origin) {
    return origin.rfind("std.", 0) == 0 && origin.find_first_of("/\\") == std::string::npos;
}

// ---- expressions ----
enum class ExprKind { Int, Float, Bool, Str, Char, Null, Var, This, Unary, Await, Binary, Cast, Call, MethodCall, Member, New, MakeCase, Match, Lambda, Extern, Index, ListLit, Tuple, Bound, Interp, Cond, With, IsTest, AsCast, NullAssert };

struct Expr {
    ExprKind kind;
    SourcePos pos;
    Type type;
    virtual ~Expr() = default;
protected:
    Expr(ExprKind k, SourcePos p, Type t) : kind(k), pos(p), type(std::move(t)) {}
};
using ExprPtr = std::unique_ptr<Expr>;

struct IntLit : Expr {
    std::string text;
    IntLit(SourcePos p, Type t, std::string s) : Expr(ExprKind::Int, p, std::move(t)), text(std::move(s)) {}
};
struct FloatLit : Expr {
    std::string text;
    FloatLit(SourcePos p, Type t, std::string s) : Expr(ExprKind::Float, p, std::move(t)), text(std::move(s)) {}
};
struct BoolLit : Expr {
    bool value;
    BoolLit(SourcePos p, Type t, bool v) : Expr(ExprKind::Bool, p, std::move(t)), value(v) {}
};
struct StrLit : Expr {
    std::string value;
    StrLit(SourcePos p, Type t, std::string v) : Expr(ExprKind::Str, p, std::move(t)), value(std::move(v)) {}
};
struct CharLit : Expr { // a char literal `'A'`: C# `'A'` (char), TS `"A"` (string — TS has no char type)
    std::string value;
    CharLit(SourcePos p, Type t, std::string v) : Expr(ExprKind::Char, p, std::move(t)), value(std::move(v)) {}
};
struct NullLit : Expr { // the `null` literal (C# `null` / TS `null`)
    explicit NullLit(SourcePos p, Type t) : Expr(ExprKind::Null, p, std::move(t)) {}
};
struct Interp : Expr { // interpolated string: `chunks` (N+1 literal pieces) interleaved with `holes` (N exprs)
    std::vector<std::string> chunks;
    std::vector<ExprPtr> holes;
    Interp(SourcePos p, Type t) : Expr(ExprKind::Interp, p, std::move(t)) {}
};
struct Cond : Expr { // `if c { a } else { b }` as a value -> ternary `c ? a : b`
    ExprPtr cond, then, els;
    Cond(SourcePos p, Type t, ExprPtr c, ExprPtr a, ExprPtr b)
        : Expr(ExprKind::Cond, p, std::move(t)), cond(std::move(c)), then(std::move(a)), els(std::move(b)) {}
};
struct Var : Expr { // reference to a local or parameter
    std::string name;
    // Capture analysis (P25 §4.18): this reference is to a variable boxed into a shared cell (its declaration
    // is `needsCell`). A value-capture target (Python cell object) reads/writes through the cell; a
    // native-by-reference target (C#/TS) ignores it and emits the plain name. Node-local, like `lhsIsRecord`.
    bool throughCell = false;
    // P40 review r5 (part 2): a read of a MODULE value inside a lambda. A lambda runs when it is called, so it
    // must see the value as it is then; a target whose closures capture by value at creation (PHP arrow fns)
    // reads it live through `node.liveModuleRead` (PHP `$GLOBALS['x']`). Elsewhere a plain name already is.
    bool liveModuleRead = false;
    // P43 D18: a read of a MODULE value — the file of the module declaring it (`node.moduleClass` spells that
    // module's class on a target with a module layout). 0 = a local or a parameter.
    int declFile = 0;
    std::string moduleClass; // stamped from declFile before emit (stampModuleClasses); empty = none
    // P44 D8 (issue #104): some lambda assigns this variable, so a call can change it between two reads, and the
    // language never narrows it (SPEC §4, narrowing). Capture analysis stamps every read of such a variable.
    bool assignedInLambda = false;
    Var(SourcePos p, Type t, std::string n) : Expr(ExprKind::Var, p, std::move(t)), name(std::move(n)) {}
};
struct This : Expr {
    // Lowering-precomputed fact (P19): inside an operator method's body. Target-neutral; only the C#
    // static-operator declaration shape consumes it (`this` -> the `lhs` first operand).
    bool insideOperator = false;
    // P37 C5: inside a user `eq` operator body. C# ignores it (eq emits as instance `override Equals`,
    // `this` stays); TS consumes it (eq emits as the static null-tolerant `T.eq(lhs, rhs)` -> `lhs`).
    bool insideEqOperator = false;
    // P42 D11 (slice 5): `super` as the receiver of a member call or read (`super.m(…)`, `super.p`) or of a
    // property write (`super.p = v`). Lowered as a `this` so every IR walker treats it as the receiver it is
    // (captures, purity); the emitter never prints it bare — a Member/MethodCall over it, or an Assign to such a
    // Member, routes to the SuperMember/SuperCall/SuperMemberSet rule, so a plugin without those rules is
    // refused at load instead of silently emitting `this.m()`. `enclosingClass` is the class whose body holds
    // the `super` (Python's two-argument `super(C, self)`, which also works inside a hoisted lambda).
    bool isSuper = false;
    std::string enclosingClass;
    explicit This(SourcePos p, Type t) : Expr(ExprKind::This, p, std::move(t)) {}
};
struct Unary : Expr {
    std::string op;
    ExprPtr operand;
    // P37 C (#62): the operand is a user type — method-form targets route `-`/`~` to its declared
    // neg/bnot operator (`T.neg(v)` on TS) instead of emitting a native unary.
    bool operandIsUserType = false;
    // P43 D10 (#94): the type that declares the operator, when it is not the operand's own type — a bounded type
    // parameter's class bound. Empty = the operand's type. Static-on-type dispatch names this owner.
    std::string opOwner;
    Unary(SourcePos p, Type t, std::string o, ExprPtr e) : Expr(ExprKind::Unary, p, std::move(t)), op(std::move(o)), operand(std::move(e)) {}
};
struct Await : Expr { // `await e` — only inside an async fn; `type` is the unwrapped result (identity in v1)
    ExprPtr operand;
    Await(SourcePos p, Type t, ExprPtr e) : Expr(ExprKind::Await, p, std::move(t)), operand(std::move(e)) {}
};
struct Binary : Expr {
    std::string op;
    ExprPtr lhs, rhs;
    // Module facts precomputed in lowering (P19), keeping the emit layer node-local: the lhs type is a
    // user record (structural `==` -> `.equals` on TS) / any named non-scalar type (operator-overload
    // dispatch on targets without native operators).
    bool lhsIsRecord = false;
    bool lhsIsUserType = false;
    std::string opOwner; // P43 D10: the operator's declaring type when not the lhs type (see Unary::opOwner)
    // Equality model (#49/#57): the lhs type is a union (structural `==` over its cases, like a record), and
    // the lhs type declares a user `operator fn eq` — which wins over the default structural/reference
    // equality on every target (TS/Py/PHP call `.eq(...)`; C# emits the user eq as `override Equals`).
    bool lhsIsUnion = false;
    bool lhsHasUserEq = false;
    // P45 (issue #120): an operand's type is nullable, so a rule that calls into the left operand (`.equals`, a user
    // `eq`) must answer for a null itself: two nulls are equal, a null and a value are not.
    bool operandsMayBeNull = false;
    // P40 review r4 #9: the left operand is a variable and the right operand may have side effects, on a
    // target that reads a variable operand late (BackendSpec::operandSnapshot) — the emitter snapshots it.
    bool snapshotLhs = false;
    Binary(SourcePos p, Type t, std::string o, ExprPtr l, ExprPtr r)
        : Expr(ExprKind::Binary, p, std::move(t)), op(std::move(o)), lhs(std::move(l)), rhs(std::move(r)) {}
};
struct Cast : Expr { // numeric conversion: the result type is `type`, the source is `operand->type`
    ExprPtr operand;
    // P37 C: non-empty = a USER explicit conversion (`operator fn explicit(): T`): method-form targets
    // rewrite this cast site to `operand.to<T>()`; C# keeps its native cast (its `explicit operator`
    // declaration makes `(T)v` legal). Empty = the ordinary numeric conversion.
    std::string convMethod;
    // P45 D1 (issue #112): the author wrote this cast; lowering builds others of its own. An explicit `(f32)` rounds
    // on every target, also from an f32, whose arithmetic the non-C# targets hold in a double.
    bool explicitCast = false;
    Cast(SourcePos p, Type t, ExprPtr o) : Expr(ExprKind::Cast, p, std::move(t)), operand(std::move(o)) {}
};
// P37 B: `x is T` — a runtime type test over a class/record hierarchy; type bool. Pure predicate: an
// `if`-condition binding form is desugared in lowering (hoisted `AsCast` Let + null check), so every
// target emits its native test (C# `is`, TS/PHP `instanceof`, Python `isinstance`).
struct IsTest : Expr {
    ExprPtr operand;
    Type testType;
    IsTest(SourcePos p, Type t, ExprPtr o, Type tt)
        : Expr(ExprKind::IsTest, p, std::move(t)), operand(std::move(o)), testType(std::move(tt)) {}
};
// P37 B: `x as T` — checked conversion; `type` is T with `nullable=true`, null on failure, NEVER throws
// (M1: a runtime guard on TS/Python/PHP — never a bare TS `as` assertion). Targets that re-evaluate the
// operand in their guard bind `tempName` inline when the operand isn't a simple var (the `With` pattern):
// TS an IIFE parameter, Python a walrus, PHP an assignment expression; C# `as` never needs it.
struct AsCast : Expr {
    ExprPtr operand;
    Type castType;
    bool operandIsSimple = true;
    std::string tempName; // set iff !operandIsSimple
    AsCast(SourcePos p, Type t, ExprPtr o, Type ct)
        : Expr(ExprKind::AsCast, p, std::move(t)), operand(std::move(o)), castType(std::move(ct)) {}
};
// P40 A4: `x!` on a NULLABLE operand — the value when it is non-null, else a throw carrying the source site.
// `type` is the operand's type made non-nullable. Every target evaluates `operand` once and the form is
// valid as an assignment target (`box.next!.v += 1`). The site (`m.pg:L:C`) is Core-owned — rules read it
// as `node.where` and the full text as `node.message`, so the message is identical on every target.
// A null `operand` is the bare FAIL form (`isFail`): the None arm of a lowered `opt!` on `Option<T>` (D12)
// — a throw in expression position, which every target spells natively (C# switch-arm throw, TS helper
// call returning never, Python helper call, PHP throw expression). `!` on a NON-nullable operand never
// reaches the IR (it lowers to the bare operand). Targets whose check re-reads the operand bind
// `tempName` inline when it is not a simple variable (Python's walrus — the AsCast pattern).
struct NullAssert : Expr {
    ExprPtr operand; // null = the fail form
    bool operandIsSimple = true;
    std::string tempName; // set iff !operandIsSimple
    NullAssert(SourcePos p, Type t, ExprPtr o) : Expr(ExprKind::NullAssert, p, std::move(t)), operand(std::move(o)) {}
};
struct Extern : Expr { // `extern("…")`: raw target code emitted verbatim (the FFI hatch)
    std::string code;
    // P40 §0: manifest prelude keys this text needs (a std binding's `requires`); emitting it records them,
    // so the helper lands in the file exactly when the text does. Empty for user-written `extern(...)`.
    std::vector<std::string> preludeKeys;
    Extern(SourcePos p, Type t, std::string c) : Expr(ExprKind::Extern, p, std::move(t)), code(std::move(c)) {}
};
struct Call : Expr { // resolved direct call; `isPrint` marks the `print` intrinsic
    std::string callee;        // source name — C# uses this (native overloading)
    std::string mangledCallee; // resolved overload's per-target name — TS uses this (== callee if unique)
    std::string linkCallee;    // P40 review r3 2(e): the resolved overload's link name (C#); empty = callee
    bool isPrint = false;
    bool isFree = false;       // a top-level free function (C# qualifies as `Program.callee`); not a local value
    // P43 D18: a free call or reference — the file of the module declaring the callee; `node.moduleClass` spells
    // that module's class on a target with a module layout. 0 = none.
    int declFile = 0;
    std::string moduleClass; // stamped from declFile before emit (stampModuleClasses); empty = none
    // P40 review r4 item 20: a REFERENCE to the function as a value (`apply(five)`), not a call — no args; rules
    // read `node.isRef` (C#/TS/Python print the resolved name, PHP the first-class callable `five(...)`).
    bool isRef = false;
    std::vector<ExprPtr> args;
    std::vector<Type> typeArgs; // P40 A4: explicit call-site type args `f<T>(…)` (empty = inferred); `node.typeArgs`
    // P40 review r3 2(a): a callee that is not a name — `adder(1)(4)`, `fs[0](4)`, `(if c {f} else {g})(4)`,
    // an immediately-invoked lambda. Non-null = the callee value expression (callee/mangledCallee are empty);
    // rules read `node.hasCalleeExpr` / `node.calleeKind` and emit it as `node.calleeExpr` (side "recv").
    ExprPtr calleeExpr;
    Call(SourcePos p, Type t, std::string c, bool print) : Expr(ExprKind::Call, p, std::move(t)), callee(std::move(c)), isPrint(print) {}
};
struct MethodCall : Expr { // `object.method(args)` — or a static call `Type.method(args)` when staticType set
    ExprPtr object;            // null for a static call
    std::string method;
    std::string staticType;    // non-empty = static call `staticType.method(args)` (object is null)
    std::vector<ExprPtr> args;
    bool isExtension = false; // resolved to an extension fn: C# keeps `obj.m(args)`, TS emits `m(obj, args)`
    // P40 review r6: the extension's name as a FREE function (`node.freeName`), when its plain name is shared by
    // another extension or by a top-level function, value or type — on a target where an extension is a free
    // function in the module scope (TS/Python/PHP) both would be one name. Empty = `method`.
    std::string freeName;
    // P43 D18: the extension's name as a member of its module class on a target whose extension methods overload by
    // receiver (C#, `node.memberName`): renamed like `freeName` only when a value, type or function shares the name.
    // Empty = `method`.
    std::string memberName;
    // P43 D18: an extension call — the file of the module declaring the extension; `node.moduleClass` spells that
    // module's class on a target with a module layout (C# calls it statically through it). 0 = none.
    int declFile = 0;
    std::string moduleClass; // stamped from declFile before emit (stampModuleClasses); empty = none
    MethodCall(SourcePos p, Type t, ExprPtr o, std::string m)
        : Expr(ExprKind::MethodCall, p, std::move(t)), object(std::move(o)), method(std::move(m)) {}
};
struct Member : Expr { // field / property access `object.field` — or a static member `staticType.field`
    ExprPtr object;            // null for a static member access
    std::string field;
    std::string staticType;    // non-empty = static access `staticType.field` (object is null)
    bool nullSafe = false;
    // P40 review r5 item 20: a `?.` read yields the target's second absent form where it has one (JS
    // `undefined`); the emitter wraps it in the spec's absentNormalize unless this consumer (see ir::Bound) folds
    // every absent form on the target.
    std::string absentConsumer;
    // The accessed member is a computed property (a getter). Native-property targets (C#/TS/Python) ignore
    // this and emit a plain field access; a target that emulates properties as methods (PHP) emits a call
    // `recv->field()`. A target-neutral fact stamped at lowering from the receiver type's members.
    bool isProperty = false;
    // A static access that names a class's static FIELD (not an enum case or a method): its mutability and
    // whether its initializer is a literal (ClassField::initIsLiteral). A target that stores constants and
    // static variables differently (PHP `K::X` vs `K::$X`) picks the spelling from these.
    bool staticField = false;
    bool staticFieldMutable = false;
    bool staticFieldInitIsLiteral = false;
    // P44 D8 (issue #104): an instance read of a field nothing can reassign — a record's field (records are
    // immutable) or a class's `let` field, own or inherited. Never a computed property: a getter may read state
    // a call changes.
    bool fieldImmutable = false;
    Member(SourcePos p, Type t, ExprPtr o, std::string f, bool ns)
        : Expr(ExprKind::Member, p, std::move(t)), object(std::move(o)), field(std::move(f)), nullSafe(ns) {}
};
struct New : Expr { // construction `Type(args)` or `Type<TypeArgs>(args)`
    std::string typeName;
    std::vector<Type> typeArgs; // explicit construction type args, e.g. `Box<i32>(7)` (empty = none)
    std::vector<ExprPtr> args;
    New(SourcePos p, Type t, std::string n) : Expr(ExprKind::New, p, std::move(t)), typeName(std::move(n)) {}
};

struct Index : Expr { // element access `receiver[a]` or multi-arg indexer `receiver[a, b]`
    ExprPtr receiver;
    std::vector<ExprPtr> indices; // 1+ subscript args in source order; single-arg (`List[i]`) is the hot path
    // Precomputed in lowering (P19): the receiver's type declares an `operator fn get` — a target without
    // `[]` overloading (TS) emits `recv.get(a, b)` instead of a subscription.
    bool receiverHasIndexer = false;
    // P45 D15 (issue #113): "list" (`List<T>`) or "array" (`T[]`) when the target's own subscript does not throw outside
    // 0..count, so the Index rule must check (BackendSpec::indexCheck "rule"); "" when nothing is left to check.
    std::string elementCheck;
    bool elementNeverNull = false; // the element type has no null, so a null read can only mean a missing element
    // Something is stored through this element (`xs[i].n = v`, a bound member whose template may write): the read must
    // stay a form the target can write through. PHP refuses `(a ?? b)->n = v` but takes `f()->n = v`.
    bool storedThrough = false;
    bool operandsRepeatable = false; // receiver and index are plain names or literals: a rule may read them twice
    Index(SourcePos p, Type t, ExprPtr r)
        : Expr(ExprKind::Index, p, std::move(t)), receiver(std::move(r)) {}
};
struct ListLit : Expr { // list literal `[a, b, c]`; `elem` is the element type T (type is List<T>)
    Type elem;
    std::vector<ExprPtr> elements;
    ListLit(SourcePos p, Type t, Type e) : Expr(ExprKind::ListLit, p, std::move(t)), elem(std::move(e)) {}
};
struct Tuple : Expr { // tuple literal `(a, b)`: C# ValueTuple, TS array `[a, b]`
    std::vector<ExprPtr> elements;
    Tuple(SourcePos p, Type t) : Expr(ExprKind::Tuple, p, std::move(t)) {}
};
struct WithField { std::string name; ExprPtr value; }; // one `name = value` override of a `with`-copy
struct With : Expr { // record copy `base with { f = v, … }`: C# native `with`; TS/Python rebuild via the ctor
    ExprPtr base;
    std::vector<WithField> fields; // the overridden fields (others copied from base) — C#'s native form
    // The ctor-rebuild, precomputed in lowering (P19): the record's fields in declaration (ctor) order,
    // each the override expression or a `<base>.field` read. A non-simple base is bound once to `tempName`
    // for single evaluation (TS IIFE / Python lambda) and the reads reference it; a simple (Var) base is
    // read directly and `tempName` is empty.
    std::vector<ExprPtr> ctorArgs;
    std::string tempName;
    bool baseIsSimple = false;
    With(SourcePos p, Type t, ExprPtr b) : Expr(ExprKind::With, p, std::move(t)), base(std::move(b)) {}
};
// A bound call/access: a portable std method/property resolved to THE ACTIVE TARGET's FFI template
// (lowering knows the target and picks its arm — P19 slice 9; the per-target triple is gone). The backend
// substitutes `$this`->receiver and `$0`,`$1`,…->args. A `$this = …` template emits a receiver assignment
// (e.g. List.clear -> TS `xxx = []`). See ast::TargetBinding.
struct Bound : Expr {
    ExprPtr receiver;
    std::vector<ExprPtr> args;
    std::string tmpl; // the active target's template ("" only when the pre-lowering refusal was bypassed)
    std::vector<std::string> preludeKeys; // P40 §0: the binding's manifest prelude keys (see ir::Extern)
    // P40 review A1 / r4 item 16: the absence-testing consumer this bound's value flows straight into —
    // "coalesce" (`??` left operand), "nullAssert" (`x!`), "nullSafe" (a `?.` receiver), or "" (none). The
    // emitter drops the template's absent normalization when the target lists that consumer as one that
    // folds every absent form (BackendSpec::absentFoldedBy).
    std::string absentConsumer;
    Bound(SourcePos p, Type t) : Expr(ExprKind::Bound, p, std::move(t)) {}
};

struct MakeCaseField { // a field of a union-case construction
    std::string name;
    ExprPtr value;
};
struct MakeCase : Expr { // union-case construction: C# `new Case(...)`, TS `{ tag: "Case", ... }`
    std::string unionName;
    std::string caseName;
    std::vector<MakeCaseField> fields;
    // P46 D5 (#126): the value of a `match` or `if` arm (set in lowering). TS merges the object literals of several arms
    // into one shape with optional payload fields, and infers a type parameter as `T | undefined` from it.
    bool isArm = false;
    MakeCase(SourcePos p, Type t, std::string u, std::string c)
        : Expr(ExprKind::MakeCase, p, std::move(t)), unionName(std::move(u)), caseName(std::move(c)) {}
};

// match patterns
enum class PatternKind { Wildcard, Literal, Binding, EnumCase, Ctor, TypeTest };
struct Binder { // one sub-slot of a constructor pattern, in declaration order (issue #43)
    std::string field;    // the case field this slot matches (declared field name)
    std::string binding;  // Binding slot: the bound name; empty when this slot is a literal or wildcard
    ExprPtr literal;       // Literal slot: the constant this slot must equal (null otherwise) — `Leaf(0)`
    // A slot with neither binding nor literal is a wildcard (`Leaf(_)`): matches anything, binds nothing.
};
struct Pattern {
    PatternKind kind = PatternKind::Wildcard;
    std::string binding;            // Binding: the bound name
    ExprPtr literal;                // Literal: the constant
    std::string enumType, enumCase; // EnumCase: Type.Case
    std::string ctorCase;           // Ctor: the union case name
    std::vector<Binder> binders;    // Ctor: field -> binding (in declared order)
    Type testType;                  // TypeTest: the runtime type tested (`d: Disk` -> C# `Disk d`, else instanceof/isinstance) (#38)
};
struct MatchArm {
    Pattern pattern;
    ExprPtr guard; // optional
    ExprPtr body;
};
struct Match : Expr {
    ExprPtr scrutinee;
    std::vector<MatchArm> arms;
    // Precomputed in lowering (P19): some arm is an unguarded wildcard/binding, or (P43) unguarded `true` and `false`
    // arms cover a bool, which C# also sees as exhaustive (its `_ => throw` would be CS8510). Sema guarantees
    // exhaustiveness, but C# can't prove it for enums — without a catch-all, the C# rule appends an
    // unreachable `_ => throw` default so the switch expression compiles without CS8524.
    bool hasCatchAll = false;
    // The match is the whole statement (its value is discarded), so its arms are void/side-effecting.
    // C# then needs a switch STATEMENT, not a switch expression (which can't have void arms and isn't a
    // statement — CS0201/CS0029); the other targets' IIFE works in either position (issue #52).
    bool isStatement = false;
    Match(SourcePos p, Type t, ExprPtr s) : Expr(ExprKind::Match, p, std::move(t)), scrutinee(std::move(s)) {}
};

// ---- statements ----
enum class StmtKind { Let, Assign, IndexAssign, ExprStmt, If, While, For, Return, Break, Continue, Yield, Throw, Try, Use, LocalFunc };

struct Stmt {
    StmtKind kind;
    SourcePos pos;
    virtual ~Stmt() = default;
protected:
    Stmt(StmtKind k, SourcePos p) : kind(k), pos(p) {}
};
using StmtPtr = std::unique_ptr<Stmt>;

struct Let : Stmt {
    std::string name;
    bool isMutable;
    Type type;
    ExprPtr init;
    // Capture analysis (P25 §4.18): this local is captured by a lambda, and `needsCell` means at least one
    // capture requires a shared mutable binding (mutated through the closure, or reassigned while a closure
    // holds it) — so a value-capture target allocates a cell here instead of a plain variable.
    bool captured = false;
    bool needsCell = false;
    // The source carried an explicit annotation (wave-2 G-library): the checker STAMPS the initializer's
    // type from the annotation (bare union cases, list literals), so comparing declared-vs-initializer
    // types can no longer tell that the annotation added information — this flag preserves the fact.
    bool declExplicit = false;
    // P43 D4: an `if x is T name` binding hoisted directly above its `if` (lowerIfCond). Polyglot scopes `name` to
    // that `if`, but every target declares it in the enclosing block, so the scope legalizer treats it as an
    // escaping binder (renamed when the enclosing block also declares the name, or when it shadows a live one).
    bool scopedToNext = false;
    // `let (a, b) = t` destructuring targets (empty = an ordinary single-name let). Emitted via the
    // per-target TupleLet rule: C# `var (a,b)=`, TS `const [a,b]=`, Python `a, b =`, PHP `[$a,$b]=` (#39b).
    std::vector<std::string> tupleNames;
    Let(SourcePos p, std::string n, bool m, Type t, ExprPtr i)
        : Stmt(StmtKind::Let, p), name(std::move(n)), isMutable(m), type(std::move(t)), init(std::move(i)) {}
};
struct Assign : Stmt {
    ExprPtr target;
    std::string op;
    ExprPtr value;
    // Capture analysis (P25 §4.18): the assignment target is a variable boxed into a shared cell — a
    // value-capture target writes through the cell (mirrors ir::Var.throughCell for the write side).
    bool targetThroughCell = false;
    // P40: non-empty = lowering EXPANDED a source compound `t op= v` into this `t = t op v` (op "=", value a
    // Binary whose lhs re-reads the target), so the Binary rule's §3.C masking/division/concat applies. The
    // emitter folds it back to `t op= v` only when that rule rendered the plain infix `t op v`.
    std::string compoundOp;
    // P40 review r4 #9: never fold back to the native `op=` — its value may have side effects and the target
    // reads a native compound's slot only after evaluating the value (BackendSpec::operandSnapshot).
    bool keepExpanded = false;
    Assign(SourcePos p, ExprPtr t, std::string o, ExprPtr v)
        : Stmt(StmtKind::Assign, p), target(std::move(t)), op(std::move(o)), value(std::move(v)) {}
};
// A write through a USER indexer `recv[a, b] = v` (issue #40). Kept distinct from Assign so each target
// renders it its own way: C# native `recv[a, b] = v` (paired into the merged `this[...]{get;set;}`),
// while targets that emulate operators as methods call `recv.set(a, b, v)`. A plain collection write
// (`xs[i] = v`, no user indexer) stays an ordinary Assign — only a user-indexer receiver lowers here.
struct IndexAssign : Stmt {
    ExprPtr receiver;
    std::vector<ExprPtr> indices;
    ExprPtr value;
    std::string elementCheck; // P45 D15 (issue #113): "list" or "array", a store the rule must check; "" = a user indexer
    IndexAssign(SourcePos p) : Stmt(StmtKind::IndexAssign, p) {}
};
struct ExprStmt : Stmt {
    ExprPtr expr;
    // P40 review r4 item 18: the expression produces a value that is thrown away and is not an invocation,
    // construction or await (`s.len()` bound to a property read, a map lookup, a union-case literal) — a target
    // that admits only statement expressions spells it with its discard form (BackendSpec::exprStmtDiscardPrefix).
    bool discard = false;
    ExprStmt(SourcePos p, ExprPtr e) : Stmt(StmtKind::ExprStmt, p), expr(std::move(e)) {}
};
struct If : Stmt {
    ExprPtr cond;
    std::vector<StmtPtr> thenBody, elseBody;
    bool hasElse = false;
    If(SourcePos p, ExprPtr c) : Stmt(StmtKind::If, p), cond(std::move(c)) {}
};
struct While : Stmt {
    ExprPtr cond;
    std::vector<StmtPtr> body;
    bool isDoWhile = false; // a post-tested `do { … } while (cond)` loop (#39a)
    While(SourcePos p, ExprPtr c) : Stmt(StmtKind::While, p), cond(std::move(c)) {}
};
struct For : Stmt { // `for binding in <seq>`: either an integer range or an arbitrary iterable
    std::string binding;
    std::vector<std::string> tupleBindings; // non-empty: `for (a, b) in …` destructuring (binding unused)
    bool isRange = false;
    ExprPtr rangeStart, rangeEnd; // range form: bounds
    bool inclusive = false;       // range form: `..=` (true) vs `..` (false)
    // P40 D7 — bounds are evaluated ONCE. `rangeEndSimple` (like With::baseIsSimple): the end bound cannot
    // change, so the condition re-reads it (`i < n`, readable). Otherwise the rule hoists it into `rangeEndTemp`
    // alongside the binding (C# `for (int i = s, __end0 = e; …)`, TS `let`, PHP comma init) and `rangeType` —
    // the widened loop-variable type sema chose — spells the declaration where a target needs it.
    bool rangeEndSimple = true;
    bool inclusiveMayWrap = false; // P40 review B6: `..=` whose end may be the loop type's max (stmt.inclusiveMayWrap)
    std::string rangeEndTemp;
    Type rangeType;
    ExprPtr iterable;             // iterable form: the sequence expression
    std::vector<StmtPtr> body;
    // Capture analysis (P25 §4.18): the loop binding is captured by a lambda created in the body. `needsCell`
    // means the cell is allocated **per iteration** (inside the loop body), so each closure closes over its
    // own binding — matching C#/JS `let`/`foreach` per-iteration semantics (`() => i` over 1..=3 → 1,2,3).
    bool captured = false;
    bool needsCell = false;
    For(SourcePos p, std::string b) : Stmt(StmtKind::For, p), binding(std::move(b)) {}
};
struct Return : Stmt {
    ExprPtr value; // may be null
    Return(SourcePos p, ExprPtr v) : Stmt(StmtKind::Return, p), value(std::move(v)) {}
};
struct Break : Stmt { explicit Break(SourcePos p) : Stmt(StmtKind::Break, p) {} };
struct Continue : Stmt { explicit Continue(SourcePos p) : Stmt(StmtKind::Continue, p) {} };
struct Yield : Stmt { // `yield <value>` inside an iterator: C# `yield return`, TS generator `yield`
    ExprPtr value;
    Yield(SourcePos p, ExprPtr v) : Stmt(StmtKind::Yield, p), value(std::move(v)) {}
};
struct Throw : Stmt {
    ExprPtr value;
    Throw(SourcePos p, ExprPtr v) : Stmt(StmtKind::Throw, p), value(std::move(v)) {}
};
// `use x = init { body }`: deterministic, scoped disposal. Lowers to a try/finally that calls
// `x.dispose()` at block end (even on throw) — exact on both targets and the SPEC's TS lowering.
struct Use : Stmt {
    std::string binding;
    Type type; // optional annotation (may be empty)
    ExprPtr init;
    std::vector<StmtPtr> body;
    Use(SourcePos p, std::string b, ExprPtr i) : Stmt(StmtKind::Use, p), binding(std::move(b)), init(std::move(i)) {}
};
struct Catch { // one `catch (binding: type) when (guard)` clause; type/guard optional
    Type type;                    // empty name = untyped catch-all
    std::string binding;          // bound exception variable (may be empty)
    ExprPtr guard;                // optional `when` guard
    std::vector<StmtPtr> body;
};
// C# has typed catches + `when` natively; TS has one untyped catch, so its backend lowers the catch
// list into an `instanceof`/guard dispatch chain. The IR keeps the structured clauses; each backend
// renders them in its own idiom (different layer, different abstraction).
struct Try : Stmt {
    std::vector<StmtPtr> body;
    std::vector<Catch> catches;
    std::vector<StmtPtr> finallyBody;
    bool hasFinally = false;
    explicit Try(SourcePos p) : Stmt(StmtKind::Try, p) {}
};

// ---- declarations ----
struct Param {
    std::string name;
    Type type;
    ExprPtr defaultValue;   // optional `= expr` default; null = required parameter
    // P37 D Tier 1: pre-rendered native annotation text emitted INLINE before the parameter
    // (space-joined: C# `[X] int p`, PHP `#[X] int $p`); empty on targets without parameter
    // annotations (gated by attributes:target.param) and for Tier 2 metadata.
    std::string attrInline;
    std::vector<std::string> attrImports; // P41 D5: the import/using lines attrInline's bindings need (see Module::attrImports)
    // Capture analysis (P25 §4.18): this parameter is captured by a nested lambda; `needsCell` if that
    // capture needs a shared mutable binding (the param is assigned somewhere its closures can observe).
    bool captured = false;
    bool needsCell = false;
};
struct GenericParam {
    std::string name;
    std::vector<Type> bounds; // `T: A & B` — C# `where T : A, B`, TS `<T extends A & B>`
    bool classMarker = false; // P43 D9 `T: class` — spelled by the manifest's `generics.classMarker` (C# `class`)
};

// A lambda / closure: `(params) => expr` or `=> { block }`. Both targets emit a native arrow function;
// a param's type is omitted from the emit when absent (the bare `x => …` form relies on target typing).
// Defined here (not with the other Expr nodes) because it needs Param + StmtPtr.
// One captured variable of a lambda (P25 §4.18), classified by the capture-analysis pass. `needsCell` is the
// authoritative decision backends consume (never re-derive): true = the variable must be a shared
// reference/cell (mutated through a closure, reassigned while a closure holds it, or self-referential);
// false = SNAPSHOT, a by-value copy is faithful. `mutatedInside`/`reassignedOutside` are provenance for the
// SHARED-RW vs SHARED-RO distinction some targets tune on. `isThis` never needs a cell (identity capture).
struct Capture {
    std::string name;
    Type declType;
    bool isThis = false;
    bool needsCell = false;
    bool mutatedInside = false;     // written through this (or a nested) lambda
    bool reassignedOutside = false; // the source variable is assigned somewhere outside this lambda
};
struct Lambda : Expr {
    std::vector<Param> params;
    bool exprBodied = true;     // `=> expr` vs `=> { block }`
    ExprPtr body;               // exprBodied
    std::vector<StmtPtr> block; // block body
    // Capture analysis (P25 §4.18): the classified free variables this lambda captures (deduped by binding,
    // first-use order); `capturesThis` forces the lexical-receiver form (TS arrow not `function`, PHP `$this`,
    // C++ `[this]`); `escapes` (the closure outlives its frame) is the load-bearing input for C++/Rust cell
    // decisions — conservatively true until precise escape analysis lands with those targets.
    std::vector<Capture> captures;
    bool capturesThis = false;
    bool escapes = true;
    Lambda(SourcePos p, Type t) : Expr(ExprKind::Lambda, p, std::move(t)) {}
};
// A hoisted nested function — the Python lowering of a **block lambda** (Python `lambda` is expression-only,
// so `(a) => { stmts }` can't stay inline). Emitted as `def <name>(<params>):` with a `nonlocal <names>`
// line for the captures it *mutates*. Created ONLY by the Python block-lambda hoist pass (§4.18); every other
// target emits block lambdas inline and never sees this node — hence it stays off the anti-silent-drop
// coverage table, and only the Python plugin needs a rule for it. Defined here (like `Lambda`) because it
// needs `Param` + `StmtPtr`.
struct LocalFunc : Stmt {
    std::string name;
    std::vector<Param> params;
    std::vector<std::string> nonlocals; // captured variables assigned inside the body (need Python `nonlocal`)
    std::vector<StmtPtr> body;
    LocalFunc(SourcePos p, std::string n) : Stmt(StmtKind::LocalFunc, p), name(std::move(n)) {}
};
struct Function {
    // P38/issue #69: where this function was declared in the .pg — same role as ir::Method::pos. A
    // top-level `fn` lowers to a Function rather than a Method, so without this the whole function-entry
    // attribution (the `fn foo() {` line registering a hit) would silently apply to methods only.
    SourcePos pos;
    std::vector<std::string> attrLines; // P37 D Tier 1: pre-rendered native annotation lines (verbatim, above the decl)
    std::vector<std::string> attrImports; // P41 D5: the import/using lines those bindings need (see Module::attrImports)
    int tempsUsed = 0; // P41 D1/D2: this body's lowering-temp count (see the BODY NODES comment above Module)
    std::string name;
    std::string mangledName; // per-target emitted name (TS); == name unless overloaded. C# uses `name`.
    std::string memberName;  // P43 D18: an extension's member name where it overloads by receiver (see MethodCall)
    std::string linkName;    // P40 review r3 2(e): the name in a module class with native overloading (C#); see FunctionDecl
    std::vector<GenericParam> generics;
    std::vector<Param> params;
    Type returnType;
    std::vector<StmtPtr> body;
    bool isEntry = false;    // a `fn main()` with no params — the program entry point
    bool isIterator = false; // body contains `yield` — C# `IEnumerable<T>`+`yield return`, TS `function*`
    bool isAsync = false;    // `async fn` — C# `async Task<T>` / TS `async…Promise<T>` / Python `async def` (§4.7)
    bool isExtension = false; // an `extension fn T.m(...)`: params[0] is the receiver `self` (type T)
    std::string actualTarget; // `actual(<target>)` impl — emitted only by the matching backend; else empty
    bool exprBodied = false; // `=> expr` vs block (extensions; regular fns always use a block today)
    ExprPtr exprBody;        // exprBodied
    std::string originModule; // module linking (§4.5): "" = entry-own, a canonical path = imported user module, "<prelude>" = std/core/lib
    // P44 D14 (#103): a compiler-synthesized helper outside the module's API (FunctionDecl::modulePrivate). Templates
    // read it as `decl.isModulePrivate`; no importer names it (allNamesByCanon).
    bool modulePrivate = false;
    // Top-level module globals this function's body references (unshadowed), in first-use order. A
    // target-neutral fact computed at lowering; consumed only where module globals aren't visible in
    // function scope (PHP emits `global $x;`). Empty / ignored on C#/TS/Python.
    std::vector<std::string> globalRefs;
};
struct RecordField {
    std::string name;
    Type type;
    // P45 (issue #120): how a record's `==` compares this field, as the C# oracle does: "userEq" (the type declares
    // `operator fn eq`), "record" or "union" (structurally); "" = the target's own `==` or identity.
    std::string equality;
};
enum class MethodKind { Method, Operator, Property };
struct Method {
    // P38/issue #69: where this method was declared in the .pg. Statement bodies carry their own positions,
    // but the DECLARATION does not — and Roslyn hangs a sequence point on a method body's opening brace, so
    // without this, method entry is attributed to nothing and the `.pg` declaration line never registers a
    // hit. Measured in spike SP1: stamping the body brace with this position turns method entry into a real
    // coverage contribution. Default-constructed (line 1, fileId 0) means "unknown" => emit a hidden
    // directive. `ir::dump()` deliberately does NOT print it, so golden IR dumps are unaffected.
    // ClassField/Global need no equivalent: their `init` is an ir::Expr, which is already positioned.
    SourcePos pos;
    std::vector<std::string> attrLines; // P37 D Tier 1: pre-rendered native annotation lines (verbatim, above the decl)
    std::vector<std::string> attrImports; // P41 D5: the import/using lines those bindings need (see Module::attrImports)
    // P41 D1/D2: this body's lowering-temp count — one allocator covers the getter/exprBody, the accessor-block
    // setter and the parameter defaults (see the BODY NODES comment above Module).
    int tempsUsed = 0;
    // P37 C5: the owning type is a record. C#'s user-eq emission differs: a record's `==` already
    // routes through the strongly-typed Equals; a CLASS needs a synthesized operator ==/!= pair.
    bool ownerIsRecord = false;
    MethodKind kind = MethodKind::Method;
    std::string name;             // method/property name; operator method name (e.g. "plus")
    std::string opSymbol;         // Operator: the source symbol ("+", "-", ...); else empty
    std::vector<GenericParam> generics;
    std::vector<Param> params;
    Type returnType;
    bool exprBodied = false;      // `=> expr` vs block
    bool isStatic = false;        // a `static fn` member — called as `Type.method(...)`, no `this`
    bool isAsync = false;         // `async` method — return wrapped in Task/Promise/async def (§4.7)
    bool isVirtual = false;       // `open fn` — C# `virtual` (overridable); SPEC §grammar 210-213
    bool isOverride = false;      // `override fn` — C# `override` (replaces a base virtual)
    bool isAbstract = false;      // `abstract fn` — no body; every target declares a real abstract member (review r5 #9)
    bool isIterator = false;      // body has a `yield` — C# `IEnumerable`, TS generator `*method()` (§4.x)
    ExprPtr exprBody;
    std::vector<StmtPtr> body;
    // Indexer pairing (issue #40): on a `get` indexer operator, a non-owning pointer to the sibling `set`
    // operator in the same class, so C# can MERGE them into one `this[...] { get; set; }` (the set method
    // still owns its own body — it also emits standalone as `.set(...)` on the method-emulation targets).
    // Stable: set after the class's `methods` vector is fully built and never reallocated afterwards.
    const Method* pairedSetter = nullptr;
    // Property accessor-block setter (#39c): a read-write computed property carries its setter here (the
    // getter is exprBody/body). C# emits `{ get …; set { … } }`, TS/Python native get/set accessors, PHP a
    // getter+setter method pair (property-set assignments route to the setter).
    bool propHasSetter = false;
    std::string setterParamName;         // the setter's value parameter (default `value`)
    std::vector<StmtPtr> setterBody;
    // Top-level module globals this member's body (incl. a property getter's expr) references — same
    // fact as ir::Function.globalRefs; consumed only by PHP (`global $x;`), empty/ignored elsewhere.
    std::vector<std::string> globalRefs;
};
struct Record { // an immutable data type (record)
    SourcePos pos;            // the declaration in the .pg (review r4 #7: the emission order follows source order)
    std::vector<std::string> attrLines; // P37 D Tier 1: pre-rendered native annotation lines (verbatim, above the decl)
    std::vector<std::string> attrImports; // P41 D5: the import/using lines those bindings need (see Module::attrImports)
    std::string name;
    std::vector<GenericParam> generics;
    std::vector<Type> bases;        // implemented interfaces
    std::vector<RecordField> fields;
    std::vector<Method> methods;
    std::string originModule; // module linking (§4.5): see ir::Function.originModule
};
struct EnumCase {
    std::string name;
    long long value;
};
struct Enum {
    SourcePos pos;            // the declaration in the .pg (review r4 #7: the emission order follows source order)
    std::string name;
    std::vector<EnumCase> cases;
    std::string originModule; // module linking (§4.5): see ir::Function.originModule
};
struct UnionCaseField {
    std::string name;
    Type type;
};
struct UnionCase {
    std::string name;
    std::vector<UnionCaseField> fields; // empty = payload-free case
};
struct Union {
    SourcePos pos;            // the declaration in the .pg (review r4 #7: the emission order follows source order)
    std::string name;
    std::vector<GenericParam> generics; // `union Option<T> { … }`
    std::vector<UnionCase> cases;
    std::string originModule; // module linking (§4.5): see ir::Function.originModule
};
struct ClassField {
    std::vector<std::string> attrLines; // P37 D Tier 1: pre-rendered native annotation lines (above the field)
    std::vector<std::string> attrImports; // P41 D5: the import/using lines those bindings need (see Module::attrImports)
    int tempsUsed = 0; // P41 D1/D2: the initializer's lowering-temp count (see the BODY NODES comment above Module)
    std::string name;
    bool isMutable = false;
    bool isStatic = false;  // a `const`/`static` member — accessed `Owner.name`, emitted `static`/`readonly`
    Type type;
    ExprPtr init;   // optional field initializer (may be null)
    // The initializer is a single literal (`7`, `-1.5`, `"s"`, `true`, `null`): a value every target can spell
    // where only a compile-time constant is allowed. P40 follow-up: PHP's class `const` (and a static property's
    // inline default) requires one — `const Y = f();` was a fatal error at load.
    bool initIsLiteral = false;
    // P42: the defs a block lambda in `init` hoisted to (expressionOnlyLambdas targets only; hoist_block_lambdas):
    // emitted, through `{"stmts": "item.hoisted"}`, in the scope the initializer runs in, just before it.
    std::vector<StmtPtr> hoisted;
};
struct Class { // a mutable reference type
    SourcePos pos;            // the declaration in the .pg (review r4 #7: the emission order follows source order)
    std::vector<std::string> attrLines; // P37 D Tier 1: pre-rendered native annotation lines (verbatim, above the decl)
    std::vector<std::string> attrImports; // P41 D5: the import/using lines those bindings need (see Module::attrImports)
    // P41 D1/D2: the CONSTRUCTOR body's lowering-temp count (initParams defaults + superArgs + initBody); each
    // field initializer is its own body (ClassField::tempsUsed). See the BODY NODES comment above Module.
    int tempsUsed = 0;
    std::string name;
    std::vector<GenericParam> generics;
    std::vector<Type> bases;        // base class and/or interfaces (single base drives `extends`/`: Base`)
    std::vector<ClassField> fields;
    bool hasInit = false;
    std::vector<Param> initParams;
    bool hasSuper = false;             // init calls `super(...)`: C# `: base(args)`, TS `super(args);`
    // Does an ANCESTOR have a real constructor to chain up to? True if a base (transitively) is a user
    // class with an `init` or an instance field initializer (both make it emit a constructor), or a
    // native/extern base (Error→`\Exception`, …) — which always has a ctor. False when the only bases are
    // interfaces or user classes with neither. PHP and Python gate their explicit base call on this, written
    // `super()` or not: neither has an implicit base-ctor call, and PHP has no default base ctor, so a call
    // to an initless base is a fatal `Cannot call constructor` (issue #48, review r4 #3).
    bool baseHasInit = false;
    // P40 B2 (D10): the `.pg` name of the native/extern class at the root of the base chain (`Error` for
    // `class B : A` with `class A : Error`), "" when the chain ends in user classes or interfaces only. A
    // plugin's `baseRootMembers` table names that root's members, so a field shadowing one gets `override`.
    std::string baseRoot;
    std::vector<ExprPtr> superArgs;    // the base-constructor arguments (hoisted out of initBody)
    std::vector<StmtPtr> superHoisted; // P42: block-lambda defs of superArgs (see ClassField::hoisted), before the base call
    std::vector<StmtPtr> initBody;
    std::vector<Method> methods;
    std::string originModule; // module linking (§4.5): see ir::Function.originModule
    std::vector<std::string> needsClasses; // review r5 #4: classes its static initializers reach (declarationOrder)
    bool isAbstract = false;               // `abstract class` — never constructed; may declare abstract methods (r5 #9)
};
struct Interface { // a contract: method signatures only (no bodies). C# `interface`, TS `interface`.
    SourcePos pos;            // the declaration in the .pg (review r4 #7: the emission order follows source order)
    std::string name;
    std::vector<GenericParam> generics;
    std::vector<Type> bases;     // extended interfaces
    std::vector<Method> methods; // signatures (body empty)
    std::string originModule; // module linking (§4.5): see ir::Function.originModule
};
struct Global { // a top-level `const`/`let` value
    SourcePos pos;            // the declaration in the .pg (review r4 #7: the emission order follows source order)
    std::string name;
    bool isConst = false;
    Type type;
    ExprPtr init;
    int tempsUsed = 0; // P41 D1/D2: the initializer's lowering-temp count (see the BODY NODES comment above Module)
    std::string originModule; // module linking (§4.5): see ir::Function.originModule
    std::vector<std::string> needsClasses; // review r5 #4: classes the initializer reaches — emitted before it
    std::vector<StmtPtr> hoisted; // P42: block-lambda defs of `init` (see ClassField::hoisted), at module scope
};
// A native-backed `extern class`: how its name spells on THE ACTIVE TARGET (`$0,$1,…` = the rendered type
// args) — lowering picks the target's arm (P19 slice 9). Construction (`Type(args)` with `$T`/`$0…` ctor
// templates) lowers through ir::Bound like any binding.
struct ExternType {
    std::string name;
    std::string typeTmpl; // the active target's type-spelling template; empty -> the bare name
};

// Module linking (§4.5): one cross-module reference this file emits as a target import. `path` is the
// imported module's emitted basename; `names` is the pre-joined selective group ("a, b as c"); for a
// `* as ns` import `isNamespace` is set and `ns` holds the alias; a bare `import "x"` has all three empty.
struct ModuleImport {
    std::string path;
    // P43 D13: `path` split into the part naming the folder and the module's own name — Python spells a bare or
    // namespace import `from <package> import <module>` (`from ..io import reader`), since `import ..io.reader` is not
    // Python. (`path` == `package` + separator + `module`; for a slash/esm style `package` is the folder part.)
    std::string package;
    std::string module;
    bool library = false; // P47: `path` names another library's package, not a file relative to this one
    std::string canon; // P43 D16 (slice 14): the imported module's canonical path (a std module's name) — compiler-side
    std::string names;
    std::string allNames; // P40 B3: a bare `import "./mod"` — every name the module emits, joined (else empty)
    // Review r7: the names of `names`/`allNames` that are TYPES ONLY on this target (manifest `typeOnlyImports`),
    // split out of them — TS imports them with `import type`. (`unboundImports` names are dropped outright.)
    std::string typeNames;
    bool isNamespace = false;
    std::string ns;
};

// P40 A2 backstop: a surface expression lowering had no rule for (sema should have refused it first).
struct LoweringFailure {
    SourcePos pos;
    std::string kind; // the surface expression kind, e.g. "range"
    // P42 D21: set when the failure is the declarations' fault, not Polyglot's (two declarations lowering to one
    // emitted name). compile() reports it verbatim as an error instead of an internal compiler error.
    std::string message;
};

// BODY NODES (P41 D1/D2/D3, issue #76). ONE temp-name allocator PER BODY: lowering numbers its desugaring temps
// (`__c0`, `__opt1`, …) 0..tempsUsed-1 within a body; the emitter's `fresh` rule temps continue from tempsUsed
// within the same body, so a lowering temp and a plugin temp never share a name (P40 review r3 2(c) — Python's
// `??` walrus `__cN` once rebound a compound's `__cN`); bodies restart at 0 so a body's text depends only on its
// own source (P41 D1/D2). A "body" is exactly a node carrying `tempsUsed`, for BOTH passes (the Lowerer resets
// its counter at the node's entry and records it at exit; the emitter seeds its counters when it begins emitting
// the node's code): Function (free / extension / extern-static redirect; params' defaults + body), Method
// (params' defaults + body/exprBody + accessor-block setter), Class (the constructor: initParams defaults +
// superArgs + initBody), ClassField (its initializer) and Global (its initializer). A lambda or local function
// nested in a body is NOT a body — it shares the enclosing allocator (a nested scope redeclaring an enclosing
// local is CS0136 on C#, and aliases on function-scoped Python/PHP). The sibling counters (`__pg_lam<N>`,
// `<binding>__cs<N>`, `__pg_t<N>`, `__dw<N>`) restart on the same nodes (D3).
struct Module {
    // P40 A2: non-empty = lowering met an expression it cannot lower. `compile()` reports each as an internal
    // compiler error and writes nothing; the emitted placeholder (`__polyglot_unlowered_expr__`) never ships.
    std::vector<LoweringFailure> loweringFailures;
    // P37 D Tier 1: verbatim import/using lines (deduped, first-use order) for the attribute bindings THIS
    // file's declarations use. P41 D5: derived from the file's slice (the per-declaration `attrImports`), never
    // collected over the whole closure — a file carries exactly the lines its own declarations need.
    std::vector<std::string> attrImports;
    std::vector<Enum> enums;
    std::vector<Union> unions;
    std::vector<Record> records;
    std::vector<Class> classes;
    std::vector<Interface> interfaces;
    std::vector<Global> globals;
    std::vector<Function> extensions; // `extension fn T.m(...)` — each isExtension, params[0] is `self`
    std::vector<Function> functions;
    std::vector<ExternType> externTypes; // native-backed `extern class` type/ctor spellings (see ExternType)
    std::vector<ModuleImport> imports;   // §4.5: this file's cross-module imports (empty for single-file builds)
    bool linked = false;                 // §4.5: this is one file of a multi-module build (drives C# `partial`)
    // Review r7: every interface name of the whole closure — a file keeps only its own declarations, but a class
    // implementing an IMPORTED interface still needs TS/PHP `implements` (it emitted `extends`).
    std::vector<std::string> linkedInterfaceNames;
    // P40 B1: this file's RESOLVED target options (every option the plugin manifest declares, defaults filled
    // in, validated against its `pattern`). Rules read them as `option.<name>`; the Core never interprets them.
    std::map<std::string, std::string> options;
    // P38/issue #69: emit origin information (LibConfig::originInfo). Off = every target emits
    // byte-for-byte as before. On = a target that declares `originMapping` records where each emitted line
    // came from; targets that declare nothing are unaffected. Deliberately named for the CONCEPT, not for
    // C#'s `#line` spelling — the Core knows nothing about either target's syntax.
    bool originInfo = false;
    // The SourceMap's file table (index = SourcePos::fileId; 0 = unknown/synthetic), copied in so the
    // emitter can turn a position into a path without depending on the compiler's types. An entry that is
    // not an on-disk path — a logical "std.io", or the empty slot 0 — is exactly how the emitter
    // recognizes "no resolvable origin" and falls back to a hidden directive.
    std::vector<std::string> sourceFiles;
    // P40 B7: the directory the HOST will write this file into, in the same canonical, forward-slashed form
    // as `sourceFiles` (the host canonicalises both sides; the Core only compares them lexically and stays
    // IO-free). When set, an origin path is emitted RELATIVE to it, so committed origin-info output is
    // identical across checkouts. Empty, or a path on a different root (another drive), = absolute.
    std::string originBaseDir;
    // P43 D18 (a target with a `moduleLayout`, else all empty): this file's namespace, spelled with the target's
    // separator ("" = the global namespace), and the class its module-level functions and values live in, as a
    // declaration key (`ColorModule` keyed with the module's file id — finishEmit qualifies or strips it).
    // `moduleClassByFile` names every module's class the same way, by file id, for the calls and reads that reach
    // into another module; the prelude-origin declarations map to the manifest's `preludeClass` ("" = free).
    std::string moduleNamespace;
    std::string moduleClass;
    std::map<int, std::string> moduleClassByFile;
    // P43 D18: a file outside the root namespace — the std types (root namespace, D12) by their qualified name
    // (`Root<sep>BinaryReader`), for a target whose unqualified class names never reach an enclosing namespace
    // (PHP: `use Root\BinaryReader;`). A std type is never keyed, so finishEmit cannot qualify it.
    std::vector<std::string> stdTypeImports;
    // P47 D19: the shared std package's namespace, for a file that takes its std types from there (C#: `using global::…;`);
    // "" = the std types are in the project's own namespace.
    std::string stdNamespace;
    // P47 D19: a library's std functions, and the shared package's helpers, are nobody else's to call.
    bool stdFunctionsInternal = false;
    // P43 D18: this file is a std module's own file (`std.io`), whose class two separately built projects may both
    // emit into one namespace — so a target guards its declaration like it guards the prelude's functions.
    bool moduleIsStd = false;
};

// A stable, deterministic textual dump of the typed IR (for inspection and the P4 gate).
std::string dump(const Module& m);

// P40 review r4 #7: one top-level declaration, as a position in the module's per-kind lists. `kind` is one of
// kDeclOrderKinds; `list` the module path of its list (`module.classes`); `index` its index in that list (for
// functions, in the target-filtered `module.functions` view the caller passes).
struct DeclRef {
    std::string kind;
    std::string list;
    std::size_t index = 0;
};
// Every kind a declaration order holds — a plugin's `mapOrder` must name a rule for each (anti-silent-drop).
inline const char* const kDeclOrderKinds[] = {"enum", "interface", "union", "record", "function", "extension",
                                              "class", "global"};
// The order in which a target that runs a module top to bottom (TS, Python, PHP) must emit its declarations.
// Declarations with no eager dependency on user code come first, in kind order — enums (nothing), interfaces
// (their base interfaces, base first), unions, records (interfaces; enum-case defaults), then functions and
// extensions (Python evaluates a default — an enum case — when it defines the function, and an initializer may
// call one). Classes and module values follow, INTERLEAVED in source order, because each runs code when it is
// reached (static initializers, value initializers) and sema guarantees that code reads only what is declared
// before it (SPEC §5 "Initialization order", through same-module calls too). The one forward edge sema allows
// is a class's base declared later: such a class moves to just after its base. Prelude declarations come first
// within their group. `functionIndices` is the target-filtered function view (an `actual` for another target
// is not emitted).
std::vector<DeclRef> declarationOrder(const Module& m, const std::vector<std::size_t>& functionIndices);

// P43 D4: the one generic child walk of the IR. `expr` sees every direct child expression of a node in source order
// (a match arm's pattern literals, guard and body; a `with`'s overrides and its rebuilt constructor arguments; a
// lambda's expression body), and `body` every direct child statement list (an `if`'s branches, a loop's body, a
// lambda's block, each catch's body). Binders — a `let`'s name, a loop binding, a `use` or `catch` variable, a
// pattern binding, a parameter — are a node's data, not its children: a scope-aware pass handles the nodes that
// introduce them itself and calls this for every other node, so a new IR node is added here and nowhere else.
using ExprVisit = std::function<void(ExprPtr&)>;
using BodyVisit = std::function<void(std::vector<StmtPtr>&)>;
void forEachChild(Expr& e, const ExprVisit& expr, const BodyVisit& body);
void forEachChild(Stmt& s, const ExprVisit& expr, const BodyVisit& body);

} // namespace mintplayer::polyglot::ir
