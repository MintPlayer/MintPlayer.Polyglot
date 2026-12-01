#include "mintplayer/polyglot/parse_cache.hpp"

#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "mintplayer/polyglot/lexer.hpp"
#include "mintplayer/polyglot/parser.hpp"

namespace mintplayer::polyglot {

namespace {

// Rewrites the file id of every position a parse stamped (`from`) to the compile's id for the module (`to`). A
// position the parser synthesized (id 0) stays 0. Every SourcePos / TypeRef / node field of ast.hpp is visited: a
// field left out here would keep the id of the compile that first parsed the module (ast.hpp says so beside its
// static_assert). The cache test (tests_p42_scale.cpp) compiles one module under two ids and compares the output's
// origin lines with an uncached compile's.
struct Restamp {
    int from;
    int to;

    void pos(SourcePos& p) const {
        if (p.fileId == from) p.fileId = to;
    }
    void type(TypeRef& t) const {
        pos(t.pos);
        types(t.args);
        types(t.ret);
    }
    void types(std::vector<TypeRef>& ts) const {
        for (auto& t : ts) type(t);
    }
    void expr(ExprPtr& e) const {
        if (!e) return;
        pos(e->pos);
        type(e->type);
        expr(e->lhs);
        expr(e->rhs);
        expr(e->extra);
        for (auto& a : e->args) expr(a);
        params(e->params);
        stmts(e->block);
        for (auto& f : e->fields) expr(f.value);
        for (auto& a : e->arms) {
            pattern(a.pattern);
            expr(a.guard);
            expr(a.body);
            stmts(a.block);
        }
        types(e->typeArgs);
        type(e->castType);
    }
    void pattern(Pattern& p) const {
        pos(p.pos);
        expr(p.literal);
        for (auto& s : p.sub) pattern(s);
        type(p.type);
    }
    void stmts(std::vector<StmtPtr>& ss) const {
        for (auto& s : ss) stmt(s);
    }
    void stmt(StmtPtr& s) const {
        if (!s) return;
        pos(s->pos);
        pos(s->namePos);
        type(s->declType);
        expr(s->target);
        expr(s->value);
        pattern(s->forBinding);
        stmts(s->thenBody);
        stmts(s->elseBody);
        for (auto& c : s->catches) {
            type(c.type);
            expr(c.guard);
            stmts(c.body);
            pos(c.pos);
        }
        stmts(s->finallyBody);
    }
    void attrs(std::vector<AttrUse>& as) const {
        for (auto& a : as) {
            pos(a.pos);
            for (auto& g : a.args) {
                expr(g.value);
                pos(g.pos);
            }
        }
    }
    void params(std::vector<Param>& ps) const {
        for (auto& p : ps) {
            type(p.type);
            pos(p.pos);
            expr(p.defaultValue);
            attrs(p.attributes);
        }
    }
    void generics(std::vector<GenericParam>& gs) const {
        for (auto& g : gs) types(g.bounds);
    }
    void bindings(std::vector<TargetBinding>& bs) const {
        for (auto& b : bs) pos(b.pos);
    }
    void members(std::vector<Member>& ms) const {
        for (auto& m : ms) {
            pos(m.pos);
            pos(m.namePos);
            type(m.type);
            expr(m.init);
            generics(m.generics);
            params(m.params);
            type(m.returnType);
            stmts(m.body);
            pos(m.bodyEnd);
            expr(m.exprBody);
            stmts(m.setterBody);
            bindings(m.bindings);
            attrs(m.attributes);
        }
    }
    void unit(CompilationUnit& u) const {
        for (auto& i : u.imports) pos(i.pos);
        for (auto& e : u.enums) {
            pos(e.pos);
            pos(e.namePos);
            for (auto& c : e.cases) pos(c.pos);
        }
        for (auto& n : u.unions) {
            pos(n.pos);
            pos(n.namePos);
            generics(n.generics);
            for (auto& c : n.cases) {
                params(c.params);
                pos(c.pos);
            }
        }
        for (auto& r : u.records) {
            pos(r.pos);
            pos(r.namePos);
            generics(r.generics);
            params(r.fields);
            types(r.bases);
            members(r.members);
            attrs(r.attributes);
        }
        for (auto& c : u.classes) {
            pos(c.pos);
            pos(c.namePos);
            generics(c.generics);
            types(c.bases);
            members(c.members);
            bindings(c.typeBindings);
            attrs(c.attributes);
        }
        for (auto& x : u.externAttrs) {
            pos(x.pos);
            pos(x.namePos);
            params(x.params);
            for (auto& a : x.arms) pos(a.pos);
        }
        for (auto& i : u.interfaces) {
            pos(i.pos);
            pos(i.namePos);
            generics(i.generics);
            types(i.bases);
            members(i.members);
        }
        for (auto& e : u.extensions) {
            type(e.receiver);
            pos(e.pos);
            generics(e.generics);
            params(e.params);
            type(e.returnType);
            stmts(e.body);
            expr(e.exprBody);
            bindings(e.bindings);
        }
        for (auto& v : u.values) {
            pos(v.pos);
            pos(v.namePos);
            type(v.type);
            expr(v.init);
        }
        for (auto& f : u.functions) {
            pos(f.pos);
            pos(f.namePos);
            generics(f.generics);
            params(f.params);
            type(f.returnType);
            stmts(f.body);
            pos(f.bodyEnd);
            attrs(f.attributes);
        }
    }
};

struct Entry {
    std::string source;
    int fileId;
    CompilationUnit unit; // never handed out: a hit copies it
};

struct Cache {
    std::mutex mu;
    std::unordered_map<std::string, std::shared_ptr<const Entry>> entries;
    std::size_t hits = 0;
    std::size_t misses = 0;
};

Cache& cache() {
    static Cache c;
    return c;
}

} // namespace

bool parseCached(const std::string& key, const std::string& source, int fileId, DiagnosticBag& diags,
                 CompilationUnit& out) {
    Cache& c = cache();
    if (fileId > 0) {
        std::shared_ptr<const Entry> hit;
        {
            std::lock_guard<std::mutex> lock(c.mu);
            if (const auto it = c.entries.find(key); it != c.entries.end() && it->second->source == source) {
                hit = it->second;
                ++c.hits;
            } else {
                ++c.misses;
            }
        }
        if (hit) { // copied outside the lock: the entry is immutable and the shared_ptr keeps it alive
            out = hit->unit;
            if (hit->fileId != fileId) Restamp{hit->fileId, fileId}.unit(out);
            return true;
        }
    }

    const std::size_t reported = diags.items().size();
    std::vector<Token> tokens = lex(source, diags, fileId);
    if (diags.hasErrors()) return false;
    out = parse(tokens, diags);
    if (diags.hasErrors()) return false;
    if (fileId > 0 && diags.items().size() == reported) {
        auto entry = std::make_shared<const Entry>(Entry{source, fileId, out});
        std::lock_guard<std::mutex> lock(c.mu);
        c.entries[key] = std::move(entry);
    }
    return true;
}

ParseCacheStats parseCacheStats() {
    Cache& c = cache();
    std::lock_guard<std::mutex> lock(c.mu);
    return {c.hits, c.misses, c.entries.size()};
}

void clearParseCache() {
    Cache& c = cache();
    std::lock_guard<std::mutex> lock(c.mu);
    c.entries.clear();
    c.hits = 0;
    c.misses = 0;
}

bool evictParseCache(const std::string& key) {
    Cache& c = cache();
    std::lock_guard<std::mutex> lock(c.mu);
    return c.entries.erase(key) != 0;
}

std::size_t pruneParseCache(const std::unordered_set<std::string>& live) {
    Cache& c = cache();
    std::lock_guard<std::mutex> lock(c.mu);
    std::size_t dropped = 0;
    for (auto it = c.entries.begin(); it != c.entries.end();) {
        if (live.count(it->first)) {
            ++it;
        } else {
            it = c.entries.erase(it);
            ++dropped;
        }
    }
    return dropped;
}

} // namespace mintplayer::polyglot
