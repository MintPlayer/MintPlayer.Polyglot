#include "mintplayer/polyglot/emitter_base.hpp"
#include "mintplayer/polyglot/declkey.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <set>
#include <stdexcept>
#include <string_view>

// The shared walk machinery for the hand-written backends — see emitter_base.hpp for the abstraction.

namespace mintplayer::polyglot {

// ---- IrExprCtx: the target-independent rule-interpreter seam over the IR ---------------------------------

namespace {
// An integer-width `.pg` type name (i8..u64, and the checked i53) — the language's int family, target-independent.
bool isIntTypeName(const TypeRef& t) {
    if (t.kind != TypeRef::Kind::Named) return false;
    const std::string& n = t.name;
    return n == "i8" || n == "i16" || n == "i32" || n == "i53" || n == "i128" || n == "i64" ||
           n == "u8" || n == "u16" || n == "u32" || n == "u64";
}
bool isFloatTypeName(const TypeRef& t) {
    return t.kind == TypeRef::Kind::Named && (t.name == "f32" || t.name == "f64");
}
bool isInt128Name(const TypeRef& t) { return t.kind == TypeRef::Kind::Named && t.name == "i128"; }
bool isInt64Name(const TypeRef& t) {
    return t.kind == TypeRef::Kind::Named && (t.name == "i64" || t.name == "u64");
}
bool isBoolTypeName(const TypeRef& t) {
    return t.kind == TypeRef::Kind::Named && t.name == "bool";
}
bool isStringTypeName(const TypeRef& t) {
    return t.kind == TypeRef::Kind::Named && t.name == "string";
}
bool isCharTypeName(const TypeRef& t) {
    return t.kind == TypeRef::Kind::Named && t.name == "char";
}

// P40 A3 (S13): an f32 literal denotes the NEAREST f32, so a target that holds f32 in a double must be handed
// that value, not the source text (`0.1f` is 0.10000000149011612 on .NET, and must print that everywhere).
// Returns the source text when the literal is exactly representable (or not an f32), else the shortest
// round-trip spelling of the widened value. The CLI never calls setlocale, so the C conversions use '.'.
std::string widenedF32Text(const std::string& text) {
    std::string t;
    for (char c : text) if (c != '_') t += c;
    const float f = std::strtof(t.c_str(), nullptr);
    const double d = std::strtod(t.c_str(), nullptr);
    const double w = static_cast<double>(f);
    if (w == d || w != w || w - w != 0) return text; // exact, NaN, or overflowed to infinity: keep the source
    char buf[40];
    for (int p = 1; p <= 17; ++p) {
        std::snprintf(buf, sizeof buf, "%.*g", p, w);
        if (std::strtod(buf, nullptr) == w) break;
    }
    std::string s = buf;
    if (s.find_first_of(".eE") == std::string::npos) s += ".0"; // stay a float literal on every target
    return s;
}

// P42 D11: is `e` the `super` receiver (an ir::This lowered from `super`)?
bool isSuperReceiver(const ir::Expr* e) {
    return e && e->kind == ir::ExprKind::This && static_cast<const ir::This&>(*e).isSuper;
}
// The super receiver's enclosing class, when `e` is a Member/MethodCall over `super` ("" otherwise).
std::string superClassOf(const ir::Expr* e) {
    return isSuperReceiver(e) ? static_cast<const ir::This&>(*e).enclosingClass : std::string();
}

// ---- P44 D8 (issue #104): reads a target checker must not narrow across a call (BackendSpec::widenComparedRead)
// A literal or `null`, under any conversion and a numeric sign: the operand that makes a compare narrow a read.
bool isUnitLiteral(const ir::Expr& x) {
    const ir::Expr* p = &x;
    while (p->kind == ir::ExprKind::Cast && static_cast<const ir::Cast&>(*p).operand)
        p = static_cast<const ir::Cast&>(*p).operand.get();
    if (p->kind == ir::ExprKind::Unary && static_cast<const ir::Unary&>(*p).op == "-" && static_cast<const ir::Unary&>(*p).operand)
        p = static_cast<const ir::Unary&>(*p).operand.get();
    switch (p->kind) {
        case ir::ExprKind::Int: case ir::ExprKind::Float: case ir::ExprKind::Bool: case ir::ExprKind::Str:
        case ir::ExprKind::Char: case ir::ExprKind::Null:
            return true;
        default:
            return false;
    }
}
// A read no call can change: `this`, a literal, a local or parameter no lambda assigns (the language narrows those
// itself, SPEC §4), a module value, a static `let` or enum case, and a record or `let` field of such a read. An
// immutable string's bound read (its length) changes only with the string. Anything else — a `var` field, a static
// `var`, a computed property, an element, another bound read, a variable a lambda assigns — may change under a call.
bool stableRead(const ir::Expr& x) {
    switch (x.kind) {
        case ir::ExprKind::This: case ir::ExprKind::Int: case ir::ExprKind::Float: case ir::ExprKind::Bool:
        case ir::ExprKind::Str: case ir::ExprKind::Char: case ir::ExprKind::Null:
            return true;
        case ir::ExprKind::Var:
            return !static_cast<const ir::Var&>(x).assignedInLambda;
        case ir::ExprKind::Cast: {
            const auto& c = static_cast<const ir::Cast&>(x);
            return !c.operand || stableRead(*c.operand);
        }
        case ir::ExprKind::NullAssert: {
            const auto& n = static_cast<const ir::NullAssert&>(x);
            return !n.operand || stableRead(*n.operand);
        }
        case ir::ExprKind::Member: {
            const auto& m = static_cast<const ir::Member&>(x);
            if (m.isProperty) return false;
            if (!m.object) return !(m.staticField && m.staticFieldMutable);
            return m.fieldImmutable && stableRead(*m.object);
        }
        case ir::ExprKind::Bound: {
            const auto& b = static_cast<const ir::Bound&>(x);
            return b.args.empty() && b.receiver && isStringTypeName(b.receiver->type) && !b.receiver->type.nullable &&
                   stableRead(*b.receiver);
        }
        default:
            return false;
    }
}
} // namespace

// Lexically a reference a checker can narrow: an identifier (or `this`) followed only by `.name`, `?.name`, a
// postfix `!` and `[…]` — no call, no operator, and not a literal (`true`, `null`, `5`, `"a"`). A call's result is
// never narrowed, so a bound read that prints as a call needs no widening.
bool textIsReference(const std::string& t) {
    auto identStart = [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return std::isalpha(u) || c == '_' || c == '$' || u >= 0x80 || c == declkey::kOpen || c == declkey::kClose;
    };
    auto ident = [&](char c) { return identStart(c) || std::isdigit(static_cast<unsigned char>(c)); };
    std::size_t i = 0;
    auto name = [&] {
        const std::size_t from = i;
        if (i >= t.size() || !identStart(t[i])) return std::string();
        while (i < t.size() && ident(t[i])) ++i;
        return t.substr(from, i - from);
    };
    const std::string head = name();
    if (head.empty() || head == "true" || head == "false" || head == "null" || head == "undefined" || head == "new" ||
        head == "typeof" || head == "await" || head == "void")
        return false;
    while (i < t.size()) {
        const char c = t[i];
        if (c == '.' || (c == '?' && i + 1 < t.size() && t[i + 1] == '.')) {
            i += c == '.' ? 1 : 2;
            if (name().empty()) return false;
            continue;
        }
        if (c == '!' && (i + 1 >= t.size() || t[i + 1] != '=')) { ++i; continue; }
        if (c == '[') {
            int depth = 0;
            for (; i < t.size(); ++i) {
                const char d = t[i];
                if (d == '"' || d == '\'' || d == '`') { // skip a string literal (backslash escapes)
                    for (++i; i < t.size() && t[i] != d; ++i) if (t[i] == '\\') ++i;
                    continue;
                }
                if (d == '[') ++depth;
                else if (d == ']' && --depth == 0) break;
            }
            if (i >= t.size()) return false;
            ++i;
            continue;
        }
        return false;
    }
    return true;
}

std::string IrExprCtx::get(const std::string& path) const {
    if (path == "node.type") return e_.type.name;
    // P43 D2: `node.type` is the base name, so a rule that casts on it (`wrap`) must not cast a value that may be
    // null — C#'s `(short)(x ?? y)` with a `short?` y throws when y is null.
    if (path == "node.typeNullable") return e_.type.nullable ? "true" : "false";
    if (path == "node.op") {
        if (e_.kind == ir::ExprKind::Binary) return static_cast<const ir::Binary&>(e_).op;
        if (e_.kind == ir::ExprKind::Unary)  return static_cast<const ir::Unary&>(e_).op;
        return targetGet(path);
    }
    if (path == "node.name" && e_.kind == ir::ExprKind::Var)    return static_cast<const ir::Var&>(e_).name;
    if (path == "node.liveModuleRead" && e_.kind == ir::ExprKind::Var) // r5 (part 2)
        return static_cast<const ir::Var&>(e_).liveModuleRead ? "true" : "false";
    if (path == "node.moduleClass") { // P43 D18: the declaring module's class (a module layout only), a key
        if (e_.kind == ir::ExprKind::Var) return static_cast<const ir::Var&>(e_).moduleClass;
        if (e_.kind == ir::ExprKind::Call) return static_cast<const ir::Call&>(e_).moduleClass;
        if (e_.kind == ir::ExprKind::MethodCall) return static_cast<const ir::MethodCall&>(e_).moduleClass;
        return "";
    }
    if (path == "node.code" && e_.kind == ir::ExprKind::Extern) return static_cast<const ir::Extern&>(e_).code;
    if (e_.kind == ir::ExprKind::Binary) { // module facts precomputed in lowering (P19)
        const auto& b = static_cast<const ir::Binary&>(e_);
        if (path == "node.lhsIsRecord")   return b.lhsIsRecord ? "true" : "false";
        if (path == "node.lhsIsUserType") return b.lhsIsUserType ? "true" : "false";
        if (path == "node.lhsIsUnion")    return b.lhsIsUnion ? "true" : "false";     // #57
        if (path == "node.operandsMayBeNull") return b.operandsMayBeNull ? "true" : "false"; // P45 (#120)
        if (path == "node.lhsHasUserEq")  return b.lhsHasUserEq ? "true" : "false";   // #49
        if (path == "node.lhsTypeName" && b.lhs) // P37 C5: static-on-type dispatch (P43 D10: on the bound for a T)
            return b.opOwner.empty() ? b.lhs->type.name : b.opOwner;
        // P37 M3: the rhs is the null literal — Python must emit an IDENTITY test (`is None`): its
        // runtime `==` would still dispatch the user/record __eq__, which derefs the null operand.
        if (path == "node.rhsIsNull" && b.rhs)
            return b.rhs->kind == ir::ExprKind::Null ? "true" : "false";
    }
    if (e_.kind == ir::ExprKind::Unary) { // P37 C (#62): user neg/bnot routing on method-form targets
        const auto& u = static_cast<const ir::Unary&>(e_);
        if (path == "node.operandIsUserType") return u.operandIsUserType ? "true" : "false";
        if (path == "node.operandTypeName" && u.operand) return u.opOwner.empty() ? u.operand->type.name : u.opOwner;
        // P40 review r4 (part 2): `-9223372036854775808` — the i64 minimum, whose magnitude has no positive i64. A
        // target that parses `-N` as the negation of a literal N (PHP: N is a float) spells it its own way.
        if (path == "node.negatesInt64Min") {
            if (u.op != "-" || !u.operand || u.operand->kind != ir::ExprKind::Int) return "false";
            std::string d;
            for (char c : static_cast<const ir::IntLit&>(*u.operand).text) {
                if (c == '_') continue;
                if (c == 'i' || c == 'u') break;
                d += c;
            }
            errno = 0;
            char* end = nullptr;
            const unsigned long long v = std::strtoull(d.c_str(), &end, 0);
            return errno != ERANGE && end != d.c_str() && *end == '\0' && v == 9223372036854775808ull ? "true" : "false";
        }
        // P42 R7: `-N` over a NONZERO integer literal — a constant whose negation needs no normalizing. JS has a -0,
        // which an i53 `-x` with x == 0 would produce and C#'s long has no form of; a literal is never that case.
        if (path == "node.negatesNonZeroIntLit") {
            if (u.op != "-" || !u.operand || u.operand->kind != ir::ExprKind::Int) return "false";
            const std::string& t = static_cast<const ir::IntLit&>(*u.operand).text;
            const std::size_t start = t.size() > 1 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X') ? 2 : 0;
            for (std::size_t i = start; i < t.size() && t[i] != 'i' && t[i] != 'u'; ++i)
                if (t[i] != '0' && t[i] != '_') return "true";
            return "false";
        }
        if (path == "node.hasUnaryOpMethod")
            return u.operandIsUserType && !specTable(spec_, "opMethod", "u" + u.op).empty() ? "true" : "false";
    }
    if (path == "node.convMethod" && e_.kind == ir::ExprKind::Cast) // P37 C: user explicit conversion
        return static_cast<const ir::Cast&>(e_).convMethod;
    if (path == "node.receiverHasIndexer" && e_.kind == ir::ExprKind::Index)
        return static_cast<const ir::Index&>(e_).receiverHasIndexer ? "true" : "false";
    if (e_.kind == ir::ExprKind::Index) { // P45 D15 (issue #113)
        const auto& ix = static_cast<const ir::Index&>(e_);
        if (path == "node.elementCheck")       return ix.elementCheck;
        if (path == "node.elementNeverNull")   return ix.elementNeverNull ? "true" : "false";
        if (path == "node.storedThrough")      return ix.storedThrough ? "true" : "false";
        if (path == "node.operandsRepeatable") return ix.operandsRepeatable ? "true" : "false";
    }
    if (path == "node.insideOperator" && e_.kind == ir::ExprKind::This)
        return static_cast<const ir::This&>(e_).insideOperator ? "true" : "false";
    if (path == "node.insideEqOperator" && e_.kind == ir::ExprKind::This) // P37 C5 (TS static eq)
        return static_cast<const ir::This&>(e_).insideEqOperator ? "true" : "false";
    if (path == "node.operandTypeName" && e_.kind == ir::ExprKind::Cast && // P37 C5 (TS static conversion)
        static_cast<const ir::Cast&>(e_).operand)
        return static_cast<const ir::Cast&>(e_).operand->type.name;
    // Type-class predicates — which `.pg` types are ints/floats/64-bit is a LANGUAGE fact, not a target
    // fact; the per-target part is only which predicate a rule consults.
    if (path == "node.typeIsInt")      return isIntTypeName(e_.type) ? "true" : "false";
    if (path == "node.typeIsSmallInt") // 32-bit-or-narrower (i64/u64 ride BigInt on JS, not bitwise ops; i53 is wider)
        return isIntTypeName(e_.type) && e_.type.name != "i64" && e_.type.name != "u64" && e_.type.name != "i53" &&
                       e_.type.name != "i128"
                   ? "true" : "false";
    if (path == "node.typeIsFloat") return isFloatTypeName(e_.type) ? "true" : "false";
    if (path == "node.typeIsInt64") return isInt64Name(e_.type) ? "true" : "false";
    if (path == "node.typeIsUnsigned") // u8..u64: where a native `~` or bitwise result leaves the type's range
        return e_.type.kind == TypeRef::Kind::Named && (e_.type.name == "u8" || e_.type.name == "u16" ||
                                                        e_.type.name == "u32" || e_.type.name == "u64")
                   ? "true" : "false";
    if (e_.kind == ir::ExprKind::Cast) { // the operand's (source) type classes, for conversion rules
        const TypeRef& from = static_cast<const ir::Cast&>(e_).operand->type;
        if (path == "node.explicitCast")
            return static_cast<const ir::Cast&>(e_).explicitCast ? "true" : "false";
        if (path == "node.castSame")
            return from.kind == TypeRef::Kind::Named && e_.type.kind == TypeRef::Kind::Named &&
                           from.name == e_.type.name
                       ? "true" : "false";
        if (path == "node.fromIsInt")   return isIntTypeName(from) ? "true" : "false";
        if (path == "node.fromIsFloat") return isFloatTypeName(from) ? "true" : "false";
        if (path == "node.fromIsInt64") return isInt64Name(from) ? "true" : "false";
    }
    if (path == "node.hasOpMethod" && e_.kind == ir::ExprKind::Binary) {
        // operator overload -> method call, on targets whose spec declares an opMethod table row
        const auto& b = static_cast<const ir::Binary&>(e_);
        return b.lhsIsUserType && !specTable(spec_, "opMethod", b.op).empty() ? "true" : "false";
    }
    if (e_.kind == ir::ExprKind::NullAssert) { // P40 A4 (node.where / node.message: the emitter's targetGet)
        const auto& n = static_cast<const ir::NullAssert&>(e_);
        if (path == "node.isFail")          return n.operand ? "false" : "true";
        if (path == "node.operandIsSimple") return n.operandIsSimple ? "true" : "false";
        if (path == "node.tempName")        return n.tempName;
    }
    if (e_.kind == ir::ExprKind::AsCast) { // P37 B: guard-shape choice + inline temp (the With pattern)
        const auto& a = static_cast<const ir::AsCast&>(e_);
        if (path == "node.operandIsSimple") return a.operandIsSimple ? "true" : "false";
        if (path == "node.tempName")        return a.tempName;
    }
    if (e_.kind == ir::ExprKind::With) {
        const auto& w = static_cast<const ir::With&>(e_);
        if (path == "node.baseIsSimple")   return w.baseIsSimple ? "true" : "false";
        if (path == "node.tempName")       return w.tempName;
        if (path == "node.ctorArgs.count") return std::to_string(w.ctorArgs.size());
        if (path == "node.fields.count")   return std::to_string(w.fields.size());
        if (path.rfind("node.fields.", 0) == 0 && path.size() > 5 && path.rfind(".name") == path.size() - 5) {
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(12)));
            if (i < w.fields.size()) return w.fields[i].name;
        }
    }
    if (e_.kind == ir::ExprKind::Call) {
        const auto& c = static_cast<const ir::Call&>(e_);
        if (path == "node.callee")        return c.callee;
        if (path == "node.mangledCallee") return c.mangledCallee;
        if (path == "node.isFree")        return c.isFree ? "true" : "false";
        if (path == "node.isRef")         return c.isRef ? "true" : "false";
        if (path == "node.args.count")    return std::to_string(c.args.size());
        if (path == "node.linkCallee")    return c.linkCallee.empty() || c.linkCallee == c.callee ? std::string() : c.linkCallee; // P40 r3 2(e)
        if (path == "node.hasCalleeExpr") return c.calleeExpr ? "true" : "";
        if (path == "node.calleeKind")    return c.calleeExpr ? exprKindName(c.calleeExpr->kind) : "";
        // P43 D18: the callee is a module value read through its module class (PHP `(MainModule::$f)(5)` — unparenthesized,
        // `MainModule::$f(5)` calls the static METHOD named by a local `$f`).
        if (path == "node.calleeIsClassMember")
            return c.calleeExpr && c.calleeExpr->kind == ir::ExprKind::Var &&
                           !static_cast<const ir::Var&>(*c.calleeExpr).moduleClass.empty()
                       ? "true"
                       : "";
    }
    if (e_.kind == ir::ExprKind::Member) {
        const auto& m = static_cast<const ir::Member&>(e_);
        if (path == "node.staticType") return m.staticType;
        if (path == "node.field")      return m.field;
        if (path == "node.nullSafe")   return m.nullSafe ? "true" : "false";
        if (path == "node.isProperty") return m.isProperty ? "true" : "false";
        if (path == "node.staticField")               return m.staticField ? "true" : "false";
        if (path == "node.staticFieldMutable")        return m.staticFieldMutable ? "true" : "false";
        if (path == "node.staticFieldInitIsLiteral")  return m.staticFieldInitIsLiteral ? "true" : "false";
        if (path == "node.superClass")                return superClassOf(m.object.get()); // P42 D11 SuperMember
    }
    if (e_.kind == ir::ExprKind::MethodCall) {
        const auto& mc = static_cast<const ir::MethodCall&>(e_);
        if (path == "node.method")      return mc.method;
        // P40 review r6: an extension called as a free function, by its emitted name (ir::MethodCall::freeName)
        if (path == "node.freeName")    return mc.freeName.empty() ? mc.method : mc.freeName;
        if (path == "node.memberName")  return mc.memberName.empty() ? mc.method : mc.memberName; // P43 D18
        if (path == "node.staticType")  return mc.staticType;
        if (path == "node.isExtension") return mc.isExtension ? "true" : "false";
        if (path == "node.args.count")  return std::to_string(mc.args.size());
        if (path == "node.superClass")  return superClassOf(mc.object.get()); // P42 D11 SuperCall
    }
    if (e_.kind == ir::ExprKind::Lambda) {
        const auto& l = static_cast<const ir::Lambda&>(e_);
        if (path == "node.exprBodied")   return l.exprBodied ? "true" : "false";
        if (path == "node.params.count") return std::to_string(l.params.size());
        // Capture facts (P25 §4.18) — for targets with explicit capture lists (PHP `use (…)`). Captures never
        // include `this` (that is `capturesThis`); `allCapturesByValue` is true when nothing needs a cell.
        if (path == "node.capturesThis")      return l.capturesThis ? "true" : "false";
        if (path == "node.allCapturesByValue") {
            for (const auto& c : l.captures) if (c.needsCell) return "false";
            return "true";
        }
        if (path == "node.captures.count")    return std::to_string(l.captures.size());
        // By-value (non-cell, non-this) captures — Python snapshots these as default args so a loop var is
        // captured PER ITERATION (`lambda …, i=i: …`) rather than by late binding (#46).
        if (path == "node.byValueCaptures.count") {
            std::size_t n = 0; for (const auto& c : l.captures) if (!c.needsCell && !c.isThis) ++n;
            return std::to_string(n);
        }
        if (path.rfind("node.byValueCaptures.", 0) == 0) {
            const std::size_t want = static_cast<std::size_t>(std::stoul(path.substr(21)));
            std::size_t j = 0;
            for (const auto& c : l.captures) if (!c.needsCell && !c.isThis) { if (j == want) return c.name; ++j; }
        }
        if (path.rfind("node.captures.", 0) == 0) { // node.captures.<i>.{name|needsCell}
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(14)));
            const std::size_t dot = path.find('.', 14);
            if (i < l.captures.size() && dot != std::string::npos) {
                const std::string rest = path.substr(dot + 1);
                if (rest == "name")      return l.captures[i].name;
                if (rest == "needsCell") return l.captures[i].needsCell ? "true" : "false";
            }
        }
        if (path.rfind("node.params.", 0) == 0) { // node.params.<i>.{name|hasType}
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(12)));
            const std::size_t dot = path.find('.', 12);
            if (i < l.params.size() && dot != std::string::npos) {
                const std::string rest = path.substr(dot + 1);
                if (rest == "name")    return l.params[i].name;
                if (rest == "hasType") return l.params[i].type.absent() ? "false" : "true";
            }
        }
    }
    if (e_.kind == ir::ExprKind::New) {
        const auto& n = static_cast<const ir::New&>(e_);
        if (path == "node.typeName")   return n.typeName;
        if (path == "node.args.count") return std::to_string(n.args.size());
    }
    if (path == "node.typeArgs.count") { // the node's construction/result/scrutinee type args, per kind
        if (const std::vector<TypeRef>* ta = nodeTypeArgs()) return std::to_string(ta->size());
    }
    if (e_.kind == ir::ExprKind::MakeCase) {
        const auto& mc = static_cast<const ir::MakeCase&>(e_);
        if (path == "node.caseName")     return mc.caseName;
        if (path == "node.fields.count") return std::to_string(mc.fields.size());
        if (path == "node.isBareArm") // P46 D5: a payload-free case of a generic union, as the value of an arm
            return mc.isArm && mc.fields.empty() && !mc.type.args.empty() ? "true" : "false";
        if (path.rfind("node.fields.", 0) == 0 && path.size() > 5 && path.rfind(".name") == path.size() - 5) {
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(12)));
            if (i < mc.fields.size()) return mc.fields[i].name;
        }
    }
    if (path == "node.elements.count") {
        if (e_.kind == ir::ExprKind::ListLit) return std::to_string(static_cast<const ir::ListLit&>(e_).elements.size());
        if (e_.kind == ir::ExprKind::Tuple)   return std::to_string(static_cast<const ir::Tuple&>(e_).elements.size());
    }
    if (path == "node.indices.count" && e_.kind == ir::ExprKind::Index)
        return std::to_string(static_cast<const ir::Index&>(e_).indices.size());
    if (path == "node.elemIsFunction" && e_.kind == ir::ExprKind::ListLit) // a function-typed element needs
        return static_cast<const ir::ListLit&>(e_).elem.kind == TypeRef::Kind::Function ? "true" : "false"; // (…)[] parens
    if (path == "node.isArray") { // a list literal whose target type is the fixed-size Array<T> (vs growable List<T>)
        const bool isArray = e_.kind == ir::ExprKind::ListLit &&
                             static_cast<const ir::ListLit&>(e_).type.name == "Array";
        return isArray ? "true" : "false";
    }
    if (path == "node.armUnion") { // its name, or "" (`{"type": "node.armUnion"}` prints it with its arguments)
        const TypeRef* u = typeRefAt(path);
        return u ? u->name : std::string();
    }
    if (e_.kind == ir::ExprKind::Match) {
        const auto& m = static_cast<const ir::Match&>(e_);
        if (path == "node.arms.count")  return std::to_string(m.arms.size());
        if (path == "node.hasCatchAll") return m.hasCatchAll ? "true" : "false";
        if (path == "node.isStatement") return m.isStatement ? "true" : "false"; // #52
        // P40 review r4 (part 2): the scrutinee's scalar spelling on this target ("" unless a non-null scalar) — TS
        // annotates its match temp with it, or a literal scrutinee (`match "01"`) keeps its literal type and every
        // arm comparison is TS2367 "no overlap" under --strict.
        if (path == "node.scrutineeScalar") {
            const TypeRef& st = m.scrutinee->type;
            if (st.kind != TypeRef::Kind::Named || st.nullable) return "";
            auto it = spec_.scalarType.find(st.name);
            return it == spec_.scalarType.end() ? std::string() : it->second;
        }
        if (path.rfind("node.arms.", 0) == 0) { // node.arms.<i>.<rest>
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(10)));
            const std::size_t dot = path.find('.', 10);
            if (i < m.arms.size() && dot != std::string::npos) {
                const ir::MatchArm& a = m.arms[i];
                const std::string rest = path.substr(dot + 1);
                if (rest == "hasGuard") return a.guard ? "true" : "false";
                if (rest == "pattern.kind") {
                    switch (a.pattern.kind) {
                        case ir::PatternKind::Wildcard: return "wildcard";
                        case ir::PatternKind::Literal:  return "literal";
                        case ir::PatternKind::Binding:  return "binding";
                        case ir::PatternKind::EnumCase: return "enumCase";
                        case ir::PatternKind::Ctor:     return "ctor";
                        case ir::PatternKind::TypeTest: return "typeTest";
                    }
                }
                // A `null` literal pattern: a target whose `==` is loose (PHP `0 == null`, Python `__eq__`)
                // spells it as an identity test instead.
                if (rest == "pattern.isNullLiteral")
                    return (a.pattern.kind == ir::PatternKind::Literal && a.pattern.literal &&
                            a.pattern.literal->kind == ir::ExprKind::Null) ? "true" : "false";
                if (rest == "pattern.binding")       return a.pattern.binding;
                if (rest == "pattern.enumType")      return a.pattern.enumType;
                if (rest == "pattern.enumCase")      return a.pattern.enumCase;
                if (rest == "pattern.ctorCase")      return a.pattern.ctorCase;
                if (rest == "pattern.binders.count") return std::to_string(a.pattern.binders.size());
                if (rest.rfind("pattern.binders.", 0) == 0) { // pattern.binders.<j>.<field>
                    const std::string sub = rest.substr(16);
                    const std::size_t j = static_cast<std::size_t>(std::stoul(sub));
                    const std::size_t jdot = sub.find('.');
                    if (j < a.pattern.binders.size() && jdot != std::string::npos) {
                        const std::string bf = sub.substr(jdot + 1);
                        if (bf == "binding")    return a.pattern.binders[j].binding;
                        if (bf == "field")      return a.pattern.binders[j].field;
                        if (bf == "isLiteral")  return a.pattern.binders[j].literal ? "true" : "false"; // #43
                        if (bf == "isWildcard") // neither a binding nor a literal slot
                            return (!a.pattern.binders[j].literal && a.pattern.binders[j].binding.empty()) ? "true" : "false";
                    }
                }
            }
        }
    }
    if (e_.kind == ir::ExprKind::Interp) { // chunks are scalar text; holes are child exprs (childExpr below)
        const auto& in = static_cast<const ir::Interp&>(e_);
        if (path == "node.chunks.count") return std::to_string(in.chunks.size());
        if (path == "node.holes.count")  return std::to_string(in.holes.size());
        if (path.rfind("node.chunks.", 0) == 0) {
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(12)));
            if (i < in.chunks.size()) return in.chunks[i];
        }
    }
    if (path.rfind("spec.delimited.", 0) == 0) { // spec.delimited.<key>.<open|sep|close>
        const std::string rest = path.substr(15);
        const std::size_t dot = rest.rfind('.');
        if (dot != std::string::npos) {
            auto it = spec_.delimited.find(rest.substr(0, dot));
            if (it != spec_.delimited.end()) {
                const std::string field = rest.substr(dot + 1);
                if (field == "open")  return it->second.open;
                if (field == "sep")   return it->second.sep;
                if (field == "close") return it->second.close;
            }
        }
        return "";
    }
    if (path == "spec.nullLit")  return spec_.nullLit;
    if (path == "spec.trueLit")  return spec_.trueLit;
    if (path == "spec.falseLit") return spec_.falseLit;
    // P45 D13: an i128 literal the target has no literal for. `node.i128Decimal`: its decimal text when it is above the
    // i64 range; `node.i128Hi`/`node.i128Lo`: its two unsigned 64-bit halves when it is above the u64 range; else "".
    if (path.rfind("node.i128", 0) == 0 && e_.kind == ir::ExprKind::Int && e_.type.kind == TypeRef::Kind::Named &&
        e_.type.name == "i128") {
        UInt128 v;
        if (!parseUInt128(static_cast<const ir::IntLit&>(e_).text, v)) return "";
        if (path == "node.i128Decimal") return v.hi || v.lo > 9223372036854775807ull ? decimalText(v) : std::string();
        if (path == "node.i128Hi")      return v.hi ? std::to_string(v.hi) : std::string();
        if (path == "node.i128Lo")      return v.hi ? std::to_string(v.lo) : std::string();
    }
    // P45 (issue #119): a u64 literal above the i64 range, as the bitwise complement of its value, which always fits an
    // i64. A target that keeps a u64's bit pattern in a signed 64-bit int spells the literal `~<this>`; "" otherwise.
    if (path == "node.u64Complement" && e_.kind == ir::ExprKind::Int && e_.type.kind == TypeRef::Kind::Named &&
        e_.type.name == "u64") {
        std::string digits;
        for (char c : static_cast<const ir::IntLit&>(e_).text) if (c != '_') digits += c;
        int base = 10;
        if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) base = 16;
        else if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'b' || digits[1] == 'B')) base = 2;
        const unsigned long long v = std::strtoull(digits.c_str() + (base == 10 ? 0 : 2), nullptr, base);
        return v > 9223372036854775807ULL ? std::to_string(~v) : std::string();
    }
    if (path == "node.text") {
        if (e_.kind == ir::ExprKind::Int)   return static_cast<const ir::IntLit&>(e_).text;
        if (e_.kind == ir::ExprKind::Float) return static_cast<const ir::FloatLit&>(e_).text;
    }
    // P40 A3 (S13): the literal's VALUE for a target that holds f32 in a double — see widenedF32Text.
    if (path == "node.widenedText" && e_.kind == ir::ExprKind::Float) {
        const std::string& text = static_cast<const ir::FloatLit&>(e_).text;
        return e_.type.kind == TypeRef::Kind::Named && e_.type.name == "f32" ? widenedF32Text(text) : text;
    }
    if (path == "node.value") {
        if (e_.kind == ir::ExprKind::Bool) return static_cast<const ir::BoolLit&>(e_).value ? "true" : "false";
        if (e_.kind == ir::ExprKind::Str)  return static_cast<const ir::StrLit&>(e_).value;
        if (e_.kind == ir::ExprKind::Char) return static_cast<const ir::CharLit&>(e_).value;
    }
    // Child type-class predicates: `<child-path>.typeIsBool` / `.typeIsFloat` / … answer the LANGUAGE
    // type-class of any child expression a rule can name — an interp hole type-gates its stringification
    // with these (a bool hole must spell "true"/"false" identically on every target, PRD §3.C).
    {
        static const std::pair<const char*, bool (*)(const TypeRef&)> kChildTypeFacts[] = {
            {".typeIsBool", isBoolTypeName},   {".typeIsFloat", isFloatTypeName},
            {".typeIsInt", isIntTypeName},     {".typeIsInt64", isInt64Name},
            {".typeIsInt128", isInt128Name}, // P45 D13: C# formats one by a helper of its own (.NET 7 and later)
            {".typeIsString", isStringTypeName}, {".typeIsChar", isCharTypeName}, // P40 A3/A6: hole forms
        };
        for (const auto& [suffix, pred] : kChildTypeFacts) {
            const std::size_t n = std::string(suffix).size();
            if (path.size() > n && path.compare(path.size() - n, n, suffix) == 0)
                if (const ir::Expr* child = childExpr(path.substr(0, path.size() - n)))
                    return pred(child->type) ? "true" : "false";
        }
    }
    return targetGet(path);
}

const ir::Expr* IrExprCtx::childExpr(const std::string& path) const {
    if (e_.kind == ir::ExprKind::Binary) {
        const auto& b = static_cast<const ir::Binary&>(e_);
        if (path == "node.lhs") return b.lhs.get();
        if (path == "node.rhs") return b.rhs.get();
    }
    if (path.rfind("node.args.", 0) == 0) { // indexed arg path `node.args.<i>` (from a `map` rule)
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(10)));
        if (e_.kind == ir::ExprKind::Call) {
            const auto& c = static_cast<const ir::Call&>(e_);
            if (i < c.args.size()) return c.args[i].get();
        }
        if (e_.kind == ir::ExprKind::New) {
            const auto& n = static_cast<const ir::New&>(e_);
            if (i < n.args.size()) return n.args[i].get();
        }
        if (e_.kind == ir::ExprKind::MethodCall) {
            const auto& mc = static_cast<const ir::MethodCall&>(e_);
            if (i < mc.args.size()) return mc.args[i].get();
        }
    }
    if (e_.kind == ir::ExprKind::MethodCall && path == "node.object")
        return static_cast<const ir::MethodCall&>(e_).object.get();
    if (e_.kind == ir::ExprKind::Call && path == "node.calleeExpr")
        return static_cast<const ir::Call&>(e_).calleeExpr.get();
    if (e_.kind == ir::ExprKind::MakeCase && path.rfind("node.fields.", 0) == 0) {
        // `node.fields.<i>` and `node.fields.<i>.value` both name the field's value expression.
        const auto& mc = static_cast<const ir::MakeCase&>(e_);
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(12)));
        if (i < mc.fields.size()) return mc.fields[i].value.get();
    }
    if (e_.kind == ir::ExprKind::Member && path == "node.object")
        return static_cast<const ir::Member&>(e_).object.get();
    if (e_.kind == ir::ExprKind::Index) {
        const auto& ix = static_cast<const ir::Index&>(e_);
        if (path == "node.receiver") return ix.receiver.get();
        if (path == "node.index")    return ix.indices.empty() ? nullptr : ix.indices[0].get(); // single-arg alias
        if (path.rfind("node.indices.", 0) == 0) { // indexed subscript `node.indices.<i>` (from a `map` rule)
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(13)));
            if (i < ix.indices.size()) return ix.indices[i].get();
        }
    }
    if (e_.kind == ir::ExprKind::Cond) {
        const auto& c = static_cast<const ir::Cond&>(e_);
        if (path == "node.cond") return c.cond.get();
        if (path == "node.then") return c.then.get();
        if (path == "node.els")  return c.els.get();
    }
    if (path.rfind("node.elements.", 0) == 0) { // indexed element path `node.elements.<i>` (from a `map` rule)
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(14)));
        if (e_.kind == ir::ExprKind::ListLit) {
            const auto& l = static_cast<const ir::ListLit&>(e_);
            if (i < l.elements.size()) return l.elements[i].get();
        }
        if (e_.kind == ir::ExprKind::Tuple) {
            const auto& t = static_cast<const ir::Tuple&>(e_);
            if (i < t.elements.size()) return t.elements[i].get();
        }
    }
    if (path == "node.operand") {
        if (e_.kind == ir::ExprKind::Cast)  return static_cast<const ir::Cast&>(e_).operand.get();
        if (e_.kind == ir::ExprKind::Unary) return static_cast<const ir::Unary&>(e_).operand.get();
        if (e_.kind == ir::ExprKind::Await) return static_cast<const ir::Await&>(e_).operand.get();
        if (e_.kind == ir::ExprKind::IsTest) return static_cast<const ir::IsTest&>(e_).operand.get();
        if (e_.kind == ir::ExprKind::AsCast) return static_cast<const ir::AsCast&>(e_).operand.get();
        if (e_.kind == ir::ExprKind::NullAssert) return static_cast<const ir::NullAssert&>(e_).operand.get();
    }
    if (e_.kind == ir::ExprKind::Lambda && path == "node.body")
        return static_cast<const ir::Lambda&>(e_).body.get();
    if (e_.kind == ir::ExprKind::Interp && path.rfind("node.holes.", 0) == 0) {
        const auto& in = static_cast<const ir::Interp&>(e_);
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(11)));
        if (i < in.holes.size()) return in.holes[i].get();
    }
    if (e_.kind == ir::ExprKind::Match) {
        const auto& m = static_cast<const ir::Match&>(e_);
        if (path == "node.scrutinee") return m.scrutinee.get();
        if (path.rfind("node.arms.", 0) == 0) { // node.arms.<i>.{body|guard|pattern.literal}
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(10)));
            const std::size_t dot = path.find('.', 10);
            if (i < m.arms.size() && dot != std::string::npos) {
                const ir::MatchArm& a = m.arms[i];
                const std::string rest = path.substr(dot + 1);
                if (rest == "body")            return a.body.get();
                if (rest == "guard")           return a.guard.get();
                if (rest == "pattern.literal") return a.pattern.literal.get();
                if (rest.rfind("pattern.binders.", 0) == 0) { // pattern.binders.<j>.literal (issue #43)
                    const std::string sub = rest.substr(16);
                    const std::size_t jdot = sub.find('.');
                    if (jdot != std::string::npos && sub.substr(jdot + 1) == "literal") {
                        const std::size_t j = static_cast<std::size_t>(std::stoul(sub.substr(0, jdot)));
                        if (j < a.pattern.binders.size()) return a.pattern.binders[j].literal.get();
                    }
                }
            }
        }
    }
    if (e_.kind == ir::ExprKind::With) {
        const auto& w = static_cast<const ir::With&>(e_);
        if (path == "node.base") return w.base.get();
        if (path.rfind("node.ctorArgs.", 0) == 0) { // indexed ctor-rebuild arg (from a `map` rule)
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(14)));
            if (i < w.ctorArgs.size()) return w.ctorArgs[i].get();
        }
        if (path.rfind("node.fields.", 0) == 0) { // `node.fields.<i>` / `.value`: the override's value expr
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(12)));
            if (i < w.fields.size()) return w.fields[i].value.get();
        }
    }
    return nullptr;
}

std::string IrExprCtx::emitChild(const std::string& path, const std::string& side) const {
    const ir::Expr* c = childExpr(path);
    if (!c) return "";
    std::string inner = emit_(*c);
    // P44 D8 (issue #104): an `==`/`!=` operand compared with a literal or `null` that reads a location a call can
    // change is spelled so the target checker does not narrow it (TS `(c.code as number) === 100`). The language
    // narrows no such read, and tsc kept the narrowing across a call that changed it (TS2367 on valid code).
    if ((path == "node.lhs" || path == "node.rhs") && e_.kind == ir::ExprKind::Binary && !spec_.widenComparedRead.empty()) {
        const auto& b = static_cast<const ir::Binary&>(e_);
        const ir::Expr* other = path == "node.lhs" ? b.rhs.get() : b.lhs.get();
        if ((b.op == "==" || b.op == "!=") && other && isUnitLiteral(*other) && !stableRead(*c) && textIsReference(inner)) {
            const std::string& w = spec_.widenComparedRead;
            std::string out;
            for (std::size_t i = 0; i < w.size();) {
                if (w.compare(i, 3, "{0}") == 0) { out += inner; i += 3; }
                else if (w.compare(i, 6, "{type}") == 0) { out += renderTypeRef(c->type); i += 6; }
                else out += w[i++];
            }
            inner = std::move(out);
        }
    }
    // P40 review r4 #9: a variable left operand the target would read only after the right operand ran is
    // snapshotted first (BackendSpec::operandSnapshot: PHP `($__c3 = $n) + bump()`). The assignment is its own
    // parenthesized primary, so no precedence wrapping applies.
    if (path == "node.lhs" && e_.kind == ir::ExprKind::Binary && static_cast<const ir::Binary&>(e_).snapshotLhs &&
        !spec_.operandSnapshot.empty()) {
        std::string out = spec_.operandSnapshot;
        const std::string tmp = freshName("__c");
        for (std::size_t at; (at = out.find("{tmp}")) != std::string::npos;) out.replace(at, 5, tmp);
        if (const std::size_t at = out.find("{0}"); at != std::string::npos) out.replace(at, 3, inner);
        return out;
    }
    if (side == "l" || side == "r") { // binary operand: wrap by precedence + associativity (shared policy)
        // A widening cast can emit as pure identity on a target (f32->f64 is textless on TS/Python/PHP),
        // which would silently swallow the parens its operand needs — `(a + b) * x` becoming `a + b * x`
        // (wave-2 f32.pg catch). Judge precedence by the expression UNDER any casts; if the cast does
        // emit real text it self-brackets, so the extra parens are harmless.
        const ir::Expr* eff = c;
        while (eff->kind == ir::ExprKind::Cast && static_cast<const ir::Cast&>(*eff).operand)
            eff = static_cast<const ir::Cast&>(*eff).operand.get();
        // P40 review r5 item 21: a lambda binds looser than every binary operator on every target (its body
        // extends as far right as it can), so as either operand it is always parenthesized — `cb ?? (() => 9)`
        // printed `cb ?? () => 9` (C# CS1525, TS1005).
        if (eff->kind == ir::ExprKind::Lambda) return "(" + inner + ")";
        if (e_.kind == ir::ExprKind::Binary && eff->kind == ir::ExprKind::Binary) {
            const std::string& po = static_cast<const ir::Binary&>(e_).op;
            const std::string& co = static_cast<const ir::Binary&>(*eff).op;
            // Two target quirks precedence levels can't express, both harmless as extra parens on the
            // other targets: JS makes bare `a && b ?? c` a SyntaxError (?? refuses to mix with &&/||
            // unparenthesized), and Python CHAINS comparisons (`a < b == c` means `a < b and b == c`),
            // so a comparison operand of a comparison keeps its parens even where C# wouldn't need them.
            auto logical = [](const std::string& o) { return o == "&&" || o == "||"; };
            auto comparison = [](const std::string& o) {
                return o == "==" || o == "!=" || o == "<" || o == "<=" || o == ">" || o == ">=";
            };
            if ((po == "??" && logical(co)) || (co == "??" && logical(po))) return "(" + inner + ")";
            if (comparison(po) && comparison(co)) return "(" + inner + ")";
            int pp = operatorPrecedence(po);
            int cp = operatorPrecedence(co);
            if (side == "r" ? cp <= pp : cp < pp) return "(" + inner + ")";
        }
        return inner;
    }
    // P40 review r4 #10: a cast can print as anything — `(double)x`, `Number(x)`, or (an identity cast on TS/PHP)
    // its bare operand, so `-f64(-y)` printed `--y`, a pre-decrement. A prefix operator's cast operand is
    // therefore judged on its PRINTED text: wrapped unless that text is lexically primary.
    // P40 review r6 (part 2): "operand" — an operand that more of the enclosing expression's own syntax FOLLOWS
    // (Python's `<then> if c else e`, a match arm's value before its ` if `). A lambda body extends as far right as
    // it can on every target, so there it is always parenthesized, as for a binary operand (r5 #21): Python printed
    // `lambda : 1 if b else None` — a lambda returning `1 if b else None`, not a choice between two values.
    if (side == "operand") return c->kind == ir::ExprKind::Lambda ? "(" + inner + ")" : inner;
    // P44 D1 (issue #108): "primary" — an operand pasted as text into a template whose own operators may bind tighter
    // than the operand's top-level one (a `wrapInt` row such as `($x << 16 >> 16)`): bare only when its printed text
    // is lexically primary. `f & 0xFFFF` printed bare split into `f & (0xFFFF << 16 >> 16)`. Judged on the text, so
    // an operand that already prints parenthesized (`(a + 1 | 0)`) gains nothing.
    if (side == "primary") return textIsPrimary(inner) ? inner : "(" + inner + ")";
    if (side == "unary" && c->kind == ir::ExprKind::Cast) return textIsPrimary(inner) ? inner : "(" + inner + ")";
    if (!side.empty() && wrapAtom(*c, side)) return "(" + inner + ")"; // "recv"/"unary": per-target policy
    return inner;
}

std::string IrExprCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "intSuffix") {
        auto it = spec_.intSuffix.find(args.empty() ? std::string() : args[0]);
        return it == spec_.intSuffix.end() ? std::string() : it->second;
    }
    if (name == "opSpelling")  return spec_.binOp(args.empty() ? std::string() : args[0]);
    // Identifier repair — generic catalog entries parameterized by the spec's `identifiers` block (P19).
    if (name == "ident")      return specIdent(spec_, args.empty() ? std::string() : args[0]);
    if (name == "identType") return specIdentType(spec_, args.empty() ? std::string() : args[0]);
    if (name == "identFn")    return specIdentFn(spec_, args.empty() ? std::string() : args[0]);
    if (name == "mangleName") return specMangle(spec_, args.empty() ? std::string() : args[0]);
    // P40 A1: literal text over the spec's `literals` data — {"fn":"literal","args":["<context>", <text>]} is
    // the escaped body, {"fn":"quoted",…} the same wrapped in the context's quote.
    if (name == "literal" && args.size() >= 2) return specLiteral(spec_, args[0], args[1]);
    if (name == "quoted" && args.size() >= 2)  return specQuoted(spec_, args[0], args[1]);
    // §3.C integer wrap — {"fn":"wrap","args":[<width>, <expr>]} over the spec's `wrapInt` templates (P19).
    // P42 R7: a checked type (i53) takes its range check instead, with the preludes the check calls.
    if (name == "wrap" && args.size() >= 2) {
        if (auto ck = spec_.checkInt.find(args[0]); ck != spec_.checkInt.end()) {
            for (const auto& p : ck->second.preludeKeys) requirePrelude(p);
            return substX(ck->second.tmpl, args[1]);
        }
        return specWrapInt(spec_, args[0], args[1]);
    }
    // Named table lookup — {"fn":"table","args":[<table>, <key>]} over the spec's `tables` data (P19).
    if (name == "table" && args.size() >= 2) return specTable(spec_, args[0], args[1]);
    // Table-template substitution — {"fn":"subst","args":[<table>, <key>, <expr>]}: look the template up,
    // fill its `$x` holes (identity when absent). The conversion rules' width-specific pieces live here.
    if (name == "subst" && args.size() >= 3) return specSubst(spec_, args[0], args[1], args[2]);
    // P40 A6 — {"fn":"parenIfContains","args":[<chars>, <text>]}: parenthesize <text> when it contains any of
    // <chars> (manifest data). C# uses it for an interpolation hole, where a top-level ':' starts a format
    // specifier; a false positive (a ':' nested in a call or a string) costs only harmless parentheses.
    // P44 D5 (issue #101): the text is not final yet. A reference to another module's name is still a declaration key
    // here, and finishEmit may prefix it with the layout's qualifier (C# `global::Ns.`, P43 D18) after this decision,
    // so `{global::Ns.TypesModule.f(v)}` reached the output and C# read `global` with the format `:Ns…` (CS0103).
    // A keyed text counts as containing the qualifier's characters; a same-namespace reference, which stays
    // unqualified, gains only harmless parentheses.
    if (name == "parenIfContains" && args.size() >= 2) {
        const bool now = args[1].find_first_of(args[0]) != std::string::npos;
        const bool later = !now && args[1].find(declkey::kOpen) != std::string::npos &&
                           spec_.moduleLayout.qualifiedPrefix.find_first_of(args[0]) != std::string::npos;
        return now || later ? "(" + args[1] + ")" : args[1];
    }
    // P40 review r4 item 21 — {"fn":"parenIfStarts","args":[<token>, <text>]}: parenthesize <text> when it begins
    // with <token> (manifest data). TS uses it for an arrow's expression body: `() => {…}` would parse an object
    // literal (a union-case construction) as a block.
    if (name == "parenIfStarts" && args.size() >= 2)
        return !args[0].empty() && args[1].compare(0, args[0].size(), args[0]) == 0 ? "(" + args[1] + ")" : args[1];
    if (name == "inlineBlock" && inline_ && e_.kind == ir::ExprKind::Lambda)
        return inline_(static_cast<const ir::Lambda&>(e_).block); // statement-bodied lambda, on one line
    return targetBuiltin(name, args);
}

std::string IrExprCtx::renderType(const std::string& path) const {
    const TypeRef* t = typeRefAt(path);
    return t ? renderTypeRef(*t) : "";
}

// The lowercase kind vocabulary `wrapAtom.recvPrimary` is written in.
const char* exprKindName(ir::ExprKind k) {
    switch (k) {
        case ir::ExprKind::Int: return "int";           case ir::ExprKind::Float: return "float";
        case ir::ExprKind::Bool: return "bool";         case ir::ExprKind::Str: return "str";
        case ir::ExprKind::Char: return "char";         case ir::ExprKind::Null: return "null";
        case ir::ExprKind::Var: return "var";           case ir::ExprKind::This: return "this";
        case ir::ExprKind::Unary: return "unary";       case ir::ExprKind::Await: return "await";
        case ir::ExprKind::Binary: return "binary";     case ir::ExprKind::Cast: return "cast";
        case ir::ExprKind::Call: return "call";         case ir::ExprKind::MethodCall: return "methodCall";
        case ir::ExprKind::Member: return "member";     case ir::ExprKind::New: return "new";
        case ir::ExprKind::MakeCase: return "makeCase"; case ir::ExprKind::Match: return "match";
        case ir::ExprKind::Lambda: return "lambda";     case ir::ExprKind::Extern: return "extern";
        case ir::ExprKind::Index: return "index";       case ir::ExprKind::ListLit: return "listLit";
        case ir::ExprKind::Tuple: return "tuple";       case ir::ExprKind::Bound: return "bound";
        case ir::ExprKind::Interp: return "interp";     case ir::ExprKind::Cond: return "cond";
        case ir::ExprKind::With: return "with";         case ir::ExprKind::IsTest: return "isTest";
        case ir::ExprKind::AsCast: return "asCast";     case ir::ExprKind::NullAssert: return "nullAssert";
    }
    return "";
}

// A bound FFI template is a primary expression iff, outside brackets and string literals, it is nothing but
// identifier characters, placeholders and member/scope punctuation (`.`, `->`, `::`, `?.`, PHP's `\`): then
// `$this.Length`, `String($0)`, `(m.get($0) ?? null)` and `\strlen($0)` are atoms, while `$0 + $1`,
// `new Foo($0)`, `$0 ?? 0` and `!$0` are not. A template that IS a single placeholder (`$0`) is as primary as
// its argument. Purely lexical, so it holds for every target's template syntax without knowing it.
bool boundTemplateIsAtomic(const BackendSpec& spec, const ir::Bound& b) {
    const std::string& t = b.tmpl;
    if (t == "$this" && b.receiver) return !receiverNeedsParens(spec, *b.receiver);
    if (t.size() == 2 && t[0] == '$' && std::isdigit(static_cast<unsigned char>(t[1]))) {
        const std::size_t i = static_cast<std::size_t>(t[1] - '0');
        return i < b.args.size() && !receiverNeedsParens(spec, *b.args[i]);
    }
    return textIsPrimary(t);
}

// The same lexical rule over any emitted text: `x`, `a.b(c)`, `(double)x`, `\strlen($x)` are primary; `-y`,
// `a + b`, `new Foo()` are not (P40 review r4 #10 decides a cast operand's parentheses on its printed text).
bool textIsPrimary(const std::string& t) {
    // P43 D15: a declaration key's bytes (\x01 <digits> \xFF, declkey.hpp) are part of the name they ride on.
    auto isIdent = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$' || c == '\\' || c == declkey::kOpen ||
               c == declkey::kClose;
    };
    if (t.empty()) return false;
    int depth = 0;
    for (std::size_t i = 0; i < t.size(); ++i) {
        const char c = t[i];
        if (c == '"' || c == '\'') { // skip a string literal (backslash escapes)
            for (++i; i < t.size() && t[i] != c; ++i) if (t[i] == '\\') ++i;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') { ++depth; continue; }
        if (c == ')' || c == ']' || c == '}') { --depth; continue; }
        if (depth > 0 || isIdent(c) || c == '.') continue;
        if (c == '-' && i + 1 < t.size() && t[i + 1] == '>') { ++i; continue; }
        if (c == ':' && i + 1 < t.size() && t[i + 1] == ':') { ++i; continue; }
        if (c == '?' && i + 1 < t.size() && t[i + 1] == '.') { ++i; continue; }
        return false;
    }
    return true;
}

bool receiverNeedsParens(const BackendSpec& spec, const ir::Expr& c) {
    if (c.kind == ir::ExprKind::Binary) { // an operator routed to a method (`a.plus(b)`) is a call
        const auto& b = static_cast<const ir::Binary&>(c);
        return !(b.lhsIsUserType && !specTable(spec, "opMethod", b.op).empty());
    }
    if (c.kind == ir::ExprKind::Bound) return !boundTemplateIsAtomic(spec, static_cast<const ir::Bound&>(c));
    const std::string k = exprKindName(c.kind);
    for (const std::string& p : spec.wrapAtomRecvPrimary) if (p == k) return false;
    return true;
}

bool IrExprCtx::wrapAtom(const ir::Expr& c, const std::string& side) const {
    if (side == "recv") return receiverNeedsParens(spec_, c);
    // "unary": a prefix operator's operand (see BackendSpec::wrapAtomRecvPrimary).
    // P40 review r3 2(b): a unary operand that is itself a unary — or a negative literal — is ALWAYS wrapped:
    // `-(-x)` printed bare is `--x`, a pre-decrement (C# returned 2 for `-(-3)`; `--2.5` failed to compile).
    if (c.kind == ir::ExprKind::Unary) return true;
    if (c.kind == ir::ExprKind::Int) return !static_cast<const ir::IntLit&>(c).text.empty() &&
                                            static_cast<const ir::IntLit&>(c).text[0] == '-';
    if (c.kind == ir::ExprKind::Float) return !static_cast<const ir::FloatLit&>(c).text.empty() &&
                                              static_cast<const ir::FloatLit&>(c).text[0] == '-';
    return receiverNeedsParens(spec_, c); // (a Cast operand is judged on its printed text in emitChild)
}

const TypeRef* IrExprCtx::typeRefAt(const std::string& path) const {
    if (path == "node.type") return &e_.type;
    if (path == "node.armUnion") { // P46 D5: the union of which an arm of this `match` or `if` builds a case
        auto unionOf = [](const ir::ExprPtr& x) -> const TypeRef* {
            return x && x->kind == ir::ExprKind::MakeCase && !x->type.name.empty() ? &x->type : nullptr;
        };
        if (e_.kind == ir::ExprKind::Match) {
            for (const auto& a : static_cast<const ir::Match&>(e_).arms)
                if (const TypeRef* u = unionOf(a.body)) return u;
        } else if (e_.kind == ir::ExprKind::Cond) {
            const auto& c = static_cast<const ir::Cond&>(e_);
            if (const TypeRef* u = unionOf(c.then)) return u;
            return unionOf(c.els);
        }
        return nullptr;
    }
    if (path == "node.calleeType" && e_.kind == ir::ExprKind::Call && static_cast<const ir::Call&>(e_).calleeExpr)
        return &static_cast<const ir::Call&>(e_).calleeExpr->type;
    if (path == "node.elem" && e_.kind == ir::ExprKind::ListLit)
        return &static_cast<const ir::ListLit&>(e_).elem;
    if (path.rfind("node.typeArgs.", 0) == 0) { // indexed into the node's kind-dispatched type-arg list
        if (const std::vector<TypeRef>* ta = nodeTypeArgs()) {
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(14)));
            if (i < ta->size()) return &(*ta)[i];
        }
    }
    if (e_.kind == ir::ExprKind::Lambda && path.rfind("node.params.", 0) == 0 &&
        path.size() > 5 && path.rfind(".type") == path.size() - 5) {
        const auto& l = static_cast<const ir::Lambda&>(e_);
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(12)));
        if (i < l.params.size()) return &l.params[i].type;
    }
    if (e_.kind == ir::ExprKind::Match && path.rfind("node.arms.", 0) == 0 &&
        path.size() > 17 && path.rfind(".pattern.testType") == path.size() - 17) { // #38 typed-match test type
        const auto& m = static_cast<const ir::Match&>(e_);
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(10)));
        if (i < m.arms.size()) return &m.arms[i].pattern.testType;
    }
    if (path == "node.testType" && e_.kind == ir::ExprKind::IsTest) // P37 B `is`
        return &static_cast<const ir::IsTest&>(e_).testType;
    if (path == "node.castType" && e_.kind == ir::ExprKind::AsCast) // P37 B `as`
        return &static_cast<const ir::AsCast&>(e_).castType;
    return nullptr;
}

// The TypeRef list `node.typeArgs` names for this node kind: a New's construction type args, a MakeCase's
// result-type args, a Match's scrutinee type args (generic union case patterns need `Full<int>`).
const std::vector<TypeRef>* IrExprCtx::nodeTypeArgs() const {
    if (e_.kind == ir::ExprKind::New)      return &static_cast<const ir::New&>(e_).typeArgs;
    if (e_.kind == ir::ExprKind::MakeCase) return &e_.type.args;
    if (e_.kind == ir::ExprKind::Match)    return &static_cast<const ir::Match&>(e_).scrutinee->type.args;
    if (e_.kind == ir::ExprKind::Call)     return &static_cast<const ir::Call&>(e_).typeArgs; // P40 A4
    return nullptr;
}

// ---- TypeRefCtx ------------------------------------------------------------------------------------------

std::string TypeRefCtx::get(const std::string& path) const {
    if (path == "type.kind") {
        switch (t_.kind) {
            case TypeRef::Kind::Named:    return "named";
            case TypeRef::Kind::Function: return "function";
            case TypeRef::Kind::Tuple:    return "tuple";
        }
    }
    if (path == "type.name")       return t_.name;
    if (path == "type.nameEmpty")  return t_.name.empty() ? "true" : "false";
    if (path == "type.nullable")   return t_.nullable ? "true" : "false";
    if (path == "type.args.count") return std::to_string(t_.args.size());
    if (path == "type.hasRet")     return t_.ret.empty() ? "false" : "true";
    if (path == "type.returnsUnit")
        return (t_.ret.empty() || (t_.ret[0].kind == TypeRef::Kind::Named && t_.ret[0].name == "unit"))
                   ? "true" : "false";
    if (path == "type.scalar") {
        auto it = spec_.scalarType.find(t_.name);
        return it == spec_.scalarType.end() ? std::string() : it->second;
    }
    if (path == "type.isValueType") { // the value-scalar family (C# `T?` = Nullable<T> only for these)
        const std::string& n = t_.name;
        bool v = n == "i8" || n == "i16" || n == "i32" || n == "i53" || n == "i128" || n == "i64" || n == "u8" || n == "u16" ||
                 n == "u32" || n == "u64" || n == "f32" || n == "f64" || n == "bool" || n == "char";
        return v ? "true" : "false";
    }
    if (path == "type.externTemplate") return externTemplate();
    return targetGet(path);
}

std::string TypeRefCtx::renderType(const std::string& path) const {
    if (path == "type.base" && t_.nullable) return renderTypeRef(base_);
    if (path == "type.ret" && !t_.ret.empty()) return renderTypeRef(t_.ret[0]);
    if (path.rfind("type.args.", 0) == 0) {
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(10)));
        if (i < t_.args.size()) return renderTypeRef(t_.args[i]);
    }
    return "";
}

std::string TypeRefCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "ident") return specIdent(spec_, args.empty() ? std::string() : args[0]);
    if (name == "identType") return specIdentType(spec_, args.empty() ? std::string() : args[0]);
    if (name == "substExtern") { // substitute `$0,$1,…` in the extern-class spelling with rendered type args
        const std::string tmpl = externTemplate();
        std::string out;
        for (std::size_t i = 0; i < tmpl.size();) {
            if (tmpl[i] == '$' && i + 1 < tmpl.size() && tmpl[i + 1] >= '0' && tmpl[i + 1] <= '9') {
                const std::size_t idx = static_cast<std::size_t>(tmpl[i + 1] - '0');
                if (idx < t_.args.size()) {
                    std::string a = renderTypeRef(t_.args[idx]);
                    // A TS arrow function type (`() => number`) inside an array template (`$0[]`) must be
                    // parenthesized, or the `[]` binds to the return type (`() => number[]`). ` => ` uniquely
                    // marks a TS function type (C# `Func<>` / Python `Callable[]` / PHP `callable` have none).
                    if (a.find(" => ") != std::string::npos) a = "(" + a + ")";
                    out += a;
                }
                i += 2;
            } else out += tmpl[i++];
        }
        return out;
    }
    return "";
}

std::string EnumDeclCtx::get(const std::string& path) const {
    if (path == "decl.name")        return e_.name;
    if (path == "decl.isPrelude")   return ir::isPreludeOrigin(e_.originModule) ? "true" : "false"; // P40 §0
    if (path == "decl.cases.count") return std::to_string(e_.cases.size());
    if (path.rfind("decl.cases.", 0) == 0) { // decl.cases.<i>.{name|value}
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(11)));
        const std::size_t dot = path.find('.', 11);
        if (i < e_.cases.size() && dot != std::string::npos) {
            const std::string rest = path.substr(dot + 1);
            if (rest == "name")  return e_.cases[i].name;
            if (rest == "value") return std::to_string(e_.cases[i].value);
        }
    }
    return "";
}

// P40 review r6 #10: every declaration-side context records a `require` through its hooks — the owning emitter's
// prelude keys — exactly as an expression context does (EvalContext::requirePrelude; evalRule handles the fn).
void EnumDeclCtx::requirePrelude(const std::string& key) const { hooks_.requirePrelude(key); }
void UnionDeclCtx::requirePrelude(const std::string& key) const { hooks_.requirePrelude(key); }
void InterfaceDeclCtx::requirePrelude(const std::string& key) const { hooks_.requirePrelude(key); }
void MethodDeclCtx::requirePrelude(const std::string& key) const { hooks_.requirePrelude(key); }
void RecordDeclCtx::requirePrelude(const std::string& key) const { hooks_.requirePrelude(key); }
void ClassDeclCtx::requirePrelude(const std::string& key) const { hooks_.requirePrelude(key); }
void FnDeclCtx::requirePrelude(const std::string& key) const { hooks_.requirePrelude(key); }
void ModuleDeclCtx::requirePrelude(const std::string& key) const { hooks_.requirePrelude(key); }
void StmtCtx::requirePrelude(const std::string& key) const { hooks_.requirePrelude(key); }

std::string EnumDeclCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "ident") return hooks_.ident(args.empty() ? std::string() : args[0]);
    if (name == "identType") return hooks_.identType(args.empty() ? std::string() : args[0]);
    return "";
}

std::string UnionDeclCtx::get(const std::string& path) const {
    if (path == "decl.name")        return u_.name;
    if (path == "decl.isPrelude")   return ir::isPreludeOrigin(u_.originModule) ? "true" : "false"; // P40 §0
    if (path == "decl.cases.count") return std::to_string(u_.cases.size());
    if (path.rfind("decl.cases.", 0) == 0) { // decl.cases.<i>.{name | fields.count | fields.<j>.name}
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(11)));
        const std::size_t dot = path.find('.', 11);
        if (i < u_.cases.size() && dot != std::string::npos) {
            const auto& c = u_.cases[i];
            const std::string rest = path.substr(dot + 1);
            if (rest == "name")         return c.name;
            if (rest == "fields.count") return std::to_string(c.fields.size());
            if (rest.rfind("fields.", 0) == 0) {
                const std::string sub = rest.substr(7);
                const std::size_t j = static_cast<std::size_t>(std::stoul(sub));
                if (j < c.fields.size() && sub.find('.') != std::string::npos &&
                    sub.substr(sub.find('.') + 1) == "name")
                    return c.fields[j].name;
            }
        }
    }
    return "";
}

std::string UnionDeclCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "generics") return hooks_.generics(u_.generics);
    if (name == "ident")    return hooks_.ident(args.empty() ? std::string() : args[0]);
    if (name == "identType") return hooks_.identType(args.empty() ? std::string() : args[0]);
    return "";
}

std::string UnionDeclCtx::renderType(const std::string& path) const {
    // decl.cases.<i>.fields.<j>.type — the only TypeRef a union rule renders.
    if (path.rfind("decl.cases.", 0) != 0) return "";
    const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(11)));
    const std::size_t dot = path.find('.', 11);
    if (i >= u_.cases.size() || dot == std::string::npos) return "";
    const std::string rest = path.substr(dot + 1);
    if (rest.rfind("fields.", 0) != 0) return "";
    const std::string sub = rest.substr(7);
    const std::size_t j = static_cast<std::size_t>(std::stoul(sub));
    if (j >= u_.cases[i].fields.size() || sub.find('.') == std::string::npos ||
        sub.substr(sub.find('.') + 1) != "type")
        return "";
    return hooks_.renderTypeRef(u_.cases[i].fields[j].type);
}

std::string DeclHooks::generics(const std::vector<ir::GenericParam>& gs) const {
    const BackendSpec& s = specFn_();
    if (s.genericsStyle.empty() || gs.empty()) return "";
    std::string out = "<";
    for (std::size_t i = 0; i < gs.size(); ++i) {
        if (i) out += ", ";
        out += gs[i].name;
        if (s.genericsStyle == "inlineBounds") {
            bool first = true;
            if (gs[i].classMarker && !s.genericsClassMarker.empty()) { // P43 D9: the marker leads
                out += s.genericsBoundsIntro + s.genericsClassMarker;
                first = false;
            }
            for (const auto& b : gs[i].bounds) {
                if (s.genericsErase.count(b.name)) continue; // compile-time-only marker (INumber)
                out += first ? s.genericsBoundsIntro : s.genericsBoundsSep;
                first = false;
                out += renderTypeRef(b);
            }
        }
    }
    return out + ">";
}

std::string DeclHooks::where(const std::vector<ir::GenericParam>& gs) const {
    const BackendSpec& s = specFn_();
    if (s.genericsStyle != "whereClauses") return "";
    std::string out;
    for (const auto& g : gs) {
        bool first = true;
        if (g.classMarker && !s.genericsClassMarker.empty()) { // P43 D9: C# wants `class` before any other constraint
            out += " where " + g.name + s.genericsBoundsIntro + s.genericsClassMarker;
            first = false;
        }
        for (const auto& b : g.bounds) {
            if (s.genericsErase.count(b.name)) continue; // compile-time-only marker (INumber)
            out += first ? " where " + g.name + s.genericsBoundsIntro : s.genericsBoundsSep;
            first = false;
            out += renderTypeRef(b);
        }
    }
    return out;
}

std::string InterfaceDeclCtx::get(const std::string& path) const {
    if (path == "decl.name")          return it_.name;
    if (path == "decl.isPrelude")     return ir::isPreludeOrigin(it_.originModule) ? "true" : "false"; // P40 §0
    if (path == "decl.bases.count")   return std::to_string(it_.bases.size());
    if (path == "decl.methods.count") return std::to_string(it_.methods.size());
    if (path.rfind("decl.methods.", 0) == 0) { // decl.methods.<i>.{name | params.count | params.<j>.{name|hasDefault}}
        const std::string sub = path.substr(13);
        const std::size_t i = static_cast<std::size_t>(std::stoul(sub));
        const std::size_t dot = sub.find('.');
        if (i < it_.methods.size() && dot != std::string::npos) {
            const ir::Method& m = it_.methods[i];
            const std::string rest = sub.substr(dot + 1);
            if (rest == "name")         return m.name;
            if (rest == "params.count") return std::to_string(m.params.size());
            if (rest.rfind("params.", 0) == 0) {
                const std::string ps = rest.substr(7);
                const std::size_t j = static_cast<std::size_t>(std::stoul(ps));
                const std::size_t pdot = ps.find('.');
                if (j < m.params.size() && pdot != std::string::npos) {
                    const std::string pf = ps.substr(pdot + 1);
                    if (pf == "name")       return m.params[j].name;
                    if (pf == "hasDefault") return m.params[j].defaultValue ? "true" : "false";
                }
            }
        }
    }
    return "";
}

std::string InterfaceDeclCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "generics") {
        if (args.empty() || args[0].empty()) return hooks_.generics(it_.generics);
        const std::size_t i = static_cast<std::size_t>(std::stoul(args[0]));
        return i < it_.methods.size() ? hooks_.generics(it_.methods[i].generics) : "";
    }
    if (name == "ident") return hooks_.ident(args.empty() ? std::string() : args[0]);
    if (name == "identType") return hooks_.identType(args.empty() ? std::string() : args[0]);
    if (name == "where") return hooks_.where(it_.generics);
    return "";
}

std::string InterfaceDeclCtx::renderType(const std::string& path) const {
    if (path.rfind("decl.bases.", 0) == 0) { // decl.bases.<i>
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(11)));
        return i < it_.bases.size() ? hooks_.renderTypeRef(it_.bases[i]) : "";
    }
    if (path.rfind("decl.methods.", 0) != 0) return ""; // decl.methods.<i>.{returnType | params.<j>.type}
    const std::string sub = path.substr(13);
    const std::size_t i = static_cast<std::size_t>(std::stoul(sub));
    const std::size_t dot = sub.find('.');
    if (i >= it_.methods.size() || dot == std::string::npos) return "";
    const ir::Method& m = it_.methods[i];
    const std::string rest = sub.substr(dot + 1);
    if (rest == "returnType") return hooks_.renderTypeRef(m.returnType);
    if (rest.rfind("params.", 0) == 0) {
        const std::string ps = rest.substr(7);
        const std::size_t j = static_cast<std::size_t>(std::stoul(ps));
        if (j < m.params.size() && ps.find('.') != std::string::npos && ps.substr(ps.find('.') + 1) == "type")
            return hooks_.renderTypeRef(m.params[j].type);
    }
    return "";
}

std::string InterfaceDeclCtx::emitChild(const std::string& path, const std::string&) const {
    // decl.methods.<i>.params.<j>.default — a param default re-enters the expression walk.
    if (!emit_ || path.rfind("decl.methods.", 0) != 0) return "";
    const std::string sub = path.substr(13);
    const std::size_t i = static_cast<std::size_t>(std::stoul(sub));
    const std::size_t dot = sub.find('.');
    if (i >= it_.methods.size() || dot == std::string::npos) return "";
    const ir::Method& m = it_.methods[i];
    const std::string rest = sub.substr(dot + 1);
    if (rest.rfind("params.", 0) != 0) return "";
    const std::string ps = rest.substr(7);
    const std::size_t j = static_cast<std::size_t>(std::stoul(ps));
    if (j >= m.params.size() || ps.find('.') == std::string::npos || ps.substr(ps.find('.') + 1) != "default")
        return "";
    return m.params[j].defaultValue ? emit_(*m.params[j].defaultValue) : "";
}

std::string MethodDeclCtx::get(const std::string& path) const {
    if (path == "decl.attrLines.count") return std::to_string(m_.attrLines.size()); // P37 D Tier 1
    if (path.rfind("decl.attrLines.", 0) == 0) {
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(15)));
        if (i < m_.attrLines.size()) return m_.attrLines[i];
    }
    if (path == "decl.kind") {
        switch (m_.kind) {
            case ir::MethodKind::Property: return "property";
            case ir::MethodKind::Operator: return "operator";
            case ir::MethodKind::Method:   return "method";
        }
    }
    if (path == "decl.name")       return m_.name;
    if (path == "decl.isPrelude")  return ownerIsPrelude_ ? "true" : "false"; // P40 §0: the owner's
    if (path == "decl.opSymbol")   return m_.opSymbol;
    if (path == "decl.ownerIsRecord") return m_.ownerIsRecord ? "true" : "false"; // P37 C5 (C# class eq)
    if (path == "decl.owner")      return owner_;
    if (path == "decl.isStatic")   return m_.isStatic ? "true" : "false";
    if (path == "decl.isAsync")    return m_.isAsync ? "true" : "false";
    if (path == "decl.isVirtual")  return m_.isVirtual ? "true" : "false";
    if (path == "decl.isOverride") return m_.isOverride ? "true" : "false";
    if (path == "decl.isAbstract") return m_.isAbstract ? "true" : "false"; // review r5 #9
    if (path == "decl.isIterator") return m_.isIterator ? "true" : "false";
    if (path == "decl.propHasSetter")  return m_.propHasSetter ? "true" : "false"; // accessor-block setter (#39c)
    if (path == "decl.propSetterParam") return m_.setterParamName;
    if (path == "decl.propSetterBody.count") return std::to_string(m_.setterBody.size());
    if (path == "decl.hasSetter")  return m_.pairedSetter ? "true" : "false"; // paired indexer set (#40)
    if (path == "decl.setterValueParam")
        return m_.pairedSetter && !m_.pairedSetter->params.empty() ? m_.pairedSetter->params.back().name : "";
    if (path == "decl.setterBody.count")
        return std::to_string(m_.pairedSetter ? m_.pairedSetter->body.size() : 0);
    if (path == "decl.exprBodied") return m_.exprBodied ? "true" : "false";
    if (path == "decl.body.count") return std::to_string(m_.body.size());
    if (path == "decl.retName")    return m_.returnType.kind == TypeRef::Kind::Named ? m_.returnType.name : "";
    if (path == "decl.returnsUnit")
        return m_.returnType.kind == TypeRef::Kind::Named &&
                       (m_.returnType.name == "unit" || m_.returnType.name.empty())
                   ? "true" : "false";
    if (path == "decl.params.count") return std::to_string(m_.params.size());
    if (path.rfind("decl.params.", 0) == 0) { // decl.params.<i>.{name|hasDefault}
        const std::string sub = path.substr(12);
        const std::size_t i = static_cast<std::size_t>(std::stoul(sub));
        const std::size_t dot = sub.find('.');
        if (i < m_.params.size() && dot != std::string::npos) {
            const std::string rest = sub.substr(dot + 1);
            if (rest == "attrInline") return m_.params[i].attrInline; // P37 D Tier 1
            if (rest == "name")       return m_.params[i].name;
            if (rest == "hasDefault") return m_.params[i].defaultValue ? "true" : "false";
        }
    }
    if (path == "decl.globalRefs.count") return std::to_string(m_.globalRefs.size());
    if (path.rfind("decl.globalRefs.", 0) == 0) {
        const std::size_t gi = static_cast<std::size_t>(std::stoul(path.substr(16)));
        if (gi < m_.globalRefs.size()) return m_.globalRefs[gi];
    }
    return "";
}

std::string MethodDeclCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "generics") return hooks_.generics(m_.generics);
    if (name == "where")    return hooks_.where(m_.generics);
    if (name == "ident")    return hooks_.ident(args.empty() ? std::string() : args[0]);
    if (name == "identType") return hooks_.identType(args.empty() ? std::string() : args[0]);
    return "";
}

std::string MethodDeclCtx::renderType(const std::string& path) const {
    if (path == "decl.returnType") return hooks_.renderTypeRef(m_.returnType);
    if (path.rfind("decl.params.", 0) == 0) { // decl.params.<i>.type
        const std::string sub = path.substr(12);
        const std::size_t i = static_cast<std::size_t>(std::stoul(sub));
        if (i < m_.params.size() && sub.find('.') != std::string::npos && sub.substr(sub.find('.') + 1) == "type")
            return hooks_.renderTypeRef(m_.params[i].type);
    }
    return "";
}

std::string MethodDeclCtx::emitChild(const std::string& path, const std::string&) const {
    if (!emit_) return "";
    if (path == "decl.exprBody") return m_.exprBody ? emit_(*m_.exprBody) : "";
    if (path.rfind("decl.params.", 0) == 0) { // decl.params.<i>.default
        const std::string sub = path.substr(12);
        const std::size_t i = static_cast<std::size_t>(std::stoul(sub));
        if (i < m_.params.size() && sub.find('.') != std::string::npos &&
            sub.substr(sub.find('.') + 1) == "default")
            return m_.params[i].defaultValue ? emit_(*m_.params[i].defaultValue) : "";
    }
    return "";
}

const std::vector<ir::StmtPtr>* MethodDeclCtx::stmtList(const std::string& path) const {
    if (path == "decl.body") return &m_.body;
    if (path == "decl.setterBody" && m_.pairedSetter) { // paired indexer set (#40)
        // P41 D2: the paired setter is ANOTHER body node, emitted inside this getter's rule — its lowering temps
        // are numbered from 0 under the setter, so the `fresh` counter continues from ITS count while it emits.
        hooks_.beginBody(m_.pairedSetter->tempsUsed);
        return &m_.pairedSetter->body;
    }
    if (path == "decl.propSetterBody") return &m_.setterBody; // accessor-block setter (#39c) — same body as the getter
    return nullptr;
}

std::string RecordDeclCtx::get(const std::string& path) const {
    if (path == "decl.attrLines.count") return std::to_string(r_.attrLines.size()); // P37 D Tier 1
    if (path.rfind("decl.attrLines.", 0) == 0) {
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(15)));
        if (i < r_.attrLines.size()) return r_.attrLines[i];
    }
    if (path == "decl.name")          return r_.name;
    if (path == "decl.isPrelude")     return ir::isPreludeOrigin(r_.originModule) ? "true" : "false"; // P40 §0
    if (path == "decl.fields.count")  return std::to_string(r_.fields.size());
    if (path == "decl.bases.count")   return std::to_string(r_.bases.size());
    if (path == "decl.methods.count") return std::to_string(r_.methods.size());
    if (path.rfind("decl.fields.", 0) == 0) { // decl.fields.<i>.{name|typeIsRecord}
        const std::string sub = path.substr(12);
        const std::size_t i = static_cast<std::size_t>(std::stoul(sub));
        const std::size_t dot = sub.find('.');
        if (i < r_.fields.size() && dot != std::string::npos) {
            const std::string rest = sub.substr(dot + 1);
            if (rest == "name") return r_.fields[i].name;
            if (rest == "equality")     return r_.fields[i].equality; // P45 (issue #120)
            if (rest == "typeName")     return r_.fields[i].type.name;
            if (rest == "typeNullable") return r_.fields[i].type.nullable ? "true" : "false";
            if (rest == "typeIsRecord")
                return isRecord_ && isRecord_(r_.fields[i].type) ? "true" : "false";
            if (rest == "typeIsRefCollection") { // List<T>/T[]/Map<K,V> fields compare by REFERENCE in record equality
                                        // (the C# oracle's default field comparer) — targets whose
                                        // native == is value-based (Python list) consult this to emit
                                        // an identity comparison instead.
                const TypeRef& t = r_.fields[i].type;
                return t.kind == TypeRef::Kind::Named && (t.name == "List" || t.name == "Array" || t.name == "Map" ||
                                                               t.name == "HashMap")
                           ? "true" : "false";
            }
        }
    }
    return "";
}

std::string RecordDeclCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "generics") return hooks_.generics(r_.generics);
    if (name == "where")    return hooks_.where(r_.generics);
    if (name == "ident")    return hooks_.ident(args.empty() ? std::string() : args[0]);
    if (name == "identType") return hooks_.identType(args.empty() ? std::string() : args[0]);
    return "";
}

std::string RecordDeclCtx::renderType(const std::string& path) const {
    if (path.rfind("decl.bases.", 0) == 0) { // decl.bases.<i>
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(11)));
        return i < r_.bases.size() ? hooks_.renderTypeRef(r_.bases[i]) : "";
    }
    if (path.rfind("decl.fields.", 0) == 0) { // decl.fields.<i>.type
        const std::string sub = path.substr(12);
        const std::size_t i = static_cast<std::size_t>(std::stoul(sub));
        if (i < r_.fields.size() && sub.find('.') != std::string::npos && sub.substr(sub.find('.') + 1) == "type")
            return hooks_.renderTypeRef(r_.fields[i].type);
    }
    return "";
}

std::unique_ptr<IrDeclCtx> RecordDeclCtx::memberCtx(const std::string& path, std::size_t index) const {
    if (path == "decl.methods" && index < r_.methods.size())
        return std::make_unique<MethodDeclCtx>(r_.methods[index], r_.name, ir::isPreludeOrigin(r_.originModule), hooks_, emit_);
    return nullptr;
}

ClassDeclCtx::ClassDeclCtx(const ir::Class& c, const DeclHooks& hooks, EmitFn emit, TypePred isInterface)
    : c_(c), hooks_(hooks), emit_(std::move(emit)) {
    for (std::size_t i = 0; i < c_.fields.size(); ++i)
        if (c_.fields[i].init) (c_.fields[i].isStatic ? staticInit_ : instanceInit_).push_back(i);
    if (c_.baseHasInit)
        for (std::size_t i : instanceInit_) if (!c_.fields[i].initIsLiteral) deferInit_.push_back(i);
    for (std::size_t i = 0; i < c_.bases.size(); ++i) {
        if (isInterface && isInterface(c_.bases[i])) ifaceBases_.push_back(i);
        else extBase_ = static_cast<int>(i);
    }
}

namespace {
// Split a `<list>.<i>.<field>` path tail into its index + trailing field ("" when the path is bare).
bool splitIndexed(const std::string& path, std::size_t prefixLen, std::size_t& idx, std::string& field) {
    const std::string sub = path.substr(prefixLen);
    if (sub.empty() || sub[0] < '0' || sub[0] > '9') return false;
    idx = static_cast<std::size_t>(std::stoul(sub));
    const std::size_t dot = sub.find('.');
    field = dot == std::string::npos ? std::string() : sub.substr(dot + 1);
    return true;
}

// Can a lowered statement list complete normally? The same reachability rules sema's flow pass applies to
// the source (flow.cpp) — read here so a template can tell that falling off a construct is impossible.
bool irBreaksOut(const std::vector<ir::StmtPtr>& b); // a `break` that leaves the ENCLOSING loop
bool irCompletes(const std::vector<ir::StmtPtr>& b) {
    for (const auto& s : b) {
        if (!s) continue;
        switch (s->kind) {
            case ir::StmtKind::Return: case ir::StmtKind::Throw:
            case ir::StmtKind::Break:  case ir::StmtKind::Continue:
                return false;
            case ir::StmtKind::If: {
                const auto& i = static_cast<const ir::If&>(*s);
                if (!irCompletes(i.thenBody) && i.hasElse && !irCompletes(i.elseBody)) return false;
                break;
            }
            case ir::StmtKind::While: {
                const auto& w = static_cast<const ir::While&>(*s);
                const bool infinite = w.cond && w.cond->kind == ir::ExprKind::Bool &&
                                      static_cast<const ir::BoolLit&>(*w.cond).value;
                if (infinite && !irBreaksOut(w.body)) return false;
                break;
            }
            case ir::StmtKind::Use:
                if (!irCompletes(static_cast<const ir::Use&>(*s).body)) return false;
                break;
            case ir::StmtKind::Try: {
                const auto& t = static_cast<const ir::Try&>(*s);
                bool any = irCompletes(t.body);
                for (const auto& c : t.catches) any = any || irCompletes(c.body);
                if (!any || (t.hasFinally && !irCompletes(t.finallyBody))) return false;
                break;
            }
            default:
                break;
        }
    }
    return true;
}
bool irBreaksOut(const std::vector<ir::StmtPtr>& b) {
    for (const auto& s : b) {
        if (!s) continue;
        switch (s->kind) {
            case ir::StmtKind::Break: return true;
            case ir::StmtKind::If: {
                const auto& i = static_cast<const ir::If&>(*s);
                if (irBreaksOut(i.thenBody) || irBreaksOut(i.elseBody)) return true;
                break;
            }
            case ir::StmtKind::Use:
                if (irBreaksOut(static_cast<const ir::Use&>(*s).body)) return true;
                break;
            case ir::StmtKind::Try: {
                const auto& t = static_cast<const ir::Try&>(*s);
                if (irBreaksOut(t.body) || irBreaksOut(t.finallyBody)) return true;
                for (const auto& c : t.catches) if (irBreaksOut(c.body)) return true;
                break;
            }
            default: // a nested loop's `break` is its own
                break;
        }
    }
    return false;
}
} // namespace

std::string ClassDeclCtx::get(const std::string& path) const {
    if (path == "decl.attrLines.count") return std::to_string(c_.attrLines.size()); // P37 D Tier 1
    if (path.rfind("decl.attrLines.", 0) == 0) {
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(15)));
        if (i < c_.attrLines.size()) return c_.attrLines[i];
    }
    if (path == "decl.name")             return c_.name;
    if (path == "decl.isPrelude")        return ir::isPreludeOrigin(c_.originModule) ? "true" : "false"; // P40 §0
    if (path == "decl.isStd")            return ir::isStdOrigin(c_.originModule) ? "true" : "false"; // P42 D21
    if (path == "decl.bases.count")      return std::to_string(c_.bases.size());
    if (path == "decl.methods.count")    return std::to_string(c_.methods.size());
    if (path == "decl.fields.count")     return std::to_string(c_.fields.size());
    if (path == "decl.hasInit")          return c_.hasInit ? "true" : "false";
    if (path == "decl.hasSuper")         return c_.hasSuper ? "true" : "false";
    if (path == "decl.baseHasInit")      return c_.baseHasInit ? "true" : "false";
    if (path == "decl.needsCtor")        return c_.hasInit || !instanceInit_.empty() ? "true" : "false";
    if (path == "decl.initBody.count")   return std::to_string(c_.initBody.size());
    if (path == "decl.superArgs.count")  return std::to_string(c_.superArgs.size());
    if (path == "decl.initParams.count") return std::to_string(c_.initParams.size());
    if (path == "decl.hasExtBase")       return extBase_ >= 0 ? "true" : "false";
    if (path == "decl.ifaceBases.count")         return std::to_string(ifaceBases_.size());
    if (path == "decl.staticInitFields.count")   return std::to_string(staticInit_.size());
    if (path == "decl.literalStaticInitCount") { // the static inits a target may keep inside the class body
        std::size_t n = 0;
        for (std::size_t i : staticInit_) if (c_.fields[i].initIsLiteral) ++n;
        return std::to_string(n);
    }
    if (path == "decl.instanceInitFields.count") return std::to_string(instanceInit_.size());
    if (path == "decl.isAbstract")       return c_.isAbstract ? "true" : "false"; // review r5 #9
    if (path == "decl.deferredInitFields.count") return std::to_string(deferInit_.size()); // review r5 #7
    std::size_t i = 0;
    std::string f;
    if (path.rfind("decl.deferredInitFields.", 0) == 0 && splitIndexed(path, 24, i, f) && i < deferInit_.size() && f == "name")
        return c_.fields[deferInit_[i]].name;
    if (path.rfind("decl.fields.", 0) == 0 && splitIndexed(path, 12, i, f) && i < c_.fields.size()) {
        const ir::ClassField& fld = c_.fields[i];
        if (f == "deferInit") // review r5 #7
            return std::find(deferInit_.begin(), deferInit_.end(), i) != deferInit_.end() ? "true" : "false";
        if (f == "attrLines.count") return std::to_string(fld.attrLines.size()); // P37 D Tier 1
        if (f.rfind("attrLines.", 0) == 0) {
            const std::size_t j = static_cast<std::size_t>(std::stoul(f.substr(10)));
            if (j < fld.attrLines.size()) return fld.attrLines[j];
        }
        if (f == "name")      return fld.name;
        if (f == "isStatic")  return fld.isStatic ? "true" : "false";
        if (f == "isMutable") return fld.isMutable ? "true" : "false";
        if (f == "hasInit")   return fld.init ? "true" : "false";
        if (f == "initIsLiteral") return fld.initIsLiteral ? "true" : "false";
        if (f == "shadowsBaseRoot") // P40 B2: the plugin's `baseRootMembers` table lists `<root>.<member>`
            return !c_.baseRoot.empty() && !fld.isStatic &&
                           !hooks_.table("baseRootMembers", c_.baseRoot + "." + fld.name).empty()
                       ? "true" : "false";
    }
    if (path.rfind("decl.initParams.", 0) == 0 && splitIndexed(path, 16, i, f) && i < c_.initParams.size()) {
        if (f == "attrInline") return c_.initParams[i].attrInline; // P37 D Tier 1
        if (f == "name")       return c_.initParams[i].name;
        if (f == "hasDefault") return c_.initParams[i].defaultValue ? "true" : "false";
    }
    if (path.rfind("decl.staticInitFields.", 0) == 0 && splitIndexed(path, 22, i, f) && i < staticInit_.size()) {
        if (f == "name") return c_.fields[staticInit_[i]].name;
        if (f == "isMutable")     return c_.fields[staticInit_[i]].isMutable ? "true" : "false";
        if (f == "initIsLiteral") return c_.fields[staticInit_[i]].initIsLiteral ? "true" : "false";
        if (f == "hoisted.count") return std::to_string(c_.fields[staticInit_[i]].hoisted.size()); // P42
    }
    if (path.rfind("decl.instanceInitFields.", 0) == 0 && splitIndexed(path, 24, i, f) && i < instanceInit_.size()) {
        if (f == "name") return c_.fields[instanceInit_[i]].name;
        if (f == "hoisted.count") return std::to_string(c_.fields[instanceInit_[i]].hoisted.size()); // P42
    }
    if (path == "decl.superHoisted.count") return std::to_string(c_.superHoisted.size()); // P42
    return "";
}

std::string ClassDeclCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "generics") return hooks_.generics(c_.generics);
    if (name == "where")    return hooks_.where(c_.generics);
    if (name == "ident")    return hooks_.ident(args.empty() ? std::string() : args[0]);
    if (name == "identType") return hooks_.identType(args.empty() ? std::string() : args[0]);
    return "";
}

std::string ClassDeclCtx::renderType(const std::string& path) const {
    if (path == "decl.extBase")
        return extBase_ >= 0 ? hooks_.renderTypeRef(c_.bases[static_cast<std::size_t>(extBase_)]) : "";
    std::size_t i = 0;
    std::string f;
    if (path.rfind("decl.bases.", 0) == 0 && splitIndexed(path, 11, i, f) && i < c_.bases.size() && f.empty())
        return hooks_.renderTypeRef(c_.bases[i]);
    if (path.rfind("decl.ifaceBases.", 0) == 0 && splitIndexed(path, 16, i, f) && i < ifaceBases_.size() && f.empty())
        return hooks_.renderTypeRef(c_.bases[ifaceBases_[i]]);
    if (path.rfind("decl.fields.", 0) == 0 && splitIndexed(path, 12, i, f) && i < c_.fields.size() && f == "type")
        return hooks_.renderTypeRef(c_.fields[i].type);
    if (path.rfind("decl.initParams.", 0) == 0 && splitIndexed(path, 16, i, f) && i < c_.initParams.size() && f == "type")
        return hooks_.renderTypeRef(c_.initParams[i].type);
    return "";
}

std::string ClassDeclCtx::emitChild(const std::string& path, const std::string&) const {
    if (!emit_) return "";
    std::size_t i = 0;
    std::string f;
    // P41 D2: a class holds SEVERAL body nodes (ir.hpp BODY NODES) — the constructor (superArgs, initParams
    // defaults, initBody) and each field initializer — and its rule interleaves them with the members' own
    // contexts, so each one re-seeds the per-body counters where its code starts.
    // P42: a list of hoisted block-lambda defs the rule did not emit before its expression is an internal error.
    auto requireHoisted = [&](const std::vector<ir::StmtPtr>& defs, const std::string& what) {
        if (!defs.empty() && !hoistedEmitted_.count(&defs))
            throw std::runtime_error("internal: " + what + " of class '" + c_.name + "' hoisted block-lambda defs "
                                     "the target's class rule never emitted (it must emit their `hoisted` list first)");
    };
    auto fieldInit = [&](std::size_t fi) -> std::string {
        requireHoisted(c_.fields[fi].hoisted, "the initializer of '" + c_.fields[fi].name + "'");
        hooks_.beginBody(c_.fields[fi].tempsUsed);
        return emit_(*c_.fields[fi].init);
    };
    if (path.rfind("decl.superArgs.", 0) == 0 && splitIndexed(path, 15, i, f) && i < c_.superArgs.size() && f.empty()) {
        requireHoisted(c_.superHoisted, "a base-constructor argument");
        hooks_.beginBody(c_.tempsUsed);
        return emit_(*c_.superArgs[i]);
    }
    if (path.rfind("decl.fields.", 0) == 0 && splitIndexed(path, 12, i, f) && i < c_.fields.size() && f == "init")
        return c_.fields[i].init ? fieldInit(i) : "";
    if (path.rfind("decl.initParams.", 0) == 0 && splitIndexed(path, 16, i, f) && i < c_.initParams.size() && f == "default") {
        hooks_.beginBody(c_.tempsUsed);
        return c_.initParams[i].defaultValue ? emit_(*c_.initParams[i].defaultValue) : "";
    }
    if (path.rfind("decl.staticInitFields.", 0) == 0 && splitIndexed(path, 22, i, f) && i < staticInit_.size() && f == "init")
        return fieldInit(staticInit_[i]);
    if (path.rfind("decl.instanceInitFields.", 0) == 0 && splitIndexed(path, 24, i, f) && i < instanceInit_.size() && f == "init")
        return fieldInit(instanceInit_[i]);
    if (path.rfind("decl.deferredInitFields.", 0) == 0 && splitIndexed(path, 24, i, f) && i < deferInit_.size() && f == "init")
        return fieldInit(deferInit_[i]); // review r5 #7
    return "";
}

const std::vector<ir::StmtPtr>* ClassDeclCtx::stmtList(const std::string& path) const {
    if (path == "decl.initBody") {
        hooks_.beginBody(c_.tempsUsed); // P41 D2: the constructor body node (see emitChild)
        return &c_.initBody;
    }
    // P42: hoisted block-lambda defs, each emitted just before the expression it was hoisted out of (see
    // emitChild's requireHoisted). They belong to that expression's body node.
    if (path == "decl.superHoisted") {
        hoistedEmitted_.insert(&c_.superHoisted);
        hooks_.beginBody(c_.tempsUsed);
        return &c_.superHoisted;
    }
    std::size_t i = 0;
    std::string f;
    const ir::ClassField* fld = nullptr;
    if (path.rfind("decl.staticInitFields.", 0) == 0 && splitIndexed(path, 22, i, f) && i < staticInit_.size())
        fld = &c_.fields[staticInit_[i]];
    else if (path.rfind("decl.instanceInitFields.", 0) == 0 && splitIndexed(path, 24, i, f) && i < instanceInit_.size())
        fld = &c_.fields[instanceInit_[i]];
    if (!fld || f != "hoisted") return nullptr;
    hoistedEmitted_.insert(&fld->hoisted);
    hooks_.beginBody(fld->tempsUsed);
    return &fld->hoisted;
}

std::unique_ptr<IrDeclCtx> ClassDeclCtx::memberCtx(const std::string& path, std::size_t index) const {
    if (path == "decl.methods" && index < c_.methods.size())
        return std::make_unique<MethodDeclCtx>(c_.methods[index], c_.name, ir::isPreludeOrigin(c_.originModule), hooks_, emit_);
    return nullptr;
}

std::string FnDeclCtx::get(const std::string& path) const {
    if (path == "decl.attrLines.count") return std::to_string(f_.attrLines.size()); // P37 D Tier 1
    if (path.rfind("decl.attrLines.", 0) == 0) {
        const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(15)));
        if (i < f_.attrLines.size()) return f_.attrLines[i];
    }
    if (path == "decl.name")        return f_.name;
    if (path == "decl.mangledName") return f_.mangledName;
    if (path == "decl.linkName") return f_.linkName.empty() || f_.linkName == f_.name ? std::string() : f_.linkName; // P40 r3 2(e)
    if (path == "decl.emitName")    return f_.mangledName.empty() ? f_.name : f_.mangledName;
    if (path == "decl.memberName")  return f_.memberName.empty() ? f_.name : f_.memberName; // P43 D18
    // A std/core/lib prelude function (originModule "<prelude>"), emitted into EVERY module. On a target
    // with one global function namespace (PHP), that redeclares it across `require`d files — the plugin
    // guards such a fn (e.g. `function_exists`). Inert for namespaced targets (C#/TS/Python) that don't read it.
    if (path == "decl.isPrelude")   return ir::isPreludeOrigin(f_.originModule) ? "true" : "false";
    // P42 D21: a std module's function, written once per OUTPUT DIRECTORY in its own `__polyglot_std_*` file. Two
    // directories' copies can be loaded into one process, so a one-global-namespace target guards it as it
    // guards a prelude fn (identical bytes, so whichever copy loads first is the same function).
    if (path == "decl.isStd")       return ir::isStdOrigin(f_.originModule) ? "true" : "false";
    // P44 D14 (#103): a compiler-synthesized helper outside the module's API (a `Meta` setter's unwrap). How a plugin
    // spells that is its manifest's `modulePrivate` key: "fact" plugins read this path (load-time checked).
    if (path == "decl.isModulePrivate") return f_.modulePrivate ? "true" : "false";
    if (path == "decl.isAsync")     return f_.isAsync ? "true" : "false";
    if (path == "decl.isIterator")  return f_.isIterator ? "true" : "false";
    if (path == "decl.exprBodied")  return f_.exprBodied ? "true" : "false";
    if (path == "decl.body.count")  return std::to_string(f_.body.size());
    if (path == "decl.retName")     return f_.returnType.kind == TypeRef::Kind::Named ? f_.returnType.name : "";
    if (path == "decl.returnsUnit")
        return f_.returnType.kind == TypeRef::Kind::Named &&
                       (f_.returnType.name == "unit" || f_.returnType.name.empty())
                   ? "true" : "false";
    if (path == "decl.params.count")     return std::to_string(f_.params.size());
    if (path == "decl.paramsTail.count") return std::to_string(f_.params.empty() ? 0 : f_.params.size() - 1);
    std::size_t i = 0;
    std::string f;
    if (path.rfind("decl.params.", 0) == 0 && splitIndexed(path, 12, i, f) && i < f_.params.size()) {
        if (f == "attrInline") return f_.params[i].attrInline; // P37 D Tier 1
        if (f == "name")       return f_.params[i].name;
        if (f == "hasDefault") return f_.params[i].defaultValue ? "true" : "false";
    }
    if (path.rfind("decl.paramsTail.", 0) == 0 && splitIndexed(path, 16, i, f) && i + 1 < f_.params.size()) {
        if (f == "name")       return f_.params[i + 1].name;
        if (f == "hasDefault") return f_.params[i + 1].defaultValue ? "true" : "false";
    }
    if (path == "decl.globalRefs.count") return std::to_string(f_.globalRefs.size());
    if (path.rfind("decl.globalRefs.", 0) == 0) {
        const std::size_t gi = static_cast<std::size_t>(std::stoul(path.substr(16)));
        if (gi < f_.globalRefs.size()) return f_.globalRefs[gi];
    }
    return "";
}

std::string FnDeclCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "generics") return hooks_.generics(f_.generics);
    if (name == "where")    return hooks_.where(f_.generics);
    if (name == "ident")    return hooks_.ident(args.empty() ? std::string() : args[0]);
    if (name == "identType") return hooks_.identType(args.empty() ? std::string() : args[0]);
    if (name == "identFn")  return hooks_.identFn(args.empty() ? std::string() : args[0]);
    if (name == "mangle")   return hooks_.mangle(args.empty() ? std::string() : args[0]);
    return "";
}

std::string FnDeclCtx::renderType(const std::string& path) const {
    if (path == "decl.returnType") return hooks_.renderTypeRef(f_.returnType);
    std::size_t i = 0;
    std::string f;
    if (path.rfind("decl.params.", 0) == 0 && splitIndexed(path, 12, i, f) && i < f_.params.size() && f == "type")
        return hooks_.renderTypeRef(f_.params[i].type);
    if (path.rfind("decl.paramsTail.", 0) == 0 && splitIndexed(path, 16, i, f) && i + 1 < f_.params.size() && f == "type")
        return hooks_.renderTypeRef(f_.params[i + 1].type);
    return "";
}

std::string FnDeclCtx::emitChild(const std::string& path, const std::string&) const {
    if (!emit_) return "";
    if (path == "decl.exprBody") return f_.exprBody ? emit_(*f_.exprBody) : "";
    std::size_t i = 0;
    std::string f;
    if (path.rfind("decl.params.", 0) == 0 && splitIndexed(path, 12, i, f) && i < f_.params.size() && f == "default")
        return f_.params[i].defaultValue ? emit_(*f_.params[i].defaultValue) : "";
    if (path.rfind("decl.paramsTail.", 0) == 0 && splitIndexed(path, 16, i, f) && i + 1 < f_.params.size() && f == "default")
        return f_.params[i + 1].defaultValue ? emit_(*f_.params[i + 1].defaultValue) : "";
    return "";
}

const std::vector<ir::StmtPtr>* FnDeclCtx::stmtList(const std::string& path) const {
    return path == "decl.body" ? &f_.body : nullptr;
}

ModuleDeclCtx::ModuleDeclCtx(const ir::Module& m, const DeclHooks& hooks, EmitFn emit,
                             const std::string& target, TypePred isRecordType, TypePred isInterface)
    : m_(m), hooks_(hooks), emit_(std::move(emit)),
      isRecord_(std::move(isRecordType)), isInterface_(std::move(isInterface)) {
    for (std::size_t i = 0; i < m_.functions.size(); ++i) {
        const ir::Function& f = m_.functions[i];
        if (f.actualTarget.empty() || f.actualTarget == target) fns_.push_back(i);
        if (entry_ < 0 && f.isEntry) entry_ = static_cast<int>(i);
    }
    order_ = ir::declarationOrder(m_, fns_);
}

std::string ModuleDeclCtx::get(const std::string& path) const {
    if (path == "module.enums.count")      return std::to_string(m_.enums.size());
    if (path == "module.unions.count")     return std::to_string(m_.unions.size());
    if (path == "module.interfaces.count") return std::to_string(m_.interfaces.size());
    if (path == "module.records.count")    return std::to_string(m_.records.size());
    if (path == "module.classes.count")    return std::to_string(m_.classes.size());
    if (path == "module.allLowercaseTypeNames.count") { // review r5 (part 2): C# CS8981 under warnings-as-errors
        auto lower = [](const std::string& keyed) {
            const std::string n = declkey::strip(keyed); // P43 D15: the printed name decides
            if (n.empty()) return false;
            for (char ch : n) if (ch < 'a' || ch > 'z') return false;
            return true;
        };
        std::size_t n = 0;
        for (const auto& c : m_.classes) if (lower(c.name)) ++n;
        for (const auto& r : m_.records) if (lower(r.name)) ++n;
        for (const auto& e : m_.enums) if (lower(e.name)) ++n;
        for (const auto& u : m_.unions) if (lower(u.name)) ++n;
        for (const auto& i : m_.interfaces) if (lower(i.name)) ++n;
        return std::to_string(n);
    }
    if (path == "module.abstractClasses.count") { // review r5 #9 (Python imports abc for them)
        std::size_t n = 0;
        for (const auto& c : m_.classes) if (c.isAbstract) ++n;
        return std::to_string(n);
    }
    if (path == "module.extensions.count") return std::to_string(m_.extensions.size());
    if (path == "module.functions.count")  return std::to_string(fns_.size());
    if (path == "module.globals.count")    return std::to_string(m_.globals.size());
    if (path == "module.imports.count")    return std::to_string(m_.imports.size());
    if (path == "module.order.count")      return std::to_string(order_.size()); // review r4 #7
    if (path == "module.userDecls.count") { // P40 B1: declarations of THIS file's own (non-prelude) code
        std::size_t n = 0;
        auto count = [&n](const auto& vec) {
            for (const auto& d : vec) if (!ir::isPreludeOrigin(d.originModule)) ++n;
        };
        count(m_.enums); count(m_.unions); count(m_.interfaces); count(m_.records);
        count(m_.classes); count(m_.extensions); count(m_.globals);
        for (std::size_t i : fns_) if (!ir::isPreludeOrigin(m_.functions[i].originModule)) ++n;
        return std::to_string(n);
    }
    if (path == "module.attrImportsBlock") { // P37 D Tier 1: verbatim import/using lines, newline-joined
        std::string out;
        for (const auto& l : m_.attrImports) {
            if (!out.empty()) out += "\n";
            out += l;
        }
        return out;
    }
    if (path == "module.linked")           return m_.linked ? "true" : "false";
    // P43 D18: a module-layout target puts this module's functions, extensions and values in its class and the
    // prelude-origin ones in the prelude class — each block is opened only when it has members.
    if (path == "module.userFunctions.count" || path == "module.preludeFunctions.count") {
        const bool prelude = path == "module.preludeFunctions.count";
        std::size_t n = 0;
        for (std::size_t i : fns_) n += ir::isPreludeOrigin(m_.functions[i].originModule) == prelude;
        return std::to_string(n);
    }
    if (path == "module.userExtensions.count" || path == "module.preludeExtensions.count") {
        const bool prelude = path == "module.preludeExtensions.count";
        std::size_t n = 0;
        for (const auto& x : m_.extensions) n += ir::isPreludeOrigin(x.originModule) == prelude;
        return std::to_string(n);
    }
    if (path == "module.userGlobals.count" || path == "module.preludeGlobals.count") {
        const bool prelude = path == "module.preludeGlobals.count";
        std::size_t n = 0;
        for (const auto& g : m_.globals) n += ir::isPreludeOrigin(g.originModule) == prelude;
        return std::to_string(n);
    }
    if (path == "module.stdTypeImports.count") return std::to_string(m_.stdTypeImports.size()); // P43 D18
    if (path.rfind("module.stdTypeImports.", 0) == 0) {
        const std::string idx = path.substr(22);
        if (!idx.empty() && idx.find_first_not_of("0123456789") == std::string::npos) {
            const std::size_t k = static_cast<std::size_t>(std::stoul(idx));
            if (k < m_.stdTypeImports.size()) return m_.stdTypeImports[k];
        }
    }
    if (path == "module.stdNamespace")     return m_.stdNamespace; // P47 D19
    if (path == "module.stdFunctionsInternal") return m_.stdFunctionsInternal ? "true" : "false"; // P47 D19
    if (path == "module.isStd")            return m_.moduleIsStd ? "true" : "false"; // P43 D18
    if (path == "module.namespace")        return m_.moduleNamespace; // P43 D18 ("" = the global namespace)
    if (path == "module.class")            return m_.moduleClass;     // P43 D18: a declaration key
    if (path == "module.hasEntry")         return entry_ >= 0 ? "true" : "false";
    if (entry_ >= 0) {
        const ir::Function& e = m_.functions[static_cast<std::size_t>(entry_)];
        if (path == "module.entry.isAsync")     return e.isAsync ? "true" : "false";
        if (path == "module.entry.mangledName") return e.mangledName;
        if (path == "module.entry.name")        return e.name;
    }
    std::size_t i = 0;
    std::string f;
    if (path.rfind("module.globals.", 0) == 0 && splitIndexed(path, 15, i, f) && i < m_.globals.size()) {
        if (f == "name")    return m_.globals[i].name;
        if (f == "isConst") return m_.globals[i].isConst ? "true" : "false";
        if (f == "hasInit") return m_.globals[i].init ? "true" : "false";
        if (f == "isPrelude") return ir::isPreludeOrigin(m_.globals[i].originModule) ? "true" : "false"; // P40 §0
        if (f == "isStd") return ir::isStdOrigin(m_.globals[i].originModule) ? "true" : "false"; // P43 D18
        if (f == "hoisted.count") return std::to_string(m_.globals[i].hoisted.size()); // P42
    }
    if (path.rfind("module.order.", 0) == 0 && splitIndexed(path, 13, i, f) && i < order_.size()) {
        if (f == "kind")  return order_[i].kind;
        if (f == "list")  return order_[i].list;
        if (f == "index") return std::to_string(order_[i].index);
    }
    if (path.rfind("module.imports.", 0) == 0 && splitIndexed(path, 15, i, f) && i < m_.imports.size()) {
        if (f == "path")        return m_.imports[i].path;
        if (f == "package")     return m_.imports[i].package; // P43 D13: a dotted specifier's package part (`..io`)
        if (f == "module")      return m_.imports[i].module;  // P43 D13: and its module name (`reader`)
        if (f == "names")       return m_.imports[i].names;
        if (f == "allNames")    return m_.imports[i].allNames; // P40 B3: bare import -> every name
        if (f == "typeNames")   return m_.imports[i].typeNames; // review r7: no runtime binding (typeOnlyImports)
        if (f == "isNamespace") return m_.imports[i].isNamespace ? "true" : "false";
        if (f == "isLibrary")   return m_.imports[i].library ? "true" : "false"; // P47: from another library's package
        if (f == "ns")          return m_.imports[i].ns;
    }
    return "";
}

std::string ModuleDeclCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "ident")  return hooks_.ident(args.empty() ? std::string() : args[0]);
    if (name == "identType") return hooks_.identType(args.empty() ? std::string() : args[0]);
    if (name == "mangle") return hooks_.mangle(args.empty() ? std::string() : args[0]);
    return "";
}

std::string ModuleDeclCtx::renderType(const std::string& path) const {
    std::size_t i = 0;
    std::string f;
    if (path.rfind("module.globals.", 0) == 0 && splitIndexed(path, 15, i, f) && i < m_.globals.size() && f == "type")
        return hooks_.renderTypeRef(m_.globals[i].type);
    return "";
}

std::string ModuleDeclCtx::emitChild(const std::string& path, const std::string&) const {
    if (!emit_) return "";
    std::size_t i = 0;
    std::string f;
    if (path.rfind("module.globals.", 0) == 0 && splitIndexed(path, 15, i, f) && i < m_.globals.size() && f == "init") {
        const ir::Global& g = m_.globals[i];
        if (!g.hoisted.empty() && !hoistedEmitted_.count(&g.hoisted))
            throw std::runtime_error("internal: the initializer of '" + g.name + "' hoisted block-lambda defs the "
                                     "target's global rule never emitted (it must emit `item.hoisted` first)");
        hooks_.beginBody(g.tempsUsed); // P41 D2: a global's initializer is a body node of its own
        return g.init ? emit_(*g.init) : "";
    }
    return "";
}

const std::vector<ir::StmtPtr>* ModuleDeclCtx::stmtList(const std::string& path) const {
    std::size_t i = 0;
    std::string f;
    if (path.rfind("module.globals.", 0) == 0 && splitIndexed(path, 15, i, f) && i < m_.globals.size() && f == "hoisted") {
        hoistedEmitted_.insert(&m_.globals[i].hoisted);
        hooks_.beginBody(m_.globals[i].tempsUsed); // the defs are part of the initializer's body node
        return &m_.globals[i].hoisted;
    }
    return nullptr;
}

std::unique_ptr<IrDeclCtx> ModuleDeclCtx::memberCtx(const std::string& path, std::size_t index) const {
    if (path == "module.enums" && index < m_.enums.size())
        return std::make_unique<EnumDeclCtx>(m_.enums[index], hooks_);
    if (path == "module.unions" && index < m_.unions.size())
        return std::make_unique<UnionDeclCtx>(m_.unions[index], hooks_);
    if (path == "module.interfaces" && index < m_.interfaces.size())
        return std::make_unique<InterfaceDeclCtx>(m_.interfaces[index], hooks_, emit_);
    if (path == "module.records" && index < m_.records.size())
        return std::make_unique<RecordDeclCtx>(m_.records[index], hooks_, emit_, isRecord_);
    if (path == "module.classes" && index < m_.classes.size())
        return std::make_unique<ClassDeclCtx>(m_.classes[index], hooks_, emit_, isInterface_);
    if (path == "module.extensions" && index < m_.extensions.size())
        return std::make_unique<FnDeclCtx>(m_.extensions[index], hooks_, emit_);
    if (path == "module.functions" && index < fns_.size())
        return std::make_unique<FnDeclCtx>(m_.functions[fns_[index]], hooks_, emit_);
    return nullptr;
}

std::string StmtCtx::get(const std::string& path) const {
    if (s_.kind == ir::StmtKind::LocalFunc) { // P25 §4.18: a hoisted nested def (Python block-lambda lowering)
        const auto& lf = static_cast<const ir::LocalFunc&>(s_);
        if (path == "stmt.name")            return lf.name;
        if (path == "stmt.params.count")    return std::to_string(lf.params.size());
        if (path == "stmt.body.count")      return std::to_string(lf.body.size());
        if (path == "stmt.nonlocals.count") return std::to_string(lf.nonlocals.size());
        if (path.rfind("stmt.params.", 0) == 0) {
            std::size_t i = 0;
            std::string f;
            if (splitIndexed(path, 12, i, f) && i < lf.params.size() && f == "name") return lf.params[i].name;
        }
        if (path.rfind("stmt.nonlocals.", 0) == 0) {
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(15)));
            if (i < lf.nonlocals.size()) return lf.nonlocals[i];
        }
    }
    if (s_.kind == ir::StmtKind::IndexAssign) {
        const auto& ia = static_cast<const ir::IndexAssign&>(s_);
        if (path == "stmt.indices.count") return std::to_string(ia.indices.size());
        if (path == "stmt.elementCheck")  return ia.elementCheck; // P45 D15 (issue #113)
    }
    if (s_.kind == ir::StmtKind::Assign) { // P42 D11 SuperMemberSet: `super.p = v` (a property setter)
        const auto& a = static_cast<const ir::Assign&>(s_);
        const auto* m = a.target && a.target->kind == ir::ExprKind::Member
                            ? static_cast<const ir::Member*>(a.target.get()) : nullptr;
        if (path == "stmt.op")         return a.op;
        if (path == "stmt.field")      return m ? m->field : std::string();
        if (path == "stmt.superClass") return m ? superClassOf(m->object.get()) : std::string();
    }
    if (s_.kind == ir::StmtKind::Let) { // `let (a, b) = t` destructuring targets (#39b)
        const auto& l = static_cast<const ir::Let&>(s_);
        if (path == "stmt.names.count") return std::to_string(l.tupleNames.size());
        if (path == "stmt.isMutable")   return l.isMutable ? "true" : "false";
        if (path.rfind("stmt.names.", 0) == 0) {
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(11)));
            if (i < l.tupleNames.size()) return l.tupleNames[i];
        }
    }
    if (s_.kind == ir::StmtKind::For) {
        const auto& f = static_cast<const ir::For&>(s_);
        if (path == "stmt.isRange")   return f.isRange ? "true" : "false";
        if (path == "stmt.inclusive") return f.inclusive ? "true" : "false";
        if (path == "stmt.rangeEndSimple") return f.rangeEndSimple ? "true" : "false"; // P40 D7
        if (path == "stmt.rangeEndTemp")   return f.rangeEndTemp;                      // the hoisted end's name
        if (path == "stmt.inclusiveMayWrap") return f.inclusiveMayWrap ? "true" : "false"; // P40 review B6
        if (path == "stmt.rangeTypeName") return f.rangeType.name; // the loop type, as a table key (B6)
        if (path == "stmt.rangeIs64") { // B6: a 64-bit counter (a target whose native int is 64-bit guards only these)
            const std::string& n = f.rangeType.name;
            return n == "i64" || n == "u64" ? "true" : "false";
        }
        if (path == "stmt.binding")   return f.binding;
        if (path == "stmt.captured")  return f.captured ? "true" : "false"; // #46: a closure captures the binding
        if (path == "stmt.driver")    return f.binding + "__it";            // per-iteration copy's loop counter
        if (path == "stmt.body.count") return std::to_string(f.body.size());
        if (path == "stmt.tupleBindings.count") return std::to_string(f.tupleBindings.size());
        if (path.rfind("stmt.tupleBindings.", 0) == 0) {
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(19)));
            if (i < f.tupleBindings.size()) return f.tupleBindings[i];
        }
    }
    if (s_.kind == ir::StmtKind::Try) {
        const auto& t = static_cast<const ir::Try&>(s_);
        if (path == "stmt.body.count")       return std::to_string(t.body.size());
        if (path == "stmt.hasFinally")       return t.hasFinally ? "true" : "false";
        if (path == "stmt.finallyBody.count") return std::to_string(t.finallyBody.size());
        if (path == "stmt.catches.count")    return std::to_string(t.catches.size());
        if (path == "stmt.hasCatchAll") { // an untyped, unguarded catch handles everything
            for (const auto& c : t.catches)
                if (c.type.name.empty() && !c.guard) return "true";
            return "false";
        }
        if (path == "stmt.catchesHaveGuard") { // any guarded catch forces the fall-through dispatch shape
            for (const auto& c : t.catches)
                if (c.guard) return "true";
            return "false";
        }
        if (path == "stmt.catchesDiverge") { // P40 review A9: no catch body completes normally, so the end of
            for (const auto& c : t.catches)     // an emulated dispatch chain is reached only when nothing matched
                if (irCompletes(c.body)) return "false";
            return "true";
        }
        std::size_t i = 0;
        std::string f;
        if (path.rfind("stmt.catches.", 0) == 0 && splitIndexed(path, 13, i, f) && i < t.catches.size()) {
            const auto& c = t.catches[i];
            if (f == "hasType")    return c.type.name.empty() ? "false" : "true";
            if (f == "typeName")   return c.type.name; // P40 D13: PHP widens a caught `Error` to \Throwable
            if (f == "hasBinding") return c.binding.empty() ? "false" : "true";
            if (f == "binding")    return c.binding;
            if (f == "hasGuard")   return c.guard ? "true" : "false";
            if (f == "body.count") return std::to_string(c.body.size());
        }
    }
    return "";
}

std::string StmtCtx::builtin(const std::string& name, const std::vector<std::string>& args) const {
    if (name == "ident")  return hooks_.ident(args.empty() ? std::string() : args[0]);
    if (name == "identType") return hooks_.identType(args.empty() ? std::string() : args[0]);
    if (name == "mangle") return hooks_.mangle(args.empty() ? std::string() : args[0]);
    if (name == "table" && args.size() >= 2) return hooks_.table(args[0], args[1]); // P40 review B6 (rangeWideType)
    return "";
}

std::string StmtCtx::renderType(const std::string& path) const {
    if (s_.kind == ir::StmtKind::For && path == "stmt.rangeType") // P40 D7: the widened loop-variable type
        return hooks_.renderTypeRef(static_cast<const ir::For&>(s_).rangeType);
    if (s_.kind == ir::StmtKind::Try && path.rfind("stmt.catches.", 0) == 0) { // stmt.catches.<i>.type
        const auto& t = static_cast<const ir::Try&>(s_);
        std::size_t i = 0;
        std::string f;
        if (splitIndexed(path, 13, i, f) && i < t.catches.size() && f == "type")
            return hooks_.renderTypeRef(t.catches[i].type);
    }
    return "";
}

std::string StmtCtx::emitChild(const std::string& path, const std::string&) const {
    if (!emit_) return "";
    if (s_.kind == ir::StmtKind::Let) { // TupleLet init (#39b)
        const auto& l = static_cast<const ir::Let&>(s_);
        if (path == "stmt.init" && l.init) return emit_(*l.init);
    }
    if (s_.kind == ir::StmtKind::IndexAssign) {
        const auto& ia = static_cast<const ir::IndexAssign&>(s_);
        if (path == "stmt.receiver" && ia.receiver) return emit_(*ia.receiver);
        if (path == "stmt.value" && ia.value)       return emit_(*ia.value);
        if (path.rfind("stmt.indices.", 0) == 0) {
            const std::size_t i = static_cast<std::size_t>(std::stoul(path.substr(13)));
            if (i < ia.indices.size()) return emit_(*ia.indices[i]);
        }
    }
    if (s_.kind == ir::StmtKind::Assign) { // P42 D11 SuperMemberSet
        const auto& a = static_cast<const ir::Assign&>(s_);
        if (path == "stmt.target" && a.target) return emit_(*a.target);
        if (path == "stmt.value" && a.value)   return emit_(*a.value);
    }
    if (s_.kind == ir::StmtKind::For) {
        const auto& f = static_cast<const ir::For&>(s_);
        if (path == "stmt.rangeStart" && f.rangeStart) return emit_(*f.rangeStart);
        if (path == "stmt.rangeEnd" && f.rangeEnd)     return emit_(*f.rangeEnd);
        if (path == "stmt.iterable" && f.iterable)     return emit_(*f.iterable);
    }
    if (s_.kind == ir::StmtKind::Try && path.rfind("stmt.catches.", 0) == 0) { // stmt.catches.<i>.guard
        const auto& t = static_cast<const ir::Try&>(s_);
        std::size_t i = 0;
        std::string f;
        if (splitIndexed(path, 13, i, f) && i < t.catches.size() && f == "guard" && t.catches[i].guard)
            return emit_(*t.catches[i].guard);
    }
    return "";
}

const std::vector<ir::StmtPtr>* StmtCtx::stmtList(const std::string& path) const {
    if (s_.kind == ir::StmtKind::LocalFunc && path == "stmt.body") // P25 §4.18
        return &static_cast<const ir::LocalFunc&>(s_).body;
    if (s_.kind == ir::StmtKind::For && path == "stmt.body")
        return &static_cast<const ir::For&>(s_).body;
    if (s_.kind == ir::StmtKind::Try) {
        const auto& t = static_cast<const ir::Try&>(s_);
        if (path == "stmt.body")        return &t.body;
        if (path == "stmt.finallyBody") return &t.finallyBody;
        if (path.rfind("stmt.catches.", 0) == 0) { // stmt.catches.<i>.body
            std::size_t i = 0;
            std::string f;
            if (splitIndexed(path, 13, i, f) && i < t.catches.size() && f == "body")
                return &t.catches[i].body;
        }
    }
    return nullptr;
}

void EmitterBase::runDeclRule(const engine::Rule& r, const engine::EvalContext& ctx, const IrDeclCtx& root,
                              const engine::RuleTable* helpers) {
    // Arm coverage: DECL-flavor rules (Line/Block/Seq/MapDecl/Stmts/Indent/MapMembers) are
    // interpreted here, not by evalRule, so marking only there left every declaration- and
    // statement-shaped rule reported as cold. Both interpreters must mark, or the denominator
    // silently counts arms no instrument can ever reach.
    if (engine::TraceSink* sink = engine::traceSink()) sink->hit(r.srcId, r.offset);
    using K = engine::Rule::Kind;
    if (r.kind == K::Fn && r.s == "preludeSlot") { // P40 §0: mark the placement; write nothing now
        slotHit_ = true;
        slotOffset_ = out_.size();
        slotLine_ = outLine_;
        slotOpen_ = r.parts.size() > 0 ? engine::evalRule(r.parts[0], ctx, helpers) : std::string();
        slotClose_ = r.parts.size() > 1 ? engine::evalRule(r.parts[1], ctx, helpers) : std::string();
        return;
    }
    switch (r.kind) {
        case K::Line:
            line(engine::evalRule(r.parts[0], ctx, helpers));
            return;
        case K::Block: {
            openBlock(engine::evalRule(r.parts[0], ctx, helpers));
            ++indent_;
            for (std::size_t i = 1; i < r.parts.size(); ++i) runDeclRule(r.parts[i], ctx, root, helpers);
            --indent_;
            closeBlock();
            return;
        }
        case K::MapDecl: {
            int n = 0;
            for (char c : ctx.get(r.s + ".count")) { if (c < '0' || c > '9') { n = 0; break; } n = n * 10 + (c - '0'); }
            for (int i = 0; i < n; ++i) {
                engine::ItemCtx item(ctx, ctx.resolvePath(r.s) + "." + std::to_string(i), i);
                // P37 D Tier 1: pre-rendered attribute lines above a line-item decl (class fields) —
                // the same shared-injection trick as MapMembers; item lists without the path no-op.
                int an = 0;
                for (char c : item.get("item.attrLines.count")) { if (c < '0' || c > '9') { an = 0; break; } an = an * 10 + (c - '0'); }
                for (int j = 0; j < an; ++j) line(item.get("item.attrLines." + std::to_string(j)));
                runDeclRule(r.parts[0], item, root, helpers);
            }
            return;
        }
        case K::Stmts: {
            if (const std::vector<ir::StmtPtr>* body = root.stmtList(ctx.resolvePath(r.s)))
                for (const auto& s : *body) emitStmt(*s);
            return;
        }
        case K::Seq:
            for (const auto& p : r.parts) runDeclRule(p, ctx, root, helpers);
            return;
        case K::Indent:
            ++indent_;
            for (const auto& p : r.parts) runDeclRule(p, ctx, root, helpers);
            --indent_;
            return;
        case K::MapMembers: {
            if (!helpers) return;
            auto it = helpers->find(r.s2);
            if (it == helpers->end()) return;
            int n = 0;
            for (char c : ctx.get(r.s + ".count")) { if (c < '0' || c > '9') { n = 0; break; } n = n * 10 + (c - '0'); }
            for (int i = 0; i < n; ++i)
                if (auto sub = root.memberCtx(ctx.resolvePath(r.s), static_cast<std::size_t>(i))) {
                    // P37 D Tier 1: pre-rendered native annotation lines go directly above the decl —
                    // one shared injection point (module decls and members both drive through here),
                    // so no plugin template needs to know attributes exist.
                    const std::string ac = sub->get("decl.attrLines.count");
                    int an = 0;
                    for (char c : ac) { if (c < '0' || c > '9') { an = 0; break; } an = an * 10 + (c - '0'); }
                    // P38: attribute lines are scaffolding above the decl — no origin of their own.
                    for (int j = 0; j < an; ++j) lineHidden(sub->get("decl.attrLines." + std::to_string(j)));
                    // P38: the whole member decl (signature, body brace, trailing brace) belongs to the
                    // declaration; its statements override with their own positions as they are emitted.
                    OriginScope memberScope(*this, sub->declPos());
                    runDeclRule(it->second, *sub, *sub, helpers);
                }
            return;
        }
        case K::MapOrder: { // review r4 #7: each declaration of the order list through its kind's rule
            int n = 0;
            for (char c : ctx.get(r.s + ".count")) { if (c < '0' || c > '9') { n = 0; break; } n = n * 10 + (c - '0'); }
            for (int i = 0; i < n; ++i) {
                const std::string at = r.s + "." + std::to_string(i);
                const std::string kind = ctx.get(at + ".kind");
                const std::string list = ctx.get(at + ".list");
                const std::string idxText = ctx.get(at + ".index");
                const std::size_t idx = idxText.empty() ? 0 : static_cast<std::size_t>(std::stoul(idxText));
                const engine::Rule* k = nullptr;
                for (const auto& p : r.parts) if (p.s == kind) k = &p;
                if (!k) continue; // unreachable: the loader requires a rule for every kind
                if (engine::TraceSink* sink = engine::traceSink()) sink->hit(k->srcId, k->offset);
                if (k->kind == K::MapMembers) {
                    if (!helpers) continue;
                    auto it = helpers->find(k->s2);
                    if (it == helpers->end()) continue;
                    if (auto sub = root.memberCtx(list, idx)) { // as MapMembers: attribute lines, then the decl
                        const std::string ac = sub->get("decl.attrLines.count");
                        int an = 0;
                        for (char c : ac) { if (c < '0' || c > '9') { an = 0; break; } an = an * 10 + (c - '0'); }
                        for (int j = 0; j < an; ++j) lineHidden(sub->get("decl.attrLines." + std::to_string(j)));
                        OriginScope memberScope(*this, sub->declPos());
                        runDeclRule(it->second, *sub, *sub, helpers);
                    }
                } else if (k->kind == K::MapDecl && !k->parts.empty()) { // as MapDecl over the item's own list
                    engine::ItemCtx item(ctx, ctx.resolvePath(list) + "." + std::to_string(idx), static_cast<int>(idx));
                    runDeclRule(k->parts[0], item, root, helpers);
                }
            }
            return;
        }
        case K::Case:
            for (const auto& arm : r.arms)
                if (engine::evalTest(arm.first, ctx)) { runDeclRule(arm.second, ctx, root, helpers); return; }
            if (!r.elseBody.empty()) runDeclRule(r.elseBody[0], ctx, root, helpers);
            return;
        case K::Call: {
            if (!helpers) return;
            auto it = helpers->find(r.s);
            if (it != helpers->end()) runDeclRule(it->second, ctx, root, helpers);
            return;
        }
        default: // a string-flavor rule at declaration position renders as one line
            line(engine::evalRule(r, ctx, helpers));
            return;
    }
}

// ---- InterpretedEmitter: the one data-parameterized backend (P19 slice 7d) ------------------------------

namespace {

// The rule-table key for an expression kind — one shared map (the three per-target switches were
// identical). "" routes to the fixed C++ path (Bound — the FFI template substitution).
const char* exprRuleKey(ir::ExprKind k) {
    switch (k) {
        case ir::ExprKind::Int:      return "Int";
        case ir::ExprKind::Float:    return "Float";
        case ir::ExprKind::Bool:     return "Bool";
        case ir::ExprKind::Null:     return "Null";
        case ir::ExprKind::Str:      return "Str";
        case ir::ExprKind::Char:     return "Char";
        case ir::ExprKind::Var:      return "Var";
        case ir::ExprKind::This:     return "This";
        case ir::ExprKind::Extern:   return "Extern";
        case ir::ExprKind::Await:    return "Await";
        case ir::ExprKind::Call:     return "Call";
        case ir::ExprKind::Member:   return "Member";
        case ir::ExprKind::Index:    return "Index";
        case ir::ExprKind::Cond:     return "Cond";
        case ir::ExprKind::ListLit:  return "ListLit";
        case ir::ExprKind::Tuple:    return "Tuple";
        case ir::ExprKind::New:      return "New";
        case ir::ExprKind::MakeCase: return "MakeCase";
        case ir::ExprKind::Unary:    return "Unary";
        case ir::ExprKind::Cast:     return "Cast";
        case ir::ExprKind::IsTest:   return "IsTest";
        case ir::ExprKind::AsCast:   return "AsCast";
        case ir::ExprKind::NullAssert: return "NullAssert";
        case ir::ExprKind::With:       return "With";
        case ir::ExprKind::Interp:     return "Interp";
        case ir::ExprKind::MethodCall: return "MethodCall";
        case ir::ExprKind::Match:      return "Match";
        case ir::ExprKind::Lambda:     return "Lambda";
        case ir::ExprKind::Binary:     return "Binary";
        default:                       return "";
    }
}

// The expression context: IrExprCtx whose type renderer routes back to the owning emitter.
class GenericExprCtx : public IrExprCtx {
public:
    GenericExprCtx(const ir::Expr& e, const BackendSpec& spec, EmitFn emit, InlineFn inlineBlock,
                   int* fresh, std::unordered_set<std::string>* preludeKeys, InterpretedEmitter& owner)
        : IrExprCtx(e, spec, std::move(emit), std::move(inlineBlock), fresh, preludeKeys), owner_(owner) {}

protected:
    std::string renderTypeRef(const TypeRef& t) const override { return owner_.renderType(t); }
    // P40 A4: the null-assert site is Core-owned (`m.pg:L:C`, from the module's file table), so the
    // message is identical on every target.
    std::string targetGet(const std::string& path) const override {
        if (e_.kind == ir::ExprKind::NullAssert) {
            if (path == "node.where")   return owner_.sourceSite(e_.pos);
            if (path == "node.message") return "null-assert failed (" + owner_.sourceSite(e_.pos) + ")";
        }
        return "";
    }

private:
    InterpretedEmitter& owner_;
};

// The type context: extern-template pick from the module's registry (already target-resolved by
// lowering); recursion routes back to the owning emitter.
class GenericTypeCtx : public TypeRefCtx {
public:
    GenericTypeCtx(const TypeRef& t, const BackendSpec& spec,
                   const std::unordered_map<std::string, const ir::ExternType*>& externs,
                   InterpretedEmitter& owner)
        : TypeRefCtx(t, spec), externs_(externs), owner_(owner) {}

protected:
    std::string externTemplate() const override {
        if (t_.kind != TypeRef::Kind::Named) return "";
        auto it = externs_.find(t_.name);
        return it != externs_.end() ? it->second->typeTmpl : std::string();
    }
    std::string renderTypeRef(const TypeRef& t) const override { return owner_.renderType(t); }
    void requirePrelude(const std::string& key) const override { owner_.requirePrelude(key); }

private:
    const std::unordered_map<std::string, const ir::ExternType*>& externs_;
    InterpretedEmitter& owner_;
};

} // namespace

InterpretedEmitter::InterpretedEmitter(SpecFn spec, const engine::RuleTable& rules,
                                       const OriginMapping* originMapping)
    : specFn_(spec), rules_(rules), hooks_(spec, *this), originMapping_(originMapping) {}

std::string InterpretedEmitter::renderType(const TypeRef& t) {
    GenericTypeCtx ctx(t, spec(), externMap_, *this);
    return engine::evalRule(rules_.at("Type"), ctx, &rules_);
}

std::string InterpretedEmitter::emitExpr(const ir::Expr& e) {
    struct Depth { // see exprDepth_ — bail with one clean error, never a stack overflow (G45).
                   // 400 levels x ~30KB/frame (MSVC Debug worst case) stays inside the 16MB reserve.
        int& d;
        explicit Depth(int& depth) : d(++depth) {
            if (d > 400) throw std::runtime_error(
                "expression is too deeply nested to emit (more than 400 levels) — split it into locals");
        }
        ~Depth() { --d; }
    } depthGuard(exprDepth_);
    // P40 §0: a std binding's `requires` — the helper is recorded exactly when its caller is emitted, so a
    // file only gets the helpers its own code calls.
    if (e.kind == ir::ExprKind::Bound)
        for (const auto& k : static_cast<const ir::Bound&>(e).preludeKeys) requires_.insert(k);
    else if (e.kind == ir::ExprKind::Extern)
        for (const auto& k : static_cast<const ir::Extern&>(e).preludeKeys) requires_.insert(k);
    const char* key = exprRuleKey(e.kind);
    // P42 D11: a member call or read on `super` takes its own rule (C# `base.`, PHP `parent::`, Python
    // `super(C, self).`), never the This-receiver spelling. A bare super never reaches here (sema refuses it).
    if (e.kind == ir::ExprKind::MethodCall && isSuperReceiver(static_cast<const ir::MethodCall&>(e).object.get()))
        key = "SuperCall";
    else if (e.kind == ir::ExprKind::Member && isSuperReceiver(static_cast<const ir::Member&>(e).object.get()))
        key = "SuperMember";
    else if (isSuperReceiver(&e))
        throw std::runtime_error("internal: a bare 'super' reached the emitter (sema admits it only as a receiver)");
    if (key[0] != '\0') {
        auto it = rules_.find(key);
        if (it != rules_.end()) {
            GenericExprCtx ctx(e, spec(), [this](const ir::Expr& c) { return emitExpr(c); },
                               [this](const std::vector<ir::StmtPtr>& b) { return inlineBlock(b); },
                               &tmp_, &requires_, *this);
            std::string s = engine::evalRule(it->second, ctx, &rules_);
            // P40 review r5 item 20: a `?.` read's second absent form (JS `undefined`) is folded into the one
            // `T?` absence by the spec's absentNormalize — unless its consumer folds every absent form itself.
            if (e.kind == ir::ExprKind::Member && !spec().absentNormalizeSuffix.empty()) {
                const auto& m = static_cast<const ir::Member&>(e);
                const auto& folds = spec().absentFoldedBy;
                if (m.nullSafe && std::find(folds.begin(), folds.end(), m.absentConsumer) == folds.end())
                    s = spec().absentNormalizePrefix + s + spec().absentNormalizeSuffix;
            }
            return s;
        }
    }
    if (e.kind == ir::ExprKind::Bound) // the FFI template substitution — fixed machinery over plugin data
        return substBoundTemplate(static_cast<const ir::Bound&>(e).tmpl, static_cast<const ir::Bound&>(e));
    return "";
}

std::string InterpretedEmitter::emit(const ir::Module& m) {
    out_.clear();
    indent_ = 0;
    externMap_.clear();
    // P41 D2/D3: the temp counters are PER BODY — every body node's context seeds them (beginBody) before its
    // code emits; nothing outside a body may mint a temp, so the module-level values are never read.
    tmp_ = 0;
    boundTmpSeq_ = 0;
    doWhileSeq_ = 0;
    requires_.clear();
    slotHit_ = false; // P40 §0: set by the Program rule's preludeSlot marker
    slotOffset_ = 0;
    slotLine_ = 0;
    slotOpen_.clear();
    slotClose_.clear();
    // P38/issue #69: record origins only when the build asked AND this target declares how. Both conditions
    // are data — the Core never asks which language it is emitting.
    originRecords_.clear();
    outLine_ = 0;
    curPos_ = SourcePos{};
    posValid_ = false;
    suppressDirectives_ = false;
    origin_ = (m.originInfo && originMapping_ && originMapping_->recordsOrigins()) ? originMapping_ : nullptr;
    sourceFiles_ = &m.sourceFiles;
    // P40 B1: the module's resolved target options answer `option.<name>` in every rule context for the
    // duration of this emit (the engine reads them; restored on exit so emits never leak into each other).
    engine::ActiveOptionsScope optionsScope(&m.options);
    originBaseDir_ = m.originBaseDir;
    for (const auto& et : m.externTypes) externMap_[et.name] = &et;
    // The two module facts record/class rules read: which named types are records (TS's structural-equals
    // dispatch) and which bases are interfaces (TS's extends/implements split). Computed for every target;
    // a target whose rules never read them is unaffected.
    std::unordered_set<std::string> recordNames, interfaceNames;
    for (const auto& r : m.records) recordNames.insert(r.name);
    for (const auto& i : m.interfaces) interfaceNames.insert(i.name);
    interfaceNames.insert(m.linkedInterfaceNames.begin(), m.linkedInterfaceNames.end()); // review r7: imported ones
    ModuleDeclCtx ctx(m, hooks_, [this](const ir::Expr& e) { return emitExpr(e); }, spec().name,
                      [&recordNames](const TypeRef& t) {
                          return t.kind == TypeRef::Kind::Named && recordNames.count(t.name) != 0;
                      },
                      [&interfaceNames](const TypeRef& t) {
                          return t.kind == TypeRef::Kind::Named && interfaceNames.count(t.name) != 0;
                      });
    runDeclRule(rules_.at("Program"), ctx, ctx, &rules_);
    for (const auto& fn : m.functions)
        if (fn.isEntry) { // an async entry needs the target's event-loop prelude, when it declares one
            if (fn.isAsync) requires_.insert("asyncEntry");
            break;
        }
    // P40 §0: the manifest preludes this file required, in DESCENDING key order (the order the historical
    // top-of-file prepend produced — kept so output is byte-identical where the slot sits at the top).
    std::vector<std::string> sorted;
    for (const auto& k : requires_)
        if (spec().preludes.count(k)) sorted.push_back(k);
    std::sort(sorted.begin(), sorted.end(), std::greater<std::string>());
    // Review r5: a prelude's own requirements (`preludeRequires`) join, each placed before its first dependent.
    std::vector<std::string> keys;
    std::set<std::string> placed;
    std::function<void(const std::string&)> place = [&](const std::string& k) {
        if (!placed.insert(k).second) return;
        if (auto d = spec().preludeRequires.find(k); d != spec().preludeRequires.end())
            for (const auto& dep : d->second) place(dep);
        keys.push_back(k);
    };
    for (const auto& k : sorted) place(k);
    if (keys.empty()) return out_;
    // P38/issue #69: preludes are spliced in AFTER the walk, so they never pass through line() — the one
    // writer of out_ that bypasses the per-line invariant. They are synthesized runtime text with no `.pg`
    // origin, so each piece is wrapped in hidden directives (which removes it from coverage entirely) and
    // every recorded output line past the slot shifts down by the number of lines inserted. Without the
    // shift a source map would point at the wrong lines; the `#line` sink is immune either way, because
    // every directive names an absolute line and nothing is relative to file position.
    const bool hide = origin_ && origin_->emitsDirectives() && !origin_->hidden.empty();
    auto piece = [&](const std::string& text) { return hide ? hideRawBlock(text) : text; };
    std::string block;
    if (!slotOpen_.empty()) block += piece(slotOpen_);
    for (const auto& k : keys) block += piece(spec().preludes.at(k));
    if (!slotClose_.empty()) block += piece(slotClose_);
    const std::size_t at = slotHit_ ? std::min(slotOffset_, out_.size()) : 0;
    const int atLine = slotHit_ ? slotLine_ : 0;
    out_.insert(at, block);
    if (origin_) {
        int added = 0;
        for (char c : block) if (c == '\n') ++added;
        for (auto& rec : originRecords_)
            if (rec.first > atLine) rec.first += added;
        outLine_ += added;
    }
    return out_;
}

// Wrap verbatim, non-line()-produced text so every one of its lines carries a hidden directive. Used for
// preludes, which are prepended after the walk and therefore never see line().
std::string EmitterBase::hideRawBlock(const std::string& text) const {
    if (!origin_ || !origin_->emitsDirectives()) return text;
    std::string out;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t nl = text.find('\n', start);
        const std::size_t end = (nl == std::string::npos) ? text.size() : nl;
        out.append(static_cast<std::size_t>(origin_->column), ' ');
        out += origin_->hidden;
        out += '\n';
        out.append(text, start, end - start);
        out += '\n';
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return out;
}

// P38/issue #69 — substitute every occurrence of `hole` in `s`. The origin templates are plugin data
// (`#line $n "$f"`), so the holes are filled here rather than by any target-specific code.
static void substHole(std::string& s, std::string_view hole, const std::string& value) {
    std::size_t at = 0;
    while ((at = s.find(hole, at)) != std::string::npos) {
        s.replace(at, hole.size(), value);
        at += value.size();
    }
}

std::string EmitterBase::sourceSite(const SourcePos& p) const {
    std::string file = "<input>";
    if (sourceFiles_ && p.fileId > 0 && static_cast<std::size_t>(p.fileId) < sourceFiles_->size() &&
        !(*sourceFiles_)[static_cast<std::size_t>(p.fileId)].empty()) {
        file = (*sourceFiles_)[static_cast<std::size_t>(p.fileId)];
        const std::size_t cut = file.find_last_of("/\\");
        if (cut != std::string::npos) file = file.substr(cut + 1);
    }
    return file + ":" + std::to_string(p.line) + ":" + std::to_string(p.col);
}

// P38/issue #69 — resolve a position to an on-disk path. Empty means "no resolvable origin": an unstamped
// position (fileId 0 — synthesized scaffolding, std overlays), or a logical module name like "std.io",
// which is a real `.pg` inside the compiler but not a file the consumer's coverage tool can open. Both take
// the hidden path, so a directive never claims a document that cannot be resolved.
std::string EmitterBase::originPathFor(const SourcePos& p) const {
    if (!sourceFiles_ || p.fileId <= 0 || static_cast<std::size_t>(p.fileId) >= sourceFiles_->size()) return {};
    const std::string& canon = (*sourceFiles_)[static_cast<std::size_t>(p.fileId)];
    // A path has a separator or a drive; a logical std name ("std.io") has neither. Cheap and IO-free.
    if (canon.find('/') == std::string::npos && canon.find('\\') == std::string::npos) return {};
    std::string out = canon; // forward slashes everywhere: uniform across platforms, and no escaping worry
    for (char& c : out) if (c == '\\') c = '/';
    // P40 B7: relative to the generated file's directory, so committed output is checkout-independent
    // (Roslyn resolves a relative `#line` path against the .cs file's folder; SP-B7a). Both sides were
    // canonicalised by the host, so a purely LEXICAL relation is exact here and the Core stays IO-free. A
    // different root (another drive) has no relative form: lexically_relative answers empty, and the
    // absolute path stands — documented in docs/coverage.md.
    if (!originBaseDir_.empty()) {
        const std::filesystem::path rel =
            std::filesystem::path(out).lexically_relative(std::filesystem::path(originBaseDir_));
        if (!rel.empty()) out = rel.generic_string();
    }
    return out;
}

void EmitterBase::emitOriginDirective() {
    if (!origin_ || !origin_->emitsDirectives()) return;
    const std::string path = posValid_ ? originPathFor(curPos_) : std::string();
    std::string text;
    if (path.empty()) {
        text = origin_->hidden;
    } else {
        text = origin_->line;
        substHole(text, "$n", std::to_string(curPos_.line));
        substHole(text, "$f", path);
    }
    if (text.empty()) return;
    out_.append(static_cast<std::size_t>(origin_->column), ' '); // column 0 for C#, not the current indent
    out_ += text;
    out_ += '\n';
    // A directive occupies a physical output line, so it MUST be counted. Without this, recorded output
    // line numbers are correct only for a target that emits no directives — which happens to hold today
    // because `directive` and `sourceMapV3` are mutually exclusive styles, but would be a silent
    // off-by-N for any future target that wanted both sinks. Counting here keeps `originRecords_`
    // physically accurate for every style, so the invariant is structural rather than coincidental.
    ++outLine_;
}

void EmitterBase::line(const std::string& s) {
    // A string carrying embedded newlines is N output lines from ONE call (module.attrImportsBlock joins
    // the `using` lines this way, and an `extern`/FFI template may contain a decoded \n). Split it so the
    // one-directive-per-line invariant holds, instead of letting one directive cover N lines.
    //
    // The split is BYTE-PRESERVING, in two respects, because "strip the directives and you get the
    // flag-off output" is this feature's main correctness test and should hold by construction rather
    // than by luck:
    //
    //   * Only the FIRST piece takes the `indent_` prefix, exactly as the unsplit append did — the
    //     embedded newlines were never followed by indentation.
    //   * A TRAILING newline in `s` yields a final EMPTY piece, which must still be emitted. `line(s)`
    //     means "append s, then end the line", so a trailing `\n` is a blank line the caller asked for:
    //     `"a\n"` has to produce `a` + a blank line, not just `a`. An earlier version broke out of the
    //     loop when the last newline landed at the end of the string, silently dropping that blank line.
    //
    // The loop is only entered when `s` CONTAINS a newline, so the no-newline case (`"a"`) never reaches
    // it — which is why the tail piece needs no special-casing: `while (start <= s.size())` runs once more
    // after the final `\n` and emits the empty remainder.
    if (recordingOrigins() && s.find('\n') != std::string::npos) {
        std::size_t start = 0;
        bool first = true;
        while (start <= s.size()) {
            const std::size_t nl = s.find('\n', start);
            const std::size_t end = (nl == std::string::npos) ? s.size() : nl;
            emitLineWithOrigin(s.substr(start, end - start), /*applyIndent=*/first);
            first = false;
            if (nl == std::string::npos) break;
            start = nl + 1;
        }
        return;
    }
    emitLineWithOrigin(s, /*applyIndent=*/true);
}

// One physical output line: its origin directive (when recording), then the text itself.
void EmitterBase::emitLineWithOrigin(const std::string& s, bool applyIndent) {
    if (recordingOrigins()) {
        emitOriginDirective();
        if (posValid_) {
            const std::string path = originPathFor(curPos_);
            if (!path.empty()) originRecords_.emplace_back(outLine_ + 1, curPos_);
        }
    }
    if (applyIndent) out_.append(static_cast<std::size_t>(indent_) * 4, ' ');
    out_ += s;
    out_ += '\n';
    ++outLine_;
}

void EmitterBase::blockBody(const std::vector<ir::StmtPtr>& body) {
    ++indent_;
    if (body.empty() && spec().blockStyle == BlockStyle::ColonIndent) line("pass"); // Python has no empty block
    for (const auto& s : body) emitStmt(*s);
    --indent_;
}

// P38: braces deliberately INHERIT the enclosing construct's origin rather than being forced hidden.
// Scoping is what makes that correct: a statement's origin is set for the whole of `emitStmt` (so an `if`'s
// braces belong to the `if` line, which really does execute), a method's is set for its whole decl rule (so
// the body's opening brace — where Roslyn hangs the method-entry sequence point — attributes to the `.pg`
// declaration line, which SP1 measured as the thing that makes that line register a hit), and both scopes
// restore on exit, so class-level scaffolding falls back to "no origin" and is hidden. Forcing braces
// hidden instead would throw away method entry; leaving the origin un-scoped would let a brace inherit some
// unrelated earlier statement's line, which is the phantom this whole design exists to prevent.
void EmitterBase::openBlock(const std::string& head) {
    switch (spec().blockStyle) {
        case BlockStyle::BracesAllman: line(head); line("{"); break;
        case BlockStyle::BracesKnR:    line(head + " {");      break;
        case BlockStyle::ColonIndent:  line(head + ":");       break;
    }
}

void EmitterBase::closeBlock() {
    if (spec().blockStyle != BlockStyle::ColonIndent) line("}"); // indentation targets have no closer
}

void EmitterBase::headBlock(const std::string& head, const std::vector<ir::StmtPtr>& body) {
    openBlock(head);
    blockBody(body);
    closeBlock();
}

// P40 review A1: `tmpl` without the spec's absent-normalization wrapper, when it is exactly one wrapper around a
// balanced body (`(x ?? null)` -> `x`, but `(a ?? null) + (b ?? null)` is left alone); else `tmpl` itself.
static std::string stripAbsentNormalize(const BackendSpec& spec, const std::string& tmpl) {
    const std::string& pre = spec.absentNormalizePrefix;
    const std::string& suf = spec.absentNormalizeSuffix;
    if (suf.empty() || tmpl.size() < pre.size() + suf.size() || tmpl.compare(0, pre.size(), pre) != 0 ||
        tmpl.compare(tmpl.size() - suf.size(), suf.size(), suf) != 0)
        return tmpl;
    const std::string body = tmpl.substr(pre.size(), tmpl.size() - pre.size() - suf.size());
    int depth = 0;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const char c = body[i];
        if (c == '"' || c == '\'') { for (++i; i < body.size() && body[i] != c; ++i) if (body[i] == '\\') ++i; continue; }
        if (c == '(' || c == '[' || c == '{') ++depth;
        if (c == ')' || c == ']' || c == '}') { if (--depth < 0) return tmpl; }
    }
    if (depth != 0) return tmpl;
    // P40 review r3: the wrapper's parentheses also grouped the body. A body that is not a primary expression
    // (an `extern` template `(c ? $0.a : $0.b ?? null)`) keeps a pair — bare, `c ? x.a : x.b ?? 0` would bind
    // the fallback to the else arm only.
    auto isIdent = [](char ch) {
        return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '$' || ch == '\\' ||
               ch == declkey::kOpen || ch == declkey::kClose; // P43 D15: a declaration key rides on the name
    };
    depth = 0;
    for (std::size_t i = 0; i < body.size(); ++i) {
        const char c = body[i];
        if (c == '"' || c == '\'') { for (++i; i < body.size() && body[i] != c; ++i) if (body[i] == '\\') ++i; continue; }
        if (c == '(' || c == '[' || c == '{') { ++depth; continue; }
        if (c == ')' || c == ']' || c == '}') { --depth; continue; }
        if (depth > 0 || isIdent(c) || c == '.') continue;
        if (c == '-' && i + 1 < body.size() && body[i + 1] == '>') { ++i; continue; }
        if (c == ':' && i + 1 < body.size() && body[i + 1] == ':') { ++i; continue; }
        if (c == '?' && i + 1 < body.size() && body[i + 1] == '.') { ++i; continue; }
        return "(" + body + ")";
    }
    return body;
}

std::string EmitterBase::substBoundTemplate(const std::string& tmplIn, const ir::Bound& b) {
    const auto& folds = spec().absentFoldedBy;
    const bool folded = !b.absentConsumer.empty() &&
                        std::find(folds.begin(), folds.end(), b.absentConsumer) != folds.end();
    const std::string tmpl = folded ? stripAbsentNormalize(spec(), tmplIn) : tmplIn;
    // A placeholder that the template uses as a member/index RECEIVER (`$this.Length`, `$0[i]`, PHP `$this->x`)
    // takes the spec's receiver parenthesization policy, exactly like a rule's `recv` operand: unwrapped,
    // `("a" + "1").len()` emitted `"a" + "1".Length` (a silent miscompile found by P40's escapes.pg).
    auto placeholder = [&](const ir::Expr& e, std::size_t after) {
        std::string s = emitExpr(e);
        const bool recv = after < tmpl.size() &&
                          (tmpl[after] == '.' || tmpl[after] == '[' || tmpl.compare(after, 2, "->") == 0 ||
                           tmpl.compare(after, 2, "?.") == 0);
        return recv && receiverNeedsParens(spec(), e) ? "(" + s + ")" : s;
    };
    // P40 slice 7: `$tmp` is a temporary private to THIS expansion — every `$tmp` in the template is one name,
    // and the next expansion gets the next one, so two expansions in one scope never collide (C#
    // `out var __pg_t1` twice is CS0128/CS0136). Allocated lazily: a template without it consumes no number.
    std::string tmpName;
    auto isIdent = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    std::string out;
    for (std::size_t i = 0; i < tmpl.size();) {
        if (tmpl.compare(i, 4, "$tmp") == 0 && (i + 4 >= tmpl.size() || !isIdent(tmpl[i + 4]))) {
            if (tmpName.empty()) tmpName = "__pg_t" + std::to_string(++boundTmpSeq_);
            out += tmpName;
            i += 4;
        }
        else if (tmpl.compare(i, 5, "$this") == 0) { if (b.receiver) out += placeholder(*b.receiver, i + 5); i += 5; }
        else if (tmpl.compare(i, 2, "$T") == 0) { out += renderType(b.type); i += 2; } // ctor: the mapped type
        else if (tmpl[i] == '$' && i + 1 < tmpl.size() && std::isdigit(static_cast<unsigned char>(tmpl[i + 1]))) {
            std::size_t idx = static_cast<std::size_t>(tmpl[i + 1] - '0');
            if (idx < b.args.size()) out += placeholder(*b.args[idx], i + 2);
            i += 2;
        } else out += tmpl[i++];
    }
    return out;
}

std::string EmitterBase::inlineBlock(const std::vector<ir::StmtPtr>& body) {
    std::string saved = std::move(out_);
    int savedIndent = indent_;
    // P38/issue #69: the output-line counter must be saved with the buffer. These statements are rendered
    // into a SCRATCH buffer and then flattened into part of one real line, so counting them would inflate
    // every subsequent line number — which silently shifts an entire source map by one line per block
    // lambda. (Observed: `const add = …` recorded as output line 5 instead of 4.)
    int savedOutLine = outLine_;
    out_.clear();
    indent_ = 0;
    // P38/issue #69: every newline in here is about to become a SPACE, so a directive emitted inside would
    // be spliced into the middle of a code line and break compilation. Mandatory, not cosmetic. The cost is
    // that a C# block lambda's interior is attributed to the statement containing it rather than
    // line-by-line — a bounded, documented gap (PRD N5), and the reason Python is unaffected (it hoists
    // block lambdas to real statements instead of flattening them).
    const bool savedSuppress = suppressDirectives_;
    suppressDirectives_ = true;
    for (const auto& s : body) emitStmt(*s);
    suppressDirectives_ = savedSuppress;
    std::string rendered = std::move(out_);
    out_ = std::move(saved);
    indent_ = savedIndent;
    outLine_ = savedOutLine;
    std::string flat;
    for (char c : rendered) flat += (c == '\n') ? ' ' : c;
    return flat;
}

// A bound template that references neither the receiver (`$this`), the mapped type (`$T`), nor any argument
// (`$0`..`$9`) spells a fixed, type-blind value — e.g. TS/Python/PHP `List.init` is `[]`. A construction with
// such a template cannot convey its own type, so the enclosing declaration must carry it (see StmtKind::Let).
static bool boundTemplateIsConstant(const std::string& tmpl) {
    for (std::size_t i = 0; i + 1 < tmpl.size(); ++i) {
        if (tmpl[i] != '$') continue;
        const char c = tmpl[i + 1];
        if (c == 'T' || std::isdigit(static_cast<unsigned char>(c)) || tmpl.compare(i, 5, "$this") == 0)
            return false;
    }
    return true;
}

// Structural TypeRef identity, for "does the declared type add information over the initializer's own
// type" (StmtKind::Let). Everything that renders participates: kind, name, nullability, args, ret.
static bool sameTypeRef(const TypeRef& a, const TypeRef& b) {
    if (a.kind != b.kind || a.name != b.name || a.nullable != b.nullable ||
        a.args.size() != b.args.size() || a.ret.size() != b.ret.size())
        return false;
    for (std::size_t i = 0; i < a.args.size(); ++i)
        if (!sameTypeRef(a.args[i], b.args[i])) return false;
    for (std::size_t i = 0; i < a.ret.size(); ++i)
        if (!sameTypeRef(a.ret[i], b.ret[i])) return false;
    return true;
}

void EmitterBase::emitStmt(const ir::Stmt& s) {
    // P38/issue #69: every line this statement produces — including the braces of any block it opens —
    // belongs to this statement's source position, and the scope restores on the way out so nothing leaks
    // into the class-level scaffolding that follows. This single scope is what makes brace inheritance
    // correct rather than a drift hazard (see openBlock).
    OriginScope originScope(*this, s.pos);
    switch (s.kind) {
        case ir::StmtKind::Assign: {
            const auto& a = static_cast<const ir::Assign&>(s);
            // P42 D11: `super.p = v` runs the base class's property setter. Its shape is per-target data (Python
            // has no `super(...).p = v`: it calls the base property's `fset`), so it is the SuperMemberSet rule.
            // A target without one excuses it by `propertySetters: false`, and the capability pass refuses the
            // setter's declaration there first — reaching here without the rule is an internal error, never a
            // silent `this`-shaped store.
            if (a.target && a.target->kind == ir::ExprKind::Member &&
                isSuperReceiver(static_cast<const ir::Member&>(*a.target).object.get())) {
                const engine::RuleTable* rules = ruleTable();
                const DeclHooks* hooks = declHooks();
                if (rules && hooks)
                    if (auto it = rules->find("SuperMemberSet"); it != rules->end()) {
                        StmtCtx ctx(s, *hooks, [this](const ir::Expr& e) { return emitExpr(e); });
                        runDeclRule(it->second, ctx, ctx, rules);
                        return;
                    }
                throw std::runtime_error("internal: 'super." + static_cast<const ir::Member&>(*a.target).field +
                                         " = ...' reached a target with no SuperMemberSet rule");
            }
            // P40: an expanded compound `t = t op v` folds back to the idiomatic `t op= v` exactly when the
            // Binary rule rendered the plain infix `t op v` (or `t op (v)`) — then the native compound means
            // the same thing. Any masking/helper/concat spelling (TS `(t + v | 0)`, PHP `t . v`) stays expanded.
            if (!a.compoundOp.empty() && !a.keepExpanded && a.value && a.value->kind == ir::ExprKind::Binary) {
                const auto& b = static_cast<const ir::Binary&>(*a.value);
                const std::string t = emitExpr(*a.target);
                const std::string v = emitExpr(*a.value);
                const std::string r = emitExpr(*b.rhs);
                const std::string head = t + " " + b.op + " ";
                if (v == head + r || v == head + "(" + r + ")")
                    line(t + " " + a.compoundOp + " " + r + spec().stmtEnd);
                else
                    line(t + " = " + v + spec().stmtEnd);
                return;
            }
            line(emitExpr(*a.target) + " " + a.op + " " + emitExpr(*a.value) + spec().stmtEnd);
            return;
        }
        case ir::StmtKind::ExprStmt:
        {
            // P40 review r4 items 18/21: a dropped non-statement value takes the target's discard form (C# `_ = `),
            // and a statement that would begin with a token the target reads as something else is parenthesized
            // (JS `{` opens a block). Both are manifest data (BackendSpec::exprStmt*).
            const auto& es = static_cast<const ir::ExprStmt&>(s);
            std::string text = emitExpr(*es.expr);
            for (const auto& tok : spec().exprStmtParenIfStarts)
                if (text.compare(0, tok.size(), tok) == 0) { text = "(" + text + ")"; break; }
            if (es.discard) text = spec().exprStmtDiscardPrefix + text;
            line(text + spec().stmtEnd);
            return;
        }
        case ir::StmtKind::Let: {
            const auto& l = static_cast<const ir::Let&>(s);
            // `let (a, b) = t` destructuring is rendered by the per-target TupleLet rule (issue #39b).
            if (!l.tupleNames.empty()) {
                if (const engine::RuleTable* rules = ruleTable())
                    if (const DeclHooks* hooks = declHooks()) {
                        auto it = rules->find("TupleLet");
                        if (it != rules->end()) {
                            StmtCtx ctx(s, *hooks, [this](const ir::Expr& e) { return emitExpr(e); });
                            runDeclRule(it->second, ctx, ctx, rules);
                            return;
                        }
                    }
            }
            // Some initializers give the target no type to reconstruct, so the DECLARATION must carry it
            // (issue #27; C# `var x = null` is also CS0815, issue #9). Two such forms:
            //   • a bare `null` (no underlying type), and
            //   • a construction whose bound template is a bare constant — e.g. TS `List.init` is `[]`, which
            //     spells no element type (C#'s `new $T()` carries `$T`, so it is NOT constant and won't fire).
            // For these, emit the declared type via localDeclTyped. Only C#/TS declare a `localDeclTyped` row —
            // Python/PHP get "" back and fall through to `localDecl` (dynamic, byte-unchanged). An empty list
            // *literal* is handled separately by the ListLit rule's ` as T[]` suffix, so it is not listed here.
            std::string decl = localDecl(l.name, l.isMutable);
            const bool uninferable = l.init && (l.init->kind == ir::ExprKind::Null ||
                (l.init->kind == ir::ExprKind::Bound &&
                 boundTemplateIsConstant(static_cast<const ir::Bound&>(*l.init).tmpl)));
            // An EXPLICIT source annotation always emits — the checker often stamps the initializer's
            // type FROM the annotation (bare union cases, contextually-typed list literals), so the
            // annotation's information is invisible to a declared-vs-initializer comparison, yet the
            // target needs it: `var n: i32? = 0` must not become C# `var n = 0` (CS0037 on the later
            // `n = null`, issue #47's dropped-annotation half), and `let e: Box<i64> = Empty` /
            // `var xs: List<Tree> = [...]` need the contextual type in TS or literal `tag`s widen to
            // string. declDiffers additionally catches non-explicit divergence, belt-and-braces.
            const bool declDiffers = l.init && !l.type.absent() && !sameTypeRef(l.type, l.init->type);
            // P42: an integer literal whose type the target cannot spell on the literal itself — C# has no
            // suffix for the sub-32 integers, so `let w = 4660u16` became `var w = 4660`, an int, and a call
            // taking a ushort failed (CS1503). Manifest table `typedLiteralLocals` (type name -> "typed")
            // lists those types; absent = every literal carries its own type.
            const ir::Expr* lit = l.init.get();
            if (lit && lit->kind == ir::ExprKind::Unary) lit = static_cast<const ir::Unary&>(*lit).operand.get();
            bool literalUntyped = false;
            if (lit && lit->kind == ir::ExprKind::Int)
                if (auto t = spec().tables.find("typedLiteralLocals"); t != spec().tables.end())
                    literalUntyped = t->second.count(l.init->type.name) > 0;
            std::string init = emitExpr(*l.init);
            if (uninferable || declDiffers || (l.declExplicit && !l.type.absent()) || literalUntyped) {
                std::string ty = renderType(literalUntyped && l.type.absent() ? l.init->type : l.type);
                if (!ty.empty()) {
                    std::string typed = localDeclTyped(l.name, l.isMutable, ty);
                    if (!typed.empty()) decl = typed;
                    // P40 review r6 (part 2): a target whose checker narrows a local to the type of its
                    // initializer (tsc: `let x: T | null = null` IS `null` until an assignment it can see, so a
                    // read after `x !== null` is `never`, TS2339) widens a `null` initializer back to the declared
                    // type — manifest row `localNullInit.typed` (TS `$x as $T`); absent = the bare `null`.
                    if (l.init->kind == ir::ExprKind::Null)
                        if (std::string w = specSubstTX(spec(), "localNullInit", "typed", ty, init); !w.empty()) init = w;
                }
            }
            line(decl + " = " + init + spec().stmtEnd);
            return;
        }

        case ir::StmtKind::Yield: {
            const auto& y = static_cast<const ir::Yield&>(s);
            std::string v = y.value ? emitExpr(*y.value) : std::string{};
            line(yieldStmt(v, static_cast<bool>(y.value))); // hook owns its own terminator
            return;
        }
        case ir::StmtKind::Throw: { // `throw v`/`raise v` — only the keyword differs (throwKeyword hook)
            const auto& t = static_cast<const ir::Throw&>(s);
            if (t.value) line(std::string(spec().throwKeyword) + " " + emitExpr(*t.value) + spec().stmtEnd);
            else line(rethrowStmt());
            return;
        }
        case ir::StmtKind::Use: { // `<decl> = init; try { body } finally { binding.dispose(); }`
            const auto& u = static_cast<const ir::Use&>(s);
            line(localDecl(u.binding, false) + " = " + emitExpr(*u.init) + spec().stmtEnd);
            openBlock("try");
            blockBody(u.body);
            switch (spec().blockStyle) { // close the try and open the finally — only the join differs per style
                case BlockStyle::BracesKnR:    line("} finally {");          break;
                case BlockStyle::BracesAllman: closeBlock(); openBlock("finally"); break;
                case BlockStyle::ColonIndent:  openBlock("finally");          break;
            }
            ++indent_;
            // Emit the receiver via the target's own Var rule ($x on PHP, x elsewhere) and the target's
            // member-access operator (`->` on PHP, `.` elsewhere) — not a hardcoded `.dispose()`. Byte-
            // identical for C#/TS/Python (Var -> `x`, memberOp defaults to `.`).
            ir::Var recv(u.pos, u.type, u.binding);
            line(emitExpr(recv) + spec().memberOp + "dispose()" + spec().stmtEnd);
            --indent_;
            closeBlock();
            return;
        }
        case ir::StmtKind::Return: {
            const auto& r = static_cast<const ir::Return&>(s);
            line(r.value ? "return " + emitExpr(*r.value) + spec().stmtEnd : std::string("return") + spec().stmtEnd);
            return;
        }
        case ir::StmtKind::Break:    line(std::string("break") + spec().stmtEnd);    return; // identical spelling, all targets
        case ir::StmtKind::Continue: line(std::string("continue") + spec().stmtEnd); return;
        case ir::StmtKind::While: { // `while (cond)` head is identical across targets; block form via headBlock
            const auto& w = static_cast<const ir::While&>(s);
            if (w.isDoWhile) {
                const std::string cond = emitExpr(*w.cond);
                if (spec().blockStyle == BlockStyle::ColonIndent) {
                    // Python has no do-while; a while-true emulation whose condition re-runs on the loop
                    // header, so a `continue` in the body re-tests it: a fresh flag makes the first pass
                    // unconditional, then every re-entry (incl. after continue) checks `cond` (#39a).
                    const std::string flag = "__dw" + std::to_string(doWhileSeq_++);
                    line(flag + " = " + std::string(spec().trueLit));
                    openBlock("while " + flag + " or (" + cond + ")");
                    ++indent_;
                    line(flag + " = " + std::string(spec().falseLit));
                    for (const auto& st : w.body) emitStmt(*st);
                    --indent_;
                    closeBlock();
                } else {
                    openBlock("do");
                    blockBody(w.body);
                    line("} while (" + cond + ")" + spec().stmtEnd);
                }
                return;
            }
            headBlock("while (" + emitExpr(*w.cond) + ")", w.body);
            return;
        }
        case ir::StmtKind::If: { // `if (cond)` head is identical; the else arm differs per block style
            const auto& i = static_cast<const ir::If&>(s);
            openBlock("if (" + emitExpr(*i.cond) + ")");
            blockBody(i.thenBody);
            if (!i.hasElse) { closeBlock(); return; }
            switch (spec().blockStyle) {
                case BlockStyle::BracesKnR:    line("} else {"); blockBody(i.elseBody); line("}"); break;
                case BlockStyle::BracesAllman: closeBlock(); openBlock("else"); blockBody(i.elseBody); closeBlock(); break;
                case BlockStyle::ColonIndent:  line("else:"); blockBody(i.elseBody); break;
            }
            return;
        }
        default: {
            // A per-kind statement RULE, when the backend's table declares one (P19 slice 7): the shape
            // is data; only a kind with no rule falls back to the imperative emitStmtTarget.
            const char* key = s.kind == ir::StmtKind::For ? "ForStmt"
                            : s.kind == ir::StmtKind::Try ? "TryStmt"
                            : s.kind == ir::StmtKind::IndexAssign ? "IndexAssign"
                            : s.kind == ir::StmtKind::LocalFunc ? "LocalFunc" : nullptr;
            if (key) {
                if (const engine::RuleTable* rules = ruleTable()) {
                    if (const DeclHooks* hooks = declHooks()) {
                        auto it = rules->find(key);
                        if (it != rules->end()) {
                            StmtCtx ctx(s, *hooks, [this](const ir::Expr& e) { return emitExpr(e); });
                            runDeclRule(it->second, ctx, ctx, rules);
                            return;
                        }
                    }
                }
            }
            emitStmtTarget(s);
            return;
        }
    }
}

} // namespace mintplayer::polyglot
