#include "mintplayer/polyglot/hoist_block_lambdas.hpp"

// Global anonymous namespace so unqualified node/enum names resolve to `ir::` (the AST defines same-named
// types in `mintplayer::polyglot`, which would otherwise shadow them — see capture_analysis.cpp).
namespace {

using namespace mintplayer::polyglot::ir;

// Rewrites block-lambda expressions to hoisted `LocalFunc` defs. A block lambda anywhere in a statement's
// expression subtree is replaced by a `Var` referencing a fresh def, and the def is inserted immediately
// before that statement. Nested statement lists (if/for/…) hoist internally, so a def lands in the same
// block as its use — preserving per-iteration/scope semantics.
class Hoister {
public:
    // Every body node that can hold an expression (ir.hpp BODY NODES) is visited — a block lambda the walk missed
    // reached the emitter with no def behind it and printed an empty Python lambda (P42 slice 4: a module-level
    // `let t = Meta.members<…>()`, whose setter lowers to a block lambda). Parameter defaults are literals (sema).
    void run(Module& m) {
        for (auto& f : m.functions)  hoistCallable(f);
        for (auto& f : m.extensions) hoistCallable(f);
        for (auto& r : m.records) for (auto& mm : r.methods) hoistCallable(mm);
        for (auto& c : m.classes) {
            for (auto& mm : c.methods) hoistCallable(mm);
            // ONE scope on the target: the constructor holds the base-call arguments, the instance-field
            // initializers and the init body, so they share one counter (a restart would reuse a def name in the
            // same function, and a late-bound reference from an expression lambda would then call the wrong def).
            begin();
            for (auto& a : c.superArgs) hoistExpr(a, c.superHoisted);
            for (auto& fld : c.fields) if (fld.init && !fld.isStatic) hoistExpr(fld.init, fld.hoisted);
            if (c.hasInit) hoistStmts(c.initBody);
            // A static-field initializer runs at module scope (after its class). Its defs do not join module
            // scope: the target wraps an initializer that hoisted any in a function called on the spot (Python
            // `def __pg_init(): …; return e`), so they are that function's locals and numbering restarts here.
            for (auto& fld : c.fields) if (fld.init && fld.isStatic) { begin(); hoistExpr(fld.init, fld.hoisted); }
        }
        for (auto& g : m.globals) if (g.init) { begin(); hoistExpr(g.init, g.hoisted); } // same wrapper as above
    }

private:
    int counter_ = 0;
    // The `__`-prefix matches the existing lowering gensym convention (`__opt`/`__w`) the codebase reserves.
    std::string fresh() { return "__pg_lam" + std::to_string(counter_++); }

    // P41 D3 (issue #76): `__pg_lam<N>` restarts per target scope. A hoisted def lands in the block of its use, so
    // sibling functions reusing N never meet; a function's text then depends on its own source only.
    void begin() { counter_ = 0; }

    // A function or method. An expression body holding a block lambda becomes a block body (`return e`, or `e`
    // for a unit function) so the def has a statement to land before; an accessor-block setter is part of the
    // same body node (its own def on the target, so sharing the counter is only tidier).
    template <typename F> void hoistCallable(F& f) {
        begin();
        if (f.exprBodied && f.exprBody) {
            std::vector<StmtPtr> defs;
            hoistExpr(f.exprBody, defs);
            if (!defs.empty()) {
                const auto pos = f.exprBody->pos;
                const bool unit = f.returnType.kind == mintplayer::polyglot::TypeRef::Kind::Named &&
                                  (f.returnType.name == "unit" || f.returnType.name.empty());
                f.body = std::move(defs);
                if (unit) f.body.push_back(std::make_unique<ExprStmt>(pos, std::move(f.exprBody)));
                else      f.body.push_back(std::make_unique<Return>(pos, std::move(f.exprBody)));
                f.exprBody.reset();
                f.exprBodied = false;
            }
        } else {
            hoistStmts(f.body);
        }
        if constexpr (requires(F& g) { g.setterBody; }) hoistStmts(f.setterBody);
    }

    void hoistStmts(std::vector<StmtPtr>& stmts) {
        std::vector<StmtPtr> out;
        out.reserve(stmts.size());
        for (auto& s : stmts) {
            std::vector<StmtPtr> defs;
            hoistStmt(*s, defs);
            for (auto& d : defs) out.push_back(std::move(d));
            out.push_back(std::move(s));
        }
        stmts = std::move(out);
    }

    void hoistStmt(Stmt& s, std::vector<StmtPtr>& defs) {
        switch (s.kind) {
        case StmtKind::Let:      hoistExpr(static_cast<Let&>(s).init, defs); break;
        case StmtKind::Assign: { auto& a = static_cast<Assign&>(s); hoistExpr(a.target, defs); hoistExpr(a.value, defs); break; }
        case StmtKind::IndexAssign: { auto& ia = static_cast<IndexAssign&>(s); hoistExpr(ia.receiver, defs); for (auto& ix : ia.indices) hoistExpr(ix, defs); hoistExpr(ia.value, defs); break; }
        case StmtKind::ExprStmt: hoistExpr(static_cast<ExprStmt&>(s).expr, defs); break;
        case StmtKind::If:     { auto& i = static_cast<If&>(s); hoistExpr(i.cond, defs); hoistStmts(i.thenBody); hoistStmts(i.elseBody); break; }
        case StmtKind::While:  { auto& w = static_cast<While&>(s); hoistExpr(w.cond, defs); hoistStmts(w.body); break; }
        case StmtKind::For:    { auto& f = static_cast<For&>(s);
                                 if (f.rangeStart) hoistExpr(f.rangeStart, defs);
                                 if (f.rangeEnd) hoistExpr(f.rangeEnd, defs);
                                 if (f.iterable) hoistExpr(f.iterable, defs);
                                 hoistStmts(f.body); break; }
        case StmtKind::Return: { auto& r = static_cast<Return&>(s); if (r.value) hoistExpr(r.value, defs); break; }
        case StmtKind::Yield:  { auto& y = static_cast<Yield&>(s);  if (y.value) hoistExpr(y.value, defs); break; }
        case StmtKind::Throw:  { auto& t = static_cast<Throw&>(s);  if (t.value) hoistExpr(t.value, defs); break; }
        case StmtKind::Use:    { auto& u = static_cast<Use&>(s); if (u.init) hoistExpr(u.init, defs); hoistStmts(u.body); break; }
        case StmtKind::Try:    { auto& t = static_cast<Try&>(s);
                                 hoistStmts(t.body);
                                 for (auto& c : t.catches) { if (c.guard) hoistExpr(c.guard, defs); hoistStmts(c.body); }
                                 hoistStmts(t.finallyBody); break; }
        case StmtKind::LocalFunc: hoistStmts(static_cast<LocalFunc&>(s).body); break; // not in input; safe
        case StmtKind::Break:
        case StmtKind::Continue: break;
        }
    }

    // Rewrite block lambdas in `slot` (and its subtree), appending their defs to `defs`.
    void hoistExpr(ExprPtr& slot, std::vector<StmtPtr>& defs) {
        if (!slot) return;
        if (slot->kind == ExprKind::Lambda) {
            auto& lam = static_cast<Lambda&>(*slot);
            if (!lam.exprBodied) {
                hoistStmts(lam.block); // hoist nested block lambdas into this def's body first
                const auto pos = lam.pos;
                Type type = slot->type;
                auto lf = std::make_unique<LocalFunc>(pos, fresh());
                lf->params.swap(lam.params);
                for (const auto& c : lam.captures) if (c.mutatedInside) lf->nonlocals.push_back(c.name);
                lf->body.swap(lam.block);
                std::string name = lf->name;
                defs.push_back(std::move(lf));
                slot = std::make_unique<Var>(pos, std::move(type), name); // destroys the old Lambda
                return;
            }
            hoistExpr(lam.body, defs); // expr-bodied lambda: recurse into its body
            return;
        }
        switch (slot->kind) {
        case ExprKind::Unary:  hoistExpr(static_cast<Unary&>(*slot).operand, defs); break;
        case ExprKind::Await:  hoistExpr(static_cast<Await&>(*slot).operand, defs); break;
        case ExprKind::Cast:   hoistExpr(static_cast<Cast&>(*slot).operand, defs); break;
        case ExprKind::NullAssert: hoistExpr(static_cast<NullAssert&>(*slot).operand, defs); break;
        case ExprKind::IsTest: hoistExpr(static_cast<IsTest&>(*slot).operand, defs); break;
        case ExprKind::AsCast: hoistExpr(static_cast<AsCast&>(*slot).operand, defs); break;
        case ExprKind::Binary: { auto& b = static_cast<Binary&>(*slot); hoistExpr(b.lhs, defs); hoistExpr(b.rhs, defs); break; }
        case ExprKind::Cond:   { auto& c = static_cast<Cond&>(*slot); hoistExpr(c.cond, defs); hoistExpr(c.then, defs); hoistExpr(c.els, defs); break; }
        case ExprKind::Call:   { auto& c = static_cast<Call&>(*slot); if (c.calleeExpr) hoistExpr(c.calleeExpr, defs); for (auto& a : c.args) hoistExpr(a, defs); break; }
        case ExprKind::MethodCall: { auto& mc = static_cast<MethodCall&>(*slot); if (mc.object) hoistExpr(mc.object, defs); for (auto& a : mc.args) hoistExpr(a, defs); break; }
        case ExprKind::Member: { auto& m = static_cast<Member&>(*slot); if (m.object) hoistExpr(m.object, defs); break; }
        case ExprKind::New:    for (auto& a : static_cast<New&>(*slot).args) hoistExpr(a, defs); break;
        case ExprKind::Index:  { auto& i = static_cast<Index&>(*slot); hoistExpr(i.receiver, defs); for (auto& ix : i.indices) hoistExpr(ix, defs); break; }
        case ExprKind::ListLit: for (auto& x : static_cast<ListLit&>(*slot).elements) hoistExpr(x, defs); break;
        case ExprKind::Tuple:  for (auto& x : static_cast<Tuple&>(*slot).elements) hoistExpr(x, defs); break;
        case ExprKind::Bound:  { auto& b = static_cast<Bound&>(*slot); if (b.receiver) hoistExpr(b.receiver, defs); for (auto& a : b.args) hoistExpr(a, defs); break; }
        case ExprKind::MakeCase: for (auto& f : static_cast<MakeCase&>(*slot).fields) hoistExpr(f.value, defs); break;
        case ExprKind::Interp: for (auto& h : static_cast<Interp&>(*slot).holes) hoistExpr(h, defs); break;
        case ExprKind::With:   { auto& w = static_cast<With&>(*slot); hoistExpr(w.base, defs); for (auto& f : w.fields) hoistExpr(f.value, defs); break; }
        case ExprKind::Match:  { auto& m = static_cast<Match&>(*slot);
                                 hoistExpr(m.scrutinee, defs);
                                 for (auto& arm : m.arms) { if (arm.guard) hoistExpr(arm.guard, defs); hoistExpr(arm.body, defs); } break; }
        default: break; // literals, Var, This, Extern
        }
    }
};

} // anonymous namespace

namespace mintplayer::polyglot {

void hoistBlockLambdas(ir::Module& m) {
    Hoister h;
    h.run(m);
}

} // namespace mintplayer::polyglot
