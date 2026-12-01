#pragma once

#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "mintplayer/polyglot/backend_engine.hpp"
#include "mintplayer/polyglot/backend_spec.hpp"
#include "mintplayer/polyglot/ir.hpp"

// Shared walk machinery for the hand-written backends — the seed of the P9 `SpecEmitter` engine (see
// docs/design/backend-spec.md). It owns the byte-identical output buffer + indentation state and the
// statement dispatch whose spelling is the same across C# and TS; everything target-specific is reached
// through the pure-virtual hooks the concrete emitters override. As later P9 slices lift more shared
// structure up here, the two emitters shrink toward `{spec data + a handful of hooks}`.
//
// Implementation in emitter_base.cpp (this repo keeps logic in .cpp; headers stay declaration-only).

namespace mintplayer::polyglot {

// BlockStyle now lives in backend_spec.hpp — it is per-target Spec data (see BackendSpec::blockStyle).

// P40 review A6 — the receiver parenthesization rule (see BackendSpec::wrapAtomRecvPrimary): true unless `c`
// is emitted as a primary expression on this target. Shared by rule `recv` operands and bound FFI templates.
const char* exprKindName(ir::ExprKind k);
bool boundTemplateIsAtomic(const BackendSpec& spec, const ir::Bound& b);
bool receiverNeedsParens(const BackendSpec& spec, const ir::Expr& c);
// Lexically a primary expression (identifier chars, brackets, member/scope punctuation only) — see .cpp.
bool textIsPrimary(const std::string& t);
// P44 D8: lexically a reference a type checker can narrow (`a.b`, `this.c?.d`, `xs[0]`, `x!.y`), not a call or a
// literal — see .cpp.
bool textIsReference(const std::string& t);

// The shared EvalContext over an ir::Expr + a BackendSpec — the seam that plugs the P18 rule interpreter
// into the real IR. Everything target-INDEPENDENT lives here: the path->IR mapping (`node.lhs`,
// `node.args.<i>`, `node.fields.<i>.name`, `spec.delimited.…`, …), the binary-operand precedence policy
// for `side:"l"/"r"`, and the spec-driven builtins (intSuffix / literal / quoted / opSpelling). A concrete
// backend subclasses with only what genuinely differs per target: extra scalar reads (semantic predicates
// its rules test), its own builtins (keyword escaping, type rendering, numeric faithfulness), and its
// atom-wrapping policy (which `recv`/`unary` children need parens).
class IrExprCtx : public engine::EvalContext {
public:
    using EmitFn = std::function<std::string(const ir::Expr&)>;
    using InlineFn = std::function<std::string(const std::vector<ir::StmtPtr>&)>;
    // `fresh` / `requires` plug the emitter's per-run state in: the single-eval temp counter a
    // `{"fresh":…}` rule mints from, and the prelude-key set a `{"fn":"require"}` read records into.
    // Backends without the machinery pass nothing.
    IrExprCtx(const ir::Expr& e, const BackendSpec& spec, EmitFn emit, InlineFn inlineBlock = {},
              int* fresh = nullptr, std::unordered_set<std::string>* preludeKeys = nullptr)
        : e_(e), spec_(spec), emit_(std::move(emit)), inline_(std::move(inlineBlock)),
          fresh_(fresh), requires_(preludeKeys) {}

    std::string get(const std::string& path) const override;
    bool has(const std::string& path) const override { return !get(path).empty(); }
    std::string emitChild(const std::string& path, const std::string& side) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    std::string freshName(const std::string& prefix) const override {
        return fresh_ ? prefix + std::to_string((*fresh_)++) : std::string();
    }
    void requirePrelude(const std::string& key) const override { if (requires_) requires_->insert(key); }
    // {"type":path}: resolve the TypeRef the path names, render it via the backend's (rule-driven) type
    // renderer. The shared part is path->TypeRef; the rendering is the per-target renderTypeRef.
    std::string renderType(const std::string& path) const override;

protected:
    virtual std::string targetGet(const std::string& /*path*/) const { return ""; } // per-target scalar reads
    virtual std::string targetBuiltin(const std::string& /*name*/,
                                      const std::vector<std::string>& /*args*/) const { return ""; }
    // "recv"/"unary" parenthesization, driven by the spec's wrapAtom kind-sets (P19 slice 6 — was a
    // per-target virtual; the policy is data).
    bool wrapAtom(const ir::Expr& child, const std::string& side) const;
    virtual std::string renderTypeRef(const TypeRef& t) const = 0;                   // the target's type renderer

    // The child ir::Expr a rule path names (`node.lhs`, indexed `node.args.<i>`, …); nullptr when the
    // path doesn't name a child of this node kind.
    const ir::Expr* childExpr(const std::string& path) const;
    // The TypeRef a rule path names (`node.type`, `node.params.<i>.type`); nullptr when it names none.
    const TypeRef* typeRefAt(const std::string& path) const;
    // The kind-dispatched `node.typeArgs` list (New construction / MakeCase result / Match scrutinee args).
    const std::vector<TypeRef>* nodeTypeArgs() const;

    const ir::Expr& e_;
    const BackendSpec& spec_;
    EmitFn emit_;
    InlineFn inline_;
    int* fresh_ = nullptr;                                 // the emitter's temp counter (may be null)
    std::unordered_set<std::string>* requires_ = nullptr;  // the emitter's prelude keys (may be null)
};

// The decl-scoped context a DECLARATION rule evaluates against: path reads over one IR declaration
// (`decl.name`, `decl.cases.<i>.value`, …) plus the statement lists a `{"stmts":path}` rule renders.
// Backends subclass per declaration kind; target-independent decls (Enum) share one context.
class IrDeclCtx : public engine::EvalContext {
public:
    std::string get(const std::string&) const override { return ""; }
    bool has(const std::string& path) const override { return !get(path).empty(); }
    std::string emitChild(const std::string&, const std::string&) const override { return ""; }
    std::string builtin(const std::string&, const std::vector<std::string>&) const override { return ""; }
    // The ir statement list a `{"stmts":path}` decl rule renders; nullptr when the path names none.
    virtual const std::vector<ir::StmtPtr>* stmtList(const std::string&) const { return nullptr; }
    // The fresh root context a `{"mapMembers":path,"rule":name}` element runs its rule against (a member
    // is a full declaration of its own — a record's methods); nullptr when the path names no member list.
    virtual std::unique_ptr<IrDeclCtx> memberCtx(const std::string& /*path*/, std::size_t /*index*/) const {
        return nullptr;
    }
    // P38/issue #69: where this declaration was written in the `.pg`, for origin emission. Default =
    // unstamped (fileId 0) = "no known origin", which renders as a hidden directive. Only declarations
    // whose emitted code can actually EXECUTE need to answer — a method (its body's opening brace is where
    // Roslyn hangs the method-entry sequence point) and a field/global with an initializer (which is IL in
    // the constructor). A bare signature or type header emits no IL, so a position there would buy nothing.
    virtual SourcePos declPos() const { return {}; }
};

class DeclHooks;

// Shared decl context for enums — pure name/value data, identical for every target (hooks only for the
// keyword-escaping `ident` builtin its name holes go through).
class EnumDeclCtx : public IrDeclCtx {
public:
    EnumDeclCtx(const ir::Enum& e, const DeclHooks& hooks) : e_(e), hooks_(hooks) {}
    std::string get(const std::string& path) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    void requirePrelude(const std::string& key) const override; // r6 #10: forwards to the hooks

private:
    const ir::Enum& e_;
    const DeclHooks& hooks_;
};

// The per-target hooks a declaration context reads through — ONE instance per backend serves every decl
// kind (type rendering, keyword escaping, the generics/bounds spellings). These are the declaration
// layer's fixed builtins; the shapes around them are rule data.
class DeclHooks {
public:
    // Takes the spec ACCESSOR, not the spec: hooks constructed as globals at static init must not load
    // the spec eagerly (a real CLI abort once raced other TUs' dynamic init); a runtime-loaded plugin's
    // accessor instead closes over its own instance data.
    using SpecFn = std::function<const BackendSpec&()>;
    explicit DeclHooks(SpecFn spec) : specFn_(spec) {}
    virtual ~DeclHooks() = default;
    virtual std::string renderTypeRef(const TypeRef& t) const = 0;
    // Identifier repair reads the spec's `identifiers` block (keyword escape / emitted-name mangle) —
    // generic catalog entries, not per-backend code (P19 slice 6).
    // P40 review r6 #10: where every declaration-side context's `require` lands (the owning emitter's prelude
    // keys). The decl contexts forward to it; the default records nothing.
    virtual void requirePrelude(const std::string& /*key*/) const {}
    // P41 D2/D3 (issue #76): a declaration context is about to emit the code of a BODY node (ir.hpp BODY NODES)
    // whose lowering minted `tempsUsed` temps. The owning emitter seeds its per-body counters from it — the
    // `fresh` temps continue the body's own sequence (one allocator per body), the bound-template `$tmp` and
    // do-while counters restart. The default (a hooks object with no emitter) does nothing.
    virtual void beginBody(int /*tempsUsed*/) const {}
    std::string ident(const std::string& n) const { return specIdent(specFn_(), n); }
    std::string identType(const std::string& n) const { return specIdentType(specFn_(), n); } // review r5
    std::string mangle(const std::string& n) const { return specMangle(specFn_(), n); }
    // Free-function-position collision repair (PHP builtins); no-op where the spec declares no `fnBuiltins`.
    std::string identFn(const std::string& n) const { return specIdentFn(specFn_(), n); }
    // A named `tables` row (P40 B2: `baseRootMembers`); "" when absent.
    std::string table(const std::string& t, const std::string& k) const { return specTable(specFn_(), t, k); }
    // Generic-parameter spelling, driven by the spec's `generics` strategy (inline bounds / trailing
    // where-clauses / none) with marker-bound erasure (INumber). Bound types render through renderTypeRef.
    std::string generics(const std::vector<ir::GenericParam>& gs) const;
    std::string where(const std::vector<ir::GenericParam>& gs) const;

protected:
    SpecFn specFn_;
};

// Shared decl context for unions: name/case/field reads; `generics`/`ident` builtins + field types go
// through the hooks. (A union's case records reuse the union's generic params, so `{"fn":"generics"}` is
// scope-independent — it always spells the union's list.)
class UnionDeclCtx : public IrDeclCtx {
public:
    UnionDeclCtx(const ir::Union& u, const DeclHooks& hooks) : u_(u), hooks_(hooks) {}
    std::string get(const std::string& path) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    void requirePrelude(const std::string& key) const override; // r6 #10: forwards to the hooks
    std::string renderType(const std::string& path) const override;

private:
    const ir::Union& u_;
    const DeclHooks& hooks_;
};

// Shared decl context for interfaces: name/method/param reads; base/return/param types render through the
// hooks. `generics` spells the interface's list with no args, a method's with the method index as its arg
// (`{"fn":"generics","args":[{"get":"item.#"}]}`); `where` spells the interface's bounds. A param default
// re-enters the expression walk via `{"emit":"item.default"}`.
class InterfaceDeclCtx : public IrDeclCtx {
public:
    using EmitFn = std::function<std::string(const ir::Expr&)>;
    InterfaceDeclCtx(const ir::Interface& it, const DeclHooks& hooks, EmitFn emit)
        : it_(it), hooks_(hooks), emit_(std::move(emit)) {}
    std::string get(const std::string& path) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    void requirePrelude(const std::string& key) const override; // r6 #10: forwards to the hooks
    std::string renderType(const std::string& path) const override;
    std::string emitChild(const std::string& path, const std::string& side) const override;

private:
    const ir::Interface& it_;
    const DeclHooks& hooks_;
    EmitFn emit_;
};

// Shared decl context for one record/class member: kind/name/flag/param reads; return/param types render
// through the hooks; `generics`/`where` spell the METHOD's own list; the expression body and param
// defaults re-enter the expression walk; `{"stmts":"decl.body"}` renders the block body. `decl.owner` is
// the containing type's name (the C# operator shape needs it for its `(Owner lhs, …)` first operand).
class MethodDeclCtx : public IrDeclCtx {
public:
    using EmitFn = std::function<std::string(const ir::Expr&)>;
    MethodDeclCtx(const ir::Method& m, std::string owner, bool ownerIsPrelude, const DeclHooks& hooks, EmitFn emit)
        : m_(m), owner_(std::move(owner)), ownerIsPrelude_(ownerIsPrelude), hooks_(hooks), emit_(std::move(emit)) {
        hooks_.beginBody(m_.tempsUsed); // P41 D2: a member's rule emits exactly this one body (params' defaults + bodies)
    }
    SourcePos declPos() const override { return m_.pos; } // P38: the method-entry attribution point
    std::string get(const std::string& path) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    void requirePrelude(const std::string& key) const override; // r6 #10: forwards to the hooks
    std::string renderType(const std::string& path) const override;
    std::string emitChild(const std::string& path, const std::string& side) const override;
    const std::vector<ir::StmtPtr>* stmtList(const std::string& path) const override;

private:
    const ir::Method& m_;
    std::string owner_;
    bool ownerIsPrelude_ = false; // P40 §0: `decl.isPrelude` of a member is its owning type's
    const DeclHooks& hooks_;
    EmitFn emit_;
};

// Shared decl context for records: name/field/base reads; field/base types render through the hooks;
// `generics`/`where`/`ident` spell through the hooks; methods run via `{"mapMembers":"decl.methods",
// "rule":"MethodDecl"}` (memberCtx mints a MethodDeclCtx per method). `isRecordType` is the one module
// fact a record rule reads (`decl.fields.<i>.typeIsRecord` — TS structural-equals dispatch); backends
// without the need pass nothing and the path answers "false".
class RecordDeclCtx : public IrDeclCtx {
public:
    using EmitFn = std::function<std::string(const ir::Expr&)>;
    using TypePred = std::function<bool(const TypeRef&)>;
    RecordDeclCtx(const ir::Record& r, const DeclHooks& hooks, EmitFn emit, TypePred isRecordType = {})
        : r_(r), hooks_(hooks), emit_(std::move(emit)), isRecord_(std::move(isRecordType)) {}
    std::string get(const std::string& path) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    void requirePrelude(const std::string& key) const override; // r6 #10: forwards to the hooks
    std::string renderType(const std::string& path) const override;
    std::unique_ptr<IrDeclCtx> memberCtx(const std::string& path, std::size_t index) const override;

private:
    const ir::Record& r_;
    const DeclHooks& hooks_;
    EmitFn emit_;
    TypePred isRecord_;
};

// Shared decl context for classes: name/base/field/ctor reads; types render through the hooks; methods
// run via `mapMembers` (memberCtx mints MethodDeclCtxs). Beyond the raw lists it precomputes the derived
// views class rules need (the data-DSL has no filtered map): `decl.staticInitFields`/`decl.instanceInitFields`
// (fields with an initializer, split by static — Python's class-attribute/`__init__` split), and the TS
// extends/implements split (`decl.extBase` = the last non-interface base, `decl.ifaceBases` = the interface
// bases, driven by the `isInterface` predicate — backends without the split pass nothing). `decl.needsCtor`
// = hasInit OR any instance field initializer (Python synthesizes `__init__` for field inits).
class ClassDeclCtx : public IrDeclCtx {
public:
    using EmitFn = std::function<std::string(const ir::Expr&)>;
    using TypePred = std::function<bool(const TypeRef&)>;
    ClassDeclCtx(const ir::Class& c, const DeclHooks& hooks, EmitFn emit, TypePred isInterface = {});
    std::string get(const std::string& path) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    void requirePrelude(const std::string& key) const override; // r6 #10: forwards to the hooks
    std::string renderType(const std::string& path) const override;
    std::string emitChild(const std::string& path, const std::string& side) const override;
    const std::vector<ir::StmtPtr>* stmtList(const std::string& path) const override;
    std::unique_ptr<IrDeclCtx> memberCtx(const std::string& path, std::size_t index) const override;

private:
    const ir::Class& c_;
    const DeclHooks& hooks_;
    EmitFn emit_;
    std::vector<std::size_t> staticInit_, instanceInit_; // field indices with an initializer, by static-ness
    // review r5 #7: instance fields whose initializer is not a literal, in a class whose base has a constructor —
    // a target that runs field initializers BEFORE the base constructor (C#) assigns them after it instead.
    std::vector<std::size_t> deferInit_;
    std::vector<std::size_t> ifaceBases_;                // base indices the predicate calls interfaces
    int extBase_ = -1;                                   // the last non-interface base index (-1 = none)
    // P42: the hoisted-def lists (ClassField::hoisted, Class::superHoisted) the rule has emitted — an initializer
    // whose list is non-empty and was not emitted first is an internal error, never an empty lambda.
    mutable std::unordered_set<const void*> hoistedEmitted_;
};

// Shared decl context for one top-level function or extension (both are ir::Function): name/flag/param
// reads; types through the hooks; the expression body / param defaults re-enter the expression walk.
// `decl.emitName` = mangledName-or-name (what Python defs); `decl.paramsTail` is the params-after-the-
// receiver view the C# extension shape needs (`(this T self, <tail>)`).
class FnDeclCtx : public IrDeclCtx {
public:
    using EmitFn = std::function<std::string(const ir::Expr&)>;
    FnDeclCtx(const ir::Function& f, const DeclHooks& hooks, EmitFn emit)
        : f_(f), hooks_(hooks), emit_(std::move(emit)) {
        hooks_.beginBody(f_.tempsUsed); // P41 D2: a function's rule emits exactly this one body (params' defaults + body)
    }
    SourcePos declPos() const override { return f_.pos; } // P38: the function-entry attribution point
    std::string get(const std::string& path) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    void requirePrelude(const std::string& key) const override; // r6 #10: forwards to the hooks
    std::string renderType(const std::string& path) const override;
    std::string emitChild(const std::string& path, const std::string& side) const override;
    const std::vector<ir::StmtPtr>* stmtList(const std::string& path) const override;

private:
    const ir::Function& f_;
    const DeclHooks& hooks_;
    EmitFn emit_;
};

// The module-scoped ROOT context the per-target "Program" scaffold rule runs against: list counts +
// `mapMembers` fan-out into every declaration kind's ctx, the globals list, and the entry-point facts.
// `module.functions` is the TARGET-FILTERED view (an `actual(other)` fn is invisible); the entry scan is
// unfiltered (matches the old drivers). The two module-fact predicates thread through to the record/class
// member contexts.
class ModuleDeclCtx : public IrDeclCtx {
public:
    using EmitFn = std::function<std::string(const ir::Expr&)>;
    using TypePred = std::function<bool(const TypeRef&)>;
    ModuleDeclCtx(const ir::Module& m, const DeclHooks& hooks, EmitFn emit, const std::string& target,
                  TypePred isRecordType = {}, TypePred isInterface = {});
    std::string get(const std::string& path) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    void requirePrelude(const std::string& key) const override; // r6 #10: forwards to the hooks
    std::string renderType(const std::string& path) const override;
    std::string emitChild(const std::string& path, const std::string& side) const override;
    const std::vector<ir::StmtPtr>* stmtList(const std::string& path) const override; // P42: a global's hoisted defs
    std::unique_ptr<IrDeclCtx> memberCtx(const std::string& path, std::size_t index) const override;

private:
    mutable std::unordered_set<const void*> hoistedEmitted_; // P42: see ClassDeclCtx::hoistedEmitted_
    const ir::Module& m_;
    const DeclHooks& hooks_;
    EmitFn emit_;
    TypePred isRecord_, isInterface_;
    std::vector<std::size_t> fns_; // actualTarget-filtered function indices
    int entry_ = -1;               // first isEntry function (unfiltered), -1 = none
    std::vector<ir::DeclRef> order_; // review r4 #7: `module.order` (ir::declarationOrder over this view)
};

// The statement-scoped context a per-kind STATEMENT rule evaluates against (`stmt.*` reads — the For
// fields today; Try lands with its own reads). Child expressions re-enter the expression walk; the body
// statement lists feed `{"stmts":…}`; bindings spell raw or through `ident` as the rule decides.
class StmtCtx : public IrDeclCtx {
public:
    using EmitFn = std::function<std::string(const ir::Expr&)>;
    StmtCtx(const ir::Stmt& s, const DeclHooks& hooks, EmitFn emit)
        : s_(s), hooks_(hooks), emit_(std::move(emit)) {}
    std::string get(const std::string& path) const override;
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    void requirePrelude(const std::string& key) const override; // r6 #10: forwards to the hooks
    std::string renderType(const std::string& path) const override;
    std::string emitChild(const std::string& path, const std::string& side) const override;
    const std::vector<ir::StmtPtr>* stmtList(const std::string& path) const override;

private:
    const ir::Stmt& s_;
    const DeclHooks& hooks_;
    EmitFn emit_;
};

// The type-scoped context the "Type" rule evaluates against: shared TypeRef reads (`type.kind`/`.name`/
// `.nullable`/`.scalar`/`.args.count`/`.returnsUnit`…) + child-type recursion (`type.args.<i>`, `type.base`,
// `type.ret` re-enter the target's renderer). Per-target: extra predicates (`type.isValueType`), the extern
// type-template selection, and the recursion target. `substExtern` (the `$0`/`$1` substitution into an
// `extern class`'s declared spelling) is a fixed builtin implemented here over the virtuals.
class TypeRefCtx : public engine::EvalContext {
public:
    TypeRefCtx(const TypeRef& t, const BackendSpec& spec) : t_(t), spec_(spec) {
        if (t_.nullable) { base_ = t_; base_.nullable = false; }
    }

    std::string get(const std::string& path) const override;
    bool has(const std::string& path) const override { return !get(path).empty(); }
    std::string emitChild(const std::string&, const std::string&) const override { return ""; } // no expr children
    std::string builtin(const std::string& name, const std::vector<std::string>& args) const override;
    std::string renderType(const std::string& path) const override;

protected:
    virtual std::string targetGet(const std::string& /*path*/) const { return ""; }
    virtual std::string externTemplate() const { return ""; }        // the extern-class spelling, "" if none
    virtual std::string renderTypeRef(const TypeRef& t) const = 0;   // recursion -> the target's renderer

    const TypeRef& t_;
    const BackendSpec& spec_;
    TypeRef base_; // the nullable-stripped copy `type.base` recurses into (valid only when t_.nullable)
};

class EmitterBase {
protected:
    std::string out_;
    int indent_ = 0;
    int doWhileSeq_ = 0; // fresh-name counter for the Python do-while emulation flag (#39a)
    int boundTmpSeq_ = 0; // P40 slice 7: per-expansion unique names for a binding template's `$tmp` token

    // ---- P40 §0: prelude placement -------------------------------------------------------------------
    // The Program rule's `{"fn":"preludeSlot"}` marker records WHERE the manifest preludes go; they are
    // spliced in there after the walk (only then is the set of required keys known). The loader guarantees
    // exactly one unconditional marker, so `slotHit_` false only happens for a rule run outside emit().
    // Optional marker args: [open, close] — literal text wrapped around the preludes when any are emitted
    // (C# puts them in a file-local `file static class __PgRt`).
    bool slotHit_ = false;
    std::size_t slotOffset_ = 0; // byte offset into out_
    int slotLine_ = 0;           // outLine_ at the marker (origin records past it shift down)
    std::string slotOpen_, slotClose_;

    // ---- P38/issue #69: origin tracking -------------------------------------------------------------
    // Off unless the build asked for it AND the target's manifest declares an `originMapping`; when off,
    // every field here is inert and `line()` is byte-for-byte what it always was.
    //
    // The rule is that EVERY emitted line carries an origin: a positioned directive where the origin is
    // known, a hidden one everywhere else (braces, scaffolding, blank separators, std helpers). Emitting
    // one only when the source line CHANGES is not merely imprecise — the following lines then drift onto
    // unrelated `.pg` lines and get reported as covered, silently inflating the number.
    const OriginMapping* origin_ = nullptr;      // the target's declared mapping (null = record nothing)
    const std::vector<std::string>* sourceFiles_ = nullptr; // fileId -> path (index 0 = unknown)
    std::string originBaseDir_; // P40 B7: ir::Module::originBaseDir of the module being emitted ("" = absolute)
    SourcePos curPos_{};        // origin of the construct currently being emitted
    bool posValid_ = false;     // false => this line has no known origin => hidden
    // Set while composing text that is NOT a fresh output line. `inlineBlock` flattens a statement body's
    // newlines into spaces inside a scratch buffer, so a directive emitted there would be spliced INTO a
    // line rather than between two, breaking compilation. Suppression is mandatory, not cosmetic.
    bool suppressDirectives_ = false;
    // (outputLine, pos) for every emitted line whose origin is known — the source-map sink's raw material.
    // Recorded for any style; only the sidecar writer consumes it. The line numbers are PHYSICAL lines of
    // the emitted file: directive lines are counted too (see emitOriginDirective), so the records stay
    // accurate even for a target that emitted directives above them.
    std::vector<std::pair<int, SourcePos>> originRecords_;
    int outLine_ = 0;           // count of physical lines appended to out_, directives included

    bool recordingOrigins() const { return origin_ != nullptr && !suppressDirectives_; }
    // Resolve a position to an on-disk path, or "" when it has none — an unstamped position (fileId 0) or
    // a logical module name like "std.io", which names a real `.pg` the consumer does not have on disk.
    // Both mean "no resolvable origin", which is exactly the hidden case.
    std::string originPathFor(const SourcePos& p) const;
    // Write one origin directive for the line that is about to be emitted (directive styles only).
    void emitOriginDirective();
    // RAII: emit `s` as scaffolding with no origin of its own.
    struct HiddenScope {
        EmitterBase& e;
        bool saved;
        explicit HiddenScope(EmitterBase& em) : e(em), saved(em.posValid_) { e.posValid_ = false; }
        ~HiddenScope() { e.posValid_ = saved; }
    };
    // RAII: the position every line emitted in this scope belongs to.
    struct OriginScope {
        EmitterBase& e;
        SourcePos savedPos;
        bool savedValid;
        OriginScope(EmitterBase& em, const SourcePos& p)
            : e(em), savedPos(em.curPos_), savedValid(em.posValid_) {
            e.curPos_ = p;
            // P44 D13 (#103): line 0 is a synthesized position (ast.hpp) — a compiler-written declaration shared by many
            // `.pg` lines (a Meta setter's unwrap helper) has no one origin, so its output is hidden, as a prelude's
            // is. Never `#line 0` (C# CS1576).
            e.posValid_ = p.fileId > 0 && p.line > 0;
        }
        ~OriginScope() { e.curPos_ = savedPos; e.posValid_ = savedValid; }
    };

    void line(const std::string& s);
    // One physical output line: its origin directive (when recording) then the text. `applyIndent` is
    // false for the continuations of a split multi-line string, which carried no indentation before.
    void emitLineWithOrigin(const std::string& s, bool applyIndent);
    // Emit `s` with NO origin (scaffolding): braces, declaration headers, blank separators, prelude text.
    void lineHidden(const std::string& s) { HiddenScope h(*this); line(s); }
    // Wrap verbatim text that never passes through line() (a prelude, prepended after the walk) so each of
    // its lines still carries a hidden directive.
    std::string hideRawBlock(const std::string& text) const;

    // Emit a block body: the statements, indented one level, with no braces of their own.
    void blockBody(const std::vector<ir::StmtPtr>& body);

    // Open a block after `head` / close it, per the target's BlockStyle (braces vs colon+indent). headBlock
    // is the common open+body+close; If/While/Use call openBlock/closeBlock directly where the else/finally
    // arms need finer control.
    void openBlock(const std::string& head);
    void closeBlock();
    void headBlock(const std::string& head, const std::vector<ir::StmtPtr>& body);

    // Render statements onto a single line (for statement-bodied lambdas, which live mid-expression).
    std::string inlineBlock(const std::vector<ir::StmtPtr>& body);

    // Substitute a bound FFI template's placeholders: `$this` -> the receiver, `$T` -> the mapped type
    // (ctor templates), `$0`…`$9` -> the args — each rendered through this emitter's own walk — and `$tmp` -> a
    // name unique to this one expansion (`__pg_t1`, `__pg_t2`, …; P40 slice 7). One shared
    // implementation serves every backend (the three hand-written copies were byte-identical).
    std::string substBoundTemplate(const std::string& tmpl, const ir::Bound& b);

    // Interpret a DECLARATION rule (P19): the decl-flavor kinds (`line`/`block`/`mapDecl`/`stmts`/`seq` +
    // `case`/`call`/bare string rules as lines) write indented lines through this emitter's own
    // line/openBlock machinery; string-flavor payloads (heads, line content) evaluate via evalRule against
    // `ctx`. `root` resolves `{"stmts":path}` statement lists (through any `mapDecl` item scoping, via
    // resolvePath).
    void runDeclRule(const engine::Rule& r, const engine::EvalContext& ctx, const IrDeclCtx& root,
                     const engine::RuleTable* helpers);

    // Statement dispatch. The statements whose spelling is identical across targets are rendered here;
    // every other kind (declarations, and the target-specific Let/Yield/Throw/Use/Try) routes to the
    // concrete backend via emitStmtTarget.
    void emitStmt(const ir::Stmt& s);

    // ---- Backend hook surface (the contract between this shared engine and a concrete backend) ----------
    // This is the realized "Hook tier" of P9's {spec data + hooks} split. It comes in two granularities:
    //
    //   (a) Wholesale per-target walks. The engine owns the statement layer but delegates the whole
    //       expression walk and the two irreducibly per-target statements (For's head, Try) to the backend,
    //       because their *shapes* diverge, not just their spelling. All the imperative codegen the design
    //       note calls the "30%" lives behind these — numeric narrowing/BigInt boundaries, Cast/tsConvert,
    //       Match, Try, string interpolation, operator-method dispatch, and every declaration emitter
    //       (enum/union/record/class/function/extension), which are likewise per-target by shape.
    virtual std::string emitExpr(const ir::Expr& e) = 0;     // the entire expression walk
    // A statement kind with neither a shared spelling nor a statement rule. Every kind is rule-served on
    // all three targets now — the hook remains only as the escape valve the anti-silent-drop loader guards.
    virtual void emitStmtTarget(const ir::Stmt& /*s*/) {}
    virtual std::string renderType(const TypeRef& t) = 0;    // the target's type spelling (the Type rule)
    // The backend's rule table + decl hooks, so the SHARED walk can dispatch per-kind statement rules
    // ("ForStmt"/"TryStmt") before falling back to emitStmtTarget (P19 slice 7 — the last statement C++).
    virtual const engine::RuleTable* ruleTable() const { return nullptr; }
    virtual const DeclHooks* declHooks() const { return nullptr; }
    //
    //   (b) The Spec — all per-target *data* the engine consults (block style, statement terminator, throw
    //       keyword, plus the type/literal/operator/bracket tables the concrete emitters read). One accessor
    //       replaces the former blockStyle()/stmtEnd()/throwKeyword() constant-hooks: those were data, and
    //       data belongs in the Spec.
    virtual const BackendSpec& spec() const = 0;
    //
    //   (c) The last statement spellings, driven by spec data (P19 slice 7): the local-declaration keyword
    //       and the yield forms are `tables` rows; the value-less rethrow is a spec scalar.
    std::string localDecl(const std::string& name, bool isMutable) {
        return specSubst(spec(), "localDecl", isMutable ? "mutable" : "const", specIdent(spec(), name));
    }
    std::string yieldStmt(const std::string& value, bool hasValue) {
        return specSubst(spec(), "yield", hasValue ? "value" : "empty", value);
    }
    // A local decl that carries its declared type (`$T $x`), for when the initializer's type can't be
    // inferred (e.g. C# `var x = null` -> CS0815; issue #9 Bug 2). Returns "" when the target declares no
    // `localDeclTyped` row (TS/Python/PHP untyped locals), so the caller falls back to the untyped form.
    std::string localDeclTyped(const std::string& name, bool isMutable, const std::string& type) {
        return specSubstTX(spec(), "localDeclTyped", isMutable ? "mutable" : "const", type, specIdent(spec(), name));
    }
    std::string rethrowStmt() { return spec().rethrow; }

public:
    virtual ~EmitterBase() = default;
    // P40 A4: a source site `<file basename>:<line>:<col>` for runtime messages (the null-assert). The
    // basename only — never a path — so emitted text is checkout-independent; `<input>` when the
    // position has no file (synthesized code, an in-memory compile without a file table).
    std::string sourceSite(const SourcePos& p) const;
};

// THE emitter (P19 slice 7d): every backend is this one class parameterized by pure data — its spec
// accessor and its parsed rule table. The IR arrives already target-resolved (lowering picks each
// binding/extern-type arm — slice 9), so nothing per-target remains here at all.
class InterpretedEmitter : public EmitterBase {
public:
    using SpecFn = DeclHooks::SpecFn;
    // `originMapping` (P38/issue #69) is the target's declared origin story, or nullptr for a target that
    // declares none — which is also what every caller predating P38 passes, and emits byte-for-byte as before.
    InterpretedEmitter(SpecFn spec, const engine::RuleTable& rules, const OriginMapping* originMapping = nullptr);

    std::string emit(const ir::Module& m);

    // The (outputLine, sourcePos) pairs recorded during the last emit() — the source-map sink's input.
    // Empty unless the build asked for origins and this target declared a mapping.
    const std::vector<std::pair<int, SourcePos>>& originRecords() const { return originRecords_; }

    // The target's type spelling: the "Type" rule evaluated against a type context whose extern-template
    // pick and recursion route back here.
    std::string renderType(const TypeRef& t) override;
    // P40 review r6 #10: a type rule's `require` (the type context routes here).
    void requirePrelude(const std::string& key) { requires_.insert(key); }

private:
    const BackendSpec& spec() const override { return specFn_(); }
    const engine::RuleTable* ruleTable() const override { return &rules_; }
    const DeclHooks* declHooks() const override { return &hooks_; }
    std::string emitExpr(const ir::Expr& e) override;

    // DeclHooks whose type renderer routes back to the owning emitter.
    class Hooks : public DeclHooks {
    public:
        Hooks(SpecFn s, InterpretedEmitter& e) : DeclHooks(s), e_(e) {}
        std::string renderTypeRef(const TypeRef& t) const override { return e_.renderType(t); }
        void requirePrelude(const std::string& key) const override { e_.requires_.insert(key); }
        void beginBody(int tempsUsed) const override { e_.beginBody(tempsUsed); }

    private:
        InterpretedEmitter& e_;
    };

    // P41 D2/D3 (issue #76): seed the per-body counters at a body node's entry (ir.hpp BODY NODES). `fresh`
    // temps continue the body's lowering sequence (ONE allocator per body, P40 review r3 2(c)); the bound-template
    // `$tmp` (`__pg_t<N>`) and do-while flag (`__dw<N>`) counters restart, so every emitted name in a body is a
    // function of that body alone.
    void beginBody(int tempsUsed) {
        tmp_ = tempsUsed;
        boundTmpSeq_ = 0;
        doWhileSeq_ = 0;
    }

    SpecFn specFn_;
    const engine::RuleTable& rules_;
    const OriginMapping* originMapping_ = nullptr; // P38: this target's declared origin story (data, not code)
    Hooks hooks_;
    std::unordered_map<std::string, const ir::ExternType*> externMap_; // the module's extern-class spellings
    int tmp_ = 0;                              // the `fresh` single-eval temp counter
    std::unordered_set<std::string> requires_; // prelude keys recorded during the walk
    // G45 (wave 2): the expression walk recurses through the rule interpreter, whose frames are deep —
    // a left-fold source chain (`a1 + a2 + … + aN`) parses ITERATIVELY but builds an N-deep IR spine,
    // so the parser's nesting guard can't bound this walk. Past the limit: one std::runtime_error
    // (surfaced as a diagnostic by the CLI's top-level handler), never a stack overflow.
    int exprDepth_ = 0;
};

} // namespace mintplayer::polyglot
