#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include "mintplayer/polyglot/declkey.hpp"
#include "mintplayer/polyglot/diagnostics.hpp"

// The AST. Type annotations are syntactic `TypeRef`s (name + generic args / tuple / function + nullable);
// the MVP scalar checker still reasons in the `Ty` enum and converts at the boundary via scalarTyOf().
// P3 widens the parser/printer to the full P1 grammar; sema/emitters still only walk the compiled MVP
// subset (the round-trip fidelity gate is parser+printer only — full semantics is P4, emission P5).

namespace mintplayer::polyglot {

// Scalar type lattice used by the MVP type checker (sema). Expr::type stays a Ty.
enum class Ty { Unknown, Unit, I32, F64, Bool, String };

inline const char* tyName(Ty t) {
    switch (t) {
        case Ty::Unit:   return "unit";
        case Ty::I32:    return "i32";
        case Ty::F64:    return "f64";
        case Ty::Bool:   return "bool";
        case Ty::String: return "string";
        default:         return "<unknown>";
    }
}

// A syntactic type reference as written in source.
struct TypeRef {
    enum class Kind { Named, Tuple, Function };
    Kind kind = Kind::Named;
    std::string name;             // Named: type name; empty Named = absent (inferred, e.g. lambda param)
    std::vector<TypeRef> args;    // Named: generic args | Tuple: elements | Function: parameter types
    std::vector<TypeRef> ret;     // Function: the single return type (size 1)
    bool nullable = false;        // trailing '?'
    // Where the type was spelled (its first token), for diagnostics about the type itself — P40 review B10: a
    // D16 "not imported" type used to point at the enclosing statement. line 0 = synthesized (no spelling).
    SourcePos pos{0, 0, 0};

    bool absent() const { return kind == Kind::Named && name.empty() && args.empty() && !nullable; }
};

inline TypeRef namedType(std::string n) {
    TypeRef t;
    t.name = std::move(n);
    return t;
}

// P42 R7 (D15): the CHECKED integer types. Arithmetic on one throws (.NET's overflow text, on every target) outside the
// type's range instead of wrapping (§3.C), and so does a narrowing cast into it. `i53` (±(2^53−1)) is a plain number on
// JS, so handles and Map keys skip `bigint`; `i128` (±(2^127−1), P45 D13) holds the product of two i64 values. Each target plugin declares the check as data
// (spec.checkInt), and the loader refuses a plugin that lacks one.
inline constexpr const char* kCheckedIntTypes[] = {"i53", "i128"};
inline bool isCheckedIntName(const std::string& n) {
    for (const char* c : kCheckedIntTypes)
        if (n == c) return true;
    return false;
}

// The magnitude of an integer literal of up to 128 bits (P45 D13): decimal, 0x or 0b, underscores and a width suffix
// dropped. No compiler type holds one portably (MSVC has no __int128), so it is two 64-bit halves.
struct UInt128 {
    unsigned long long hi = 0, lo = 0;
};
inline bool parseUInt128(const std::string& text, UInt128& out) {
    std::size_t i = 0;
    unsigned base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) { base = 16; i = 2; }
    else if (text.size() > 2 && text[0] == '0' && (text[1] == 'b' || text[1] == 'B')) { base = 2; i = 2; }
    unsigned long long limb[4] = {0, 0, 0, 0}; // 32 bits each, the lowest first
    bool any = false;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '_') continue;
        if (c == 'i' || c == 'u') break; // the width suffix (no digit is either)
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
        if (d >= static_cast<int>(base)) return false;
        unsigned long long carry = static_cast<unsigned long long>(d);
        for (unsigned long long& l : limb) {
            l = l * base + carry;
            carry = l >> 32;
            l &= 0xFFFFFFFFull;
        }
        if (carry != 0) return false;
        any = true;
    }
    out.hi = limb[3] << 32 | limb[2];
    out.lo = limb[1] << 32 | limb[0];
    return any;
}
inline std::string decimalText(UInt128 v) {
    unsigned long long limb[4] = {v.lo & 0xFFFFFFFFull, v.lo >> 32, v.hi & 0xFFFFFFFFull, v.hi >> 32};
    std::string s;
    do {
        unsigned long long rest = 0;
        for (int i = 3; i >= 0; --i) {
            const unsigned long long t = rest << 32 | limb[i];
            limb[i] = t / 10;
            rest = t % 10;
        }
        s.insert(s.begin(), static_cast<char>('0' + rest));
    } while (limb[0] | limb[1] | limb[2] | limb[3]);
    return s;
}
// Does a literal's magnitude fit an i128? The type is symmetric, so its negation fits as well.
inline bool literalFitsI128(const std::string& text) {
    UInt128 v;
    return parseUInt128(text, v) && v.hi <= 0x7FFFFFFFFFFFFFFFull;
}

// Collapse a TypeRef to the scalar lattice for the MVP checker; non-scalar/named types are Unknown.
inline Ty scalarTyOf(const TypeRef& t) {
    if (t.kind != TypeRef::Kind::Named || t.nullable || !t.args.empty()) return Ty::Unknown;
    if (t.name == "i32") return Ty::I32;
    if (t.name == "f64") return Ty::F64;
    if (t.name == "bool") return Ty::Bool;
    if (t.name == "string") return Ty::String;
    if (t.name == "unit") return Ty::Unit;
    return Ty::Unknown;
}

// P42 R8 (D16): the owning pointer of an AST node. It is `std::unique_ptr` with one addition: COPYING it clones
// the node, so a whole parse (a CompilationUnit) is a value. The per-process parse cache (parse_cache.hpp) keeps one
// pristine parse per module and hands every compile its own copy (sema annotates the tree it is given). Moving
// never allocates and is noexcept, so a vector of nodes still moves (never copies) when it grows: the nodes below
// an element keep their addresses, which sema's pointer maps rely on (asserted at the end of this file).
template <class T>
class Own {
public:
    Own() noexcept = default;
    Own(std::nullptr_t) noexcept {}
    explicit Own(T* p) noexcept : p_(p) {}
    template <class U>
    Own(std::unique_ptr<U>&& p) noexcept : p_(std::move(p)) {}
    Own(Own&& o) noexcept = default;
    Own(const Own& o) : p_(o.p_ ? std::make_unique<T>(*o.p_) : nullptr) {}
    ~Own() = default;
    Own& operator=(Own&& o) noexcept = default;
    Own& operator=(const Own& o) {
        if (this != &o) p_ = o.p_ ? std::make_unique<T>(*o.p_) : nullptr;
        return *this;
    }
    template <class U>
    Own& operator=(std::unique_ptr<U>&& p) noexcept {
        p_ = std::move(p);
        return *this;
    }
    Own& operator=(std::nullptr_t) noexcept {
        p_.reset();
        return *this;
    }

    T* get() const noexcept { return p_.get(); }
    T& operator*() const noexcept { return *p_; }
    T* operator->() const noexcept { return p_.get(); }
    explicit operator bool() const noexcept { return static_cast<bool>(p_); }
    T* release() noexcept { return p_.release(); }
    void reset(T* p = nullptr) noexcept { p_.reset(p); }

    friend bool operator==(const Own& a, std::nullptr_t) noexcept { return !a.p_; }
    friend bool operator==(const Own& a, const Own& b) noexcept { return a.p_ == b.p_; }

private:
    std::unique_ptr<T> p_;
};

struct Expr;
using ExprPtr = Own<Expr>;
struct Stmt;
using StmtPtr = Own<Stmt>;

// P37 D — an attribute attached to a declaration: `[Name(args)]`. One usage syntax for both tiers;
// the resolved DECLARATION picks the tier (Tier 1 `extern attribute` pass-through vs Tier 2
// `attribute` portable metadata). Args are compile-time constants; a named arg carries its name.
struct AttrArg {
    std::string name; // empty = positional
    ExprPtr value;
    SourcePos pos;
};
struct AttrUse {
    std::string name;
    std::vector<AttrArg> args;
    SourcePos pos;
};

struct Param {
    std::string name;
    TypeRef type;            // absent() = inferred
    SourcePos pos;
    ExprPtr defaultValue;    // optional `= expr`
    bool hasDefault = false;
    std::vector<AttrUse> attributes; // P37 D: parameter attributes (`fn f([NotNull] s: string)`)
};

struct GenericParam {
    std::string name;
    std::vector<TypeRef> bounds;   // `T: A & B`
    // P43 D9: the `class` marker in the bound list (`T: class`, `T: class & IEntry`) — every argument is a reference
    // type, so a native `T?` is faithful (C# `where T : class`). A bound that is itself a class, record or union
    // already implies it (sema refuses the redundant marker). A separate flag, not a bound, so a later `struct`
    // marker is a sibling and nothing that walks `bounds` meets a non-type.
    bool classMarker = false;
};

struct FieldInit {           // `name = value` inside a `with { ... }` expression
    std::string name;
    ExprPtr value;
};

// ---- patterns (for `match`) ----
enum class PatKind { Wildcard, Literal, Binding, Ctor, Tuple };
struct Pattern {
    PatKind kind = PatKind::Wildcard;
    SourcePos pos;
    std::string name;            // Binding / Ctor name
    ExprPtr literal;             // Literal pattern's value
    std::vector<Pattern> sub;    // Ctor arguments / Tuple elements
    TypeRef type;                // typed binding `x: T`
    bool hasType = false;
    // P43 #95 (D7): a qualified case pattern `Shape.Circle(r)` / `Shape.Dot` (a Ctor). `qualifier` is the union (or
    // enum) as written; the name pass turns it into that type's declaration key, and sema requires it to be the
    // matched value's type. `noParens`: written without an argument list (`Shape.Dot`), so the printer keeps it so.
    std::string qualifier;
    SourcePos qualifierPos;
    bool noParens = false;
};

struct MatchArm {
    Pattern pattern;
    ExprPtr guard;               // optional `if <expr>`
    ExprPtr body;                // when !bodyIsBlock
    bool bodyIsBlock = false;
    std::vector<StmtPtr> block;  // when bodyIsBlock
};

enum class ExprKind {
    IntLit, FloatLit, CharLit, StringLit, InterpString, BoolLit, NullLit,
    Name, This, Super,
    Unary, Binary, Range, Cast, Extern, Await,
    Call, Member, Index, NullAssert,
    Lambda, ListLit, TupleLit, With, IfExpr, Match,
    Is, As, // P37 B: `x is T [name]` type test (bool) / `x as T` checked conversion (T?, null on failure)
};

struct Expr {
    ExprKind kind;
    SourcePos pos;
    TypeRef type;                   // resolved semantic type, filled by sema (P4); empty = unknown

    std::string text;
    bool boolVal = false;
    bool flag = false;          // Member null-safe | Range inclusive | Lambda has block body
    // Range (a `for` iterable, set by sema — P40 D7): the end bound reads the same value on every
    // iteration (a literal, a module value, or an immutable local/param), so it may be re-read in the loop
    // condition; otherwise lowering hoists it into a temp so it is evaluated exactly once.
    bool rangeEndSimple = false;
    // Range (P40 review B6): the end bound is a literal provably below the loop type's maximum, so an inclusive
    // range's counter can never step past the maximum. Otherwise a target with a wrapping counter guards it.
    bool rangeEndBelowMax = false;
    // Name (set by sema — P40 D14): a read of a nullable local/param that null flow-narrowing proved
    // non-null here (`if x != null { … x … }`). `type` is the non-nullable type; lowering keeps the
    // variable's nullable type on the read and converts it (a value-type Nullable<T> needs the unwrap on C#).
    bool narrowedNonNull = false;
    // Call (set by sema — P40 review r4): `recv.f(args)` / `Type.g(args)` names a FIELD of function type, not a
    // method — the call goes through the field's value (lowered like any function-value callee). Review r5: also a bare
    // `name(args)` naming a MODULE VALUE of function type.
    bool calleeIsField = false;
    // Name (set by sema — P40 review r4 item 20): a top-level function used as a VALUE (`apply(five)`); its
    // overloadName/linkName carry the resolved names, and lowering emits a function reference (ir::Call isRef).
    bool fnRef = false;
    // Lambda (set by sema — P40 review r4 item 18): an expression-bodied lambda flowing into a function type
    // returning unit — its body's value is discarded (lowering marks a non-statement body for the discard form).
    bool lambdaUnitResult = false;
    // Lambda with a block body (set by sema — P40 follow-up): it flows into a function type whose result is a
    // concrete non-unit type, so every path of the block must `return` a value or `throw` (the flow pass checks
    // it, as for a function). Unset when the result type is unknown or unit.
    bool lambdaNeedsValue = false;
    // Call (set by sema — P40 review r5 item 20): `recv?.m(args)` (a method, bound std member, extension or a
    // function-typed field) on a MAYBE-NULL receiver. `type` is the result made nullable; lowering evaluates the
    // receiver once and calls only when it is present (an `if` as a statement, a null-testing match as a value).
    bool nullSafeCall = false;
    // Name (set by sema — P40 review r5 item 23): no call can rebind this name — a `let`/parameter, or a `var`
    // local no lambda assigns. Such a name needs no snapshot ahead of a side-effecting assigned value.
    bool callStable = false;
    // Name (set by sema — P40 review r5, part 2): a read of a MODULE value from inside a lambda (see ir::Var).
    bool liveModuleRead = false;
    // Call `Meta.member` / `Meta.get` written by the `Meta.members` desugaring (P42 D8), for a member or level
    // known to carry the attribute: its result is `A`, not `A?`.
    bool metaPresent = false;
    // P42 D8: the compiler-written result of a desugared intrinsic (`Meta.members<T, A, V>()` becomes a list
    // literal of `MetaMember(...)` constructions). Only its `typeArgs` were spelled by the user: the D16 scope pass
    // judges those and nothing below, and the user-name checks skip the subtree (its `_pg_` locals are ours).
    bool synthesized = false;
    // Cast (set by sema — P43 D1): a widening the arm join of an `if`/`match`/`??`/list literal inserted, so the arms
    // agree on one type when the value has no slot. A slot the value then flows into converts each ORIGINAL arm on
    // its own instead (checkConvert unwraps this cast first), so the join never refuses what the slot accepts.
    bool armJoin = false;
    // P43 #95 (D7): a Name the name pass made from a qualified case `Shape.Circle` — the union's declaration key (the
    // case is reached through it, so the module needs the union visible, not the case; a local `Circle` does not
    // shadow it). Empty for every other Name.
    std::string caseQualifier;
    SourcePos caseQualifierPos;

    ExprPtr lhs;                // operand/object/left/callee/base/cond/scrutinee
    ExprPtr rhs;                // Binary/Range right | IfExpr then
    ExprPtr extra;              // IfExpr else
    std::vector<ExprPtr> args;  // Call/Index args | List/Tuple elements
    std::vector<Param> params;  // Lambda params
    std::vector<StmtPtr> block; // Lambda block body
    std::vector<FieldInit> fields; // With field inits
    std::vector<MatchArm> arms; // Match arms
    std::vector<TypeRef> typeArgs; // Call: explicit generic args, e.g. List<i32>()
    std::vector<std::string> chunks; // InterpString: N+1 literal chunks around N holes (in `args`)
    TypeRef castType;              // Cast/Is/As: the target/tested type (operand is `lhs`; Is binding is `text`)
    std::string overloadName;      // Call: the resolved overload's mangled name (set by sema); empty = none
    std::string linkName;          // Call: the resolved overload's LINK name (FunctionDecl::linkName); empty = none
    // P43 D18: the file of the module-level declaration a Call, a function reference or a module-value Name
    // resolved to (set by sema) — C# and PHP reach it through that module's class. 0 = none (a local, a lambda).
    int declFile = 0;
    std::string staticOwner;       // Name/Call: resolves to a static/const member of this enclosing class
                                   // (set by sema so lowering can qualify it as `Owner.member`); empty = none
    // Member (the callee of a call, set by sema — P42 slice 6): the key (`extensionKey`) of the extension the call
    // resolved to — `List<i32>.sum` for a specialization, `List.map` for a generic one. Lowering and the scope pass
    // read it instead of re-deriving the key from the receiver's name, which cannot tell the two apart. Empty = none.
    std::string extKey;
    // P43 D10 (#94): this expression is typed as a bounded type parameter `T`, and the member, method, operator or
    // indexer applied to it resolved through this bound (set by sema). The expression keeps its type `T`; lowering
    // reads the bound where it reads a receiver's type name (a computed property, an operator's routing, a bound std
    // member). Empty = not through a bound.
    TypeRef viaBound;
    std::vector<std::string> preludeKeys; // Extern: manifest prelude keys the text needs (P40 §0 binding `requires`)
};

struct CatchClause {
    std::string name;            // bound exception variable
    TypeRef type;                // caught type
    ExprPtr guard;               // optional `when (expr)`
    std::vector<StmtPtr> body;
    SourcePos pos;
};

enum class StmtKind { Let, Assign, ExprStmt, If, While, For, Return, Break, Continue, Throw, Yield, Use, Try };

struct Stmt {
    StmtKind kind;
    SourcePos pos;

    std::string name;               // Let / Use binding name
    std::vector<std::string> tupleNames; // Let: `let (a, b) = t` destructuring targets (empty = single name) #39b
    SourcePos namePos;              // Let / Use: the binding-name identifier (go-to-def / semantic-token anchor)
    bool isMutable = false;         // Let: `var` (true) vs `let` (false)
    TypeRef declType;               // Let / Use: explicit annotation (when hasDeclType)
    bool hasDeclType = false;
    bool dropUnused = false;        // Let (set by sema, r4): an unread `_`-prefixed local with a constant init — not emitted

    ExprPtr target;                 // Assign: lvalue
    std::string op;                 // Assign: "=", "+=", ...
    ExprPtr value;                  // Let/Use init | Assign RHS | ExprStmt | Return/Throw/Yield value | If/While/For cond/iterable

    Pattern forBinding;             // For: the loop binding (Binding or Tuple)
    bool isDoWhile = false;         // While: a `do { … } while (cond)` (post-tested) loop (#39a)
    std::vector<StmtPtr> thenBody;  // If-then / While / For / Use / Try body
    std::vector<StmtPtr> elseBody;  // If-else
    bool hasElse = false;

    std::vector<CatchClause> catches;  // Try
    std::vector<StmtPtr> finallyBody;  // Try
    bool hasFinally = false;           // Try
};

struct FunctionDecl {
    std::string name;
    std::string mangledName;       // per-target name for overloads (set by sema); == name when not overloaded
    // P40 review r3 2(e) / r4 #12-#13: the name for a target that puts a module's functions into one class WITH
    // native overloading (C#; P43 D18 made that class per module): == name unless the module has a REAL clash — a
    // call where a second same-named declaration of that class could also apply, so the target's own overload
    // resolution might bind another overload than sema chose (a generic beside a specific one). Then the
    // always-mangled signature name. (A target WITHOUT overloading names a function by its `mangledName`: since
    // D18 no target links two modules' functions into one scope, so no program-wide unique name is needed.)
    std::string linkName;
    SourcePos pos;                 // the `fn` keyword
    SourcePos namePos;             // the function-name identifier (where go-to-definition targets it; §4.8)
    std::vector<GenericParam> generics;
    std::vector<Param> params;
    TypeRef returnType = namedType("unit");
    std::vector<StmtPtr> body;
    SourcePos bodyEnd;             // end of the body (the `}` / end of `=> expr`) — the scope extent for locals (§4.8 completion)
    bool isExpect = false;         // `expect fn` — a capability signature with no body (§4.4)
    std::string actualTarget;      // `actual(<target>) fn` — the per-target implementation; empty otherwise
    std::vector<AttrUse> attributes; // P37 D: attributes attached to this function
    bool isAsync = false;          // `async fn` — a coroutine; each backend wraps the return in Task/Promise/async def (§4.7)
    std::string originModule;      // module linking (§4.5): "" = entry-own; a canonical path = imported user module; "<prelude>" = core/lib/std
    // P44 D14/D15 (#103): a function the COMPILER wrote — a `Meta` setter's checked-unwrap helper, synthesized by sema
    // in the module whose `Meta` call needs it. `synthesized`: no user spelled it, so the name walker and the D16
    // scope pass skip it whole (as they skip a desugared subtree) and its position is a line-0 identity (D13).
    // `modulePrivate`: not part of the module's API — never imported, and each plugin prints it outside the module's
    // exports as its manifest's `modulePrivate` key declares (`decl.isModulePrivate`).
    bool synthesized = false;
    bool modulePrivate = false;
};

// A per-target call-site binding for a method/property: raw target code with `$this` (the receiver)
// and `$0`,`$1`,… (the arguments) substituted at each use. `$this = …` forms emit a receiver
// assignment. This is how a portable .pg std type (e.g. List<T>) binds to native C#/JS operations.
struct TargetBinding {
    std::string target;   // "csharp" / "typescript"
    std::string code;     // template, e.g. "$this.Add($0)" or "$this = $this.filter(e => !($0(e)))"
    SourcePos pos;
    // P40 §0: the manifest prelude keys this template needs — a std binding's object form
    // `{ "template": …, "requires": [...] }`. Lowering copies them onto the ir::Bound/ir::Extern, and
    // emitting that node records them, so a helper is emitted exactly where its caller is.
    std::vector<std::string> preludeKeys;
    // P42: a std binding's `"simple"` template (StdBinding::simpleTmpl) — lowering picks it over `code` when
    // every placeholder it repeats is rereadable. Empty for source arms and plain-string bindings.
    std::string simpleCode;
};


// P37 D Tier 1 — `extern attribute Name(params) { actual(t) extern("…") [import "…"] | actual(t) refuse }`:
// a typed binding to each target's NATIVE annotation. The `code` template is the ENTIRE annotation line
// emitted verbatim above the declaration (`[X($0)]` / `@X($0)` / `#[X($0)]`); `importLine` is a verbatim
// import/using line accumulated once into the module header. `refuse` = a loud per-target refusal arm.
struct ExternAttrArm {
    std::string target;
    std::string code;
    std::string importLine;
    bool refuse = false;
    SourcePos pos;
};
struct ExternAttrDecl {
    std::string name;
    SourcePos pos;
    SourcePos namePos;
    std::vector<Param> params;
    std::vector<ExternAttrArm> arms;
    std::string originModule;
};

// A member of a record/class/interface body.
enum class MemberKind { Field, Const, Constructor, Method, Operator, Property };
struct Member {
    MemberKind kind;
    SourcePos pos;
    SourcePos namePos;                   // the member-name identifier (go-to-def / semantic-token anchor)
    std::vector<std::string> modifiers;  // abstract/open/override/static/private
    bool isAsync = false;                // `async` method — return wrapped in Task/Promise/async def (§4.7)
    std::string name;                    // field/const/method/operator/property name (Init: "init")
    bool isMutable = false;              // Field/Property: var vs let
    TypeRef type;                        // Field/Const/Property type
    ExprPtr init;                        // Field/Const initializer | Property read-only getter (`=> expr`)
    std::vector<GenericParam> generics;  // Method/Operator
    std::vector<Param> params;           // Method/Operator/Init
    TypeRef returnType;                  // Method/Operator
    std::vector<StmtPtr> body;           // block body
    SourcePos bodyEnd;                   // end of the body (`}` / end of `=> expr`) — scope extent for locals (§4.8)
    ExprPtr exprBody;                    // `=> expr` body
    bool hasBody = false;                // false = stub (interface method `;`)
    bool exprBodied = false;             // true = `=> expr`, false = block
    // Property accessor block `{ get => …; set(v) { … } }` (#39c): the setter half. `hasSetter` marks a
    // read-write computed property; `setterParam` is the value parameter (default `value`); the getter is
    // in init/body/exprBodied as for a read-only property.
    bool hasSetter = false;
    std::string setterParam;
    std::vector<StmtPtr> setterBody;
    std::vector<TargetBinding> bindings; // Method/Property: per-target FFI binding arms; empty = ordinary
    std::vector<AttrUse> attributes;     // P37 D: attributes on a method (v1: methods only among members)
};

struct RecordDecl {
    std::string name;
    SourcePos pos;
    SourcePos namePos;                   // the type-name identifier (go-to-def / semantic-token anchor)
    std::vector<GenericParam> generics;
    std::vector<Param> fields;           // positional fields
    std::vector<TypeRef> bases;          // implemented interfaces
    std::vector<Member> members;         // optional body
    std::string originModule;            // module linking (§4.5): see FunctionDecl.originModule
    // P37 D Tier 2: declared via `attribute Name(params)` — a pure data shape (no body). Reuses the
    // record machinery end-to-end but is EMITTED only if some Meta query materializes it.
    bool isAttribute = false;
    std::vector<AttrUse> attributes;     // attributes attached to this record
};
struct ClassDecl {
    std::vector<std::string> modifiers;
    std::string name;
    SourcePos pos;
    SourcePos namePos;                   // the type-name identifier (go-to-def / semantic-token anchor)
    std::vector<GenericParam> generics;
    std::vector<TypeRef> bases;          // base class and/or interfaces
    std::vector<Member> members;
    bool isExtern = false;               // `extern class`: native-backed std type; not emitted (only its bindings)
    std::vector<TargetBinding> typeBindings; // `extern class`: the `type { actual… }` per-target spelling arms
    std::string originModule;            // module linking (§4.5): see FunctionDecl.originModule
    std::vector<AttrUse> attributes;     // P37 D: attributes attached to this class
    // P40 review r5 #4 (set by sema): same-file classes its static initializers reach (directly or through the
    // bodies they call) — the emission order defines them before this class when it moves the class forward.
    std::vector<std::string> needsClasses;
};
struct InterfaceDecl {
    std::string name;
    SourcePos pos;
    SourcePos namePos;                   // the type-name identifier (go-to-def / semantic-token anchor)
    std::vector<GenericParam> generics;
    std::vector<TypeRef> bases;
    std::vector<Member> members;
    std::string originModule;            // module linking (§4.5): see FunctionDecl.originModule
};
struct ExtensionDecl {                   // `extension fn Receiver.name<...>(...): ret body`
    TypeRef receiver;
    std::string name;
    SourcePos pos;
    std::vector<GenericParam> generics;
    std::vector<Param> params;
    TypeRef returnType = namedType("unit");
    std::vector<StmtPtr> body;
    ExprPtr exprBody;
    bool exprBodied = false;
    std::vector<TargetBinding> bindings; // per-target FFI arms (a bound method on an existing type, e.g. string)
    std::string originModule;            // module linking (§4.5): see FunctionDecl.originModule
};

// A type as source spells it, with no spaces (`List<i32>`, `Map<string,List<u8>>`, `(i32)=>bool`, `i32?`).
inline std::string typeSpelling(const TypeRef& t) {
    std::string s;
    auto list = [&](const std::vector<TypeRef>& ts) {
        for (std::size_t i = 0; i < ts.size(); ++i) s += (i ? "," : "") + typeSpelling(ts[i]);
    };
    if (t.kind == TypeRef::Kind::Named) {
        s = t.name;
        if (!t.args.empty()) { s += "<"; list(t.args); s += ">"; }
    } else {
        s = "(";
        list(t.args);
        s += ")";
        if (t.kind == TypeRef::Kind::Function) s += "=>" + (t.ret.empty() ? std::string("unit") : typeSpelling(t.ret[0]));
    }
    if (t.nullable) s += "?";
    return s;
}
inline bool typeMentionsAny(const TypeRef& t, const std::vector<GenericParam>& gs) {
    if (t.kind == TypeRef::Kind::Named && t.args.empty())
        for (const auto& g : gs) if (g.name == t.name) return true;
    for (const auto& a : t.args) if (typeMentionsAny(a, gs)) return true;
    for (const auto& r : t.ret) if (typeMentionsAny(r, gs)) return true;
    return false;
}
// P42 slice 6: an extension's identity. A receiver with type arguments, none of them one of the extension's type
// variables, is a SPECIALIZATION (`extension fn List<i32>.sum()`): it is keyed by its full spelling (`List<i32>.sum`),
// so `List<i64>.sum` and a generic `List<T>.sum` (keyed `List.sum`, by the receiver's name) are three extensions,
// not duplicates. A call tries the specialization for its receiver first: the more specific one wins. Sema lifts
// the receiver's type variables into `generics` before anything reads the key, so `List<T>` is never mistaken for
// a specialization (only a pass that runs before sema sees it unlifted, and there the spelling is still an identity).
inline std::string extensionKey(const TypeRef& receiver, const std::vector<GenericParam>& generics, const std::string& name) {
    if (!receiver.args.empty() && !typeMentionsAny(receiver, generics)) {
        TypeRef r = receiver;
        r.nullable = false;
        return typeSpelling(r) + "." + name;
    }
    return receiver.name + "." + name;
}
inline std::string extensionKey(const ExtensionDecl& e) { return extensionKey(e.receiver, e.generics, e.name); }
// P43 D15 (slice 14): a USER extension's identity — its key with the declaring module's file id on the method name
// (`i32.twice\x013\xFF`, declkey.hpp). Two modules may each declare `i32.twice`: a call binds the one its module sees
// (sema), and every table keyed by the identity keeps the two apart. A std or core extension keeps the bare key.
inline std::string extensionId(const ExtensionDecl& e) {
    if (e.originModule == "<prelude>" || e.pos.fileId <= 0) return extensionKey(e);
    return extensionKey(e.receiver, e.generics, declkey::make(e.name, e.pos.fileId));
}
// The key an identity was made from (extensionKey): the identity without its trailing file id.
inline std::string extensionIdKey(const std::string& id) { return declkey::dropTrailing(id); }
// The receiver part of a key as an identifier fragment: `List<i32>.sum` -> `List_i32`, `List.map` -> `List`.
// P43 D15: a declaration key (declkey.hpp) inside the receiver is copied whole — the output strips it, and turning its
// bytes into `_` would print the file id.
inline std::string extensionKeyIdent(const std::string& key) {
    std::string recv = key.substr(0, key.rfind('.'));
    std::string out;
    for (std::size_t i = 0; i < recv.size(); ++i) {
        if (const std::size_t n = declkey::infixAt(recv, i)) {
            out.append(recv, i, n);
            i += n - 1;
            continue;
        }
        const char ch = recv[i];
        const bool word = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_';
        if (word) out += ch;
        else if (ch == '?') out += "_opt"; // `List<i32?>` stays apart from `List<i32>`
        else if (!out.empty() && out.back() != '_') out += '_';
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

struct ValueDecl {                       // top-level `const` / `let`
    bool isConst = false;
    std::string name;
    SourcePos pos;
    SourcePos namePos;                   // the value-name identifier (go-to-def / semantic-token anchor)
    TypeRef type;
    bool hasType = false;
    ExprPtr init;
    std::string originModule;            // module linking (§4.5): see FunctionDecl.originModule
    // P40 review r5 #4 (set by sema): same-file classes the initializer reaches — directly or through any body it
    // runs (functions, constructors, methods, extensions, static initializers). They are emitted before the value.
    std::vector<std::string> needsClasses;
};

struct EnumCase {
    std::string name;
    bool hasValue = false;
    long long value = 0;
    SourcePos pos;
};
struct EnumDecl {
    std::string name;
    SourcePos pos;
    SourcePos namePos;                   // the type-name identifier (go-to-def / semantic-token anchor)
    std::vector<EnumCase> cases;
    std::string originModule;            // module linking (§4.5): see FunctionDecl.originModule
};

struct UnionCase {
    std::string name;
    std::vector<Param> params;   // empty = payload-free case
    SourcePos pos;
};
struct UnionDecl {
    std::string name;
    SourcePos pos;
    SourcePos namePos;                   // the type-name identifier (go-to-def / semantic-token anchor)
    std::vector<GenericParam> generics;  // `union Option<T> { … }`
    std::vector<UnionCase> cases;
    std::string originModule;            // module linking (§4.5): see FunctionDecl.originModule
};

struct ImportName {                  // one entry of a `{ a, b as c }` group
    std::string name;
    std::string alias;               // `as X` rebinding (empty = imported under its own name)
};
struct ImportDecl {                  // `import { a, b as c } from "spec"` | `import * as ns from "spec"` | `import "spec"`
    std::string path;                // the decoded specifier string: "std.io", "./physics" (no quotes)
    std::vector<ImportName> names;   // selective group (empty for namespace/bare imports)
    std::string nsAlias;             // `* as ns` -> "ns" (empty unless isNamespace)
    bool isNamespace = false;        // `import * as ns from "spec"`
    SourcePos pos;
};

struct CompilationUnit {
    std::vector<ImportDecl> imports;
    std::vector<EnumDecl> enums;
    std::vector<UnionDecl> unions;
    std::vector<RecordDecl> records;
    std::vector<ClassDecl> classes;
    std::vector<ExternAttrDecl> externAttrs; // P37 D Tier 1 declarations
    std::vector<InterfaceDecl> interfaces;
    std::vector<ExtensionDecl> extensions;
    std::vector<ValueDecl> values;
    std::vector<FunctionDecl> functions;
    // P37 D Tier 2: attribute types some Meta query materializes (filled by sema, read by lowering —
    // an attached-but-unqueried attribute record emits ZERO output).
    std::vector<std::string> metaMaterialized;
    // P43 D16 (slice 14): set by sema (`check`): every call carries its resolution, so lowering reads what a call names
    // from the call itself (a top-level function stamps `overloadName`) instead of matching its name over the unit.
    bool checked = false;
};

// P42 R8: a growing vector must MOVE its elements (see Own): every node type moves without throwing. A new node
// type joins this list; a new SourcePos / TypeRef / node field also joins the parse cache's restamp walk
// (parse_cache.cpp), or a cached module's positions would keep the file id of the compile that parsed it.
static_assert(std::is_nothrow_move_constructible_v<Expr> && std::is_nothrow_move_constructible_v<Stmt> &&
              std::is_nothrow_move_constructible_v<Param> && std::is_nothrow_move_constructible_v<AttrArg> &&
              std::is_nothrow_move_constructible_v<AttrUse> && std::is_nothrow_move_constructible_v<Pattern> &&
              std::is_nothrow_move_constructible_v<MatchArm> && std::is_nothrow_move_constructible_v<FieldInit> &&
              std::is_nothrow_move_constructible_v<CatchClause> && std::is_nothrow_move_constructible_v<Member> &&
              std::is_nothrow_move_constructible_v<FunctionDecl> && std::is_nothrow_move_constructible_v<RecordDecl> &&
              std::is_nothrow_move_constructible_v<ClassDecl> && std::is_nothrow_move_constructible_v<InterfaceDecl> &&
              std::is_nothrow_move_constructible_v<ExtensionDecl> && std::is_nothrow_move_constructible_v<ValueDecl> &&
              std::is_nothrow_move_constructible_v<EnumDecl> && std::is_nothrow_move_constructible_v<UnionDecl> &&
              std::is_nothrow_move_constructible_v<UnionCase> && std::is_nothrow_move_constructible_v<ExternAttrDecl> &&
              std::is_nothrow_move_constructible_v<ImportDecl> && std::is_nothrow_move_constructible_v<TypeRef>,
              "an AST node type must be nothrow-move-constructible (a vector of it would copy, i.e. deep-clone, on growth)");

} // namespace mintplayer::polyglot
