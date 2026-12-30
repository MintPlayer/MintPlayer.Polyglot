#include "mintplayer/polyglot/reachability.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

// P40 §0 — see reachability.hpp for the contract. The walker below follows the reference set the S14 spike
// proved against all conformance programs on all four targets (identical run output, 21–38% smaller files).

namespace mintplayer::polyglot {

namespace {

// Every prelude declaration of a module, by every name a reference can use.
struct PreludeIndex {
    std::unordered_map<std::string, std::vector<const ir::Union*>> unions;
    std::unordered_map<std::string, std::vector<const ir::Record*>> records;
    std::unordered_map<std::string, std::vector<const ir::Class*>> classes;
    std::unordered_map<std::string, std::vector<const ir::Interface*>> interfaces;
    std::unordered_map<std::string, std::vector<const ir::Enum*>> enums;
    std::unordered_map<std::string, std::vector<const ir::Global*>> globals;
    // functions + extensions, keyed by source name AND mangled name (overloads share a source name)
    std::unordered_map<std::string, std::vector<const ir::Function*>> functions;
    // A union case name -> every indexed union declaring it, with that union's origin, in declaration order.
    std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>> caseToUnion;
    std::unordered_map<std::string, std::string> externTypeText; // extern type name -> its target spelling
    // P42 R8: every indexed name (each kind above; a function under both spellings) -> the origins declaring it.
    std::unordered_map<std::string, std::vector<std::string>> origins;

    // Whether an indexed declaration has the name. `exclude` (the per-root index, R8) leaves one origin's out:
    // the answer is the one an index built WITHOUT that origin's declarations would give.
    bool names(const std::string& n, const std::string* exclude = nullptr) const {
        const auto it = origins.find(n);
        if (it == origins.end()) return false;
        if (!exclude) return true;
        for (const auto& o : it->second)
            if (o != *exclude) return true;
        return false;
    }
    // The union a case name reaches — the LAST indexed union declaring it (outside `exclude`), or null.
    const std::string* unionOfCase(const std::string& n, const std::string* exclude = nullptr) const {
        const auto it = caseToUnion.find(n);
        if (it == caseToUnion.end()) return nullptr;
        for (auto e = it->second.rbegin(); e != it->second.rend(); ++e)
            if (!exclude || e->second != *exclude) return &e->first;
        return nullptr;
    }
};

// `in(origin)` picks the declarations indexed: the prelude's (reachability), or the user modules' (r6 #6).
template <class In>
PreludeIndex buildIndex(const ir::Module& m, In in) {
    PreludeIndex ix;
    auto named = [&](auto& map, const std::string& n, const auto* d) {
        map[n].push_back(d);
        ix.origins[n].push_back(d->originModule);
    };
    for (const auto& d : m.unions)
        if (in(d.originModule)) {
            named(ix.unions, d.name, &d);
            for (const auto& c : d.cases) ix.caseToUnion[c.name].emplace_back(d.name, d.originModule);
        }
    for (const auto& d : m.records)    if (in(d.originModule)) named(ix.records, d.name, &d);
    for (const auto& d : m.classes)    if (in(d.originModule)) named(ix.classes, d.name, &d);
    for (const auto& d : m.interfaces) if (in(d.originModule)) named(ix.interfaces, d.name, &d);
    for (const auto& d : m.enums)      if (in(d.originModule)) named(ix.enums, d.name, &d);
    for (const auto& d : m.globals)    if (in(d.originModule)) named(ix.globals, d.name, &d);
    auto fn = [&](const ir::Function& d) {
        if (!in(d.originModule)) return;
        named(ix.functions, d.name, &d);
        if (!d.mangledName.empty() && d.mangledName != d.name) named(ix.functions, d.mangledName, &d);
    };
    for (const auto& d : m.functions)  fn(d);
    for (const auto& d : m.extensions) fn(d);
    for (const auto& et : m.externTypes)
        if (!et.typeTmpl.empty()) ix.externTypeText[et.name] = et.typeTmpl;
    return ix;
}

class Walker {
public:
    // `spelledOnly` (P40 review r6 #6): mark only names the emitted code can SPELL — declared and resolved types
    // at declaration positions, callees, constructions, static receivers, cases, patterns — not every
    // expression's own type, and not the opaque target text (no user name hides in a std template).
    // `exclude` (P42 R8): the index's declarations of that origin count as absent (the per-root index, read for one
    // file). Only a spelledOnly walker takes one: it never drains, so it never walks an excluded declaration.
    explicit Walker(const PreludeIndex& ix, bool spelledOnly = false, const std::string* exclude = nullptr)
        : ix_(ix), spelledOnly_(spelledOnly), exclude_(exclude) {}

    std::set<std::string> reached;
    // P43 D16 (slice 14): every function or extension call with the file of the declaration sema bound — a name that
    // several modules declare is resolved through it (crossModuleReferences), never dropped as ambiguous.
    std::set<std::pair<std::string, int>> calls;

    // Mark a referenced name. A prelude declaration enters the worklist once; a union case reaches its union.
    void mark(const std::string& n) {
        if (n.empty()) return;
        if (ix_.names(n, exclude_)) {
            if (reached.insert(n).second) work_.push_back(n);
            return;
        }
        if (const std::string* u = ix_.unionOfCase(n, exclude_))
            if (reached.insert(*u).second) work_.push_back(*u);
    }

    // The backstop: every identifier in opaque target text that names a prelude declaration (or case).
    void text(const std::string& s) {
        if (spelledOnly_) return;
        std::size_t i = 0;
        while (i < s.size()) {
            const unsigned char ch = static_cast<unsigned char>(s[i]);
            if (std::isalpha(ch) || ch == '_') {
                std::size_t j = i + 1;
                while (j < s.size() && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_')) ++j;
                mark(s.substr(i, j - i));
                i = j;
            } else {
                ++i;
            }
        }
    }

    void drain() {
        while (!work_.empty()) {
            const std::string n = work_.front();
            work_.pop_front();
            if (auto it = ix_.unions.find(n); it != ix_.unions.end())         for (auto* d : it->second) unionDecl(*d);
            if (auto it = ix_.records.find(n); it != ix_.records.end())       for (auto* d : it->second) record(*d);
            if (auto it = ix_.classes.find(n); it != ix_.classes.end())       for (auto* d : it->second) klass(*d);
            if (auto it = ix_.interfaces.find(n); it != ix_.interfaces.end()) for (auto* d : it->second) iface(*d);
            if (auto it = ix_.globals.find(n); it != ix_.globals.end())       for (auto* d : it->second) global(*d);
            if (auto it = ix_.functions.find(n); it != ix_.functions.end())
                for (auto* d : it->second) {
                    // Both spellings stay in step: a phase-2 re-lowering of the shared prelude may reference
                    // it by either, and the other overloads of a source name are reached with it.
                    mark(d->name);
                    mark(d->mangledName);
                    function(*d);
                }
            // enums reference nothing
        }
    }

    void unionDecl(const ir::Union& u) {
        generics(u.generics);
        for (const auto& c : u.cases)
            for (const auto& f : c.fields) type(f.type);
    }
    void record(const ir::Record& r) {
        lines(r.attrLines);
        generics(r.generics);
        for (const auto& b : r.bases) type(b);
        for (const auto& f : r.fields) type(f.type);
        for (const auto& m : r.methods) method(m);
    }
    void klass(const ir::Class& c) {
        lines(c.attrLines);
        generics(c.generics);
        for (const auto& b : c.bases) type(b);
        for (const auto& f : c.fields) {
            lines(f.attrLines);
            type(f.type);
            if (f.init) expr(*f.init);
        }
        params(c.initParams);
        {
            Scope s(*this, c.initParams);
            for (const auto& a : c.superArgs) expr(*a);
            body(c.initBody);
        }
        for (const auto& m : c.methods) method(m);
    }
    void iface(const ir::Interface& i) {
        generics(i.generics);
        for (const auto& b : i.bases) type(b);
        for (const auto& m : i.methods) method(m);
    }
    void global(const ir::Global& g) {
        type(g.type);
        if (g.init) expr(*g.init);
    }
    void function(const ir::Function& f) {
        lines(f.attrLines);
        generics(f.generics);
        params(f.params);
        type(f.returnType);
        Scope s(*this, f.params);
        if (f.exprBody) expr(*f.exprBody);
        body(f.body);
        for (const auto& g : f.globalRefs) mark(g);
    }

private:
    const PreludeIndex& ix_;
    bool spelledOnly_ = false;
    const std::string* exclude_ = nullptr;
    std::deque<std::string> work_;
    // P42 slice 3: the names bound in the enclosing bodies (parameters, locals, loop/catch/pattern binders), innermost
    // last. A `Var` names a local or a MODULE value. Only the second is a reference to a declaration, so a bound name
    // is never marked: a parameter `codePage` must not pull in another module's top-level `codePage` function (that
    // added an import cycle to std.encoding, and made its file depend on the root that reached it).
    std::vector<std::set<std::string>> scopes_;

    // Opens a scope for the walk of one body and closes it on exit.
    struct Scope {
        Walker& w;
        explicit Scope(Walker& walker) : w(walker) { w.scopes_.emplace_back(); }
        Scope(Walker& walker, const std::vector<ir::Param>& ps) : Scope(walker) {
            for (const auto& p : ps) w.bind(p.name);
        }
        ~Scope() { w.scopes_.pop_back(); }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    };
    void bind(const std::string& n) {
        if (!n.empty() && !scopes_.empty()) scopes_.back().insert(n);
    }
    bool isBound(const std::string& n) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
            if (it->count(n)) return true;
        return false;
    }

    void lines(const std::vector<std::string>& ls) { for (const auto& l : ls) text(l); }

    void type(const ir::Type& t) {
        if (t.kind == TypeRef::Kind::Named) {
            mark(t.name);
            if (auto et = ix_.externTypeText.find(t.name); et != ix_.externTypeText.end()) text(et->second);
        }
        for (const auto& a : t.args) type(a);
        for (const auto& r : t.ret) type(r);
    }
    void generics(const std::vector<ir::GenericParam>& gs) {
        for (const auto& g : gs)
            for (const auto& b : g.bounds) type(b);
    }
    void params(const std::vector<ir::Param>& ps) {
        for (const auto& p : ps) {
            type(p.type);
            if (p.defaultValue) expr(*p.defaultValue);
        }
    }
    void body(const std::vector<ir::StmtPtr>& b) {
        Scope scope(*this); // a `let` binds to the end of its block
        for (const auto& s : b)
            if (s) stmt(*s);
    }
    // The pattern's own references; its binders are bound by the caller (they scope over the arm).
    void pattern(const ir::Pattern& p) {
        if (p.literal) expr(*p.literal);
        mark(p.enumType);
        mark(p.ctorCase);
        for (const auto& b : p.binders)
            if (b.literal) expr(*b.literal);
        type(p.testType);
    }
    void bindPattern(const ir::Pattern& p) {
        bind(p.binding);
        for (const auto& b : p.binders) bind(b.binding);
    }
    void method(const ir::Method& m) {
        lines(m.attrLines);
        generics(m.generics);
        params(m.params);
        type(m.returnType);
        {
            Scope s(*this, m.params);
            if (m.exprBody) expr(*m.exprBody);
            body(m.body);
        }
        {
            Scope s(*this);
            bind(m.setterParamName.empty() ? std::string("value") : m.setterParamName);
            body(m.setterBody);
        }
        for (const auto& g : m.globalRefs) mark(g);
    }

    void expr(const ir::Expr& e) {
        using K = ir::ExprKind;
        // (a lambda's own type is its signature, which a target may spell; any other expression's is inferred)
        if (!spelledOnly_ || e.kind == K::Lambda || e.kind == K::Null) type(e.type);
        switch (e.kind) {
            case K::Int: case K::Float: case K::Bool: case K::Str: case K::Char: case K::Null: case K::This:
                break;
            case K::Var: {
                const std::string& n = static_cast<const ir::Var&>(e).name;
                if (!isBound(n)) mark(n);
                break;
            }
            case K::Unary: expr(*static_cast<const ir::Unary&>(e).operand); break;
            case K::Await: expr(*static_cast<const ir::Await&>(e).operand); break;
            case K::Binary: {
                const auto& b = static_cast<const ir::Binary&>(e);
                expr(*b.lhs);
                expr(*b.rhs);
                break;
            }
            case K::Cast: expr(*static_cast<const ir::Cast&>(e).operand); break;
            case K::NullAssert: { // the helper it needs is recorded by its rule's `require` at emit
                const auto& na = static_cast<const ir::NullAssert&>(e);
                if (na.operand) expr(*na.operand);
                break;
            }
            case K::IsTest: {
                const auto& t = static_cast<const ir::IsTest&>(e);
                expr(*t.operand);
                type(t.testType);
                break;
            }
            case K::AsCast: {
                const auto& a = static_cast<const ir::AsCast&>(e);
                expr(*a.operand);
                type(a.castType);
                break;
            }
            case K::Call: {
                const auto& c = static_cast<const ir::Call&>(e);
                mark(c.callee);
                mark(c.mangledCallee);
                if (spelledOnly_ && c.isFree && c.declFile)
                    calls.insert({c.mangledCallee.empty() ? c.callee : c.mangledCallee, c.declFile});
                if (c.calleeExpr) expr(*c.calleeExpr);
                for (const auto& a : c.args) expr(*a);
                for (const auto& t : c.typeArgs) type(t);
                break;
            }
            case K::MethodCall: {
                const auto& m = static_cast<const ir::MethodCall&>(e);
                if (m.object) expr(*m.object);
                mark(m.staticType);
                if (m.isExtension) mark(m.method);
                if (spelledOnly_ && m.isExtension && m.declFile)
                    calls.insert({m.freeName.empty() ? m.method : m.freeName, m.declFile});
                for (const auto& a : m.args) expr(*a);
                break;
            }
            case K::Member: {
                const auto& m = static_cast<const ir::Member&>(e);
                if (m.object) expr(*m.object);
                mark(m.staticType);
                break;
            }
            case K::New: {
                const auto& n = static_cast<const ir::New&>(e);
                mark(n.typeName);
                for (const auto& t : n.typeArgs) type(t);
                for (const auto& a : n.args) expr(*a);
                break;
            }
            case K::MakeCase: {
                const auto& m = static_cast<const ir::MakeCase&>(e);
                mark(m.unionName);
                mark(m.caseName);
                for (const auto& f : m.fields)
                    if (f.value) expr(*f.value);
                break;
            }
            case K::Match: {
                const auto& m = static_cast<const ir::Match&>(e);
                expr(*m.scrutinee);
                for (const auto& a : m.arms) {
                    pattern(a.pattern);
                    Scope s(*this);
                    bindPattern(a.pattern);
                    if (a.guard) expr(*a.guard);
                    if (a.body) expr(*a.body);
                }
                break;
            }
            case K::Lambda: {
                const auto& l = static_cast<const ir::Lambda&>(e);
                params(l.params);
                Scope s(*this, l.params);
                if (l.body) expr(*l.body);
                body(l.block);
                for (const auto& c : l.captures) type(c.declType);
                break;
            }
            case K::Extern: text(static_cast<const ir::Extern&>(e).code); break;
            case K::Index: {
                const auto& i = static_cast<const ir::Index&>(e);
                expr(*i.receiver);
                for (const auto& a : i.indices) expr(*a);
                break;
            }
            case K::ListLit: {
                const auto& l = static_cast<const ir::ListLit&>(e);
                type(l.elem);
                for (const auto& a : l.elements) expr(*a);
                break;
            }
            case K::Tuple:
                for (const auto& a : static_cast<const ir::Tuple&>(e).elements) expr(*a);
                break;
            case K::Bound: {
                const auto& b = static_cast<const ir::Bound&>(e);
                if (b.receiver) expr(*b.receiver);
                for (const auto& a : b.args) expr(*a);
                text(b.tmpl);
                break;
            }
            case K::Interp:
                for (const auto& h : static_cast<const ir::Interp&>(e).holes) expr(*h);
                break;
            case K::Cond: {
                const auto& c = static_cast<const ir::Cond&>(e);
                expr(*c.cond);
                expr(*c.then);
                expr(*c.els);
                break;
            }
            case K::With: {
                const auto& w = static_cast<const ir::With&>(e);
                expr(*w.base);
                for (const auto& f : w.fields)
                    if (f.value) expr(*f.value);
                for (const auto& a : w.ctorArgs)
                    if (a) expr(*a);
                break;
            }
        }
    }

    void stmt(const ir::Stmt& s) {
        using K = ir::StmtKind;
        switch (s.kind) {
            case K::Let: {
                const auto& l = static_cast<const ir::Let&>(s);
                type(l.type);
                if (l.init) expr(*l.init); // (the initializer still sees an outer binding of the name)
                bind(l.name);
                for (const auto& n : l.tupleNames) bind(n);
                break;
            }
            case K::Assign: {
                const auto& a = static_cast<const ir::Assign&>(s);
                expr(*a.target);
                expr(*a.value);
                break;
            }
            case K::IndexAssign: {
                const auto& a = static_cast<const ir::IndexAssign&>(s);
                expr(*a.receiver);
                for (const auto& i : a.indices) expr(*i);
                expr(*a.value);
                break;
            }
            case K::ExprStmt: expr(*static_cast<const ir::ExprStmt&>(s).expr); break;
            case K::If: {
                const auto& i = static_cast<const ir::If&>(s);
                expr(*i.cond);
                body(i.thenBody);
                body(i.elseBody);
                break;
            }
            case K::While: {
                const auto& w = static_cast<const ir::While&>(s);
                expr(*w.cond);
                body(w.body);
                break;
            }
            case K::For: {
                const auto& f = static_cast<const ir::For&>(s);
                if (f.rangeStart) expr(*f.rangeStart);
                if (f.rangeEnd) expr(*f.rangeEnd);
                if (f.iterable) expr(*f.iterable);
                Scope sc(*this);
                bind(f.binding);
                for (const auto& n : f.tupleBindings) bind(n);
                body(f.body);
                break;
            }
            case K::Return: {
                const auto& r = static_cast<const ir::Return&>(s);
                if (r.value) expr(*r.value);
                break;
            }
            case K::Break: case K::Continue: break;
            case K::Yield: expr(*static_cast<const ir::Yield&>(s).value); break;
            case K::Throw: {
                const auto& t = static_cast<const ir::Throw&>(s);
                if (t.value) expr(*t.value);
                break;
            }
            case K::Try: {
                const auto& t = static_cast<const ir::Try&>(s);
                body(t.body);
                for (const auto& c : t.catches) {
                    type(c.type);
                    Scope sc(*this);
                    bind(c.binding);
                    if (c.guard) expr(*c.guard);
                    body(c.body);
                }
                body(t.finallyBody);
                break;
            }
            case K::Use: {
                const auto& u = static_cast<const ir::Use&>(s);
                type(u.type);
                expr(*u.init);
                Scope sc(*this);
                bind(u.binding);
                body(u.body);
                break;
            }
            case K::LocalFunc: {
                const auto& l = static_cast<const ir::LocalFunc&>(s);
                bind(l.name); // (named in its own body too: a hoisted block lambda may recurse through its binding)
                params(l.params);
                Scope sc(*this, l.params);
                body(l.body);
                break;
            }
        }
    }
};

// The prelude names reachable from the declarations `root(origin)` picks, plus everything reachable from `forced`.
template <class Root>
std::set<std::string> reachFrom(const ir::Module& m, Root root, const std::set<std::string>* forced) {
    const PreludeIndex ix = buildIndex(m, [](const std::string& o) { return ir::isPreludeOrigin(o); });
    Walker w(ix);
    if (forced)
        for (const auto& n : *forced) w.mark(n);
    for (const auto& d : m.unions)     if (root(d.originModule)) w.unionDecl(d);
    for (const auto& d : m.records)    if (root(d.originModule)) w.record(d);
    for (const auto& d : m.classes)    if (root(d.originModule)) w.klass(d);
    for (const auto& d : m.interfaces) if (root(d.originModule)) w.iface(d);
    for (const auto& d : m.globals)    if (root(d.originModule)) w.global(d);
    for (const auto& d : m.functions)  if (root(d.originModule)) w.function(d);
    for (const auto& d : m.extensions) if (root(d.originModule)) w.function(d);
    // (an enum references nothing)
    w.drain(); // (drain marks both spellings of every reached function — see Walker::drain)
    return w.reached;
}

// Walk the declarations in `s` (the walker roots of one origin; an enum references nothing), in list order.
template <class Pick>
void walkSlots(const ir::Module& m, const OriginSlots& s, Walker& w, Pick pick) {
    for (std::size_t i : s.unions)     if (pick(m.unions[i]))     w.unionDecl(m.unions[i]);
    for (std::size_t i : s.records)    if (pick(m.records[i]))    w.record(m.records[i]);
    for (std::size_t i : s.classes)    if (pick(m.classes[i]))    w.klass(m.classes[i]);
    for (std::size_t i : s.interfaces) if (pick(m.interfaces[i])) w.iface(m.interfaces[i]);
    for (std::size_t i : s.globals)    if (pick(m.globals[i]))    w.global(m.globals[i]);
    for (std::size_t i : s.functions)  if (pick(m.functions[i]))  w.function(m.functions[i]);
    for (std::size_t i : s.extensions) if (pick(m.extensions[i])) w.function(m.extensions[i]);
}

} // namespace

SlotsByOrigin slotsByOrigin(const ir::Module& m) {
    SlotsByOrigin out;
    auto slot = [&](const auto& vec, std::vector<std::size_t> OriginSlots::*list) {
        for (std::size_t i = 0; i < vec.size(); ++i) (out[vec[i].originModule].*list).push_back(i);
    };
    slot(m.enums, &OriginSlots::enums);
    slot(m.unions, &OriginSlots::unions);
    slot(m.records, &OriginSlots::records);
    slot(m.classes, &OriginSlots::classes);
    slot(m.interfaces, &OriginSlots::interfaces);
    slot(m.globals, &OriginSlots::globals);
    slot(m.extensions, &OriginSlots::extensions);
    slot(m.functions, &OriginSlots::functions);
    return out;
}

struct ClosureIndex::Impl {
    const ir::Module& m;
    const SlotsByOrigin& slots;
    PreludeIndex user;    // every user declaration (std modules' included); a file's own are excluded per query
    PreludeIndex prelude; // the prelude's, for the copy a per-file-prelude file holds (D21)
    // Every user name -> (declaring module, the name its module emits it under). Modules merge into one flat
    // namespace (§4.5), so a name names one declaration; overloads are told apart by their mangled names.
    // Types and values are one flat namespace (§4.5); FUNCTIONS are not — two modules may each declare a `run` —
    // so a name declared by more than one module is ambiguous and is never added here.
    std::unordered_map<std::string, std::pair<std::string, std::string>> owner;
    // P43 D16 (slice 14): (emitted function name, declaring file) -> its module. A call carries the file of the
    // declaration it binds, so a name two modules declare still finds its one module.
    std::map<std::pair<std::string, int>, std::string> fnByFile;

    Impl(const ir::Module& mod, const SlotsByOrigin& s)
        : m(mod), slots(s), user(buildIndex(mod, [](const std::string& o) { return !ir::isPreludeOrigin(o); })),
          prelude(buildIndex(mod, [](const std::string& o) { return ir::isPreludeOrigin(o); })) {
        std::unordered_map<std::string, std::set<std::string>> declaredIn; // name -> every user module declaring it
        auto note = [&](const std::string& n, const std::string& origin, const std::string& emitted) {
            if (ir::isPreludeOrigin(origin)) return;
            declaredIn[n].insert(origin);
            owner[n] = {origin, emitted};
        };
        auto own = [&](const auto& vec) { for (const auto& d : vec) note(d.name, d.originModule, d.name); };
        own(m.unions); own(m.records); own(m.classes); own(m.interfaces); own(m.enums); own(m.globals);
        auto ownFn = [&](const std::vector<ir::Function>& vec) {
            for (const auto& d : vec) {
                const std::string emitted = d.mangledName.empty() ? d.name : d.mangledName;
                note(emitted, d.originModule, emitted);
                if (emitted != d.name) note(d.name, d.originModule, std::string()); // overloads' source name: none alone
                if (!ir::isPreludeOrigin(d.originModule) && d.pos.fileId) fnByFile[{emitted, d.pos.fileId}] = d.originModule;
            }
        };
        ownFn(m.functions); ownFn(m.extensions);
        for (const auto& [n, origins] : declaredIn)
            if (origins.size() > 1) owner.erase(n);
    }
};

ClosureIndex::ClosureIndex(const ir::Module& m, const SlotsByOrigin& slots) : impl_(std::make_unique<Impl>(m, slots)) {}
ClosureIndex::~ClosureIndex() = default;

std::map<std::string, std::set<std::string>> crossModuleReferences(const ClosureIndex& index,
                                                                   const std::string& fileOrigin, bool holdsPrelude) {
    const ClosureIndex::Impl& ix = index.impl();
    const auto any = [](const auto&) { return true; };
    const auto own = ix.slots.find(fileOrigin);
    // The file's own declarations are excluded from the index for this query: only the OTHER modules' count.
    Walker w(ix.user, /*spelledOnly=*/true, &fileOrigin);
    if (own != ix.slots.end()) walkSlots(ix.m, own->second, w, any);
    if (holdsPrelude) { // P42 D21: the prelude copy this file carries — exactly what the per-file pruning keeps
        Walker reach(ix.prelude);
        if (own != ix.slots.end()) walkSlots(ix.m, own->second, reach, any);
        reach.drain();
        const std::set<std::string>& held = reach.reached;
        if (const auto p = ix.slots.find(ir::kPreludeOrigin); p != ix.slots.end()) {
            struct Held {
                const std::set<std::string>& held;
                bool operator()(const ir::Function& d) const { return held.count(d.name) || held.count(d.mangledName); }
                bool operator()(const ir::Union& d) const { return held.count(d.name) != 0; }
                bool operator()(const ir::Record& d) const { return held.count(d.name) != 0; }
                bool operator()(const ir::Class& d) const { return held.count(d.name) != 0; }
                bool operator()(const ir::Interface& d) const { return held.count(d.name) != 0; }
                bool operator()(const ir::Global& d) const { return held.count(d.name) != 0; }
            };
            walkSlots(ix.m, p->second, w, Held{held});
        }
    }
    std::map<std::string, std::set<std::string>> out; // (no drain: only what THIS file's code spells)
    for (const auto& n : w.reached)
        if (auto it = ix.owner.find(n);
            it != ix.owner.end() && it->second.first != fileOrigin && !it->second.second.empty())
            out[it->second.first].insert(it->second.second);
    for (const auto& [name, file] : w.calls) // P43 D16: a name several modules declare, by the call's own binding
        if (!ix.owner.count(name))
            if (auto it = ix.fnByFile.find({name, file}); it != ix.fnByFile.end() && it->second != fileOrigin)
                out[it->second].insert(name);
    return out;
}

std::set<std::string> preludeReach(const ir::Module& m, const std::set<std::string>* forcedReach) {
    return reachFrom(m, [](const std::string& o) { return !ir::isPreludeOrigin(o); }, forcedReach);
}

std::set<std::string> preludeReachOf(const ir::Module& m, const std::function<bool(const std::string&)>& inClosure,
                                     const std::set<std::string>* forcedReach) {
    return reachFrom(m, [&](const std::string& o) { return !ir::isPreludeOrigin(o) && inClosure(o); }, forcedReach);
}

std::set<std::string> pruneUnreachablePrelude(ir::Module& m, const std::set<std::string>* forcedReach) {
    std::set<std::string> reached = preludeReach(m, forcedReach);
    auto erase = [](auto& vec, auto drop) { vec.erase(std::remove_if(vec.begin(), vec.end(), drop), vec.end()); };
    auto dropNamed = [&](const auto& d) { return ir::isPreludeOrigin(d.originModule) && !reached.count(d.name); };
    auto dropFn = [&](const ir::Function& d) {
        return ir::isPreludeOrigin(d.originModule) && !reached.count(d.name) &&
               (d.mangledName.empty() || !reached.count(d.mangledName));
    };
    erase(m.enums, dropNamed);
    erase(m.unions, dropNamed);
    erase(m.records, dropNamed);
    erase(m.classes, dropNamed);
    erase(m.interfaces, dropNamed);
    erase(m.globals, dropNamed);
    erase(m.functions, dropFn);
    erase(m.extensions, dropFn);
    return reached;
}

} // namespace mintplayer::polyglot
