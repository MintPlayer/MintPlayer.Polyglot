#include "mintplayer/polyglot/lower.hpp"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <functional>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "mintplayer/polyglot/backend.hpp"
#include "mintplayer/polyglot/capture_analysis.hpp"
#include "mintplayer/polyglot/declkey.hpp"
#include "mintplayer/polyglot/hoist_block_lambdas.hpp"

namespace mintplayer::polyglot {

namespace {

// Strip a numeric literal's width suffix (`100u8`, `0i64`, `1.5f32`) — the type rides on the expr; the
// backends re-add a target-appropriate suffix (C# `L`/`UL`, TS BigInt `n`) from that type.
bool isPrimitiveTypeName(const std::string& n) {
    return n == "i8" || n == "i16" || n == "i32" || n == "i53" || n == "i128" || n == "i64" || n == "u8" || n == "u16" || n == "u32" ||
           n == "u64" || n == "f32" || n == "f64" || n == "bool" || n == "char" || n == "string";
}

std::string stripNumericSuffix(const std::string& text) {
    static const char* intSfx[] = {"i8", "i16", "i32", "i53", "i128", "i64", "u8", "u16", "u32", "u64"};
    static const char* fltSfx[] = {"f32", "f64", "f", "d"};
    auto strip = [&](const char* const* sfx, std::size_t count) -> std::string {
        for (std::size_t i = 0; i < count; ++i) {
            std::size_t n = std::char_traits<char>::length(sfx[i]);
            if (text.size() > n && text.compare(text.size() - n, n, sfx[i]) == 0)
                return text.substr(0, text.size() - n);
        }
        return {};
    };
    if (std::string s = strip(intSfx, std::size(intSfx)); !s.empty()) return s;
    // 'f'/'d' (and the f32/f64 tails) are hex digits: a radix literal never carries a float suffix,
    // so stripping one would truncate its digits (`0xff` -> `0xf`).
    const bool radix = text.size() > 1 && text[0] == '0' &&
                       (text[1] == 'x' || text[1] == 'X' || text[1] == 'b' || text[1] == 'B' ||
                        text[1] == 'o' || text[1] == 'O');
    if (!radix) {
        if (std::string s = strip(fltSfx, std::size(fltSfx)); !s.empty()) return s;
    }
    return text;
}

// The top-level module globals a function body references but does not itself bind. This is the fact PHP
// needs to emit `global $x;` (module globals aren't visible in a PHP function's scope). Target-neutral,
// collected on the AST: referenced Names ∩ module globals, minus every name the function binds itself
// (params + any let/use/for/lambda/catch/match binder). Conservative on shadowing — a locally-bound name is
// never reported as a global ref, so we never emit a `global` that would wrongly alias a local; a genuinely
// missed global surfaces as a loud runtime error the differential gate catches, never a silent miscompile.
struct GlobalRefScan {
    std::unordered_set<std::string> bound;
    std::vector<std::string> used; // first-use order, for deterministic output
    std::unordered_set<std::string> usedSeen;
    void use_(const std::string& n) { if (!n.empty() && usedSeen.insert(n).second) used.push_back(n); }
    void pat(const Pattern& p) {
        if ((p.kind == PatKind::Binding || p.kind == PatKind::Ctor) && !p.name.empty()) bound.insert(p.name);
        for (const auto& s : p.sub) pat(s);
    }
    void ex(const Expr* e) {
        if (!e) return;
        if (e->kind == ExprKind::Name) use_(e->text);
        for (const auto& p : e->params) bound.insert(p.name); // lambda params
        ex(e->lhs.get()); ex(e->rhs.get()); ex(e->extra.get());
        for (const auto& a : e->args) ex(a.get());
        for (const auto& s : e->block) st(s.get());
        for (const auto& f : e->fields) ex(f.value.get());
        for (const auto& a : e->arms) { pat(a.pattern); ex(a.guard.get()); ex(a.body.get()); for (const auto& s : a.block) st(s.get()); }
    }
    void st(const Stmt* s) {
        if (!s) return;
        if ((s->kind == StmtKind::Let || s->kind == StmtKind::Use) && !s->name.empty()) bound.insert(s->name);
        if (s->kind == StmtKind::For) pat(s->forBinding);
        ex(s->value.get()); ex(s->target.get());
        for (const auto& t : s->thenBody) st(t.get());
        for (const auto& t : s->elseBody) st(t.get());
        for (const auto& c : s->catches) { if (!c.name.empty()) bound.insert(c.name); ex(c.guard.get()); for (const auto& t : c.body) st(t.get()); }
        for (const auto& t : s->finallyBody) st(t.get());
    }
};
std::vector<std::string> scanGlobalRefs(const std::unordered_set<std::string>& globals,
                                        const std::vector<Param>& params,
                                        const std::vector<StmtPtr>& body, const Expr* exprBody) {
    GlobalRefScan s;
    for (const auto& p : params) s.bound.insert(p.name);
    for (const auto& st : body) s.st(st.get());
    if (exprBody) s.ex(exprBody);
    std::vector<std::string> refs;
    for (const auto& n : s.used)
        if (globals.count(n) && !s.bound.count(n)) refs.push_back(n);
    return refs;
}

class Lowerer { // per-target since P19 slice 9: binding/extern-type arms are picked here, not at emit
public:
    Lowerer(const CompilationUnit& unit, std::string target) : target_(std::move(target)) {
        if (const Backend* b = findBackend(target_)) {
            nativeCompound_ = b->nativeCompoundAssign();
            lateOperands_ = b->lateOperandReads();
            nativeCoalesceAssign_ = b->nativeCoalesceAssign();
            assignValueFirst_ = b->assignValueFirst();
            checksElements_ = b->checksElements();
        }
        // Names that denote a constructible type, so `Name(args)` lowers to a construction, not a call.
        // (Error/Iterable arrive as core-prelude `extern class`es in unit.classes — no special-case here.)
        for (const auto& r : unit.records) typeNames_.insert(r.name);
        for (const auto& c : unit.classes) typeNames_.insert(c.name);
        neverNullNames_ = typeNames_;
        for (const auto& e : unit.enums) neverNullNames_.insert(e.name);
        for (const auto& u : unit.unions) neverNullNames_.insert(u.name);
        for (const auto& i : unit.interfaces) neverNullNames_.insert(i.name);
        for (const auto& e : unit.enums) for (const auto& c : e.cases) enumCases_[e.name].insert(c.name);
        for (const auto& u : unit.unions)
            for (const auto& c : u.cases) {
                caseUnion_[c.name] = u.name;
                unionCases_[u.name].insert(c.name);
                for (const auto& f : c.params) caseFields_[c.name].push_back(f.name);
            }
        // P42 slice 6: the key (ast.hpp); P43 D15 (slice 14): every extension table is keyed by the declaration's IDENTITY
        // (extensionId: two modules may each declare `i32.twice`), and a call carries the identity sema chose.
        for (const auto& e : unit.extensions) {
            extParams_[extensionId(e)] = &e.params;
            extIdsByKey_[extensionKey(e)].push_back(extensionId(e));
        }
        for (const auto& r : unit.records) recordParams_[r.name] = &r.fields; // review r5 #11: omitted positional defaults
        // P40 B3: a std (prelude) extension written in .pg — a guard over unchecked primitives — is emitted
        // under a reserved `_pg_` name. On the targets where an extension is a free function (TS/Python/PHP)
        // its plain name (`contains`, `split`, …) would share the user's function namespace and silently shadow
        // a user `fn contains`; the `_pg_` prefix is refused in user code, so it cannot.
        // P40 review B10: and it is lowered as a plain prelude FREE function whose first parameter is the
        // receiver (`s.charAt(1)` -> `_pg_string__charAt(s, 1)`), not as an extension: on C# an extension is a
        // `this` method that every assembly granted InternalsVisibleTo saw on `string`. An internal guard is not API.
        // P42 D21: the name is `_pg_<Receiver>__<name>`, the shape a .pg-bodied extern static has too
        // (`_pg_<Type>__<name>`, below). It is a function of the declaration alone, never of what else the unit
        // holds, so a std module's shared file has the same bytes whichever root writes it, and same-named guards
        // on two receivers (`i32.toHex`, `i64.toHex`) stay two functions. They used to share `_pg_toHex`: one
        // file defines it twice, or two std files export it, and a file importing both binds one of them (TS
        // refuses the duplicate import; Python rebinds the name silently; PHP's function_exists keeps the first).
        // The double underscore keeps these names apart from the target plugins' own prelude helpers, which are
        // `_pg_<name>` without one (`_pg_u16_has`, the Python/PHP UTF-16 `contains`, would otherwise be what a
        // library's `u16.has` emits as); the plugin loader refuses a prelude that spells one (backend_spec_json),
        // and user code can declare neither shape. Two declarations that still meet on one name (a static and an
        // extension of one member, or names that themselves hold `__`) are refused here, never emitted. Compared
        // ASCII case-folded: PHP function names are case-insensitive, so `String.charAt` beside `string.charAt` would
        // meet there, and a library compiles for every target.
        // (scope, folded emitted name) -> {the declaration that claimed it, the name as emitted}
        std::map<std::pair<int, std::string>, std::pair<std::string, std::string>> freeNameOwner;
        // P43 D15: compared as PRINTED — a receiver's declaration key (declkey.hpp) leaves with the output, so two
        // receivers that print alike meet on one name like any other spelling.
        // P43 D16 (slice 14): a user extension's free name lives in its module's file (TS/Python) or class (C#/PHP,
        // D18), so it is claimed in that module's scope (`scope` = its file id) — another module never renames or
        // refuses it. The std guards and statics keep one scope (-1): a file may import several std modules' guards.
        auto claimFreeName = [&](int scope, const std::string& emitted, const std::string& owner, const SourcePos& pos) {
            std::string folded = declkey::strip(emitted);
            for (char& ch : folded)
                if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            auto [it, fresh] = freeNameOwner.emplace(std::make_pair(scope, folded), std::make_pair(owner, emitted));
            if (fresh || it->second.first == owner) return;
            const std::string& prior = it->second.second;
            failures_.push_back({pos, "", owner + " and " + it->second.first +
                                              (declkey::strip(prior) == declkey::strip(emitted)
                                                   ? " would both be emitted as the function '" + emitted + "'"
                                                                : " would be emitted as the functions '" + emitted +
                                                                      "' and '" + prior +
                                                                      "', which differ only in case (PHP function names "
                                                                      "are case-insensitive)") +
                                              "; rename one of them"});
        };
        // P42 slice 6: a specialization's receiver part is its spelling as an identifier (`List<i32>.sum` ->
        // `_pg_List_i32__sum`), so the per-type specializations of one name stay apart.
        for (const auto& e : unit.extensions)
            if (e.bindings.empty() && ir::isPreludeOrigin(e.originModule) && (!e.body.empty() || e.exprBody)) {
                const std::string key = extensionKey(e);
                const std::string fn = "_pg_" + extensionKeyIdent(key) + "__" + e.name;
                claimFreeName(-1, fn, "the extension '" + key + "'", e.pos);
                extEmitName_[key] = fn;
                freeFns_.insert(fn);
                freeFnFile_[fn] = e.pos.fileId; // P43 D18
            }
        for (const auto& e : unit.extensions) extFile_[extensionId(e)] = e.pos.fileId; // P43 D18
        // P40 review r6 (part 2): where an extension is a free function in the module scope (TS/Python/PHP), a user
        // extension whose name is also another extension's (`i32.twice` and `string.twice`) or a top-level
        // function's, value's or type's (`let twice = 7`) would be a second declaration of that one name (TS
        // "Identifier 'twice' has already been declared", a Python rebinding). Such an extension is emitted as a
        // free function under `<name>$<Receiver>` (mangled per target like an overload: `twice__i32`); the
        // targets with real extension methods keep the plain name (`node.method` / `decl.name`).
        // P43 D16 (slice 14): only the declaring MODULE's own declarations count — its file (TS/Python) or class
        // (C#/PHP, D18) is where the name lives, so the name is a function of that module alone and stays the same
        // whichever root emits it. A clash with a name the module IMPORTS is resolved in the importer, which imports
        // that name under an alias (aliasClashingImports, compiler.cpp), as an imported overload never renames the
        // importer's own declarations either.
        {
            std::map<std::pair<int, std::string>, int> extCount; // (module, name) -> its own extensions of that name
            std::map<int, std::unordered_set<std::string>> taken; // module -> the printed names of its own declarations
            for (const auto& e : unit.extensions)
                if (e.bindings.empty() && !extEmitName_.count(extensionKey(e))) ++extCount[{e.pos.fileId, e.name}];
            // P43 D15: a value, type or case is named by its declaration key; the clash is with the printed name.
            auto take = [&](int file, const std::string& n) { taken[file].insert(declkey::strip(n)); };
            for (const auto& f : unit.functions) take(f.pos.fileId, f.name);
            for (const auto& v : unit.values) take(v.pos.fileId, v.name);
            for (const auto& c : unit.classes) take(c.pos.fileId, c.name);
            for (const auto& r : unit.records) take(r.pos.fileId, r.name);
            for (const auto& i : unit.interfaces) take(i.pos.fileId, i.name);
            for (const auto& en : unit.enums) take(en.pos.fileId, en.name);
            for (const auto& u : unit.unions) {
                take(u.pos.fileId, u.name);
                for (const auto& c : u.cases) take(u.pos.fileId, c.name);
            }
            for (const auto& e : unit.extensions) {
                const std::string key = extensionKey(e);
                if (!e.bindings.empty() || extEmitName_.count(key)) continue;
                const int file = e.pos.fileId;
                const auto own = taken.find(file);
                const bool takenHere = own != taken.end() && own->second.count(e.name);
                if (extCount[{file, e.name}] > 1 || takenHere) {
                    // P42 slice 6 (PR #84 review): the spelling ident is not injective (`List<A_B>` and `List<A<B>>`
                    // are both `List_A_B`), so two specializations can meet on one free name: a duplicate on TS, a
                    // silent rebinding on Python. They are claimed like the std guards, and a collision is refused.
                    const std::string fn = e.name + "$" + extensionKeyIdent(key);
                    claimFreeName(file, fn, "the extension '" + key + "'", e.pos);
                    extFreeName_[extensionId(e)] = fn;
                    // P43 D18: as a class member that overloads by receiver (C#), only a value, type or function of
                    // that name clashes (a field and a method may not share one; a same-signature method is CS0111)
                    if (takenHere) extMemberName_[extensionId(e)] = fn;
                }
            }
        }
        // P40 B3: an `extern class` static with a .pg body (std `string.fromCodePoint`, a guard) is emitted as a
        // prelude free function `_pg_<Type>__<name>`; `Type.name(args)` calls it.
        // P42 slice 2: an INSTANCE method with a .pg body (std `Bytes.copyTo`, a range guard over an unchecked bound
        // primitive) is emitted the same way, with the receiver as a leading `self` parameter, like a std extension
        // guard: the native type has no class to hold the method, and the check is written once, not per target.
        // Unlike an extension it is a member of the type, so a caller that can name the type can call it.
        for (const auto& c : unit.classes) {
            if (!c.isExtern) continue;
            for (const auto& mem : c.members) {
                if (mem.kind != MemberKind::Method || !mem.bindings.empty() || (mem.body.empty() && !mem.exprBody)) continue;
                bool isStatic = false;
                for (const auto& mod : mem.modifiers) if (mod == "static") isStatic = true;
                const std::string fn = "_pg_" + c.name + "__" + mem.name;
                claimFreeName(-1, fn, std::string(isStatic ? "the static '" : "the method '") + c.name + "." + mem.name + "'",
                              mem.namePos.fileId != 0 ? mem.namePos : mem.pos);
                if (isStatic) staticRedirect_[c.name + "." + mem.name] = fn;
                else instanceRedirect_[c.name + "." + mem.name] = {fn, &mem.params};
                freeFns_.insert(fn);
                freeFnFile_[fn] = c.pos.fileId; // P43 D18: a member of the class's module
            }
        }
        for (const auto& fn : unit.functions) freeFns_.insert(fn.name); // top-level fns -> C# qualifies as Program.fn
        // Per-target FFI bindings on std types (e.g. List.add): keyed "Type.member" so a call/access on a
        // receiver of that type lowers to a substituted template instead of a member call.
        // A bound `operator fn get`/`set` (an extern class's indexer) is ALSO keyed apart, in indexerBindings_: the
        // `recv[i]` paths must find the indexer, never an ordinary method that happens to be named `get` or `set`
        // (`Map.get`), which shares its "Type.member" key here.
        for (const auto& c : unit.classes)
            for (const auto& mem : c.members)
                if (!mem.bindings.empty()) {
                    bindings_[c.name + "." + mem.name] = {&mem.bindings, &mem.params};
                    if (mem.kind == MemberKind::Operator) indexerBindings_[c.name + "." + mem.name] = {&mem.bindings, &mem.params};
                }
        for (const auto& r : unit.records)
            for (const auto& mem : r.members)
                if (!mem.bindings.empty()) {
                    bindings_[r.name + "." + mem.name] = {&mem.bindings, &mem.params};
                    if (mem.kind == MemberKind::Operator) indexerBindings_[r.name + "." + mem.name] = {&mem.bindings, &mem.params};
                }
        // A bound extension method (`extension fn string.toUpper() { actual… }`): a method on an existing
        // type — keyed like any member binding, so a call `s.toUpper()` lowers to the substituted template.
        for (const auto& e : unit.extensions)
            if (!e.bindings.empty()) bindings_[extensionId(e)] = {&e.bindings, &e.params};
        // Bound constructors on an `extern class` (its `init` has binding arms): `Type(args)` lowers to a
        // substituted ctor template instead of a plain `new Type(...)`.
        for (const auto& c : unit.classes)
            for (const auto& mem : c.members)
                if (mem.kind == MemberKind::Constructor && !mem.bindings.empty()) ctorBindings_[c.name] = {&mem.bindings, &mem.params};
        // Named base types, so a binding/member inherited from a base resolves on a subclass receiver
        // (e.g. `Error.message`, declared on the core-prelude `extern class Error`, on a `: Error` subclass).
        for (const auto& c : unit.classes) for (const auto& b : c.bases) if (!b.name.empty()) bases_[c.name].push_back(b.name);
        for (const auto& r : unit.records) for (const auto& b : r.bases) if (!b.name.empty()) bases_[r.name].push_back(b.name);
        // Module facts precomputed onto IR nodes (P19), so the emit layer never scans the module: record
        // names (structural `==`), record decls (the `with` ctor-rebuild reads field order), and the types
        // declaring an `operator fn get` (a target without `[]` overloading calls `.get(i)`).
        for (const auto& r : unit.records) { recordNames_.insert(r.name); records_[r.name] = &r; }
        auto noteIndexer = [&](const std::string& name, const std::vector<Member>& ms) {
            for (const auto& mem : ms) {
                if (mem.kind == MemberKind::Operator && mem.name == "get") indexerTypes_.insert(name);
                if (mem.kind == MemberKind::Operator && mem.name == "eq") userEqTypes_.insert(name); // #49

                // Computed properties (getters): a target that emulates them as methods (PHP) needs the
                // access site to call `recv->name()`; native-property targets ignore the stamp.
                if (mem.kind == MemberKind::Property) propertyMembers_[name].insert(mem.name);
            }
        };
        for (const auto& r : unit.records) noteIndexer(r.name, r.members);
        for (const auto& c : unit.classes) noteIndexer(c.name, c.members);
        // Class static fields: a static access `Owner.name` to one carries its mutability and literal-ness
        // (ir::Member::staticField*), so a target that spells constants and static variables differently can.
        for (const auto& c : unit.classes)
            for (const auto& mem : c.members)
                if (mem.kind == MemberKind::Field || mem.kind == MemberKind::Const) {
                    bool isStatic = mem.kind == MemberKind::Const;
                    for (const auto& mod : mem.modifiers) if (mod == "static") isStatic = true;
                    if (isStatic) staticFields_[c.name + "." + mem.name] = {mem.isMutable, mem.init && isLiteralInit(*mem.init)};
                    else if (!mem.isMutable) immutableFields_[c.name].insert(mem.name); // P44 D8: a `let` field
                }
        // P44 D8 (issue #104): every field of a record is immutable (a record is immutable value data, SPEC §4).
        for (const auto& r : unit.records) {
            for (const auto& f : r.fields) immutableFields_[r.name].insert(f.name);
            for (const auto& mem : r.members)
                if (mem.kind == MemberKind::Field) immutableFields_[r.name].insert(mem.name);
        }
        // P37 D: attribute machinery — Tier 1 bindings by name, and the Tier 2 materialized set (attribute
        // records some Meta query constructs; the rest emit nothing).
        unit_ = &unit;
        for (const auto& ea : unit.externAttrs) externAttrMap_[ea.name] = &ea;
        for (const auto& n : unit.metaMaterialized) materialized_.insert(n);
        if (const Backend* b = findBackend(target_)) spell_ = b->constSpelling();
    }

    // P37 D Tier 1: render each pass-through attribute into its native annotation line for the ACTIVE
    // target — the arm's template IS the whole line, with $0…/$name substituted from the (constant) args;
    // the arm's import line is recorded on the DECLARATION (`imports`, deduped) — P41 D5: a file's import block
    // is derived from the declarations its slice holds, never from the whole closure. Tier 2 attributes render
    // nothing.
    std::vector<std::string> renderAttrLines(const std::vector<AttrUse>& attrs, std::vector<std::string>* imports = nullptr) {
        std::vector<std::string> out;
        for (const auto& a : attrs) {
            auto it = externAttrMap_.find(a.name);
            if (it == externAttrMap_.end()) continue; // Tier 2: compile-time data, no emission
            const ExternAttrDecl& d = *it->second;
            const ExternAttrArm* arm = nullptr;
            for (const auto& cand : d.arms)
                if (cand.target == target_ && !cand.refuse) arm = &cand;
            if (!arm) continue; // no arm for this target: D12 refused it before lowering
            // Resolve each declared param to its constant value (positional, named, or default).
            std::vector<std::string> values;
            for (std::size_t i = 0; i < d.params.size(); ++i) {
                const Expr* v = nullptr;
                std::size_t positional = 0;
                for (const auto& arg : a.args) {
                    if (arg.name.empty()) {
                        if (positional == i) { v = arg.value.get(); }
                        ++positional;
                    } else if (arg.name == d.params[i].name) {
                        v = arg.value.get();
                    }
                }
                if (!v && d.params[i].hasDefault) v = d.params[i].defaultValue.get();
                values.push_back(v ? constAttrText(*v) : std::string());
            }
            std::string line = arm->code;
            // $<name> first (longest names first so a prefix never clobbers), then $0…$n.
            std::vector<std::size_t> order(d.params.size());
            for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
            std::sort(order.begin(), order.end(), [&](std::size_t x, std::size_t y) {
                return d.params[x].name.size() > d.params[y].name.size();
            });
            for (std::size_t i : order) substAll(line, "$" + d.params[i].name, values[i]);
            for (std::size_t i = 0; i < values.size(); ++i) substAll(line, "$" + std::to_string(i), values[i]);
            out.push_back(std::move(line));
            if (imports && !arm->importLine.empty() &&
                std::find(imports->begin(), imports->end(), arm->importLine) == imports->end())
                imports->push_back(arm->importLine);
        }
        return out;
    }
    static void substAll(std::string& s, const std::string& key, const std::string& val) {
        for (std::size_t i = 0; (i = s.find(key, i)) != std::string::npos; i += val.size())
            s.replace(i, key.size(), val);
    }
    // Render a constant attribute argument as target source text (bools differ per target; strings are
    // double-quoted with minimal escaping, which every current target accepts).
    std::string constAttrText(const Expr& v) const {
        switch (v.kind) {
            case ExprKind::IntLit:
            case ExprKind::FloatLit: return v.text;
            case ExprKind::BoolLit:
                return v.boolVal ? spell_.trueLit : spell_.falseLit;
            case ExprKind::StringLit: {
                std::string out = "\"";
                for (char c : v.text) {
                    if (c == '"' || c == '\\') out += '\\';
                    out += c;
                }
                return out + "\"";
            }
            case ExprKind::Unary: // `-5`, or P42 D22's `~Flags.A` (every target spells `~` on an integer)
                return v.text + (v.lhs ? constAttrText(*v.lhs) : std::string());
            case ExprKind::Member: // enum member — the plugin's enumMemberOp spells the accessor
                if (v.lhs) return v.lhs->text + spell_.enumMemberOp + v.text;
                return "";
            case ExprKind::Binary: // P42 D22: an enum flag combination; `| & ^` are spelled alike on every target
                return "(" + (v.lhs ? constAttrText(*v.lhs) : std::string()) + " " + v.text + " " +
                       (v.rhs ? constAttrText(*v.rhs) : std::string()) + ")";
            case ExprKind::ListLit: { // array of consts — the plugin's constArray delimiters
                std::string items;
                for (const auto& el : v.args) {
                    if (!items.empty()) items += ", ";
                    if (el) items += constAttrText(*el);
                }
                return spell_.arrayOpen + items + spell_.arrayClose;
            }
            default:
                return "";
        }
    }

    // A "Type.member" FFI binding: its per-target arms, plus the declared params (for filling defaults).
    struct BindingEntry { const std::vector<TargetBinding>* arms = nullptr; const std::vector<Param>* params = nullptr; };

    // P40 slice 7: lower the defaults of the parameters a call omitted (from index `given` on). Each call
    // lowers the declaration's checked default expression afresh, so every call site owns its own IR.
    void appendDefaults(const std::vector<Param>& params, std::size_t given, std::vector<ir::ExprPtr>& out) {
        for (std::size_t i = given; i < params.size(); ++i)
            if (params[i].hasDefault && params[i].defaultValue) out.push_back(expr(*params[i].defaultValue));
    }

    // Build an ir::Bound from a receiver, args and a "Type.member" binding — the ACTIVE target's arm
    // (lowering is per-target since P19 slice 9; a used member with no arm was refused before lowering).
    ir::ExprPtr makeBound(const TypeRef& type, SourcePos pos, const Expr* recv,
                          const BindingEntry& entry, const std::vector<ExprPtr>* args) {
        const std::vector<TargetBinding>& arms = *entry.arms;
        auto b = std::make_unique<ir::Bound>(pos, type);
        if (recv) b->receiver = expr(*recv); // null for a static member binding (template uses only $0,$1,…)
        if (args) {
            for (const auto& a : *args) b->args.push_back(expr(*a));
            // P40 slice 7: a template has no native default to fall back on, so an omitted trailing
            // parameter's (sema-checked, literal) default is filled in here — `$1` of `indexOf(n, from = 0)`.
            if (entry.params) appendDefaults(*entry.params, args->size(), b->args);
        }
        std::vector<const Expr*> ast{recv};
        if (args) for (const auto& a : *args) ast.push_back(a.get());
        pickArm(*b, arms, ast);
        if (b->receiver) markStoredThrough(*b->receiver);
        return b;
    }
    // P45 D15 (#113): the element reads a store goes through (Index::storedThrough), from the store's receiver inwards.
    static void markStoredThrough(ir::Expr& receiver) {
        for (ir::Expr* e = &receiver; e;) {
            if (e->kind == ir::ExprKind::Index) {
                auto& ix = static_cast<ir::Index&>(*e);
                ix.storedThrough = true;
                e = ix.receiver.get();
            } else if (e->kind == ir::ExprKind::Member) {
                e = static_cast<ir::Member&>(*e).object.get();
            } else {
                return;
            }
        }
    }
    static std::unique_ptr<ir::Assign> makeAssign(SourcePos pos, ir::ExprPtr target, std::string op, ir::ExprPtr value) {
        markStoredThrough(*target);
        return std::make_unique<ir::Assign>(pos, std::move(target), std::move(op), std::move(value));
    }

    // P42: may this LOWERED operand be spelled twice in a template? A local or temp, `this`, a literal, or a
    // plain field chain over those reads the same value twice and costs nothing to re-read. A call, a getter,
    // a `?.` read, a bound member or anything computed is not.
    static bool irRereadable(const ir::Expr& e) {
        switch (e.kind) {
            case ir::ExprKind::Var: case ir::ExprKind::This: case ir::ExprKind::Int: case ir::ExprKind::Float:
            case ir::ExprKind::Bool: case ir::ExprKind::Char: case ir::ExprKind::Str: case ir::ExprKind::Null:
                return true;
            case ir::ExprKind::Member: {
                const auto& m = static_cast<const ir::Member&>(e);
                if (m.isProperty || m.nullSafe) return false;
                return m.object ? irRereadable(*m.object) : m.staticField;
            }
            default:
                return false;
        }
    }

    // The ACTIVE target's arm onto a bound node: its `simple` template when it has one and every placeholder
    // that template names more than once may be read twice, else its template. Read twice means rereadable (so
    // no operand is evaluated twice) and, by `repeatOk(slot)` (slot 0 = `$this`, slot 1 + i = `$i`), unchanged by
    // any other operand: the template runs its operands between the two reads (`($this[$0] = $1, ($0 >>> 0) <
    // $this.length || …)` reads `$0` again after `$1`).
    static void pickArm(ir::Bound& b, const std::vector<TargetBinding>& arms, const std::string& target,
                        const std::function<bool(std::size_t)>& repeatOk) {
        for (const auto& arm : arms) {
            if (arm.target != target) continue;
            b.tmpl = arm.code;
            b.preludeKeys = arm.preludeKeys;
            if (arm.simpleCode.empty()) continue;
            const std::string& s = arm.simpleCode;
            bool ok = true;
            auto count = [&](const std::string& ph) {
                std::size_t n = 0;
                for (std::size_t at = s.find(ph); at != std::string::npos; at = s.find(ph, at + ph.size())) ++n;
                return n;
            };
            if (count("$this") > 1 && (!b.receiver || !irRereadable(*b.receiver) || !repeatOk(0))) ok = false;
            for (std::size_t i = 0; ok && i < 10; ++i)
                if (count("$" + std::to_string(i)) > 1 &&
                    (i >= b.args.size() || !irRereadable(*b.args[i]) || !repeatOk(i + 1)))
                    ok = false;
            if (ok) b.tmpl = s;
        }
    }
    // P42 slice 2 review: `ast` holds the operands' source expressions in slot order (the receiver first, null
    // when there is none; a default lowering filled in has no slot and is a literal). When any operand may run
    // code, the operands a `simple` template reads twice must be ones no code can change (`repeatSafe`);
    // otherwise the second read could see a different receiver or index from the first, and the template's
    // check would test a slot other than the one it used. The helper form evaluates each operand once.
    void pickArm(ir::Bound& b, const std::vector<TargetBinding>& arms, const std::vector<const Expr*>& ast) const {
        bool anyImpure = false;
        for (const Expr* p : ast)
            if (p && !evalOnce_.count(p) && !rereadable(*p)) anyImpure = true;
        pickArm(b, arms, target_, [&](std::size_t slot) {
            return !anyImpure || slot >= ast.size() || !ast[slot] || repeatSafe(*ast[slot]);
        });
    }
    // Can no operand's code change this one between two reads? A literal, `this`, a type or enum name, a name
    // no call can rebind (sema's `callStable`: a `let`, a parameter, a `var` no lambda assigns), or a part
    // already evaluated once into a temp (evalOnce_).
    bool repeatSafe(const Expr& p) const {
        if (evalOnce_.count(&p)) return true;
        switch (p.kind) {
            case ExprKind::IntLit: case ExprKind::FloatLit: case ExprKind::CharLit: case ExprKind::StringLit:
            case ExprKind::BoolLit: case ExprKind::NullLit: case ExprKind::This: case ExprKind::Super:
                return true;
            case ExprKind::Name:
                return p.callStable || typeNames_.count(p.text) > 0 || enumCases_.count(p.text) > 0;
            default:
                return false;
        }
    }

    ir::Module run(const CompilationUnit& unit) {
        ir::Module m;
        // Top-level global names — the set a function or member body may reference from an outer scope
        // (PHP `global $x;`). A member, because the record/class loops below lower methods before the
        // globals themselves are lowered.
        // (P43 D18: on a module-layout target, stampModuleClasses drops the values whose module has a class.)
        for (const auto& v : unit.values) moduleGlobals_.insert(v.name);
        for (const auto& e : unit.enums) {
            ir::Enum ie;
            ie.name = e.name;
            ie.pos = e.pos;
            long long next = 0;
            for (const auto& c : e.cases) { long long v = c.hasValue ? c.value : next; ie.cases.push_back({c.name, v}); next = v + 1; }
            ie.originModule = e.originModule;
            m.enums.push_back(std::move(ie));
        }
        for (const auto& u : unit.unions) {
            ir::Union iu;
            iu.name = u.name;
            iu.pos = u.pos;
            iu.generics = generics(u.generics);
            iu.originModule = u.originModule;
            for (const auto& c : u.cases) {
                ir::UnionCase ic;
                ic.name = c.name;
                for (const auto& f : c.params) ic.fields.push_back({f.name, f.type});
                iu.cases.push_back(std::move(ic));
            }
            m.unions.push_back(std::move(iu));
        }
        for (const auto& r : unit.records) {
            // P37 D Tier 2: an `attribute` record is emitted ONLY when some Meta query materialized it —
            // attached-but-unqueried metadata produces zero runtime output.
            if (r.isAttribute && !materialized_.count(r.name)) continue;
            ir::Record rec;
            rec.name = r.name;
            rec.pos = r.pos;
            rec.attrLines = renderAttrLines(r.attributes, &rec.attrImports);
            rec.generics = generics(r.generics);
            for (const auto& b : r.bases) rec.bases.push_back(b);
            for (const auto& f : r.fields) {
                const std::string t = f.type.kind == TypeRef::Kind::Named ? f.type.name : std::string();
                rec.fields.push_back({f.name, f.type, userEqTypes_.count(t)   ? "userEq"
                                                      : recordNames_.count(t) ? "record"
                                                      : unionCases_.count(t)  ? "union" : ""});
            }
            for (const auto& mem : r.members)
                if (mem.kind == MemberKind::Method || mem.kind == MemberKind::Operator || mem.kind == MemberKind::Property) {
                    rec.methods.push_back(method(mem));
                    rec.methods.back().ownerIsRecord = true;
                }
            rec.originModule = r.originModule;
            m.records.push_back(std::move(rec));
        }
        for (const auto& c : unit.classes) if (!c.isExtern) { ir::Class ic = lowerClass(c); ic.originModule = c.originModule; m.classes.push_back(std::move(ic)); } // extern = native-backed, not emitted
        for (const auto& d : unit.interfaces) { // contracts: signatures only, emitted as `interface`
            ir::Interface ii;
            ii.name = d.name;
            ii.pos = d.pos;
            ii.generics = generics(d.generics);
            for (const auto& b : d.bases) ii.bases.push_back(b);
            for (const auto& mem : d.members)
                if (mem.kind == MemberKind::Method || mem.kind == MemberKind::Operator) ii.methods.push_back(method(mem));
            ii.originModule = d.originModule;
            m.interfaces.push_back(std::move(ii));
        }
        // `extern class` type/ctor spellings -> the IR registry the emitters consult (replaces the hardcoded
        // List/Iterable/Error mappings). Type arms come from the `type { … }` block, ctor arms from `init`.
        for (const auto& c : unit.classes) {
            if (!c.isExtern) continue;
            ir::ExternType et; et.name = c.name;
            for (const auto& b : c.typeBindings)
                if (b.target == target_) et.typeTmpl = b.code;
            m.externTypes.push_back(std::move(et));
        }
        for (const auto& v : unit.values) { // top-level const/let
            ir::Global g;
            g.name = v.name;
            g.pos = v.pos;
            g.needsClasses = v.needsClasses; // review r5 #4
            g.isConst = v.isConst;
            g.type = v.hasType ? v.type : (v.init ? v.init->type : TypeRef{});
            beginBody(); // P41 D1: a global's initializer is a body of its own
            if (v.init) g.init = expr(*v.init);
            g.tempsUsed = endBody();
            g.originModule = v.originModule;
            m.globals.push_back(std::move(g));
        }
        for (const auto& ext : unit.extensions) {
            if (!ext.bindings.empty()) continue; // a bound extension isn't emitted — it's a call-site template
            ir::Function f;
            f.pos = ext.pos; // P38: ExtensionDecl has no namePos (ast.hpp) — the decl start is the anchor
            f.name = ext.name;
            const std::string extKey = extensionId(ext); // P43 D15 (a std guard's identity is its key)
            const auto en = extEmitName_.find(extKey);
            const bool stdGuard = en != extEmitName_.end(); // P40 review B10: a plain free function, not an extension
            if (stdGuard) { f.name = en->second; f.mangledName = en->second; }
            // r6: a shared name — the free-function targets declare it under its own name (`decl.emitName`);
            // `decl.name` stays the extension method's name
            if (auto fr = extFreeName_.find(extKey); fr != extFreeName_.end())
                f.mangledName = fr->second;
            // P43 D18: the name as a member of the module class (`decl.memberName`), for a target whose extensions are
            // methods that overload by receiver (C#): renamed only where a value, type or function shares the name
            if (auto mn = extMemberName_.find(extKey); mn != extMemberName_.end()) f.memberName = mn->second;
            f.isExtension = !stdGuard;
            f.generics = generics(ext.generics);
            f.returnType = ext.returnType;
            beginBody(); // P41 D1: params' defaults + body share one allocator, restarted per function
            f.params.push_back({"self", ext.receiver}); // the receiver becomes the leading `self` parameter
            for (const auto& p : ext.params) f.params.push_back(irParam(p));
            inExtension_ = true; // inside the body, `this` denotes the receiver -> lower to `self`
            // P42 slice 6: a std guard is a free function, and a free function emits a block (the parser gives a
            // user `fn f() => e` a `return e` body), so an expression-bodied guard gets that body too: C# printed
            // `sortWith`'s guard as an empty block (CS0161).
            if (ext.exprBody && stdGuard) f.body.push_back(std::make_unique<ir::Return>(ext.exprBody->pos, expr(*ext.exprBody)));
            else if (ext.exprBody) { f.exprBodied = true; f.exprBody = expr(*ext.exprBody); }
            else f.body = block(ext.body);
            inExtension_ = false;
            f.tempsUsed = endBody();
            f.originModule = ext.originModule;
            f.globalRefs = scanGlobalRefs(moduleGlobals_, ext.params, ext.body, ext.exprBody.get());
            if (stdGuard) m.functions.push_back(std::move(f));
            else m.extensions.push_back(std::move(f));
        }
        for (const auto& c : unit.classes) { // P40 B3: .pg-bodied extern statics -> prelude free functions
            if (!c.isExtern) continue;
            for (const auto& mem : c.members) {
                const std::string key = c.name + "." + mem.name;
                auto rd = staticRedirect_.find(key);
                auto ird = instanceRedirect_.find(key); // P42 slice 2: .pg-bodied extern instance methods
                if (rd == staticRedirect_.end() && ird == instanceRedirect_.end()) continue;
                const bool instance = rd == staticRedirect_.end();
                const std::string& fnName = instance ? ird->second.fn : rd->second;
                ir::Function f;
                f.pos = mem.namePos.fileId != 0 ? mem.namePos : mem.pos;
                f.name = fnName;
                f.mangledName = fnName;
                f.generics = generics(mem.generics);
                f.returnType = mem.returnType;
                beginBody(); // P41 D1
                if (instance) { // the receiver leads, as in an extension; a generic class's parameters join the fn's
                    std::vector<ir::GenericParam> own = generics(c.generics);
                    f.generics.insert(f.generics.begin(), own.begin(), own.end());
                    TypeRef self;
                    self.kind = TypeRef::Kind::Named;
                    self.name = c.name;
                    for (const auto& g : own) {
                        TypeRef a;
                        a.kind = TypeRef::Kind::Named;
                        a.name = g.name;
                        self.args.push_back(std::move(a));
                    }
                    f.params.push_back({"self", std::move(self)});
                }
                for (const auto& p : mem.params) f.params.push_back(irParam(p));
                inExtension_ = instance; // `this` denotes the receiver -> `self`
                // P45: a free function emits a block, so an expression body (`Math.bigMul`) becomes `return e`, as for a guard above
                if (mem.exprBody) f.body.push_back(std::make_unique<ir::Return>(mem.exprBody->pos, expr(*mem.exprBody)));
                else f.body = block(mem.body);
                inExtension_ = false;
                f.tempsUsed = endBody();
                f.originModule = c.originModule;
                f.globalRefs = scanGlobalRefs(moduleGlobals_, mem.params, mem.body, mem.exprBody.get());
                m.functions.push_back(std::move(f));
            }
        }
        for (const auto& fn : unit.functions) {
            if (fn.isExpect) continue; // capability signature only — the `actual`s carry the implementation
            ir::Function f;
            f.pos = fn.namePos.fileId != 0 ? fn.namePos : fn.pos; // P38: the function-entry anchor
            f.name = fn.name;
            f.mangledName = fn.mangledName.empty() ? fn.name : fn.mangledName;
            f.linkName = fn.linkName.empty() ? fn.name : fn.linkName;
            f.actualTarget = fn.actualTarget;
            f.generics = generics(fn.generics);
            f.returnType = fn.returnType;
            f.isEntry = (fn.name == "main" && fn.params.empty());
            f.isAsync = fn.isAsync;
            f.attrLines = renderAttrLines(fn.attributes, &f.attrImports);
            beginBody(); // P41 D1: params' defaults + body share one allocator, restarted per function
            for (const auto& p : fn.params) f.params.push_back(irParam(p));
            sawYield_ = false;
            f.body = block(fn.body);
            f.isIterator = sawYield_;
            f.tempsUsed = endBody();
            f.originModule = fn.originModule;
            f.modulePrivate = fn.modulePrivate; // P44 D14 (#103)
            f.globalRefs = scanGlobalRefs(moduleGlobals_, fn.params, fn.body, nullptr);
            m.functions.push_back(std::move(f));
        }

        // Stamp ir::Class.baseHasInit transitively now that every class/interface is lowered (issue #48).
        // A base contributes a chainable ctor when it is a user class with an `init` or an instance field
        // initializer (or one whose own ancestors do), OR a base that is neither a user class nor a user
        // interface — i.e. an extern/native type like Error/Exception, which always has a constructor.
        // Interface bases contribute nothing. Every target must run that constructor: an emitted
        // constructor chains to it even without a written `super()` (review r4 #3).
        {
            std::unordered_map<std::string, const ir::Class*> byName;
            for (const auto& c : m.classes) byName[c.name] = &c;
            std::unordered_set<std::string> ifaceNames;
            for (const auto& it : m.interfaces) ifaceNames.insert(it.name);
            std::unordered_map<std::string, int> memo; // per-class: -1 computing, 0 no, 1 yes
            std::function<bool(const ir::Class&)> classChains = [&](const ir::Class& c) -> bool {
                auto mit = memo.find(c.name);
                if (mit != memo.end() && mit->second >= 0) return mit->second == 1;
                memo[c.name] = -1; // guard against inheritance cycles
                bool chains = false;
                for (const auto& b : c.bases) {
                    auto cit = byName.find(b.name);
                    if (cit != byName.end()) {                 // a user class base
                        // P40 review r4 #3: a base whose only constructor work is an instance field
                        // initializer still gets a runtime constructor (needsCtor) that must run.
                        bool baseInits = cit->second->hasInit;
                        for (const auto& f : cit->second->fields) if (!f.isStatic && f.init) baseInits = true;
                        if (baseInits || classChains(*cit->second)) { chains = true; break; }
                    } else if (ifaceNames.count(b.name) == 0) { // not a class, not an interface → native base
                        chains = true; break;
                    }
                }
                memo[c.name] = chains ? 1 : 0;
                return chains;
            };
            for (auto& c : m.classes) {
                c.baseHasInit = classChains(c);
                // Review r4 #3: a constructor with no written `super()` in a class with a base class still
                // calls the base constructor (C# does so implicitly; TS requires the call — it threw "Must
                // call super constructor" — and PHP/Python only run it when called). The argument-less
                // implicit call is well-typed: sema refuses an omitted `super(…)` when the base needs args.
                if (c.hasInit && !c.hasSuper)
                    for (const auto& b : c.bases)
                        if (ifaceNames.count(b.name) == 0) { c.hasSuper = true; break; }
            }
            // P40 B2: the native root of each base chain (same walk, same cycle guard).
            std::unordered_set<std::string> visiting;
            std::function<std::string(const ir::Class&)> rootOf = [&](const ir::Class& c) -> std::string {
                if (!visiting.insert(c.name).second) return "";
                std::string root;
                for (const auto& b : c.bases) {
                    auto cit = byName.find(b.name);
                    if (cit != byName.end()) { root = rootOf(*cit->second); break; }
                    if (ifaceNames.count(b.name) == 0) { root = b.name; break; }
                }
                visiting.erase(c.name);
                return root;
            };
            for (auto& c : m.classes) c.baseRoot = rootOf(c);
        }
        m.loweringFailures = std::move(failures_); // P40 A2 backstop: compile() turns these into an ICE
        return m;
    }

private:
    std::string target_;        // the active target name — binding/extern arms are picked for it
    const CompilationUnit* unit_ = nullptr; // P37 D: Meta resolution re-reads decl attributes
    std::unordered_map<std::string, const ExternAttrDecl*> externAttrMap_; // Tier 1 bindings by name
    std::unordered_set<std::string> materialized_;  // Tier 2 attribute records some Meta query constructs
    Backend::ConstSpelling spell_;                  // the active plugin's constant spellings (data, not names)
    // P41 D1/D2 (issue #76): the fresh-name counter for desugared bindings (`__c`, `__opt`, `__end`, …) is ONE
    // ALLOCATOR PER BODY — see the BODY NODES comment in ir.hpp. `beginBody()` at a body node's entry restarts
    // it; `endBody()` at its exit yields the node's `tempsUsed`, which the emitter seeds its `fresh` counter
    // from. Lambdas and local functions never call these: they share the enclosing body's allocator.
    int tmpCounter_ = 0;
    void beginBody() { tmpCounter_ = 0; }
    int endBody() const { return tmpCounter_; }
    // P40: the target's native `a op= b` is faithful to its Binary rule (plugin trait); else compounds expand.
    bool nativeCompound_ = false;
    bool checksElements_ = false;                     // P45 D15: the plugin's rules check a list/array index
    std::unordered_set<std::string> neverNullNames_;  // declared types; any other bare name may be a type parameter
    bool lateOperands_ = false; // review r4 #9: the target reads a variable operand when its operator runs
    bool nativeCoalesceAssign_ = false;
    bool assignValueFirst_ = false; // review r5 #23: a plain `t = v` runs v before t's receiver/indices
    // P40: surface sub-expressions of a compound target that were hoisted into a temp — `expr()` lowers each
    // to that temp's Var, so the write side and the re-read side both see the single evaluation.
    std::unordered_map<const Expr*, std::string> evalOnce_;
    std::vector<ir::LoweringFailure> failures_; // P40 A2: expressions with no lowering (a Polyglot bug)
    bool sawYield_ = false;     // set while lowering a function body that contains `yield`
    bool inExtension_ = false;  // set while lowering an extension body, so `this` lowers to `self`
    bool inOperator_ = false;   // set while lowering a (non-indexer) operator body; stamps This.insideOperator
    bool inEqOperator_ = false; // set while lowering a user `eq` body; stamps This.insideEqOperator (P37 C5)
    std::string curClass_;      // the class being lowered; stamps a `super` receiver's enclosingClass (P42 D11)
    std::unordered_set<std::string> moduleGlobals_; // top-level let/const names (PHP `global` fact)
    std::unordered_map<std::string, BindingEntry> bindings_; // "Type.member" -> FFI arms
    std::unordered_map<std::string, BindingEntry> indexerBindings_; // "Type.get"/"Type.set" -> a bound `operator fn`'s arms
    std::unordered_map<std::string, BindingEntry> ctorBindings_; // "Type" -> ctor FFI arms
    std::unordered_map<std::string, const std::vector<Param>*> recordParams_; // record -> positional fields (defaults, r5 #11)
    std::unordered_map<std::string, const std::vector<Param>*> extParams_; // extensionId -> extension params (defaults)
    std::unordered_map<std::string, std::vector<std::string>> extIdsByKey_; // extensionKey -> its declarations' identities
    std::unordered_map<std::string, std::string> extEmitName_;    // "Recv.method" -> emitted name (std .pg guards)
    std::unordered_map<std::string, std::string> extFreeName_;    // "Recv.method" -> free-function name (r6: a shared name)
    std::unordered_map<std::string, std::string> extMemberName_;  // P43 D18: the same, only where a value/type/fn clashes
    std::unordered_map<std::string, std::string> staticRedirect_; // "Type.member" -> prelude free fn (extern static with a body)
    struct InstanceRedirect { std::string fn; const std::vector<Param>* params = nullptr; };
    std::unordered_map<std::string, InstanceRedirect> instanceRedirect_; // "Type.member" -> free fn (extern instance method with a body)
    std::unordered_set<std::string> freeFns_;                                     // top-level function names
    // P43 D18: the declaring file of each extension ("Recv.method") and of each synthesized free function (a std
    // guard, an extern member with a .pg body) — what a call through the module's class names.
    std::unordered_map<std::string, int> extFile_;
    std::unordered_map<std::string, int> freeFnFile_;    int freeFnFile(const std::string& fn) const {
        auto it = freeFnFile_.find(fn);
        return it == freeFnFile_.end() ? 0 : it->second;
    }
    std::unordered_set<std::string> typeNames_;
    std::unordered_set<std::string> recordNames_;                    // user records (structural `==`)
    std::unordered_map<std::string, const RecordDecl*> records_;     // record name -> decl (field order for `with`)
    std::unordered_set<std::string> indexerTypes_;                   // types declaring `operator fn get`
    std::unordered_set<std::string> userEqTypes_;                    // types declaring `operator fn eq` (#49)
    std::unordered_map<std::string, std::unordered_set<std::string>> propertyMembers_; // type -> computed-property names
    std::unordered_map<std::string, std::unordered_set<std::string>> immutableFields_; // P44 D8: type -> `let`/record fields
    struct StaticFieldFacts { bool isMutable; bool initIsLiteral; };
    std::unordered_map<std::string, StaticFieldFacts> staticFields_; // "Class.field" -> its facts (class statics)
    // A single literal — optionally a negated numeric one — is what every target accepts as a compile-time
    // constant (ir::ClassField::initIsLiteral).
    static bool isLiteralInit(const Expr& e) {
        switch (e.kind) {
            case ExprKind::IntLit: case ExprKind::FloatLit: case ExprKind::CharLit:
            case ExprKind::StringLit: case ExprKind::BoolLit: case ExprKind::NullLit:
                return true;
            case ExprKind::Unary:
                return e.text == "-" && e.lhs && (e.lhs->kind == ExprKind::IntLit || e.lhs->kind == ExprKind::FloatLit);
            default:
                return false;
        }
    }
    // Stamps a static Member with the facts of the class static field it names (no-op for anything else).
    void stampStaticField(ir::Member& m) const {
        // Review r6 (part 2): a static computed property is a property access too — a target that emulates
        // properties as methods (PHP; Python for a static one) calls it.
        if (auto pit = propertyMembers_.find(m.staticType); pit != propertyMembers_.end() && pit->second.count(m.field))
            m.isProperty = true;
        auto it = staticFields_.find(m.staticType + "." + m.field);
        if (it == staticFields_.end()) return;
        m.staticField = true;
        m.staticFieldMutable = it->second.isMutable;
        m.staticFieldInitIsLiteral = it->second.initIsLiteral;
    }
    std::unordered_map<std::string, std::unordered_set<std::string>> enumCases_;
    // Does an operator on a value of this type route to a user operator member (P37 C)? Not for a scalar, and
    // not for an enum (P42 D22): its `| & ^ ~`, comparisons and `|=` are the integer operators on every target —
    // TS used to look `|` up in its opMethod table and emit `Color.bor(…)`.
    // P43 D10 (#94): the type a member, operator or indexer on `x` resolved against — its bound when `x` is a
    // bounded type parameter (sema's Expr::viaBound), else its own type.
    static const TypeRef& eff(const Expr& x) { return x.viaBound.name.empty() ? x.type : x.viaBound; }
    bool routesUserOperators(const std::string& n) const {
        return !isPrimitiveTypeName(n) && n != "unit" && !enumCases_.count(n);
    }
    std::unordered_map<std::string, std::string> caseUnion_;                       // case -> union
    std::unordered_map<std::string, std::vector<std::string>> caseFields_;         // case -> field names
    std::unordered_map<std::string, std::unordered_set<std::string>> unionCases_;  // union -> case names
    std::unordered_map<std::string, std::vector<std::string>> bases_;              // type -> named base(s)

    // Resolve a "Type.member" FFI binding, walking base types so an inherited binding (e.g. `message`
    // declared on the `Error` base) fires on a subclass receiver too.
    const BindingEntry* findBinding(const std::string& typeName, const std::string& member) const {
        if (auto it = bindings_.find(typeName + "." + member); it != bindings_.end()) return &it->second;
        if (auto b = bases_.find(typeName); b != bases_.end())
            for (const auto& base : b->second)
                if (auto r = findBinding(base, member)) return r;
        return nullptr;
    }
    // Is `member` a computed property of `typeName` or of one of its bases? P42 slice 5: an inherited getter read
    // through a subclass receiver (or through `super`, whose type is the base) is a property access too — PHP
    // calls it `recv->p()`; keyed by the declaring type alone, `sub.p` read as a missing field there.
    // P44 D8 (issue #104): is `member` a field of `typeName` (own or inherited) that nothing can reassign?
    bool isImmutableFieldOf(const std::string& typeName, const std::string& member) const {
        if (auto it = immutableFields_.find(typeName); it != immutableFields_.end() && it->second.count(member))
            return true;
        if (auto b = bases_.find(typeName); b != bases_.end())
            for (const auto& base : b->second)
                if (isImmutableFieldOf(base, member)) return true;
        return false;
    }
    bool isPropertyOf(const std::string& typeName, const std::string& member) const {
        if (auto pit = propertyMembers_.find(typeName); pit != propertyMembers_.end() && pit->second.count(member))
            return true;
        if (auto b = bases_.find(typeName); b != bases_.end())
            for (const auto& base : b->second)
                if (isPropertyOf(base, member)) return true;
        return false;
    }
    // The bound indexer half (`op` = "get" or "set") of `recv[i]` / `recv[i] = v`: an `operator fn`, never a
    // method of that name (PR #84 review: `Map.get`/`Map.set` are methods, and `m[k]` must not become them).
    const BindingEntry* findIndexerBinding(const std::string& typeName, const std::string& op) const {
        if (auto it = indexerBindings_.find(typeName + "." + op); it != indexerBindings_.end()) return &it->second;
        if (auto b = bases_.find(typeName); b != bases_.end())
            for (const auto& base : b->second)
                if (auto r = findIndexerBinding(base, op)) return r;
        return nullptr;
    }
    // P42 slice 2: a .pg-bodied instance method of an extern class (or of one of its bases).
    const InstanceRedirect* findInstanceRedirect(const std::string& typeName, const std::string& member) const {
        if (auto it = instanceRedirect_.find(typeName + "." + member); it != instanceRedirect_.end()) return &it->second;
        if (auto b = bases_.find(typeName); b != bases_.end())
            for (const auto& base : b->second)
                if (auto r = findInstanceRedirect(base, member)) return r;
        return nullptr;
    }

    ir::Pattern pattern(const Pattern& p, const std::string& scrutEnum, const std::string& scrutUnion) {
        ir::Pattern ip;
        switch (p.kind) {
            case PatKind::Wildcard: ip.kind = ir::PatternKind::Wildcard; break;
            case PatKind::Literal:  ip.kind = ir::PatternKind::Literal; if (p.literal) ip.literal = expr(*p.literal); break;
            case PatKind::Ctor: {
                ip.kind = ir::PatternKind::Ctor;
                ip.ctorCase = p.name;
                const auto fit = caseFields_.find(p.name);
                // Every sub-slot in declaration order (issue #43): a binder binds a field, a LITERAL slot
                // carries its constant (its equality test must not be dropped), a wildcard binds nothing.
                for (std::size_t i = 0; i < p.sub.size(); ++i) {
                    ir::Binder b;
                    b.field = (fit != caseFields_.end() && i < fit->second.size())
                                  ? fit->second[i]
                                  : (p.sub[i].kind == PatKind::Binding ? p.sub[i].name : std::string());
                    if (p.sub[i].kind == PatKind::Literal && p.sub[i].literal) b.literal = expr(*p.sub[i].literal);
                    else if (p.sub[i].kind == PatKind::Binding) b.binding = p.sub[i].name;
                    // else: wildcard slot (no binding, no literal)
                    ip.binders.push_back(std::move(b));
                }
                break;
            }
            case PatKind::Binding:
                if (p.hasType && p.type.kind == TypeRef::Kind::Named && !p.type.name.empty()) {
                    // `d: Disk` — a runtime type test (#38): C# declaration pattern / instanceof / isinstance.
                    ip.kind = ir::PatternKind::TypeTest; ip.binding = p.name; ip.testType = p.type;
                } else if (!scrutEnum.empty() && enumCases_.at(scrutEnum).count(p.name)) {
                    ip.kind = ir::PatternKind::EnumCase; ip.enumType = scrutEnum; ip.enumCase = p.name;
                } else if (!scrutUnion.empty() && unionCases_.at(scrutUnion).count(p.name)) {
                    ip.kind = ir::PatternKind::Ctor; ip.ctorCase = p.name; // payload-free case
                } else {
                    ip.kind = ir::PatternKind::Binding; ip.binding = p.name;
                }
                break;
            default: ip.kind = ir::PatternKind::Wildcard; break;
        }
        return ip;
    }

    // An unguarded wildcard/binding arm catches everything — precomputed so the C# rule knows whether to
    // append its unreachable `_ => throw` default (P19). P43: so do unguarded `true` and `false` arms over a bool;
    // C# sees that coverage too, so the appended `_ => throw` was unreachable and refused (CS8510), and the other
    // targets' fallbacks were dead code.
    static void setHasCatchAll(ir::Match& m) {
        bool sawTrue = false, sawFalse = false;
        for (const auto& a : m.arms) {
            if (a.guard) continue;
            if (a.pattern.kind == ir::PatternKind::Wildcard || a.pattern.kind == ir::PatternKind::Binding)
                m.hasCatchAll = true;
            else if (a.pattern.kind == ir::PatternKind::Literal && a.pattern.literal &&
                     a.pattern.literal->kind == ir::ExprKind::Bool)
                (static_cast<const ir::BoolLit&>(*a.pattern.literal).value ? sawTrue : sawFalse) = true;
        }
        if (sawTrue && sawFalse) m.hasCatchAll = true;
    }

    // P46 D5 (#126): marks a union case that is the value of a `match` or `if` arm (ir::MakeCase::isArm).
    static void markArm(ir::ExprPtr& body) {
        ir::Expr* x = body.get();
        while (x && x->kind == ir::ExprKind::Cast) x = static_cast<ir::Cast*>(x)->operand.get();
        if (x && x->kind == ir::ExprKind::MakeCase) static_cast<ir::MakeCase*>(x)->isArm = true;
    }

    ir::ExprPtr matchExpr(const Expr& e) {
        auto m = std::make_unique<ir::Match>(e.pos, e.type, expr(*e.lhs));
        std::string scrutEnum, scrutUnion;
        if (e.lhs->type.kind == TypeRef::Kind::Named) {
            if (enumCases_.count(e.lhs->type.name)) scrutEnum = e.lhs->type.name;
            else if (unionCases_.count(e.lhs->type.name)) scrutUnion = e.lhs->type.name;
        }
        for (const auto& arm : e.arms) {
            ir::MatchArm ia;
            ia.pattern = pattern(arm.pattern, scrutEnum, scrutUnion);
            if (arm.guard) ia.guard = expr(*arm.guard);
            ia.body = (!arm.bodyIsBlock && arm.body) ? expr(*arm.body)
                                                     : std::make_unique<ir::IntLit>(e.pos, e.type, "0"); // block arms: P5-4b
            markArm(ia.body);
            m->arms.push_back(std::move(ia));
        }
        setHasCatchAll(*m);
        return m;
    }

    // `opt ?? rhs` (opt: Option<X>) -> `match opt { Some(v) => v, None => rhs }`. The element type is e.type
    // (sema gave the `??` node the element type X), so the bound `v` and the match are typed X.
    ir::ExprPtr coalesceOption(const Expr& e) {
        return optionMatch(e, [&] { return expr(*e.rhs); });
    }
    // `match <e.lhs> { Some(v) => v, None => noneBody() }` typed e.type — shared by `opt ?? d` and `opt!`
    // (whose None arm is the NullAssert fail form, P40 D12). The None body is lowered after the scrutinee.
    template <class NoneFn>
    ir::ExprPtr optionMatch(const Expr& e, NoneFn noneBody) {
        ir::ExprPtr scrut = expr(*e.lhs); // scrutinee keeps its Option<X> type
        return optionMatchOn(std::move(scrut), e.pos, e.type,
                             [&](const std::string& v) { return std::make_unique<ir::Var>(e.pos, e.type, v); },
                             noneBody);
    }
    // `match <scrut> { Some(v) => someBody(v), None => noneBody() }` typed `result`.
    template <class SomeFn, class NoneFn>
    ir::ExprPtr optionMatchOn(ir::ExprPtr scrut, SourcePos pos, const TypeRef& result, SomeFn someBody, NoneFn noneBody) {
        std::string v = "__opt" + std::to_string(tmpCounter_++);
        auto m = std::make_unique<ir::Match>(pos, result, std::move(scrut));
        ir::MatchArm some;
        some.pattern.kind = ir::PatternKind::Ctor;
        some.pattern.ctorCase = "Some";
        some.pattern.binders.push_back({"value", v}); // bind the Some payload field
        some.body = someBody(v);
        m->arms.push_back(std::move(some));
        ir::MatchArm none;
        none.pattern.kind = ir::PatternKind::Ctor;
        none.pattern.ctorCase = "None";
        none.body = noneBody();
        m->arms.push_back(std::move(none));
        setHasCatchAll(*m);
        return m;
    }

    // ---- The T?-representation boundary (SPEC §4.4) ----
    // A user generic's `T?` is an `Option<X>` at a concrete use site; a concrete `X?` is a native nullable.
    // Sema marks each crossing with an implicit Cast; these expand it with the existing match machinery
    // (no new IR node, no plugin rule).
    //
    // Option -> native: `match o { Some(v) => (X?)v, None => null }`, typed `X?` (the Some arm widens to the
    // nullable so C#'s switch expression has a natural type for a value-type X).
    ir::ExprPtr optionToNative(const Expr& e) {
        const TypeRef nat = e.castType;
        TypeRef elem = nat;
        elem.nullable = false;
        return optionMatchOn(expr(*e.lhs), e.pos, nat,
                             [&](const std::string& v) {
                                 return std::make_unique<ir::Cast>(e.pos, nat, std::make_unique<ir::Var>(e.pos, elem, v));
                             },
                             [&] { return std::make_unique<ir::NullLit>(e.pos, nat); });
    }
    // native -> Option: `match n { null => None, v => Some((X)v) }`, typed `Option<X>`. The scrutinee is
    // evaluated once (every target's match binds it); the bound `v` is the non-null read (C# unwraps a
    // Nullable<T>, the other targets read it bare — the P40 D14 narrowed-read convention).
    ir::ExprPtr nativeToOption(const Expr& e) {
        const TypeRef& opt = e.castType;
        const TypeRef nat = e.lhs->type;
        std::string v = "__opt" + std::to_string(tmpCounter_++);
        auto m = std::make_unique<ir::Match>(e.pos, opt, expr(*e.lhs));
        ir::MatchArm none;
        none.pattern.kind = ir::PatternKind::Literal;
        none.pattern.literal = std::make_unique<ir::NullLit>(e.pos, nat);
        // The None arm is up-cast to the union so the match has a natural type (`Option<X>`) where a target
        // infers through it (a C# generic call `present(n switch {…})`); a same-type Cast is the bare value on
        // the other targets (node.castSame).
        none.body = std::make_unique<ir::Cast>(e.pos, opt, std::make_unique<ir::MakeCase>(e.pos, opt, "Option", "None"));
        markArm(none.body);
        m->arms.push_back(std::move(none));
        ir::MatchArm some;
        some.pattern.kind = ir::PatternKind::Binding;
        some.pattern.binding = v;
        auto mc = std::make_unique<ir::MakeCase>(e.pos, opt, "Option", "Some");
        mc->fields.push_back({"value", std::make_unique<ir::Cast>(e.pos, opt.args[0], std::make_unique<ir::Var>(e.pos, nat, v))});
        some.body = std::move(mc);
        m->arms.push_back(std::move(some));
        setHasCatchAll(*m);
        return m;
    }
    static bool isOptionType(const TypeRef& t) {
        return t.kind == TypeRef::Kind::Named && t.name == "Option" && t.args.size() == 1 && !t.nullable;
    }

    static std::vector<ir::GenericParam> generics(const std::vector<GenericParam>& gs) {
        std::vector<ir::GenericParam> out;
        for (const auto& g : gs) out.push_back({g.name, g.bounds, g.classMarker});
        return out;
    }

    static std::string operatorSymbol(const std::string& method) {
        if (method == "plus") return "+";
        if (method == "minus") return "-";
        if (method == "times") return "*";
        if (method == "div") return "/";
        if (method == "rem") return "%";
        if (method == "eq") return "==";
        if (method == "lt") return "<";
        if (method == "le") return "<=";
        if (method == "gt") return ">";
        if (method == "ge") return ">=";
        if (method == "band") return "&";  // P37 C (#63): bitwise/shift operator members
        if (method == "bor") return "|";
        if (method == "bxor") return "^";
        if (method == "shl") return "<<";
        if (method == "shr") return ">>";
        if (method == "neg") return "-";  // unary
        if (method == "bnot") return "~"; // unary
        return method;
    }

    ir::Class lowerClass(const ClassDecl& c) {
        struct ClassScope { // P42 D11: restored on every exit, a nested lowering never leaks the name
            std::string& slot; std::string saved;
            ClassScope(std::string& s, const std::string& name) : slot(s), saved(s) { slot = name; }
            ~ClassScope() { slot = saved; }
        } classScope(curClass_, c.name);
        ir::Class ic;
        ic.name = c.name;
        ic.pos = c.pos;
        ic.needsClasses = c.needsClasses; // review r5 #4
        for (const auto& mod : c.modifiers) if (mod == "abstract") ic.isAbstract = true; // review r5 #9
        ic.attrLines = renderAttrLines(c.attributes, &ic.attrImports);
        ic.generics = generics(c.generics);
        ic.bases = c.bases;
        for (const auto& mem : c.members) {
            switch (mem.kind) {
                case MemberKind::Field:
                case MemberKind::Const: {
                    ir::ClassField f;
                    f.attrLines = renderAttrLines(mem.attributes, &f.attrImports);
                    f.name = mem.name;
                    f.isMutable = mem.isMutable;
                    f.isStatic = mem.kind == MemberKind::Const;
                    for (const auto& mod : mem.modifiers) if (mod == "static") f.isStatic = true;
                    f.type = mem.type;
                    beginBody(); // P41 D1: a field initializer is a body of its own
                    if (mem.init) { f.init = expr(*mem.init); f.initIsLiteral = isLiteralInit(*mem.init); }
                    f.tempsUsed = endBody();
                    ic.fields.push_back(std::move(f));
                    break;
                }
                case MemberKind::Constructor:
                    assert(!ic.hasInit && "sema refuses a second constructor (P42 D12)");
                    ic.hasInit = true;
                    beginBody(); // P41 D1: the constructor (params' defaults + superArgs + initBody) is one body
                    for (const auto& p : mem.params) ic.initParams.push_back(irParam(p));
                    // A `super(...)` call carries the base-ctor args; hoist it out of the body so each
                    // backend can place it idiomatically (C# `: base(...)`, TS leading `super(...);`).
                    for (const auto& st : mem.body) {
                        if (st->kind == StmtKind::ExprStmt && st->value &&
                            st->value->kind == ExprKind::Call && st->value->lhs &&
                            st->value->lhs->kind == ExprKind::Super) {
                            ic.hasSuper = true;
                            for (const auto& a : st->value->args) ic.superArgs.push_back(expr(*a));
                            continue;
                        }
                        if (auto s = stmt(*st)) ic.initBody.push_back(std::move(s));
                    }
                    ic.tempsUsed = endBody();
                    break;
                case MemberKind::Method:
                case MemberKind::Operator:
                case MemberKind::Property:
                    ic.methods.push_back(method(mem));
                    break;
            }
        }
        // Pair a get/set indexer so C# can merge them into one `this[...] { get; set; }` (issue #40). Safe:
        // ic.methods is complete here and its buffer is never reallocated afterwards (the Class is only moved).
        ir::Method* getM = nullptr;
        ir::Method* setM = nullptr;
        for (auto& mm : ic.methods) {
            if (mm.kind == ir::MethodKind::Operator && mm.opSymbol == "get") getM = &mm;
            else if (mm.kind == ir::MethodKind::Operator && mm.opSymbol == "set") setM = &mm;
        }
        if (getM && setM) getM->pairedSetter = setM;
        return ic;
    }

    // Lower a parameter, carrying its optional `= default` (so emitters reproduce it in the signature
    // and callers may omit trailing defaulted arguments — both C# and TS support default parameters).
    // P41 D5: the import lines a parameter's attribute bindings need ride on the ir::Param (`attrImports`); the
    // slice pass reads them through the owning declaration.
    ir::Param irParam(const Param& p) {
        ir::Param ip{p.name, p.type, nullptr};
        for (const std::string& l : renderAttrLines(p.attributes, &ip.attrImports)) {
            if (!ip.attrInline.empty()) ip.attrInline += " ";
            ip.attrInline += l;
        }
        if (p.hasDefault && p.defaultValue) ip.defaultValue = expr(*p.defaultValue);
        return ip;
    }

    ir::Method method(const Member& m) {
        ir::Method im;
        // P38/issue #69: the declaration's own origin, for the method-entry sequence point. Prefer the name
        // token; fall back to the member's start. A synthesized member (std overlay/skeleton) is unstamped
        // (fileId 0), which the emitter reads as "no known origin" and renders as a hidden directive.
        im.pos = m.namePos.fileId != 0 ? m.namePos : m.pos;
        im.name = m.name;
        im.attrLines = renderAttrLines(m.attributes, &im.attrImports);
        im.isAsync = m.isAsync;
        beginBody(); // P41 D1: a member (params' defaults + getter/body + accessor setter) is one body
        for (const auto& mod : m.modifiers) {
            if (mod == "static") im.isStatic = true;
            else if (mod == "open") im.isVirtual = true;
            else if (mod == "override") im.isOverride = true;
            else if (mod == "abstract") im.isAbstract = true; // review r5 #9
        }
        im.generics = generics(m.generics);
        // Same module-global fact as on ir::Function — a property getter's expr counts as its body.
        im.globalRefs = scanGlobalRefs(moduleGlobals_, m.params, m.body,
                                       m.kind == MemberKind::Property ? m.init.get() : m.exprBody.get());
        if (m.kind == MemberKind::Property) {
            im.kind = ir::MethodKind::Property;
            im.returnType = m.type;
            if (m.init) { im.exprBodied = true; im.exprBody = expr(*m.init); }
            else if (!m.body.empty()) { im.exprBodied = false; im.body = block(m.body); } // block-bodied getter (#39c)
            else im.exprBodied = true; // bound/skeleton property (overlay-armed) — unchanged
            if (m.hasSetter) { // accessor-block setter (#39c)
                im.propHasSetter = true;
                im.setterParamName = m.setterParam;
                im.setterBody = block(m.setterBody);
            }
            im.tempsUsed = endBody();
            return im;
        }
        im.kind = (m.kind == MemberKind::Operator) ? ir::MethodKind::Operator : ir::MethodKind::Method;
        if (m.kind == MemberKind::Operator) {
            im.opSymbol = operatorSymbol(m.name);
            if (m.name == "explicit") { // P37 C: explicit conversion — method-form targets emit `to<T>()`
                im.opSymbol = "explicit";
                std::string tgt = m.returnType.name;
                if (!tgt.empty()) tgt[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(tgt[0])));
                im.name = "to" + tgt;
            }
        }
        im.returnType = m.returnType;
        for (const auto& p : m.params) im.params.push_back(irParam(p));
        // A real operator (not a `get`/`set` indexer) rebinds `this` on targets whose operator declaration
        // is static (C#): stamp the fact on every This lowered from its body (nested lambdas included). The
        // indexer accessors are INSTANCE members (C# `this[...]{get;set;}`), so `this` stays `this` (#40).
        // `get`/`set` indexers and `eq` (C# `override Equals`, #49) are INSTANCE members, so `this` stays
        // `this`; only a genuinely static operator (C# `operator +`, taking lhs/rhs) rebinds `this` -> lhs.
        // `hash` (P40 review A9) is an instance member everywhere (C# `override GetHashCode`, `__hash__`, `hash()`).
        const bool opBody = im.kind == ir::MethodKind::Operator && im.opSymbol != "get" &&
                            im.opSymbol != "set" && im.opSymbol != "==" && im.opSymbol != "hash";
        // P37 C5: an `eq` body is target-split — instance `override Equals` on C# (`this` stays) but the
        // static null-tolerant `T.eq(lhs, rhs)` on TS (`this` -> `lhs`). A second node-local fact carries
        // the distinction; each target's This rule picks its side.
        const bool eqBody = im.kind == ir::MethodKind::Operator && im.opSymbol == "==";
        if (opBody) inOperator_ = true;
        if (eqBody) inEqOperator_ = true;
        sawYield_ = false; // a `yield` anywhere in the body marks the method an iterator (mirrors ir::Function)
        if (m.exprBodied && m.exprBody) { im.exprBodied = true; im.exprBody = expr(*m.exprBody); }
        else { im.exprBodied = false; im.body = block(m.body); }
        im.isIterator = sawYield_;
        if (opBody) inOperator_ = false;
        if (eqBody) inEqOperator_ = false;
        im.tempsUsed = endBody();
        return im;
    }

    ir::ExprPtr expr(const Expr& e) {
        // P40: a compound target's impure receiver/index, already evaluated once into a temp.
        if (!evalOnce_.empty())
            if (auto it = evalOnce_.find(&e); it != evalOnce_.end())
                return std::make_unique<ir::Var>(e.pos, e.type, it->second);
        // P40 review r5 item 20: the receiver of a `?.` call, already evaluated once and proven present — the
        // narrowed read of its binding (C# unwraps a Nullable<T>; elsewhere the same-type conversion is bare).
        if (!nsRecv_.empty())
            if (auto it = nsRecv_.find(&e); it != nsRecv_.end()) {
                TypeRef nn = e.type;
                nn.nullable = false;
                return std::make_unique<ir::Cast>(e.pos, nn, std::make_unique<ir::Var>(e.pos, e.type, it->second));
            }
        if (e.kind == ExprKind::Call && e.nullSafeCall && nsActive_ != &e) return nullSafeCallExpr(e);
        switch (e.kind) {
            case ExprKind::IntLit:    return std::make_unique<ir::IntLit>(e.pos, e.type, stripNumericSuffix(e.text));
            case ExprKind::FloatLit:  return std::make_unique<ir::FloatLit>(e.pos, e.type, stripNumericSuffix(e.text));
            case ExprKind::BoolLit:   return std::make_unique<ir::BoolLit>(e.pos, e.type, e.boolVal);
            case ExprKind::NullLit:   return std::make_unique<ir::NullLit>(e.pos, e.type);
            case ExprKind::StringLit: return std::make_unique<ir::StrLit>(e.pos, e.type, e.text);
            case ExprKind::CharLit:   return std::make_unique<ir::CharLit>(e.pos, e.type, e.text);
            case ExprKind::InterpString: {
                auto in = std::make_unique<ir::Interp>(e.pos, e.type);
                in->chunks = e.chunks;
                for (const auto& a : e.args) in->holes.push_back(expr(*a));
                return in;
            }
            case ExprKind::Name:
                if (e.narrowedNonNull && isOptionType(e.castType)) { // an Option local proven present (SPEC
                    // §4.4): the read unwraps it, `match o { Some(v) => v, None => <unreachable fail> }` — the
                    // `o!` form (P40 D12), whose None arm the narrowing proves dead.
                    return optionMatchOn(std::make_unique<ir::Var>(e.pos, e.castType, e.text), e.pos, e.type,
                                         [&](const std::string& v) { return std::make_unique<ir::Var>(e.pos, e.type, v); },
                                         [&]() -> ir::ExprPtr { return std::make_unique<ir::NullAssert>(e.pos, e.type, nullptr); });
                }
                if (e.narrowedNonNull) { // P40 D14: a flow-narrowed read keeps the variable's nullable type and
                    TypeRef vt = e.type; // converts to the non-null one (C# unwraps a Nullable<T>; the other
                    vt.nullable = true;  // targets' same-type conversion is the bare read)
                    return std::make_unique<ir::Cast>(e.pos, e.type, std::make_unique<ir::Var>(e.pos, vt, e.text));
                }
                if (e.fnRef) { // P40 review r4 item 20: a top-level function used as a value
                    auto ref = std::make_unique<ir::Call>(e.pos, e.type, e.text, /*isPrint=*/false);
                    ref->isRef = true;
                    ref->isFree = true;
                    ref->mangledCallee = e.overloadName.empty() ? e.text : e.overloadName;
                    ref->linkCallee = e.linkName;
                    ref->declFile = e.declFile;       // P43 D18
                    return ref;
                }
                if (auto u = caseUnion_.find(e.text); u != caseUnion_.end()) // bare payload-free union case
                    return std::make_unique<ir::MakeCase>(e.pos, e.type, u->second, e.text);
                if (!e.staticOwner.empty()) { // bare ref to an enclosing-class static/const -> `Owner.name`
                    auto m = std::make_unique<ir::Member>(e.pos, e.type, nullptr, e.text, false);
                    m->staticType = e.staticOwner;
                    stampStaticField(*m);
                    return m;
                }
                {
                    auto v = std::make_unique<ir::Var>(e.pos, e.type, e.text);
                    v->liveModuleRead = e.liveModuleRead; // r5 (part 2)
                    v->declFile = e.declFile;             // P43 D18: a module value
                    return v;
                }
            case ExprKind::This: {
                if (inExtension_) return std::make_unique<ir::Var>(e.pos, e.type, "self"); // receiver alias
                auto t = std::make_unique<ir::This>(e.pos, e.type);
                t->insideOperator = inOperator_;
                t->insideEqOperator = inEqOperator_;
                return t;
            }
            case ExprKind::Unary: {
                auto u = std::make_unique<ir::Unary>(e.pos, e.type, e.text, expr(*e.lhs));
                // P37 C (#62): a user-typed operand routes to its neg/bnot operator on method-form targets.
                const TypeRef& ot = eff(*e.lhs);
                if (ot.kind == TypeRef::Kind::Named && !ot.name.empty())
                    u->operandIsUserType = routesUserOperators(ot.name);
                u->opOwner = e.lhs->viaBound.name; // P43 D10: a bounded T's operator is its bound's
                return u;
            }
            case ExprKind::Await:     return std::make_unique<ir::Await>(e.pos, e.type, expr(*e.lhs));
            case ExprKind::Cast: {
                // The T?-representation boundary (SPEC §4.4): Option<X> <-> native X?.
                if (isOptionType(e.lhs->type) && !isOptionType(e.castType) && e.castType.nullable) return optionToNative(e);
                if (isOptionType(e.castType) && !isOptionType(e.lhs->type) && e.lhs->type.nullable) return nativeToOption(e);
                auto c = std::make_unique<ir::Cast>(e.pos, e.castType, expr(*e.lhs));
                c->explicitCast = !e.castType.nullable;
                c->convMethod = e.overloadName; // P37 C: user explicit conversion — method targets call to<T>()
                return c;
            }
            case ExprKind::Is: { // binding-less test (a bound form was rewritten by lowerIfCond)
                auto t = std::make_unique<ir::IsTest>(e.pos, namedType("bool"), expr(*e.lhs), e.castType);
                return t;
            }
            case ExprKind::As: return makeAsCast(e);
            // P40 A4: `x!` — a checked assertion on a nullable operand (ir::NullAssert, throwing at the
            // source site); a no-op on a non-nullable one (incl. a flow-narrowed variable); and on an
            // optional generic `Option<T>`, a match whose None arm is the fail form (D12).
            case ExprKind::NullAssert: {
                const TypeRef& ot = e.lhs->type;
                if (ot.kind == TypeRef::Kind::Named && ot.name == "Option" && !ot.args.empty())
                    return optionMatch(e, [&]() -> ir::ExprPtr {
                        return std::make_unique<ir::NullAssert>(e.pos, e.type, nullptr);
                    });
                if (!ot.nullable) return expr(*e.lhs);
                auto na = std::make_unique<ir::NullAssert>(e.pos, e.type, expr(*e.lhs));
                if (na->operand) markAbsentConsumer(*na->operand, "nullAssert"); // r4 item 16 (TS2871)
                na->operandIsSimple = e.lhs->kind == ExprKind::Name || e.lhs->kind == ExprKind::This;
                if (!na->operandIsSimple) na->tempName = "__nn" + std::to_string(tmpCounter_++);
                return na;
            }
            case ExprKind::Extern: {
                auto x = std::make_unique<ir::Extern>(e.pos, e.type, e.text);
                x->preludeKeys = e.preludeKeys; // P40 §0: a synthesized std actual's helper requirements
                return x;
            }
            case ExprKind::Binary: {
                // `opt ?? rhs` on an optional generic desugars to `match opt { Some(v) => v, None => rhs }`,
                // reusing the existing match machinery (no special-case in either emitter).
                if (e.text == "??" && e.lhs->type.kind == TypeRef::Kind::Named && e.lhs->type.name == "Option")
                    return coalesceOption(e);
                // P40 review r6 (part 2): a generic `T?` (an Option) compared with `null` is a PRESENCE test —
                // `match o { Some(_) => true/false, None => false/true }`. Converting it to the native `T?` first
                // spelled `(T?)v` / `null` arms, which have no common type for an unconstrained C# `T` (CS8506).
                if ((e.text == "==" || e.text == "!=") &&
                    (e.lhs->kind == ExprKind::NullLit || e.rhs->kind == ExprKind::NullLit)) {
                    const Expr& other = e.lhs->kind == ExprKind::NullLit ? *e.rhs : *e.lhs;
                    if (other.kind == ExprKind::Cast && other.lhs && isOptionType(other.lhs->type) &&
                        !isOptionType(other.castType) && other.castType.nullable) {
                        const bool present = e.text == "!=";
                        return optionMatchOn(expr(*other.lhs), e.pos, e.type,
                                             [&](const std::string&) { return std::make_unique<ir::BoolLit>(e.pos, e.type, present); },
                                             [&] { return std::make_unique<ir::BoolLit>(e.pos, e.type, !present); });
                    }
                }
                auto b = std::make_unique<ir::Binary>(e.pos, e.type, e.text, expr(*e.lhs), expr(*e.rhs));
                // P40 review A1: a bound left operand of `??` — `??` folds every absent form, so the emitter
                // may drop the template's absent-value normalization there (BackendSpec::absentNormalize).
                // P40 review r3 item 3: not only a DIRECT left operand — tsc's "always nullish" check (TS2871)
                // also looks through a nested `??`'s right operand and both arms of a conditional, so every
                // bound whose value flows into this `??` left operand along those paths is marked.
                if (e.text == "??" && b->lhs) markAbsentConsumer(*b->lhs, "coalesce");
                // Comparing against a null literal is a null TEST, never structural equality — don't
                // route it to the record equals() (TS/PHP `.equals(null)` would read fields off null).
                const bool rhsIsNullLit = e.rhs->kind == ExprKind::NullLit;
                if (!rhsIsNullLit && eff(*e.lhs).kind == TypeRef::Kind::Named && !eff(*e.lhs).name.empty()) {
                    const std::string& ln = eff(*e.lhs).name;
                    b->lhsIsRecord = recordNames_.count(ln) != 0;
                    b->lhsIsUserType = routesUserOperators(ln);
                    b->opOwner = e.lhs->viaBound.name; // P43 D10: a bounded T's operator is its bound's
                    b->lhsIsUnion = unionCases_.count(ln) != 0;   // #57: structural `==` over union cases
                    b->lhsHasUserEq = userEqTypes_.count(ln) != 0; // #49: user `operator fn eq` wins
                    b->operandsMayBeNull = eff(*e.lhs).nullable || eff(*e.rhs).nullable; // P45 (#120)
                }
                if (e.text != "&&" && e.text != "||" && e.text != "??" && !rereadable(*e.rhs))
                    b->snapshotLhs = lateVariable(*b->lhs);
                return b;
            }
            case ExprKind::Member: {
                // Static const binding `Type.FIELD` (e.g. Math.PI as a bound `extern class` const):
                // the LHS is a type name, the binding template uses no receiver.
                if (e.lhs->kind == ExprKind::Name && typeNames_.count(e.lhs->text)) {
                    if (auto it = bindings_.find(e.lhs->text + "." + e.text); it != bindings_.end())
                        return makeBound(e.type, e.pos, nullptr, it->second, nullptr);
                }
                // A static member of a type — an enum case `Color.Green`, or a static const/field
                // `Owner.NAME`: the LHS is a *type name* (record/class in typeNames_, or an enum), not a
                // value. Stamp `staticType` so the Member rule takes its static branch (`Type::field` on PHP,
                // `Type.field` on C#/TS/Python — byte-identical to the value-receiver path there) instead of
                // lowering the type name to a value receiver (which PHP would emit as `$Color->Green`).
                if (e.lhs->kind == ExprKind::Name &&
                    (typeNames_.count(e.lhs->text) || enumCases_.count(e.lhs->text))) {
                    auto m = std::make_unique<ir::Member>(e.pos, e.type, nullptr, e.text, e.flag);
                    m->staticType = e.lhs->text;
                    stampStaticField(*m);
                    return m;
                }
                if (eff(*e.lhs).kind == TypeRef::Kind::Named) { // bound std/core property (List.count, Error.message)
                    if (auto arms = findBinding(eff(*e.lhs).name, e.text))
                        return makeBound(e.type, e.pos, e.lhs.get(), *arms, nullptr);
                }
                // r5 item 20: inside a lowered `h?.f(5)` the receiver is the proven-present binding — a plain read.
                const bool nullSafe = e.flag && !nsRecv_.count(e.lhs.get());
                auto mem = std::make_unique<ir::Member>(e.pos, e.type, expr(*e.lhs), e.text, nullSafe);
                if (nullSafe && mem->object) markAbsentConsumer(*mem->object, "nullSafe"); // a `?.` receiver
                if (eff(*e.lhs).kind == TypeRef::Kind::Named && isPropertyOf(eff(*e.lhs).name, e.text))
                    mem->isProperty = true; // the accessed member is a computed property (own or inherited)
                else if (eff(*e.lhs).kind == TypeRef::Kind::Named && isImmutableFieldOf(eff(*e.lhs).name, e.text))
                    mem->fieldImmutable = true; // P44 D8: a record field or a class's `let` field
                return mem;
            }
            case ExprKind::Match:     return matchExpr(e);
            case ExprKind::IfExpr: {
                ir::ExprPtr test = expr(*e.lhs), yes = expr(*e.rhs), no = expr(*e.extra);
                markArm(yes);
                markArm(no);
                return std::make_unique<ir::Cond>(e.pos, e.type, std::move(test), std::move(yes), std::move(no));
            }
            case ExprKind::Lambda: {
                auto lam = std::make_unique<ir::Lambda>(e.pos, e.type);
                for (const auto& p : e.params) lam->params.push_back({p.name, p.type});
                if (e.flag) { lam->exprBodied = false; lam->block = block(e.block); }
                else if (e.lhs && e.lhs->kind == ExprKind::Call && e.lhs->nullSafeCall &&
                         (e.lambdaUnitResult || isUnitOrEmpty(e.lhs->type))) {
                    lam->exprBodied = false; // r5 item 20: `() => r?.run()` is the statement form, as a block
                    lam->block = nullSafeCallStmts(*e.lhs);
                }
                else { lam->exprBodied = true; lam->body = expr(*e.lhs); }
                // P40 review r4 item 18: an expression lambda flowing into `(…) => unit` whose body is not a
                // statement expression (a bound property read, a lookup, a case literal) becomes a block holding
                // that expression as a discarded statement — C# admits only statement expressions there (CS0201).
                if (e.lambdaUnitResult && lam->exprBodied && lam->body && !isStatementExpr(*lam->body)) {
                    auto st = std::make_unique<ir::ExprStmt>(e.pos, std::move(lam->body));
                    st->discard = true;
                    lam->exprBodied = false;
                    lam->block.push_back(std::move(st));
                }
                return lam;
            }
            case ExprKind::Call: {
                // P37 D Tier 2: a Meta intrinsic resolves NOW, at transpile time — the output carries
                // only the answer: a bool literal, a construction of the attribute record from its
                // recorded constant args, or a typed null. Nothing is looked up at run time.
                if (e.lhs && e.lhs->kind == ExprKind::Member && e.lhs->lhs &&
                    e.lhs->lhs->kind == ExprKind::Name && e.lhs->lhs->text == "Meta" &&
                    e.typeArgs.size() == 2 && !typeNames_.count("Meta"))
                    return lowerMetaCall(e);
                if (e.lhs && e.lhs->kind == ExprKind::Member && !e.calleeIsField) { // method call `obj.method(args)`
                    // Static call `Type.method(args)`: the receiver is a type name, not a value.
                    if (e.lhs->lhs->kind == ExprKind::Name &&
                        (typeNames_.count(e.lhs->lhs->text) || isPrimitiveTypeName(e.lhs->lhs->text))) {
                        // A bound static method `Type.method(args)` (e.g. a future Math.sqrt as an
                        // `extern class` static): substitute the args into the template, no receiver.
                        if (auto b = bindings_.find(e.lhs->lhs->text + "." + e.lhs->text); b != bindings_.end())
                            return makeBound(e.type, e.pos, nullptr, b->second, &e.args);
                        if (auto rd = staticRedirect_.find(e.lhs->lhs->text + "." + e.lhs->text); rd != staticRedirect_.end()) {
                            auto call = std::make_unique<ir::Call>(e.pos, e.type, rd->second, /*isPrint=*/false);
                            call->isFree = true;
                            call->mangledCallee = rd->second;
                            call->declFile = freeFnFile(rd->second); // P43 D18
                            for (const auto& a : e.args) call->args.push_back(expr(*a));
                            return call;
                        }
                        auto mc = std::make_unique<ir::MethodCall>(e.pos, e.type, nullptr, e.lhs->text);
                        mc->staticType = e.lhs->lhs->text;
                        for (const auto& a : e.args) mc->args.push_back(expr(*a));
                        return mc;
                    }
                    const TypeRef& rt = eff(*e.lhs->lhs); // receiver type, resolved by sema (P43 D10: its bound for a T)
                    // P42 slice 6: the extension sema resolved (a specialization keys by its spelled receiver, which
                    // the receiver's name alone cannot tell apart); a lowering run without sema falls back to the name.
                    // P43 D15: the key sema resolved is the declaration's identity (extensionId); without one, the
                    // name's only declaration, if it has exactly one.
                    std::string extKey = e.lhs->extKey;
                    if (extKey.empty()) {
                        extKey = rt.name + "." + e.lhs->text;
                        if (auto ids = extIdsByKey_.find(extKey); ids != extIdsByKey_.end() && ids->second.size() == 1)
                            extKey = ids->second.front();
                    }
                    const bool isExt = rt.kind == TypeRef::Kind::Named && extParams_.count(extKey) > 0;
                    if (isExt) // a bound extension: a specialization's, or a user module's own (its identity, D15)
                        if (auto b = bindings_.find(extKey); b != bindings_.end())
                            return makeBound(e.type, e.pos, e.lhs->lhs.get(), b->second, &e.args);
                    if (rt.kind == TypeRef::Kind::Named) { // bound std/core method (List.add / List.removeAll / inherited)
                        if (auto arms = findBinding(rt.name, e.lhs->text))
                            return makeBound(e.type, e.pos, e.lhs->lhs.get(), *arms, &e.args);
                        // P42 slice 2: a .pg-bodied extern instance method — a free function, the receiver is argument 0.
                        if (auto rd = findInstanceRedirect(rt.name, e.lhs->text)) {
                            auto call = std::make_unique<ir::Call>(e.pos, e.type, rd->fn, /*isPrint=*/false);
                            call->isFree = true;
                            call->mangledCallee = rd->fn;
                            call->declFile = freeFnFile(rd->fn); // P43 D18
                            call->args.push_back(expr(*e.lhs->lhs));
                            for (const auto& a : e.args) call->args.push_back(expr(*a));
                            if (rd->params) appendDefaults(*rd->params, e.args.size(), call->args);
                            return call;
                        }
                    }
                    if (isExt)
                        if (auto en = extEmitName_.find(extKey); en != extEmitName_.end()) {
                            // P40 review B10: a std .pg guard is a plain free function — the receiver is argument 0.
                            auto call = std::make_unique<ir::Call>(e.pos, e.type, en->second, /*isPrint=*/false);
                            call->isFree = true;
                            call->mangledCallee = en->second;
                            call->declFile = freeFnFile(en->second); // P43 D18
                            call->args.push_back(expr(*e.lhs->lhs));
                            for (const auto& a : e.args) call->args.push_back(expr(*a));
                            if (auto p = extParams_.find(extKey); p != extParams_.end())
                                appendDefaults(*p->second, e.args.size(), call->args);
                            return call;
                        }
                    auto mc = std::make_unique<ir::MethodCall>(e.pos, e.type, expr(*e.lhs->lhs), e.lhs->text);
                    if (isExt) {
                        mc->isExtension = true;
                        if (auto f = extFile_.find(extKey); f != extFile_.end()) mc->declFile = f->second; // P43 D18
                        if (auto en = extEmitName_.find(extKey); en != extEmitName_.end()) mc->method = en->second;
                        if (auto fr = extFreeName_.find(extKey); fr != extFreeName_.end()) mc->freeName = fr->second;
                        if (auto mn = extMemberName_.find(extKey); mn != extMemberName_.end()) mc->memberName = mn->second;
                    }
                    for (const auto& a : e.args) mc->args.push_back(expr(*a));
                    if (mc->isExtension) // P40 slice 7: an extension's omitted defaults are filled at the call
                        if (auto p = extParams_.find(extKey); p != extParams_.end())
                            appendDefaults(*p->second, e.args.size(), mc->args);
                    return mc;
                }
                if (e.lhs && (e.lhs->kind != ExprKind::Name || e.calleeIsField)) { // r5: a module function value too
                    // P40 review r3 2(a): any other callee is a function VALUE — `adder(1)(4)`, `fs[0](4)`,
                    // `(if c {f} else {g})(4)`, an immediately-invoked lambda. It used to lower to an empty
                    // callee name, so `adder(10)(4)` emitted `(4)` and returned the argument.
                    auto call = std::make_unique<ir::Call>(e.pos, e.type, "", /*isPrint=*/false);
                    call->calleeExpr = expr(*e.lhs);
                    for (const auto& a : e.args) call->args.push_back(expr(*a));
                    return call;
                }
                std::string callee = (e.lhs && e.lhs->kind == ExprKind::Name) ? e.lhs->text : "";
                if (!callee.empty() && typeNames_.count(callee)) { // record/class construction
                    if (auto it = ctorBindings_.find(callee); it != ctorBindings_.end()) { // bound ctor (extern class)
                        TypeRef ct; ct.name = callee; ct.args = e.typeArgs; // full type so `$T` renders `Name<args>`
                        return makeBound(ct, e.pos, /*recv=*/nullptr, it->second, &e.args);
                    }
                    auto n = std::make_unique<ir::New>(e.pos, e.type, callee);
                    n->typeArgs = e.typeArgs; // explicit `Box<i32>(7)` type args (empty if inferred)
                    for (const auto& a : e.args) n->args.push_back(expr(*a));
                    // review r5 #11: a record's omitted positional defaults are filled here, like an extension's —
                    // no target's record constructor carried them (C# CS7036, TS `undefined`, Python/PHP errors).
                    if (auto rp = recordParams_.find(callee); rp != recordParams_.end())
                        appendDefaults(*rp->second, e.args.size(), n->args);
                    return n;
                }
                if (auto u = caseUnion_.find(callee); u != caseUnion_.end()) { // union case construction
                    auto mc = std::make_unique<ir::MakeCase>(e.pos, e.type, u->second, callee);
                    const auto& fields = caseFields_[callee];
                    for (std::size_t i = 0; i < e.args.size(); ++i)
                        mc->fields.push_back({i < fields.size() ? fields[i] : "_" + std::to_string(i), expr(*e.args[i])});
                    return mc;
                }
                if (!e.staticOwner.empty()) { // bare call to an enclosing-class static method -> `Owner.method(args)`
                    auto mc = std::make_unique<ir::MethodCall>(e.pos, e.type, nullptr, callee);
                    mc->staticType = e.staticOwner;
                    for (const auto& a : e.args) mc->args.push_back(expr(*a));
                    return mc;
                }
                auto call = std::make_unique<ir::Call>(e.pos, e.type, callee, /*isPrint=*/false); // print is now std.io.print, a normal free fn
                // a top-level fn (vs a function-valued local). P43 D16 (slice 14): as sema resolved it — a name match
                // over the unit took a local `f` for another module's `fn f` (skipping its legalized rename).
                call->isFree = unit_->checked ? !e.overloadName.empty() : freeFns_.count(callee) > 0;
                if (call->isFree) call->declFile = e.declFile; // P43 D18
                call->mangledCallee = e.overloadName.empty() ? callee : e.overloadName; // TS overload target
                call->linkCallee = e.linkName; // C#: the module class's link name (P40 review r3 2(e))
                call->typeArgs = e.typeArgs; // P40 A4: explicit `f<T>(…)` survives (C# CS0411 otherwise)
                for (const auto& a : e.args) call->args.push_back(expr(*a));
                return call;
            }
            case ExprKind::Index: {
                // Element access `recv[a]` or a multi-arg indexer `recv[a, b]`. The result type is the
                // element type sema resolved onto the node; `receiverHasIndexer` marks a user `operator fn
                // get` receiver (a target without `[]` overloading emits `recv.get(a, b)`). Every subscript
                // arg is carried in declaration order (issue #42); a bare `recv[]` degrades to a single `0`.
                // P42 S4: an extern class's `operator fn get` is a bound template (`$this[$0]`): fill it, as a bound
                // method call does. The user-indexer path below spelled `b.get(i)` on TS/Python/PHP.
                if (eff(*e.lhs).kind == TypeRef::Kind::Named)
                    if (const BindingEntry* get = findIndexerBinding(eff(*e.lhs).name, "get"))
                        return makeBound(e.type, e.pos, e.lhs.get(), *get, &e.args);
                auto ix = std::make_unique<ir::Index>(e.pos, e.type, expr(*e.lhs));
                if (!e.args.empty())
                    for (const auto& a : e.args) ix->indices.push_back(expr(*a));
                else
                    ix->indices.push_back(std::make_unique<ir::IntLit>(e.pos, namedType("i32"), "0"));
                ix->receiverHasIndexer = eff(*e.lhs).kind == TypeRef::Kind::Named &&
                                         indexerTypes_.count(eff(*e.lhs).name) != 0;
                ix->elementCheck = elementCheckOf(e);
                if (!ix->elementCheck.empty()) {
                    ix->elementNeverNull = neverNull(ix->type);
                    auto plain = [&](const Expr& p) {
                        return evalOnce_.count(&p) || p.kind == ExprKind::Name || p.kind == ExprKind::This ||
                               p.kind == ExprKind::IntLit;
                    };
                    ix->operandsRepeatable = plain(*e.lhs) && plain(*e.args[0]);
                }
                return ix;
            }
            case ExprKind::ListLit: {
                TypeRef elem = e.type.kind == TypeRef::Kind::Named && !e.type.args.empty() ? e.type.args[0] : TypeRef{};
                auto lst = std::make_unique<ir::ListLit>(e.pos, e.type, elem);
                for (const auto& a : e.args) lst->elements.push_back(expr(*a));
                return lst;
            }
            case ExprKind::TupleLit: {
                auto tup = std::make_unique<ir::Tuple>(e.pos, e.type);
                for (const auto& a : e.args) tup->elements.push_back(expr(*a));
                return tup;
            }
            case ExprKind::With: { // record copy `base with { f = v, … }`
                auto w = std::make_unique<ir::With>(e.pos, e.type, expr(*e.lhs));
                for (const auto& f : e.fields) w->fields.push_back({f.name, expr(*f.value)});
                // Precompute the ctor-rebuild (P19): the record's fields in declaration order, each the
                // override or a `<base>.field` read. A non-simple base gets a fresh temp for single eval;
                // a simple Var base is read directly (its name re-lowered per field).
                w->baseIsSimple = w->base->kind == ir::ExprKind::Var;
                std::string baseName = w->baseIsSimple ? static_cast<const ir::Var&>(*w->base).name
                                                       : "__w" + std::to_string(tmpCounter_++);
                if (!w->baseIsSimple) w->tempName = baseName;
                if (auto rit = records_.find(e.type.name); rit != records_.end()) {
                    for (const auto& fld : rit->second->fields) {
                        const Expr* over = nullptr;
                        for (const auto& f : e.fields) if (f.name == fld.name) { over = f.value.get(); break; }
                        if (over) w->ctorArgs.push_back(expr(*over));
                        else w->ctorArgs.push_back(std::make_unique<ir::Member>(
                            e.pos, fld.type,
                            std::make_unique<ir::Var>(e.pos, e.lhs->type, baseName), fld.name, false));
                    }
                }
                return w;
            }
            // A surface form with no lowering rule must FAIL LOUDLY, never silently emit a placeholder: a
            // silent `0` once masked an unlowered `if`-expression as a cross-target-identical miscompile, and
            // the later poison identifier still let TS/Python/PHP builds exit 0 (failing only at runtime).
            // P40 A2: sema refuses both forms below (a range outside a `for` iterable — the `for` site lowers
            // its range directly — and any `super` but the hoisted base-ctor call), so reaching them is a
            // compiler bug: record it and compile() reports an internal compiler error and writes nothing.
            // The switch is exhaustive on purpose (no `default:`): a new ExprKind is a build error (/we4062,
            // -Werror=switch) until it gets an arm here.
            case ExprKind::Range: return unlowered(e, "range");
            case ExprKind::Super: {
                // P42 D11: sema admits `super` only as the receiver of a member call, read or property write
                // inside an instance member of a derived class (the base-constructor call is hoisted in
                // lowerClass). It is that same object, so it lowers as a `this` marked isSuper. Outside every
                // class there is no base to name, so reaching one is the compiler bug the backstop records.
                if (curClass_.empty()) return unlowered(e, "super");
                auto t = std::make_unique<ir::This>(e.pos, e.type);
                t->isSuper = true;
                t->enclosingClass = curClass_;
                return t;
            }
        }
        return unlowered(e, "unknown"); // an out-of-range enum value
    }
    ir::ExprPtr unlowered(const Expr& e, const char* kind) {
        failures_.push_back({e.pos, kind});
        return std::make_unique<ir::Extern>(e.pos, e.type, "__polyglot_unlowered_expr__");
    }

    ir::StmtPtr stmt(const Stmt& s) {
        switch (s.kind) {
            case StmtKind::Let: {
                if (s.dropUnused) return nullptr; // r4: an unread `_x = <constant>` has no effect (C# CS0219)
                ir::Type t = s.hasDeclType ? s.declType : (s.value ? s.value->type : TypeRef{});
                auto let = std::make_unique<ir::Let>(s.pos, s.name, s.isMutable, t, expr(*s.value));
                let->declExplicit = s.hasDeclType;
                let->tupleNames = s.tupleNames; // `let (a, b) = t` destructuring (#39b)
                return let;
            }
            case StmtKind::Assign: {
                if (auto bound = boundIndexWrite(s)) return bound;
                // A plain write `recv[a, b] = v` through a USER indexer lowers to an IndexAssign so each
                // target renders it its own way (C# native subscript-set vs a `set(...)` method call). A
                // native collection write (`xs[i] = v`, no user indexer) or a compound op stays an Assign.
                if (s.op == "=" && s.target && s.target->kind == ExprKind::Index && s.target->lhs &&
                    eff(*s.target->lhs).kind == TypeRef::Kind::Named &&
                    indexerTypes_.count(eff(*s.target->lhs).name) != 0) {
                    std::vector<const Expr*> hoisted = valueFirstHoist(s);
                    auto ia = std::make_unique<ir::IndexAssign>(s.pos);
                    ia->receiver = expr(*s.target->lhs);
                    for (const auto& a : s.target->args) ia->indices.push_back(expr(*a));
                    ia->value = expr(*s.value);
                    for (const Expr* p : hoisted) evalOnce_.erase(p);
                    return ia;
                }
                // P37 C7: a compound op lowers to `target = <op>(target, value)` when the target is a
                // USER type (operator-method routing: C# native operator, TS static-on-type, Python
                // dunder) or sits behind a USER indexer (which has no native `[...] op=` on any
                // method-form target — it needs the get+set pair even for scalar elements). Sema
                // restricts the target to a simple receiver; P42: a user indexer's INDICES may still have
                // effects (`g[next()] += 1` called next() twice), so they are evaluated once first
                // (hoistTargetParts, the compound rule the bound-indexer path uses too).
                const bool userTypedTarget = s.op != "=" && s.op != "??=" && s.target &&
                    s.target->type.kind == TypeRef::Kind::Named && !s.target->type.name.empty() &&
                    routesUserOperators(s.target->type.name);
                const bool userIndexerTarget = s.op != "=" && s.op != "??=" && s.target &&
                    s.target->kind == ExprKind::Index && s.target->lhs &&
                    eff(*s.target->lhs).kind == TypeRef::Kind::Named &&
                    indexerTypes_.count(eff(*s.target->lhs).name) != 0;
                if (userTypedTarget || userIndexerTarget) {
                    const std::vector<const Expr*> hoisted =
                        userIndexerTarget ? hoistTargetParts(s) : std::vector<const Expr*>{};
                    const std::string binOp = s.op.substr(0, s.op.size() - 1);
                    auto read = expr(*s.target);
                    auto rhs = expr(*s.value);
                    auto b = std::make_unique<ir::Binary>(s.pos, s.target->type, binOp,
                                                          std::move(read), std::move(rhs));
                    b->lhsIsUserType = userTypedTarget; // operator-method routing (scalar elements stay native)
                    if (userIndexerTarget) {
                        auto ia = std::make_unique<ir::IndexAssign>(s.pos); // user indexer: get+set pair
                        ia->receiver = expr(*s.target->lhs);
                        for (const auto& a : s.target->args) ia->indices.push_back(expr(*a));
                        ia->value = std::move(b);
                        for (const Expr* p : hoisted) evalOnce_.erase(p);
                        return ia;
                    }
                    if (!elementCheckOf(*s.target).empty()) return elementStore(s.pos, expr(*s.target), std::move(b));
                    return makeAssign(s.pos, expr(*s.target), "=", std::move(b));
                }
                // P40: a compound op on a built-in scalar slot (local, field, static, element) is the binary
                // op plus a store — `t op= v` means `t = t op v` with t's receiver/indices evaluated once. On
                // a target whose native compound is not faithful to its Binary rule (no §3.C wrap on TS/
                // Python/PHP, float `/=` on Python, `+=` on a PHP string) lower it to exactly that, so the
                // Binary rule's masking, integer division and concatenation apply. An impure receiver/index
                // is evaluated once into a temp first (in source order, ahead of the value, as `op=` does).
                // P42 R7: a checked slot (i53) expands on every target: no native compound checks its range, and the
                // Binary rule's check then applies (C# `h = __PgRt.Ck53(h + d)`).
                // P45 D15 (#113): so does an element whose index the rules check: a native compound would skip the check.
                const bool checkedElement = s.target && !elementCheckOf(*s.target).empty();
                if ((!nativeCompound_ || checkedElement || (s.target && isCheckedIntName(s.target->type.name))) &&
                    s.op != "=" && s.op != "??=" && s.target)
                    return expandCompound(s);
                if ((!nativeCoalesceAssign_ || checkedElement) && s.op == "??=" && s.target) return expandCoalesceAssign(s);
                // The receiver, index and value are the rule's arguments, evaluated in source order: nothing to hoist.
                if (checkedElement) {
                    auto target = expr(*s.target);
                    return elementStore(s.pos, std::move(target), expr(*s.value));
                }
                if (s.op == "=") {
                    std::vector<const Expr*> hoisted = valueFirstHoist(s);
                    auto target = expr(*s.target);
                    for (const Expr* p : hoisted) evalOnce_.erase(p);
                    return makeAssign(s.pos, std::move(target), s.op, expr(*s.value));
                }
                return makeAssign(s.pos, expr(*s.target), s.op, expr(*s.value));
            }
            case StmtKind::ExprStmt: {
                if (s.value->kind == ExprKind::Call && s.value->nullSafeCall) { // r5 item 20: `r?.run()`
                    auto parts = nullSafeCallStmts(*s.value);
                    ir::StmtPtr last = std::move(parts.back());
                    parts.pop_back();
                    for (auto& p : parts) pendingStmts_.push_back(std::move(p));
                    return last;
                }
                auto ev = expr(*s.value);
                // A match whose value is discarded is a STATEMENT match (void/side-effecting arms) — C#
                // must render a switch statement, not a switch expression (issue #52).
                if (ev->kind == ir::ExprKind::Match) static_cast<ir::Match&>(*ev).isStatement = true;
                const bool discard = !isStatementExpr(*ev); // P40 review r4 item 18 (C# CS0201)
                auto es = std::make_unique<ir::ExprStmt>(s.pos, std::move(ev));
                es->discard = discard;
                return es;
            }
            case StmtKind::If: {
                // P37 B3: `x is T name` on the condition's `&&` spine — hoist `let name = x as T` before
                // the `if` (via pendingStmts_) and test `name != null` instead. Single-eval by
                // construction (the operand is evaluated once, inside the AsCast), and every target then
                // reads the narrowed binding directly: C# `var c = x as T; if (c != null …)`, TS
                // `const c = x instanceof T ? x : null; if (c !== null …)`, Python/PHP alike.
                auto cond = lowerIfCond(*s.value);
                // The hoisted binding Lets must survive the NESTED block() calls below (each flushes
                // pendingStmts_ into ITS body) — steal them now, restore after, so the OUTER block()
                // emits them directly above this `if`.
                std::vector<ir::StmtPtr> hoisted;
                hoisted.swap(pendingStmts_);
                auto node = std::make_unique<ir::If>(s.pos, std::move(cond));
                node->thenBody = block(s.thenBody);
                if (s.hasElse) { node->hasElse = true; node->elseBody = block(s.elseBody); }
                pendingStmts_ = std::move(hoisted);
                return node;
            }
            case StmtKind::While: {
                auto node = std::make_unique<ir::While>(s.pos, expr(*s.value));
                node->body = block(s.thenBody);
                node->isDoWhile = s.isDoWhile;
                return node;
            }
            case StmtKind::For: {
                std::string binding = s.forBinding.kind == PatKind::Binding ? s.forBinding.name : "_";
                auto node = std::make_unique<ir::For>(s.pos, binding);
                if (s.forBinding.kind == PatKind::Tuple) // `for (a, b) in …`: destructure each element
                    for (const auto& sub : s.forBinding.sub)
                        node->tupleBindings.push_back(sub.kind == PatKind::Binding ? sub.name : "_");
                if (s.value && s.value->kind == ExprKind::Range) {
                    node->isRange = true;
                    node->rangeStart = expr(*s.value->lhs);
                    node->rangeEnd = expr(*s.value->rhs);
                    node->inclusive = s.value->flag;
                    node->rangeType = s.value->type; // sema's widened bound type = the loop variable's
                    node->rangeEndSimple = s.value->rangeEndSimple; // D7: else hoisted, evaluated once
                    node->inclusiveMayWrap = node->inclusive && !s.value->rangeEndBelowMax; // P40 review B6
                    if (!node->rangeEndSimple) node->rangeEndTemp = "__end" + std::to_string(tmpCounter_++);
                } else if (s.value) {
                    node->iterable = expr(*s.value);
                }
                node->body = block(s.thenBody);
                return node;
            }
            case StmtKind::Return:
                return std::make_unique<ir::Return>(s.pos, s.value ? expr(*s.value) : nullptr);
            case StmtKind::Break:    return std::make_unique<ir::Break>(s.pos);
            case StmtKind::Continue: return std::make_unique<ir::Continue>(s.pos);
            case StmtKind::Yield:
                sawYield_ = true;
                return std::make_unique<ir::Yield>(s.pos, s.value ? expr(*s.value) : nullptr);
            case StmtKind::Throw:
                return std::make_unique<ir::Throw>(s.pos, s.value ? expr(*s.value) : nullptr);
            case StmtKind::Use: {
                auto node = std::make_unique<ir::Use>(s.pos, s.name, expr(*s.value));
                if (s.hasDeclType) node->type = s.declType;
                node->body = block(s.thenBody);
                return node;
            }
            case StmtKind::Try: {
                auto node = std::make_unique<ir::Try>(s.pos);
                node->body = block(s.thenBody);
                for (const auto& c : s.catches) {
                    ir::Catch ic;
                    ic.type = c.type;
                    ic.binding = c.name;
                    // P40 review A9: a binding the clause never reads (`catch (e: T)` with `e` unused, or the
                    // `_` discard) is dropped — every target has a binding-less typed catch, and C# warns
                    // CS0168 on an unused catch variable. Name-based, so a shadowed use keeps it (safe side).
                    if (!c.name.empty()) {
                        GlobalRefScan uses;
                        uses.ex(c.guard.get());
                        for (const auto& b : c.body) uses.st(b.get());
                        if (!uses.usedSeen.count(c.name)) ic.binding.clear();
                    }
                    if (c.guard) ic.guard = expr(*c.guard);
                    ic.body = block(c.body);
                    node->catches.push_back(std::move(ic));
                }
                if (s.hasFinally) { node->hasFinally = true; node->finallyBody = block(s.finallyBody); }
                return node;
            }
            default:
                return nullptr; // statements beyond the current surface are lowered in later P5 increments
        }
    }

    // P40 review r4 item 18: is this expression, used as a statement, a "statement expression" on every target — an
    // invocation, construction or await, a statement-position match, or something that yields no value (unit, or a
    // type sema left open)? Anything else computes a value only to drop it, which C# refuses (CS0201) unless it is
    // spelled as a discard; ExprStmt::discard carries that fact to the emitter.
    static bool isUnitOrEmpty(const TypeRef& t) {
        return t.kind == TypeRef::Kind::Named && !t.nullable && (t.name == "unit" || t.name.empty());
    }
    static bool isStatementExpr(const ir::Expr& x) {
        switch (x.kind) {
            case ir::ExprKind::Call: case ir::ExprKind::MethodCall: case ir::ExprKind::New: case ir::ExprKind::Await:
                return true;
            case ir::ExprKind::Match: return static_cast<const ir::Match&>(x).isStatement;
            default: break;
        }
        const TypeRef& t = x.type;
        return t.kind == TypeRef::Kind::Named && (t.name == "unit" || t.name.empty());
    }

    // P40 review r3 item 3: mark every bound whose value flows straight into a `??` left operand — the operand
    // itself, a nested `??`'s right side (its left side was marked when that `??` was lowered) and both arms
    // of a conditional. `??` folds every absent form, so their absent-normalization (TS `?? null`) may go.
    // P40 review r4 item 16: generalized from the `??` left operand to every absence-testing consumer (`x!`,
    // a `?.` receiver); the target's manifest says which of them fold every absent form (absentFoldedBy).
    static void markAbsentConsumer(ir::Expr& x, const char* consumer) {
        switch (x.kind) {
            case ir::ExprKind::Bound: {
                auto& b = static_cast<ir::Bound&>(x);
                if (b.absentConsumer.empty()) b.absentConsumer = consumer;
                break;
            }
            case ir::ExprKind::Member: { // r5 item 20: a `?.` read is an absent-producing value too
                auto& m = static_cast<ir::Member&>(x);
                if (m.nullSafe && m.absentConsumer.empty()) m.absentConsumer = consumer;
                break;
            }
            case ir::ExprKind::Binary: {
                auto& b = static_cast<ir::Binary&>(x);
                if (b.op == "??" && b.rhs) markAbsentConsumer(*b.rhs, consumer);
                break;
            }
            case ir::ExprKind::Cond: {
                auto& c = static_cast<ir::Cond&>(x);
                if (c.then) markAbsentConsumer(*c.then, consumer);
                if (c.els) markAbsentConsumer(*c.els, consumer);
                break;
            }
            default: break;
        }
    }

    // P40: may this surface expression be lowered twice (the write and the re-read of a compound target)
    // without changing behaviour? Names, `this`, literals, field reads off such a base, and built-in
    // arithmetic over them. A call, a computed property (getter), a bound std member, a user operator or
    // anything else is not — it is evaluated once into a temp instead.
    bool rereadable(const Expr& e) const {
        auto primitive = [](const TypeRef& t) {
            return t.kind == TypeRef::Kind::Named && !t.nullable && isPrimitiveTypeName(t.name);
        };
        switch (e.kind) {
            case ExprKind::IntLit: case ExprKind::FloatLit: case ExprKind::CharLit: case ExprKind::StringLit:
            case ExprKind::BoolLit: case ExprKind::NullLit: case ExprKind::Name: case ExprKind::This:
            case ExprKind::Super: // P42 D11: the same object as `this` (a receiver only; never hoisted to a temp)
                return true;
            case ExprKind::Member: {
                if (!e.lhs || e.flag) return false; // a null-safe `?.` read is not a plain field read
                if (e.lhs->kind == ExprKind::Name &&
                    (typeNames_.count(e.lhs->text) || enumCases_.count(e.lhs->text)))
                    return true; // a static field `Owner.f`
                if (eff(*e.lhs).kind == TypeRef::Kind::Named) {
                    if (findBinding(eff(*e.lhs).name, e.text)) return false;
                    if (isPropertyOf(eff(*e.lhs).name, e.text)) return false;
                }
                return rereadable(*e.lhs);
            }
            case ExprKind::Unary:
                return e.lhs && primitive(e.lhs->type) && rereadable(*e.lhs);
            case ExprKind::Binary:
                return e.lhs && e.rhs && e.text != "??" && primitive(e.lhs->type) && primitive(e.rhs->type) &&
                       rereadable(*e.lhs) && rereadable(*e.rhs);
            default:
                return false;
        }
    }

    // P40: `t op= v` -> `t = t op v` (ir::Assign::compoundOp keeps the source op for the emitter's fold).
    // P40 review r4 item 17: `t ??= v` on a target without a native `??=` (Python) is `if t == null { t = v }` —
    // the value is evaluated only when the target is null, and the target's receiver/indices once (the same
    // hoisting as a compound: an impure value may rebind a receiver before the store re-reads it).
    ir::StmtPtr expandCoalesceAssign(const Stmt& s) {
        std::vector<const Expr*> hoisted = hoistTargetParts(s);
        auto read = expr(*s.target);
        auto write = expr(*s.target);
        for (const Expr* p : hoisted) evalOnce_.erase(p);
        auto test = std::make_unique<ir::Binary>(s.pos, namedType("bool"), "==", std::move(read),
                                                 std::make_unique<ir::NullLit>(s.pos, s.target->type));
        auto node = std::make_unique<ir::If>(s.pos, std::move(test));
        if (!elementCheckOf(*s.target).empty() && !provedByRead(s, *write))
            node->thenBody.push_back(elementStore(s.pos, std::move(write), expr(*s.value)));
        else
            node->thenBody.push_back(makeAssign(s.pos, std::move(write), "=", expr(*s.value)));
        return node;
    }

    // P45 D15 (issue #113): "list" or "array" for a subscript of a built-in `List<T>`/`T[]` whose index the plugin's rules
    // must check; "" on a target whose own subscript throws, and for a user or bound indexer (its `get`/`set` checks).
    std::string elementCheckOf(const Expr& e) const {
        if (!checksElements_ || e.kind != ExprKind::Index || !e.lhs || e.args.size() != 1) return {};
        const TypeRef& recv = eff(*e.lhs);
        if (recv.kind != TypeRef::Kind::Named || indexerTypes_.count(recv.name)) return {};
        return recv.name == "List" ? "list" : recv.name == "Array" ? "array" : "";
    }
    // Can a value of this type never be null? A bare name that is not a declared type may be a type parameter, which a
    // caller can instantiate with a nullable type: then no.
    bool neverNull(const TypeRef& t) const {
        return !t.nullable && (t.kind != TypeRef::Kind::Named || !t.args.empty() || isPrimitiveTypeName(t.name) ||
                               neverNullNames_.count(t.name) != 0);
    }
    // A store into a list or array element, through the IndexAssign rule. `target` is the lowered element read. The rule
    // passes receiver, index and value in that order and checks after them, which is what C# does.
    static ir::StmtPtr elementStore(SourcePos pos, ir::ExprPtr target, ir::ExprPtr value) {
        auto& ix = static_cast<ir::Index&>(*target);
        auto ia = std::make_unique<ir::IndexAssign>(pos);
        ia->elementCheck = ix.elementCheck;
        ia->receiver = std::move(ix.receiver);
        ia->indices = std::move(ix.indices);
        ia->value = std::move(value);
        return ia;
    }

    // P42 S4: a write through an extern class's bound `operator fn set` (`$this[$0] = $1`, Python
    // `$this.__setitem__($0, $1)`) fills that template on every target. It used to take the user-indexer path,
    // which spells `b.set(i, v)` on TS/Python/PHP — on TS that is `Uint8Array.prototype.set`, a silent no-op or
    // a RangeError. A compound `b[i] op= v` is `set(i, get(i) op v)`, with the receiver and indices evaluated
    // once (hoistTargetParts, the compound rule). Null when the target is not such an element.
    ir::StmtPtr boundIndexWrite(const Stmt& s) {
        if (s.op == "??=" || !s.target || s.target->kind != ExprKind::Index || !s.target->lhs ||
            eff(*s.target->lhs).kind != TypeRef::Kind::Named)
            return nullptr;
        const BindingEntry* set = findIndexerBinding(eff(*s.target->lhs).name, "set");
        if (!set) return nullptr;
        const bool compound = s.op != "=";
        // P42 slice 2 review: a `simple` store template reads its receiver and index again AFTER the value has run
        // (TS: `($this[$0] = $1, ($0 >>> 0) < $this.length || …)`). On such an arm the parts an impure value could
        // change are evaluated into temps first, as on a value-first target, so the check tests the slot the
        // store used and the inline form survives.
        bool simpleArm = false;
        for (const auto& arm : *set->arms)
            if (arm.target == target_ && !arm.simpleCode.empty()) simpleArm = true;
        std::vector<const Expr*> hoisted = compound ? hoistTargetParts(s) : valueFirstHoist(s, simpleArm);
        auto b = std::make_unique<ir::Bound>(s.pos, namedType("unit"));
        b->receiver = expr(*s.target->lhs);
        for (const auto& a : s.target->args) b->args.push_back(expr(*a));
        ir::ExprPtr value;
        if (compound) {
            auto read = expr(*s.target); // the bound `get` (the Index case), over the same hoisted parts
            value = std::make_unique<ir::Binary>(s.pos, s.target->type, s.op.substr(0, s.op.size() - 1),
                                                 std::move(read), expr(*s.value));
        } else {
            value = expr(*s.value);
        }
        b->args.push_back(std::move(value));
        // Picked while the hoisted parts are still in evalOnce_: a temp is safe to read twice.
        std::vector<const Expr*> ast{s.target->lhs.get()};
        for (const auto& a : s.target->args) ast.push_back(a.get());
        ast.push_back(s.value.get());
        pickArm(*b, *set->arms, ast);
        markStoredThrough(*b->receiver);
        for (const Expr* p : hoisted) evalOnce_.erase(p);
        return std::make_unique<ir::ExprStmt>(s.pos, std::move(b));
    }

    // P45 D15 (#113): a compound target's read checked the index, so its store needs no second check — unless the value's
    // own code could shrink the list in between. Clears the check on `write` when it is proved.
    bool provedByRead(const Stmt& s, ir::Expr& write) const {
        if (!s.value || !rereadable(*s.value)) return false;
        static_cast<ir::Index&>(write).elementCheck.clear();
        return true;
    }

    ir::StmtPtr expandCompound(const Stmt& s) {
        std::vector<const Expr*> hoisted = hoistTargetParts(s);
        const Expr& t = *s.target;
        auto write = expr(t);
        auto read = expr(t);
        for (const Expr* p : hoisted) evalOnce_.erase(p);
        const std::string binOp = s.op.substr(0, s.op.size() - 1);
        auto b = std::make_unique<ir::Binary>(s.pos, t.type, binOp, std::move(read), expr(*s.value));
        // Review r4 #9: on a late-read target, a native `t op= v` reads t after v ran — it is kept expanded, and a
        // variable t is snapshotted (a field/static/element read is fetched in order).
        const bool valueImpure = s.value && !rereadable(*s.value);
        if (valueImpure) b->snapshotLhs = lateVariable(*b->lhs);
        const bool element = !elementCheckOf(t).empty(); // P45 D15 (#113)
        if (element && !provedByRead(s, *write)) return elementStore(s.pos, std::move(write), std::move(b));
        auto a = makeAssign(s.pos, std::move(write), "=", std::move(b));
        a->compoundOp = s.op;
        a->keepExpanded = element || (lateOperands_ && valueImpure); // folded back, `t op= v` would skip the read's check
        return a;
    }

    // P40 review r5 item 23: a plain `t = v` on a target that evaluates the value FIRST (BackendSpec::
    // assignValueFirst — Python, PHP) wrote the slot as the value left it: `xs[j] = incJ()` stored at the bumped
    // index, `d.v = swapD()` into the swapped object. When the value may have side effects, the target's receiver
    // and indices are evaluated into temps ahead of it (hoistTargetParts — the r4 compound/`??=` rule), in source
    // order. A pure value cannot observe the order, and a targetFirst target (C#, JS) is unchanged.
    // Only a part the value could change is hoisted: a name no call can rebind (`callStable`: a `let`, a parameter,
    // a `var` no lambda assigns) and the parts hoistTargetParts already treats as immune stay in place, so an
    // ordinary `xs[i] = f(i)` is emitted unchanged. `rereadsTarget` applies the same rule on a target-first
    // target, for a store whose template reads the target's parts again after the value (P42, boundIndexWrite).
    std::vector<const Expr*> valueFirstHoist(const Stmt& s, bool rereadsTarget = false) {
        if ((!assignValueFirst_ && !rereadsTarget) || !s.target || !s.value || rereadable(*s.value)) return {};
        if (s.target->kind != ExprKind::Member && s.target->kind != ExprKind::Index) return {};
        auto stable = [](const Expr* p) { return p && p->kind == ExprKind::Name && p->callStable; };
        bool any = false;
        if (s.target->lhs && !stable(s.target->lhs.get())) any = true;
        if (s.target->kind == ExprKind::Index)
            for (const auto& a : s.target->args) if (!stable(a.get())) any = true;
        if (!any) return {};
        return hoistTargetParts(s, stable);
    }

    // The receiver/index parts of a compound target that must be evaluated once into a temp (pushed to
    // pendingStmts_, recorded in evalOnce_ — the caller erases them after lowering its reads/writes).
    std::vector<const Expr*> hoistTargetParts(const Stmt& s, const std::function<bool(const Expr*)>& alsoImmune = {}) {
        const Expr& t = *s.target;
        std::vector<const Expr*> parts; // the target's receiver, then its indices — source evaluation order
        if ((t.kind == ExprKind::Member || t.kind == ExprKind::Index) && t.lhs) parts.push_back(t.lhs.get());
        if (t.kind == ExprKind::Index)
            for (const auto& a : t.args) parts.push_back(a.get());
        // P40 review r3 2(d): C# and JS evaluate the target's receiver and indices BEFORE the value; Python and
        // PHP evaluate an assignment's right side first. So when the value may have side effects (it could
        // rebind `G.cur` or bump an index variable), every part that could change is hoisted too — only
        // literals, `this` and type names (a static's owner) are immune.
        const bool valueImpure = s.value && !rereadable(*s.value);
        auto immune = [&](const Expr& p) {
            if (alsoImmune && alsoImmune(&p)) return true;
            switch (p.kind) {
                case ExprKind::IntLit: case ExprKind::FloatLit: case ExprKind::CharLit: case ExprKind::StringLit:
                case ExprKind::BoolLit: case ExprKind::NullLit: case ExprKind::This: case ExprKind::Super: return true;
                case ExprKind::Name: return typeNames_.count(p.text) > 0 || enumCases_.count(p.text) > 0;
                default: return false;
            }
        };
        std::vector<const Expr*> hoisted;
        for (const Expr* p : parts) {
            if (rereadable(*p) && !(valueImpure && !immune(*p))) continue;
            std::string name = "__c" + std::to_string(tmpCounter_++);
            pendingStmts_.push_back(std::make_unique<ir::Let>(p->pos, name, false, p->type, expr(*p)));
            evalOnce_[p] = name;
            hoisted.push_back(p);
        }
        return hoisted;
    }

    // P40 review r4 #9: on a target that reads a variable operand only when its operator runs (PHP's CV
    // operands), is this lowered left operand such a variable — a local, parameter or module value, under any
    // conversions (an identity cast prints bare)? Anything else is evaluated into a temporary in order.
    bool lateVariable(const ir::Expr& x) const {
        if (!lateOperands_) return false;
        const ir::Expr* p = &x;
        while (p->kind == ir::ExprKind::Cast && static_cast<const ir::Cast&>(*p).operand)
            p = static_cast<const ir::Cast&>(*p).operand.get();
        return p->kind == ir::ExprKind::Var;
    }

    std::vector<ir::StmtPtr> block(const std::vector<StmtPtr>& body) {
        std::vector<ir::StmtPtr> out;
        for (const auto& s : body) {
            auto st = stmt(*s);
            // Statements a lowering hoisted out of `s` (P37 B3 `is`-binding Lets) go first.
            for (auto& p : pendingStmts_) out.push_back(std::move(p));
            pendingStmts_.clear();
            if (st) out.push_back(std::move(st));
        }
        return out;
    }

    // P37 D Tier 2 — resolve a Meta query against the unit's recorded attribute attachments.
    ir::ExprPtr lowerMetaCall(const Expr& e) {
        const std::string& method = e.lhs->text;
        const std::string& tn = e.typeArgs[0].name;
        const std::string& an = e.typeArgs[1].name;
        const std::vector<AttrUse>* attrs = nullptr;
        if (method == "param") { // Meta.param<T, A>("method", "param")
            const std::string& mem = e.args.size() > 0 ? e.args[0]->text : std::string();
            const std::string& par = e.args.size() > 1 ? e.args[1]->text : std::string();
            auto paramAttrs = [&](const std::vector<Member>& ms) -> const std::vector<AttrUse>* {
                for (const auto& m : ms)
                    if (m.name == mem)
                        for (const auto& p : m.params)
                            if (p.name == par) return &p.attributes;
                return nullptr;
            };
            for (const auto& c : unit_->classes) if (c.name == tn) attrs = paramAttrs(c.members);
            for (const auto& r : unit_->records) if (r.name == tn && !attrs) attrs = paramAttrs(r.members);
        } else if (method == "member") {
            const std::string& mem = e.args.empty() ? std::string() : e.args[0]->text;
            auto memberAttrs = [&](const std::vector<Member>& ms) -> const std::vector<AttrUse>* {
                for (const auto& m : ms) if (m.name == mem) return &m.attributes;
                return nullptr;
            };
            for (const auto& c : unit_->classes) if (c.name == tn) attrs = memberAttrs(c.members);
            // P42 D10: a record's positional fields are members too (sema resolves them); they used to lower
            // to `null` because only the body members were searched.
            for (const auto& r : unit_->records) {
                if (r.name != tn || attrs) continue;
                for (const auto& f : r.fields) if (f.name == mem) attrs = &f.attributes;
                if (!attrs) attrs = memberAttrs(r.members);
            }
        } else {
            for (const auto& c : unit_->classes) if (c.name == tn) attrs = &c.attributes;
            for (const auto& r : unit_->records) if (r.name == tn) attrs = &r.attributes;
        }
        const AttrUse* use = nullptr;
        if (attrs)
            for (const auto& a : *attrs) if (a.name == an) use = &a;
        if (method == "has")
            return std::make_unique<ir::BoolLit>(e.pos, namedType("bool"), use != nullptr);
        if (!use) {
            TypeRef nt = namedType(an);
            nt.nullable = true;
            return std::make_unique<ir::NullLit>(e.pos, nt);
        }
        const RecordDecl* adecl = nullptr;
        for (const auto& r : unit_->records) if (r.name == an) adecl = &r;
        auto n = std::make_unique<ir::New>(e.pos, namedType(an), an);
        if (adecl) {
            for (std::size_t i = 0; i < adecl->fields.size(); ++i) {
                const Expr* v = nullptr;
                std::size_t positional = 0;
                for (const auto& arg : use->args) {
                    if (arg.name.empty()) {
                        if (positional == i) v = arg.value.get();
                        ++positional;
                    } else if (arg.name == adecl->fields[i].name) {
                        v = arg.value.get();
                    }
                }
                if (!v && adecl->fields[i].hasDefault) v = adecl->fields[i].defaultValue.get();
                if (v) n->args.push_back(expr(*v));
            }
        }
        return n;
    }

    // P37 B: `x as T` → ir::AsCast (checked conversion, null on failure). Targets whose guard
    // re-evaluates the operand (TS/Python/PHP) bind an inline temp when it isn't a simple variable.
    ir::ExprPtr makeAsCast(const Expr& e) {
        TypeRef nt = e.castType;
        nt.nullable = true;
        auto cast = std::make_unique<ir::AsCast>(e.pos, nt, expr(*e.lhs), e.castType);
        cast->operandIsSimple = e.lhs->kind == ExprKind::Name || e.lhs->kind == ExprKind::This;
        if (!cast->operandIsSimple) cast->tempName = "__as" + std::to_string(tmpCounter_++);
        return cast;
    }
    // P37 B3: lower an `if` condition, rewriting each bound `is` on the `&&` spine (see StmtKind::If).
    ir::ExprPtr lowerIfCond(const Expr& e) {
        if (e.kind == ExprKind::Binary && e.text == "&&") {
            auto b = std::make_unique<ir::Binary>(e.pos, namedType("bool"), "&&",
                                                  lowerIfCond(*e.lhs), lowerIfCond(*e.rhs));
            return b;
        }
        if (e.kind == ExprKind::Is && !e.text.empty()) {
            TypeRef nt = e.castType;
            nt.nullable = true;
            auto bindLet = std::make_unique<ir::Let>(e.pos, e.text, false, nt, makeAsCast(e));
            bindLet->scopedToNext = true; // P43 D4: Polyglot scopes it to the `if` below; it is emitted above it
            pendingStmts_.push_back(std::move(bindLet));
            return std::make_unique<ir::Binary>(e.pos, namedType("bool"), "!=",
                                                std::make_unique<ir::Var>(e.pos, nt, e.text),
                                                std::make_unique<ir::NullLit>(e.pos, TypeRef{}));
        }
        return expr(e);
    }
    std::vector<ir::StmtPtr> pendingStmts_; // hoisted by the CURRENT statement's lowering; flushed by block()

    // ---- P40 review r5 item 20: `recv?.m(args)` on a maybe-null receiver ----
    // The call itself is lowered by the ordinary paths (method, bound std member, extension, field value) with
    // its receiver read through `nsRecv_` — a binding evaluated once and proven present — so every kind of call
    // gets the same null-safe form, on every target, from existing IR (no new node, no plugin rule).
    std::unordered_map<const Expr*, std::string> nsRecv_;
    const Expr* nsActive_ = nullptr;
    ir::ExprPtr lowerCallWithRecv(const Expr& call, const std::string& binding) {
        const Expr* recv = call.lhs->lhs.get();
        const Expr* savedActive = nsActive_;
        nsRecv_[recv] = binding;
        nsActive_ = &call;
        auto body = expr(call);
        nsActive_ = savedActive;
        nsRecv_.erase(recv);
        return body;
    }
    // As a value: `match recv { null => null, v => (T?)call(v) }`, typed `T?` — the receiver is evaluated once
    // (every target's match binds it) and the present arm widens to the nullable so C#'s switch expression has
    // a natural type (the native→Option conversion's shape, SPEC §4.4).
    ir::ExprPtr nullSafeCallExpr(const Expr& e) {
        const Expr& recv = *e.lhs->lhs;
        std::string v = "__ns" + std::to_string(tmpCounter_++);
        auto m = std::make_unique<ir::Match>(e.pos, e.type, expr(recv));
        ir::MatchArm none;
        none.pattern.kind = ir::PatternKind::Literal;
        none.pattern.literal = std::make_unique<ir::NullLit>(e.pos, recv.type);
        none.body = std::make_unique<ir::NullLit>(e.pos, e.type);
        m->arms.push_back(std::move(none));
        ir::MatchArm some;
        some.pattern.kind = ir::PatternKind::Binding;
        some.pattern.binding = v;
        some.body = std::make_unique<ir::Cast>(e.pos, e.type, lowerCallWithRecv(e, v));
        m->arms.push_back(std::move(some));
        setHasCatchAll(*m);
        return m;
    }
    // As a statement (its value, if any, discarded): `if recv != null { call(recv) }` — a receiver that is not a
    // plain variable is evaluated once into a temp first. A match statement cannot hold a unit call on C#.
    std::vector<ir::StmtPtr> nullSafeCallStmts(const Expr& e) {
        std::vector<ir::StmtPtr> out;
        const Expr& recv = *e.lhs->lhs;
        auto r = expr(recv);
        std::string v;
        if (r->kind == ir::ExprKind::Var && !static_cast<const ir::Var&>(*r).liveModuleRead)
            v = static_cast<const ir::Var&>(*r).name;
        else {
            v = "__ns" + std::to_string(tmpCounter_++);
            out.push_back(std::make_unique<ir::Let>(recv.pos, v, false, recv.type, std::move(r)));
        }
        auto test = std::make_unique<ir::Binary>(e.pos, namedType("bool"), "!=",
                                                 std::make_unique<ir::Var>(e.pos, recv.type, v),
                                                 std::make_unique<ir::NullLit>(e.pos, recv.type));
        auto node = std::make_unique<ir::If>(e.pos, std::move(test));
        auto call = lowerCallWithRecv(e, v);
        const bool discard = !isStatementExpr(*call);
        auto es = std::make_unique<ir::ExprStmt>(e.pos, std::move(call));
        es->discard = discard;
        node->thenBody.push_back(std::move(es));
        out.push_back(std::move(node));
        return out;
    }
};

} // namespace

// #41 / P43 #96 (D4): Polyglot scopes lexically — an inner `let x` may shadow an outer one, and a nested `let x` may
// precede an outer `let x` — and a target whose own scoping differs gets its colliding binders renamed, by its
// manifest's `localScoping` (backend_spec.hpp):
//   * noShadow (C#): a nested local may not reuse a name declared ANYWHERE in an enclosing scope of the same method,
//     earlier or later (CS0136), so such a binder becomes `<name>__cs<N>`;
//   * function (Python, PHP): one scope per function, so a nested binder that shadows a binding still in scope would
//     overwrite it (and a Python `except … as e` deletes `e` afterwards); such a binder becomes `<name>__sh<N>`.
//     Sequential reuse (two sibling loops over `i`) is the same variable on these targets, and stays as written;
//   * lexical (TS): nothing beyond the escaping binders below.
// On every target, an escaping binder — a `use` variable, or an `is` binding hoisted above its `if` — is declared in
// the enclosing block while Polyglot scopes it to one statement; it is renamed (`escape`) when it shadows a live
// binding or, on a block-scoped target, when the block declares the name again.
// Every binder is covered: a `let` and its tuple names, a loop binding, a `use` and a `catch` variable, a match arm's
// pattern variables, a local function's name; every reference it binds follows, a call of a local function value
// (`Call.callee`) included. A lambda or local function starts a fresh declaration space (its own function on Python
// and PHP; C# 8 lets their parameters and locals shadow the enclosing method's, and Polyglot's C# needs C# 9), but
// references inside one still follow a rename made outside. Code without a collision is byte-identical; `__` is
// reserved to the compiler, so a new name never meets a user name. Runs after lowering, over the generic child walk
// (ir::forEachChild).
namespace {
struct ScopeLegalizer {
    struct Frame {
        std::unordered_map<std::string, int> declared;        // every name declared directly in this scope, counted
        std::unordered_map<std::string, std::string> active;  // name -> emitted name, for the binders passed so far
        bool root = false;                                     // a method, lambda or local-function parameter scope
    };
    explicit ScopeLegalizer(LocalScoping m) : mode(m), suffix(m == LocalScoping::NoShadow ? "__cs" : "__sh") {}
    LocalScoping mode;
    std::string suffix;
    std::vector<Frame> frames;
    int seq = 0;
    std::unordered_set<std::string> moduleValues; // top-level `let`/`const` names an escaping binder may shadow
    // P43 D16 (slice 14): per declaring module — its own values and the other modules' values its code reads. A value
    // of a module it never reads is no binding of its file, so it never renames the module's locals.
    std::map<std::string, std::unordered_set<std::string>> moduleValuesOf;

    static void readsIn(ir::ExprPtr& e, std::unordered_set<std::string>& out) {
        if (!e) return;
        if (e->kind == ir::ExprKind::Var)
            if (const auto& v = static_cast<const ir::Var&>(*e); v.declFile != 0) out.insert(declkey::strip(v.name));
        ir::forEachChild(*e, [&](ir::ExprPtr& c) { readsIn(c, out); }, [&](std::vector<ir::StmtPtr>& b) { readsIn(b, out); });
    }
    static void readsIn(std::vector<ir::StmtPtr>& body, std::unordered_set<std::string>& out) {
        for (auto& s : body)
            if (s)
                ir::forEachChild(*s, [&](ir::ExprPtr& c) { readsIn(c, out); },
                                 [&](std::vector<ir::StmtPtr>& b) { readsIn(b, out); });
    }
    static void readsIn(ir::Function& f, std::unordered_set<std::string>& out) {
        readsIn(f.body, out);
        readsIn(f.exprBody, out);
        for (auto& p : f.params) readsIn(p.defaultValue, out);
    }
    static void readsIn(ir::Method& mm, std::unordered_set<std::string>& out) {
        readsIn(mm.body, out);
        readsIn(mm.exprBody, out);
        readsIn(mm.setterBody, out);
        for (auto& p : mm.params) readsIn(p.defaultValue, out);
    }
    void enter(const std::string& origin) { moduleValues = moduleValuesOf[origin]; }

    void run(ir::Module& m) {
        // P43 D15: a module value's name is its declaration key; a local is printed beside its SOURCE name.
        for (auto& g : m.globals) {
            moduleValuesOf[g.originModule].insert(declkey::strip(g.name));
            readsIn(g.hoisted, moduleValuesOf[g.originModule]);
            readsIn(g.init, moduleValuesOf[g.originModule]);
        }
        for (auto& f : m.functions) readsIn(f, moduleValuesOf[f.originModule]);
        for (auto& f : m.extensions) readsIn(f, moduleValuesOf[f.originModule]);
        for (auto& r : m.records) for (auto& mm : r.methods) readsIn(mm, moduleValuesOf[r.originModule]);
        for (auto& c : m.classes) {
            auto& into = moduleValuesOf[c.originModule];
            for (auto& mm : c.methods) readsIn(mm, into);
            for (auto& p : c.initParams) readsIn(p.defaultValue, into);
            readsIn(c.superHoisted, into);
            for (auto& a : c.superArgs) readsIn(a, into);
            readsIn(c.initBody, into);
            for (auto& fl : c.fields) { readsIn(fl.hoisted, into); readsIn(fl.init, into); }
        }
        for (auto& f : m.functions)  { enter(f.originModule); function(f); }
        for (auto& f : m.extensions) { enter(f.originModule); function(f); }
        for (auto& r : m.records) { enter(r.originModule); for (auto& mm : r.methods) method(mm); }
        for (auto& c : m.classes) {
            enter(c.originModule);
            for (auto& mm : c.methods) method(mm);
            // The constructor: its parameters, then the base-call arguments and the body as one scope.
            top(names(c.initParams), [&] {
                Frame f;
                declaredIn(c.superHoisted, f.declared);
                declaredIn(c.initBody, f.declared);
                frames.push_back(std::move(f));
                walk(c.superHoisted);
                for (auto& a : c.superArgs) expr(a);
                walk(c.initBody);
                frames.pop_back();
            });
            // A field initializer declares no local, but a lambda in it may nest colliding ones.
            for (auto& fl : c.fields) top({}, [&] { block(fl.hoisted); expr(fl.init); });
        }
        for (auto& g : m.globals) { enter(g.originModule); top({}, [&] { block(g.hoisted); expr(g.init); }); }
    }

    static std::vector<std::string> names(const std::vector<ir::Param>& ps) {
        std::vector<std::string> out;
        for (const auto& p : ps) out.push_back(p.name);
        return out;
    }
    void function(ir::Function& f) {
        top(names(f.params), [&] {
            block(f.body);
            expr(f.exprBody);
        });
    }
    void method(ir::Method& mm) {
        top(names(mm.params), [&] {
            block(mm.body);
            expr(mm.exprBody);
        });
        if (!mm.setterBody.empty()) top({mm.setterParamName}, [&] { block(mm.setterBody); });
    }

    // One body: `<binding>__cs<N>` restarts per body (P41 D3, issue #76), so a body's text depends on its own source.
    template <class F> void top(const std::vector<std::string>& params, F&& inside) {
        seq = 0;
        rooted(params, inside);
    }
    // A parameter scope that starts a fresh declaration space (a method, a lambda, a local function).
    template <class F> void rooted(const std::vector<std::string>& params, F&& inside) {
        Frame f;
        f.root = true;
        for (const auto& p : params) {
            ++f.declared[p];
            f.active[p] = p;
        }
        frames.push_back(std::move(f));
        inside();
        frames.pop_back();
    }

    // Does `n` collide with an enclosing scope of the same declaration space — a name declared there at all
    // (noShadow), or one bound there and still in scope (function)?
    bool collides(const std::string& n) const {
        // Function-scoped: a local named like a module value makes the name local for the WHOLE function (Python
        // then fails a read of the module value elsewhere in it; PHP's `global $g` would be overwritten).
        if (mode == LocalScoping::Function && moduleValues.count(n)) return true;
        if (mode == LocalScoping::Lexical || frames.back().root) return false;
        for (std::size_t i = frames.size() - 1; i-- > 0;) {
            if (mode == LocalScoping::NoShadow ? frames[i].declared.count(n) != 0 : frames[i].active.count(n) != 0)
                return true;
            if (frames[i].root) break;
        }
        return false;
    }
    // Declares binder `n` in the current scope (from here on), returning its emitted name.
    std::string bind(const std::string& n) {
        if (n.empty() || n == "_") return n;
        std::string out = collides(n) ? n + suffix + std::to_string(seq++) : n;
        frames.back().active[n] = out;
        return out;
    }
    // The emitted name of the innermost binding of `n` in scope ("" when no local binds it).
    std::string resolve(const std::string& n) const {
        for (auto it = frames.rbegin(); it != frames.rend(); ++it)
            if (auto f = it->active.find(n); f != it->active.end()) return f->second;
        return std::string();
    }

    // The names a statement list declares in its own (emitted) block: its lets, local functions and `use`
    // variables (a `use` is emitted as `<decl> = init; try { … } finally { … }` in the enclosing block).
    static void declaredIn(const std::vector<ir::StmtPtr>& stmts, std::unordered_map<std::string, int>& out) {
        for (const auto& s : stmts) {
            if (s->kind == ir::StmtKind::Let) {
                const auto& l = static_cast<const ir::Let&>(*s);
                if (!l.name.empty()) ++out[l.name];
                for (const auto& t : l.tupleNames) ++out[t];
            } else if (s->kind == ir::StmtKind::LocalFunc) {
                ++out[static_cast<const ir::LocalFunc&>(*s).name];
            } else if (s->kind == ir::StmtKind::Use) {
                ++out[static_cast<const ir::Use&>(*s).binding];
            }
        }
    }
    // A statement list's own scope.
    void block(std::vector<ir::StmtPtr>& stmts) {
        Frame f;
        declaredIn(stmts, f.declared);
        frames.push_back(std::move(f));
        walk(stmts);
        frames.pop_back();
    }
    // The current frame's binding of a name, kept so an escaping binder's scope can end.
    struct Saved {
        std::string name;
        bool had = false;
        std::string prev;
    };
    Saved save(const std::string& n) const {
        const auto& a = frames.back().active;
        auto it = a.find(n);
        return Saved{n, it != a.end(), it != a.end() ? it->second : std::string()};
    }
    void restore(const Saved& sv) {
        auto& a = frames.back().active;
        if (sv.had) a[sv.name] = sv.prev;
        else a.erase(sv.name);
    }
    // The statements of the current frame, in order. An `is` binding hoisted above its `if` is in scope for that
    // one statement; its binding is taken back once the statement is walked.
    void walk(std::vector<ir::StmtPtr>& stmts) {
        std::vector<Saved> pending;
        for (auto& s : stmts) {
            if (s->kind == ir::StmtKind::Let && static_cast<ir::Let&>(*s).scopedToNext) {
                auto& l = static_cast<ir::Let&>(*s);
                expr(l.init);
                pending.push_back(save(l.name));
                l.name = escape(l.name);
                continue;
            }
            stmt(*s);
            for (auto it = pending.rbegin(); it != pending.rend(); ++it) restore(*it);
            pending.clear();
        }
        for (auto it = pending.rbegin(); it != pending.rend(); ++it) restore(*it);
    }
    // P43 D4: an escaping binder — a `use` variable, or an `is` binding hoisted above its `if` — is scoped by
    // Polyglot to one statement but declared by every target in the enclosing block, where it stays live after that
    // statement. So on EVERY target it is renamed when it shadows a binding in scope (the shadowed one may be read
    // after the statement and would then read this one; function-scoped, it would be overwritten), and on a
    // block-scoped target also when the block declares the name again (a redeclaration: TS SyntaxError, C# CS0128),
    // besides the target's own rule (noShadow: CS0136).
    std::string escape(const std::string& n) {
        if (n.empty() || n == "_") return n;
        const auto& d = frames.back().declared;
        auto dc = d.find(n);
        const bool twice = mode != LocalScoping::Function && dc != d.end() && dc->second > 1;
        const bool clash = !resolve(n).empty() || moduleValues.count(n) != 0 || twice || collides(n);
        std::string out = clash ? n + suffix + std::to_string(seq++) : n;
        frames.back().active[n] = out;
        return out;
    }
    // A scope that binds `binders` (a loop binding, a `use` or `catch` variable, a match arm's pattern variables)
    // around what `inside` walks; each binder is renamed in place when it collides.
    template <class F> void binderScope(const std::vector<std::string*>& binders, F&& inside) {
        Frame f;
        for (const std::string* b : binders) if (!b->empty()) ++f.declared[*b];
        frames.push_back(std::move(f));
        for (std::string* b : binders) *b = bind(*b);
        inside();
        frames.pop_back();
    }

    void stmt(ir::Stmt& s) {
        using K = ir::StmtKind;
        switch (s.kind) {
            case K::Let: {
                auto& l = static_cast<ir::Let&>(s);
                expr(l.init); // the initializer reads the enclosing binding (`let x = x + 1`)
                l.name = bind(l.name);
                for (auto& t : l.tupleNames) t = bind(t);
                return;
            }
            case K::If: {
                auto& i = static_cast<ir::If&>(s);
                expr(i.cond);
                block(i.thenBody);
                block(i.elseBody);
                return;
            }
            case K::While: {
                auto& w = static_cast<ir::While&>(s);
                expr(w.cond);
                block(w.body);
                return;
            }
            case K::For: {
                auto& f = static_cast<ir::For&>(s);
                expr(f.rangeStart); // evaluated outside the binding
                expr(f.rangeEnd);
                expr(f.iterable);
                std::vector<std::string*> bs;
                if (f.tupleBindings.empty()) bs.push_back(&f.binding);
                for (auto& t : f.tupleBindings) bs.push_back(&t);
                binderScope(bs, [&] { block(f.body); });
                return;
            }
            case K::Use: { // an escaping binder: declared in this block, in Polyglot scope for the body only
                auto& u = static_cast<ir::Use&>(s);
                expr(u.init);
                const Saved sv = save(u.binding);
                u.binding = escape(u.binding);
                block(u.body);
                restore(sv);
                return;
            }
            case K::Try: {
                auto& t = static_cast<ir::Try&>(s);
                block(t.body);
                for (auto& c : t.catches) binderScope({&c.binding}, [&] { expr(c.guard); block(c.body); });
                block(t.finallyBody);
                return;
            }
            case K::LocalFunc: {
                auto& lf = static_cast<ir::LocalFunc&>(s);
                lf.name = bind(lf.name);
                for (auto& n : lf.nonlocals) if (std::string r = resolve(n); !r.empty()) n = r;
                rooted(names(lf.params), [&] { block(lf.body); });
                return;
            }
            default:
                ir::forEachChild(s, [&](ir::ExprPtr& x) { expr(x); }, [&](std::vector<ir::StmtPtr>& b) { block(b); });
                return;
        }
    }

    void expr(ir::ExprPtr& e) {
        if (!e) return;
        using K = ir::ExprKind;
        switch (e->kind) {
            case K::Var: {
                auto& v = static_cast<ir::Var&>(*e);
                if (std::string r = resolve(v.name); !r.empty()) v.name = r;
                return;
            }
            case K::Call: {
                // A call of a local function value names the local (`f(3)` with `let f = …`); a free function or a
                // method is not bound by any local frame, so `resolve` leaves it alone.
                auto& c = static_cast<ir::Call&>(*e);
                if (!c.isFree && !c.calleeExpr && !c.callee.empty())
                    if (std::string r = resolve(c.callee); !r.empty() && r != c.callee) {
                        for (std::string* n : {&c.mangledCallee, &c.linkCallee})
                            if (*n == c.callee) *n = r;
                        c.callee = r;
                    }
                break; // and its arguments
            }
            case K::Lambda: {
                auto& l = static_cast<ir::Lambda&>(*e);
                rooted(names(l.params), [&] {
                    if (l.exprBodied) expr(l.body);
                    else block(l.block);
                });
                return;
            }
            case K::Match: {
                auto& m = static_cast<ir::Match&>(*e);
                expr(m.scrutinee);
                for (auto& arm : m.arms) {
                    std::vector<std::string*> bs;
                    if (!arm.pattern.binding.empty()) bs.push_back(&arm.pattern.binding);
                    for (auto& b : arm.pattern.binders) if (!b.binding.empty()) bs.push_back(&b.binding);
                    binderScope(bs, [&] {
                        expr(arm.pattern.literal);
                        for (auto& b : arm.pattern.binders) expr(b.literal);
                        expr(arm.guard);
                        expr(arm.body);
                    });
                }
                return;
            }
            default: break;
        }
        ir::forEachChild(*e, [&](ir::ExprPtr& x) { expr(x); }, [&](std::vector<ir::StmtPtr>& b) { block(b); });
    }
};
} // namespace

ir::Module lower(const CompilationUnit& unit, const std::string& target) {
    Lowerer lowerer(unit, target);
    ir::Module m = lowerer.run(unit);
    // Target-trait passes gate on PLUGIN FLAGS, never target names (the Core cannot know what
    // languages exist): scope legalization for targets that forbid shadowed nested locals (#41,
    // CS0136-class rules), and block-lambda hoisting for expression-only-lambda targets.
    const Backend* b = findBackend(target);
    if (b) { ScopeLegalizer sl(b->localScoping()); sl.run(m); } // every target: `use`/`is` binders escape (P43 D4)
    analyzeCaptures(m); // P25 §4.18: classify closure captures + stamp cell decisions onto the IR
    if (b && b->expressionOnlyLambdas()) hoistBlockLambdas(m);
    return m;
}

} // namespace mintplayer::polyglot
