#include "mintplayer/polyglot/parser.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <utility>

namespace mintplayer::polyglot {

namespace {

class Parser {
public:
    Parser(const std::vector<Token>& tokens, DiagnosticBag& diags)
        : toks_(tokens), diags_(diags) {}

    CompilationUnit parseUnit() {
        CompilationUnit unit;
        while (!at(TokKind::End)) {
            // P37 D8: attribute lists prefix a declaration (`[` is illegal at top level otherwise).
            std::vector<AttrUse> attrs;
            while (at(TokKind::LBracket)) parseAttrList(attrs);
            if (at(TokKind::KwImport)) unit.imports.push_back(parseImport());
            else if (at(TokKind::KwFn)) { unit.functions.push_back(parseFunction()); unit.functions.back().attributes = std::move(attrs); attrs.clear(); }
            else if (at(TokKind::KwAsync)) { unit.functions.push_back(parseAsyncFunction()); unit.functions.back().attributes = std::move(attrs); attrs.clear(); }
            else if (at(TokKind::KwExpect)) unit.functions.push_back(parseExpect());
            else if (at(TokKind::KwActual)) unit.functions.push_back(parseActual());
            else if (at(TokKind::KwEnum)) unit.enums.push_back(parseEnum());
            else if (at(TokKind::KwUnion)) unit.unions.push_back(parseUnion());
            else if (at(TokKind::KwRecord)) { unit.records.push_back(parseRecord()); unit.records.back().attributes = std::move(attrs); attrs.clear(); }
            else if (at(TokKind::KwClass) || at(TokKind::KwAbstract) || at(TokKind::KwOpen) ||
                     at(TokKind::KwSealed)) { unit.classes.push_back(parseClass()); unit.classes.back().attributes = std::move(attrs); attrs.clear(); }
            else if (at(TokKind::KwExtern) && peek(1).kind == TokKind::KwClass) unit.classes.push_back(parseClass());
            else if (at(TokKind::KwExtern) && peek(1).kind == TokKind::Identifier && peek(1).text == "attribute")
                unit.externAttrs.push_back(parseExternAttr()); // P37 D Tier 1
            else if (atContextual("attribute") && peek(1).kind == TokKind::Identifier)
                unit.records.push_back(parseAttributeDecl()); // P37 D Tier 2
            else if (at(TokKind::KwInterface)) unit.interfaces.push_back(parseInterface());
            else if (at(TokKind::KwExtension)) unit.extensions.push_back(parseExtension());
            else if (at(TokKind::KwConst) || at(TokKind::KwLet)) unit.values.push_back(parseValueDecl());
            else {
                error("expected a declaration");
                if (!recoverToTopLevel()) break;
            }
            if (!attrs.empty())
                diags_.error(attrs.front().pos, "attributes are not supported on this declaration (v1: "
                                                "classes, records, functions, and methods)");
        }
        return unit;
    }

    // `import { a, b as c } from "spec"` | `import * as ns from "spec"` | `import "spec"` (bare).
    // `from`/`as` are contextual identifiers (not reserved); the specifier is a quoted string so a bare
    // `"std.io"` reads as a logical name and `"./x"` as an importer-relative path.
    ImportDecl parseImport() {
        ImportDecl d;
        d.pos = peek().pos;
        expect(TokKind::KwImport, "'import'");

        if (at(TokKind::StringLit)) { // bare side-effect import: `import "spec"`
            d.path = advance().text;
            accept(TokKind::Semicolon);
            return d;
        }
        if (at(TokKind::Star)) {      // namespace import: `import * as ns from "spec"`
            advance();
            expectContextual("as");
            d.isNamespace = true;
            d.nsAlias = expect(TokKind::Identifier, "a namespace alias").text;
        } else {                      // named group: `import { a, b as c } from "spec"`
            expect(TokKind::LBrace, "'{'");
            if (!at(TokKind::RBrace)) {
                do {
                    if (at(TokKind::RBrace)) break;
                    ImportName n;
                    n.name = expect(TokKind::Identifier, "an imported name").text;
                    if (atContextual("as")) { advance(); n.alias = expect(TokKind::Identifier, "an alias").text; }
                    d.names.push_back(std::move(n));
                } while (accept(TokKind::Comma));
            }
            expect(TokKind::RBrace, "'}'");
        }
        expectContextual("from");
        if (at(TokKind::InterpStart))
            error("a module specifier must be a plain string, not an interpolated one");
        d.path = expect(TokKind::StringLit, "a quoted module specifier").text;
        accept(TokKind::Semicolon);
        return d;
    }
    bool atContextual(const char* kw) const { return at(TokKind::Identifier) && peek().text == kw; }
    void expectContextual(const char* kw) {
        if (atContextual(kw)) advance();
        else error(std::string("expected '") + kw + "'");
    }

private:
    const std::vector<Token>& toks_;
    DiagnosticBag& diags_;
    std::size_t idx_ = 0;
    bool panicked_ = false;
    SourcePos lastBlockEnd_;   // the most recent block's closing '}' position — read right after parseBlock()
    int pendingAngles_ = 0; // leftover '>' borrowed from a split '>>' / '>>>' when closing nested generics
    bool allowIsBinding_ = false; // inside an `if` condition: `x is T name` may bind (P37 B3)
    // While parsing a match-arm GUARD, a trailing `ident =>` / `(…) =>` is the arm's `=>`, NOT a lambda —
    // suppress the bare-lambda parse so `Pair(a, b) if a == b => …` doesn't swallow the arrow (issue #39d).
    bool suppressLambda_ = false;
    bool inInterface_ = false;      // an interface member may be a signature without a body
    bool returnTypeOfBody_ = false; // in parseReturnType: a trailing `=>` may start the body (P45 D17)
    static constexpr std::size_t kNoType = static_cast<std::size_t>(-1); // skipTypeAtom: the tokens are not a type

    // G45 (wave 2): recursion-depth guard. Parsing, checking, and emitting all recurse over the nesting
    // structure, so unbounded source nesting is a stack overflow (a process abort, not a diagnostic).
    // 256 nested levels is far beyond any real program; deeper input gets ONE clean error instead.
    static constexpr int kMaxNesting = 256;
    int depth_ = 0;
    struct DepthGuard {
        Parser& p;
        bool exceeded;
        explicit DepthGuard(Parser& parser) : p(parser), exceeded(++parser.depth_ > kMaxNesting) {
            if (exceeded) p.error("nests too deeply (more than " + std::to_string(kMaxNesting) + " levels)");
        }
        ~DepthGuard() { --p.depth_; }
    };

    const Token& peek(std::size_t ahead = 0) const {
        std::size_t i = idx_ + ahead;
        return i < toks_.size() ? toks_[i] : toks_.back();
    }
    bool at(TokKind k) const { return peek().kind == k; }
    const Token& advance() { return toks_[idx_ < toks_.size() - 1 ? idx_++ : idx_]; }

    bool accept(TokKind k) { if (at(k)) { advance(); return true; } return false; }
    static bool isKeywordKind(TokKind k) { return k >= TokKind::KwFn && k <= TokKind::KwNull; }
    Token expect(TokKind k, const char* what) {
        if (at(k)) return advance();
        // P43 #92: a keyword where a name is expected says so — "expected a parameter name" alone sent people
        // searching the SPEC for why `actual` is not a name.
        if (k == TokKind::Identifier && isKeywordKind(peek().kind))
            error(std::string("expected ") + what + ", but '" + peek().text + "' is a reserved word");
        else
            error(std::string("expected ") + what);
        return peek();
    }
    // P43 D6: a name where nothing but a name can stand — after `.`, and as the name in a member, field or enum-case
    // declaration — may be a keyword (`file.open()`, `fn with()`, `enum Mode { In, Out, in }`): no other reading
    // exists there, so the word needs no reserving. Each target escapes it like any name (`ident`). A name that
    // binds in a scope (a parameter, a local, a top-level declaration) stays reserved.
    Token expectMemberName(const char* what) {
        if (isKeywordKind(peek().kind)) {
            Token t = advance();
            t.kind = TokKind::Identifier;
            return t;
        }
        return expect(TokKind::Identifier, what);
    }
    void error(std::string msg) {
        if (!panicked_) diags_.error(peek().pos, std::move(msg));
        panicked_ = true;
    }

    bool recoverToTopLevel() {
        while (!at(TokKind::End) && !at(TokKind::KwImport) && !at(TokKind::KwFn) &&
               !at(TokKind::KwEnum) && !at(TokKind::KwUnion) && !at(TokKind::KwRecord) &&
               !at(TokKind::KwClass) && !at(TokKind::KwInterface) && !at(TokKind::KwExtension) &&
               !at(TokKind::KwConst) && !at(TokKind::KwLet))
            advance();
        panicked_ = false;
        return !at(TokKind::End);
    }

    std::vector<GenericParam> parseGenericParams() {
        std::vector<GenericParam> gs;
        if (!accept(TokKind::Lt)) return gs;
        do {
            GenericParam g;
            g.name = expect(TokKind::Identifier, "a type parameter").text;
            if (accept(TokKind::Colon)) {
                do {
                    // P43 D9: `class` is one of the `&`-joined items, in any position (C# spells it first).
                    if (at(TokKind::KwClass)) {
                        if (g.classMarker) error("duplicate 'class' in the bounds of '" + g.name + "'");
                        advance();
                        g.classMarker = true;
                    } else {
                        g.bounds.push_back(parseType());
                    }
                } while (accept(TokKind::Amp));
            }
            gs.push_back(std::move(g));
        } while (accept(TokKind::Comma));
        expectAngleClose();
        return gs;
    }

    // Parameter list between '(' and ')'. Caller consumes the parentheses.
    std::vector<Param> parseParamList() {
        std::vector<Param> ps;
        if (at(TokKind::RParen)) return ps;
        do {
            Param p;
            p.pos = peek().pos;
            while (at(TokKind::LBracket)) parseAttrList(p.attributes); // P37 D: parameter attributes
            p.name = expect(TokKind::Identifier, "a parameter name").text;
            expect(TokKind::Colon, "':'");
            p.type = parseType();
            if (accept(TokKind::Assign)) { p.defaultValue = parseExpr(); p.hasDefault = true; }
            ps.push_back(std::move(p));
        } while (accept(TokKind::Comma));
        return ps;
    }

    static const char* modifierText(TokKind k) {
        switch (k) {
            case TokKind::KwAbstract: return "abstract";
            case TokKind::KwOpen:     return "open";
            case TokKind::KwSealed:   return "sealed";
            case TokKind::KwOverride: return "override";
            case TokKind::KwStatic:   return "static";
            case TokKind::KwPrivate:  return "private";
            case TokKind::KwAsync:    return "async";
            default:                  return "";
        }
    }
    bool atModifier() const {
        return at(TokKind::KwAbstract) || at(TokKind::KwOpen) || at(TokKind::KwOverride) ||
               at(TokKind::KwStatic) || at(TokKind::KwPrivate) || at(TokKind::KwAsync);
    }

    // Parse a binding body `{ actual(target) extern("…template…") … }` into `out`. The receiver (`$this`),
    // args (`$0`,…) and (for ctor/type bindings) the mapped type (`$T`) are substituted at each use site.
    // P37 D8 — one attribute list `[A(args), B]` (stacked lists parse by calling this in a loop).
    // Declaration-prefix position only; `[` is otherwise illegal there, so one-token lookahead suffices.
    // Args: positional or named (`name = value`) constant expressions (sema enforces const-ness).
    void parseAttrList(std::vector<AttrUse>& out) {
        expect(TokKind::LBracket, "'['");
        do {
            AttrUse a;
            a.pos = peek().pos;
            a.name = expect(TokKind::Identifier, "an attribute name").text;
            if (accept(TokKind::LParen)) {
                if (!at(TokKind::RParen)) {
                    do {
                        AttrArg arg;
                        arg.pos = peek().pos;
                        if (at(TokKind::Identifier) && peek(1).kind == TokKind::Assign) {
                            arg.name = advance().text; // named arg `name = value`
                            advance();                 // '='
                        }
                        arg.value = parseExpr();
                        a.args.push_back(std::move(arg));
                    } while (accept(TokKind::Comma));
                }
                expect(TokKind::RParen, "')'");
            }
            out.push_back(std::move(a));
        } while (accept(TokKind::Comma));
        expect(TokKind::RBracket, "']'");
    }

    // P37 D Tier 2 — `attribute Name(params)`: a pure data shape (typed params, NO body). Parsed as a
    // record flagged isAttribute so the record machinery carries it end-to-end; a `{` body is refused
    // toward the Tier 3 boundary (behavior-transforming decorators don't exist).
    RecordDecl parseAttributeDecl() {
        RecordDecl d;
        d.pos = peek().pos;
        d.isAttribute = true;
        advance(); // contextual 'attribute'
        { Token nt = expect(TokKind::Identifier, "an attribute name"); d.name = nt.text; d.namePos = nt.pos; }
        expect(TokKind::LParen, "'('");
        d.fields = parseParamList();
        expect(TokKind::RParen, "')'");
        if (at(TokKind::LBrace))
            error("an `attribute` is a pure data shape — no body (behavior-transforming decorators are "
                  "refused; P37 Tier 3)");
        accept(TokKind::Semicolon);
        return d;
    }

    // P37 D Tier 1 — `extern attribute Name(params) { actual(t) extern("<verbatim line>") [import "<line>"]
    // | actual(t) refuse }`. The extern template is the ENTIRE native annotation line; the import string is
    // a verbatim import/using line accumulated once into the module header.
    ExternAttrDecl parseExternAttr() {
        ExternAttrDecl d;
        d.pos = peek().pos;
        expect(TokKind::KwExtern, "'extern'");
        advance(); // contextual 'attribute'
        { Token nt = expect(TokKind::Identifier, "an attribute name"); d.name = nt.text; d.namePos = nt.pos; }
        expect(TokKind::LParen, "'('");
        d.params = parseParamList();
        expect(TokKind::RParen, "')'");
        expect(TokKind::LBrace, "'{'");
        while (at(TokKind::KwActual)) {
            ExternAttrArm arm;
            arm.pos = peek().pos;
            advance(); // 'actual'
            expect(TokKind::LParen, "'('");
            arm.target = expect(TokKind::Identifier, "a target name").text;
            expect(TokKind::RParen, "')'");
            if (atContextual("refuse")) {
                advance();
                arm.refuse = true;
            } else {
                expect(TokKind::KwExtern, "'extern' (or 'refuse')");
                expect(TokKind::LParen, "'('");
                arm.code = expect(TokKind::StringLit, "the native annotation line").text;
                expect(TokKind::RParen, "')'");
                if (accept(TokKind::KwImport))
                    arm.importLine = expect(TokKind::StringLit, "a verbatim import/using line").text;
            }
            accept(TokKind::Semicolon);
            d.arms.push_back(std::move(arm));
        }
        expect(TokKind::RBrace, "'}'");
        return d;
    }

    // Assumes the current token is the opening '{'.
    void parseBindingArms(std::vector<TargetBinding>& out) {
        advance(); // '{'
        while (at(TokKind::KwActual)) {
            TargetBinding b;
            b.pos = peek().pos;
            advance(); // 'actual'
            expect(TokKind::LParen, "'('");
            b.target = expect(TokKind::Identifier, "a target name").text;
            expect(TokKind::RParen, "')'");
            expect(TokKind::KwExtern, "'extern'");
            expect(TokKind::LParen, "'('");
            b.code = expect(TokKind::StringLit, "a raw target-code template string").text;
            expect(TokKind::RParen, "')'");
            accept(TokKind::Semicolon);
            out.push_back(std::move(b));
        }
        expect(TokKind::RBrace, "'}'");
    }
    // A per-target FFI binding body instead of a portable one. Returns true and fills m.bindings if present.
    // An EMPTY block `{ }` also parses as a binding body with zero arms (P19 slice 9b: a std SKELETON
    // declares the shape; the active target's plugin overlay injects the arms at compile time).
    bool tryParseBindings(Member& m) {
        if (!(at(TokKind::LBrace) &&
              (peek(1).kind == TokKind::KwActual || peek(1).kind == TokKind::RBrace)))
            return false;
        parseBindingArms(m.bindings);
        m.hasBody = true;
        return true;
    }

    void parseMemberBody(Member& m) {
        if (tryParseBindings(m)) return;
        if (accept(TokKind::Arrow)) { m.exprBody = parseExpr(); m.hasBody = true; m.exprBodied = true; m.bodyEnd = peek().pos; }
        else if (at(TokKind::LBrace)) { m.body = parseBlock(); m.hasBody = true; m.exprBodied = false; m.bodyEnd = lastBlockEnd_; }
        else { accept(TokKind::Semicolon); m.hasBody = false; } // interface stub
    }

    Member parseMember() {
        Member m;
        m.pos = peek().pos;
        // §3.B: a finalizer (`~Name() { … }`) is unspeakable — Polyglot refuses GC/finalizer hooks (no
        // deterministic-destruction contract across .NET's GC and JS/PHP/Python). A C#/C++-habituated author
        // will still try one, so catch the `~` member form and refuse out loud with a targeted message
        // (issue #54) instead of two confusing raw parse errors, then brace-skip the whole construct so no
        // cascade follows. Mirrors the lock/unsafe statement refusal in parseBlock().
        if (at(TokKind::Tilde)) {
            SourcePos sp = peek().pos;
            diags_.error(sp, "Polyglot refuses finalizers (`~Name`) — there is no cross-target deterministic "
                             "destruction/GC-hook contract; use `use`/IDisposable-style scoping instead (PRD §3.B)");
            advance(); // '~'
            while (!at(TokKind::End) && !at(TokKind::LBrace) && !at(TokKind::Semicolon) && !at(TokKind::RBrace)) advance(); // name + `()`
            if (at(TokKind::LBrace)) { // skip the balanced `{ … }` body
                int depth = 0;
                do {
                    if (at(TokKind::LBrace)) ++depth;
                    else if (at(TokKind::RBrace)) --depth;
                    advance();
                } while (depth > 0 && !at(TokKind::End));
            } else {
                accept(TokKind::Semicolon);
            }
            m.kind = MemberKind::Field; // discarded: compilation aborts on the diagnostic before sema
            return m;
        }
        while (atModifier()) {
            if (at(TokKind::KwAsync)) { m.isAsync = true; advance(); }
            else m.modifiers.push_back(modifierText(advance().kind));
        }

        if (at(TokKind::KwConstructor)) {
            m.kind = MemberKind::Constructor;
            m.name = "constructor";
            advance();
            expect(TokKind::LParen, "'('");
            m.params = parseParamList();
            expect(TokKind::RParen, "')'");
            parseMemberBody(m); // a normal block ctor, or (on an `extern class`) per-target binding arms
            return m;
        }
        if (at(TokKind::KwConst)) {
            m.kind = MemberKind::Const;
            advance();
            { Token nt = expectMemberName("a constant name"); m.name = nt.text; m.namePos = nt.pos; }
            expect(TokKind::Colon, "':'");
            m.type = parseType();
            if (at(TokKind::LBrace) &&
                (peek(1).kind == TokKind::KwActual || peek(1).kind == TokKind::RBrace)) {
                tryParseBindings(m); // a bound const (e.g. Math.PI) — `{ }` = overlay-armed skeleton
            } else {
                expect(TokKind::Assign, "'='");
                m.init = parseExpr();
            }
            accept(TokKind::Semicolon);
            return m;
        }
        if (at(TokKind::KwOperator) || at(TokKind::KwFn)) {
            m.kind = at(TokKind::KwOperator) ? MemberKind::Operator : MemberKind::Method;
            advance();
            if (m.kind == MemberKind::Operator) expect(TokKind::KwFn, "'fn'");
            { Token nt = expectMemberName("a method name"); m.name = nt.text; m.namePos = nt.pos; }
            m.generics = parseGenericParams();
            expect(TokKind::LParen, "'('");
            m.params = parseParamList();
            expect(TokKind::RParen, "')'");
            // Only an interface member and an `abstract` method may leave the body out.
            const bool needsBody = !inInterface_ &&
                std::find(m.modifiers.begin(), m.modifiers.end(), "abstract") == m.modifiers.end();
            if (accept(TokKind::Colon)) m.returnType = parseReturnType(needsBody);
            else m.returnType = namedType("unit");
            parseMemberBody(m);
            return m;
        }
        if (at(TokKind::KwLet) || at(TokKind::KwVar)) {
            m.isMutable = at(TokKind::KwVar);
            advance();
            { Token nt = expectMemberName("a member name"); m.name = nt.text; m.namePos = nt.pos; }
            expect(TokKind::Colon, "':'");
            m.type = parseType();
            if (at(TokKind::LBrace) && (peek(1).kind == TokKind::KwActual || peek(1).kind == TokKind::RBrace)) {
                m.kind = MemberKind::Property; // bound property — `{ }` = overlay-armed skeleton (P19 s9b)
                tryParseBindings(m);
            }
            else if (at(TokKind::LBrace) && (peek(1).text == "get" || peek(1).text == "set")) {
                // Accessor block `{ get => expr | get { … }; set(v) { … } }` (#39c). The getter fills the
                // usual init/body/exprBodied; the setter fills hasSetter/setterParam/setterBody.
                m.kind = MemberKind::Property;
                advance(); // '{'
                while (!at(TokKind::RBrace) && !at(TokKind::End)) {
                    if (atContextual("get")) {
                        advance();
                        if (accept(TokKind::Arrow)) { m.init = parseExpr(); m.exprBodied = true; }
                        else { m.body = parseBlock(); m.exprBodied = false; }
                    } else if (atContextual("set")) {
                        advance();
                        m.setterParam = "value";
                        if (accept(TokKind::LParen)) { m.setterParam = expect(TokKind::Identifier, "a setter parameter name").text; expect(TokKind::RParen, "')'"); }
                        m.setterBody = parseBlock();
                        m.hasSetter = true;
                    } else { error("expected 'get' or 'set' in a property accessor block"); break; }
                    accept(TokKind::Semicolon);
                }
                expect(TokKind::RBrace, "'}'");
            }
            else if (accept(TokKind::Arrow)) { m.kind = MemberKind::Property; m.init = parseExpr(); }
            else if (accept(TokKind::Assign)) { m.kind = MemberKind::Field; m.init = parseExpr(); }
            else { m.kind = MemberKind::Field; }
            accept(TokKind::Semicolon);
            return m;
        }
        error("expected a member");
        m.kind = MemberKind::Field;
        return m;
    }

    std::vector<Member> parseMemberBlock() {
        std::vector<Member> members;
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace) && !at(TokKind::End)) {
            std::vector<AttrUse> attrs; // P37 D8: member-prefix attribute lists
            while (at(TokKind::LBracket)) parseAttrList(attrs);
            members.push_back(parseMember());
            members.back().attributes = std::move(attrs);
            if (panicked_) { // skip to the next member boundary
                while (!at(TokKind::RBrace) && !at(TokKind::End) && !at(TokKind::Semicolon)) advance();
                accept(TokKind::Semicolon);
                panicked_ = false;
            }
        }
        expect(TokKind::RBrace, "'}'");
        return members;
    }

    RecordDecl parseRecord() {
        RecordDecl d;
        d.pos = peek().pos;
        expect(TokKind::KwRecord, "'record'");
        { Token nt = expect(TokKind::Identifier, "a record name"); d.name = nt.text; d.namePos = nt.pos; }
        d.generics = parseGenericParams();
        expect(TokKind::LParen, "'('");
        d.fields = parseParamList();
        expect(TokKind::RParen, "')'");
        if (accept(TokKind::Colon)) {
            do { d.bases.push_back(parseType()); } while (accept(TokKind::Comma));
        }
        if (at(TokKind::LBrace)) d.members = parseMemberBlock();
        else accept(TokKind::Semicolon);
        return d;
    }

    ClassDecl parseClass() {
        ClassDecl d;
        d.pos = peek().pos;
        // `extern class`: a native-backed std type (e.g. List<T>). The front-end knows its shape and
        // per-target bindings, but the backends do not emit its declaration — it maps to a target type.
        if (accept(TokKind::KwExtern)) d.isExtern = true;
        while (at(TokKind::KwAbstract) || at(TokKind::KwOpen) || at(TokKind::KwSealed))
            d.modifiers.push_back(modifierText(advance().kind));
        expect(TokKind::KwClass, "'class'");
        { Token nt = expect(TokKind::Identifier, "a class name"); d.name = nt.text; d.namePos = nt.pos; }
        d.generics = parseGenericParams();
        if (accept(TokKind::Colon)) {
            do { d.bases.push_back(parseType()); } while (accept(TokKind::Comma));
        }
        // Class body: members, plus (on an `extern class`) an optional `type { actual… }` block declaring the
        // per-target type spelling. `type` isn't a member start, so `type {` is unambiguous.
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace) && !at(TokKind::End)) {
            if (at(TokKind::Identifier) && peek().text == "type" && peek(1).kind == TokKind::LBrace) {
                advance(); // 'type'
                parseBindingArms(d.typeBindings);
                continue;
            }
            std::vector<AttrUse> attrs; // P37 D8: member-prefix attribute lists
            while (at(TokKind::LBracket)) parseAttrList(attrs);
            d.members.push_back(parseMember());
            d.members.back().attributes = std::move(attrs);
            if (panicked_) {
                while (!at(TokKind::RBrace) && !at(TokKind::End) && !at(TokKind::Semicolon)) advance();
                accept(TokKind::Semicolon);
                panicked_ = false;
            }
        }
        expect(TokKind::RBrace, "'}'");
        return d;
    }

    InterfaceDecl parseInterface() {
        InterfaceDecl d;
        d.pos = peek().pos;
        expect(TokKind::KwInterface, "'interface'");
        { Token nt = expect(TokKind::Identifier, "an interface name"); d.name = nt.text; d.namePos = nt.pos; }
        d.generics = parseGenericParams();
        if (accept(TokKind::Colon)) {
            do { d.bases.push_back(parseType()); } while (accept(TokKind::Comma));
        }
        inInterface_ = true;
        d.members = parseMemberBlock();
        inInterface_ = false;
        return d;
    }

    ExtensionDecl parseExtension() {
        ExtensionDecl d;
        d.pos = peek().pos;
        expect(TokKind::KwExtension, "'extension'");
        expect(TokKind::KwFn, "'fn'");
        d.receiver = parseType();         // e.g. string, i32, List<T>
        expect(TokKind::Dot, "'.'");
        d.name = expect(TokKind::Identifier, "an extension method name").text;
        d.generics = parseGenericParams();
        expect(TokKind::LParen, "'('");
        d.params = parseParamList();
        expect(TokKind::RParen, "')'");
        if (accept(TokKind::Colon)) d.returnType = parseReturnType(true);
        if (at(TokKind::LBrace) && peek(1).kind == TokKind::KwActual) parseBindingArms(d.bindings); // bound method
        else if (accept(TokKind::Arrow)) { d.exprBody = parseExpr(); d.exprBodied = true; }
        else { d.body = parseBlock(); d.exprBodied = false; }
        return d;
    }

    ValueDecl parseValueDecl() {
        ValueDecl d;
        d.pos = peek().pos;
        d.isConst = at(TokKind::KwConst);
        advance(); // const / let
        { Token nt = expect(TokKind::Identifier, "a name"); d.name = nt.text; d.namePos = nt.pos; }
        if (accept(TokKind::Colon)) { d.type = parseType(); d.hasType = true; }
        expect(TokKind::Assign, "'='");
        d.init = parseExpr();
        accept(TokKind::Semicolon);
        return d;
    }

    EnumDecl parseEnum() {
        EnumDecl d;
        d.pos = peek().pos;
        expect(TokKind::KwEnum, "'enum'");
        { Token nt = expect(TokKind::Identifier, "an enum name"); d.name = nt.text; d.namePos = nt.pos; }
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace) && !at(TokKind::End)) {
            const std::size_t caseStart = idx_; // P40 S8 audit: progress guard (see the match-arm loop)
            EnumCase c;
            c.pos = peek().pos;
            c.name = expectMemberName("an enum case name").text;
            if (accept(TokKind::Assign)) {
                // P42 D22: a negative value too (`ByLayer = -1`); sema checks the value fits i32.
                bool negative = false;
                if (at(TokKind::Minus) && peek(1).kind == TokKind::IntLit) { advance(); negative = true; }
                if (at(TokKind::IntLit)) {
                    // Guarded parse (G42): a bare std::stoll would THROW std::out_of_range on a >2^63
                    // literal and abort the whole process — diagnose instead.
                    const Token& vt = advance();
                    errno = 0;
                    char* end = nullptr;
                    const long long v = std::strtoll(vt.text.c_str(), &end, 0);
                    if (errno == ERANGE || end == vt.text.c_str() || *end != '\0')
                        diags_.error(vt.pos, "enum value '" + vt.text + "' is not a plain integer that fits in 64 bits");
                    else { c.hasValue = true; c.value = negative ? -v : v; }
                }
                else error("expected an integer enum value");
            }
            d.cases.push_back(std::move(c));
            accept(TokKind::Comma); // optional separator (cases may be newline-separated)
            if (idx_ == caseStart) advance(); // a token no case parse consumed (`enum E { 1 }`) — skip it
        }
        expect(TokKind::RBrace, "'}'");
        return d;
    }

    UnionDecl parseUnion() {
        UnionDecl d;
        d.pos = peek().pos;
        expect(TokKind::KwUnion, "'union'");
        { Token nt = expect(TokKind::Identifier, "a union name"); d.name = nt.text; d.namePos = nt.pos; }
        d.generics = parseGenericParams(); // `union Option<T> { … }` — type params shared by all cases
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace) && !at(TokKind::End)) {
            const std::size_t caseStart = idx_; // P40 S8 audit: progress guard (see the match-arm loop)
            UnionCase c;
            c.pos = peek().pos;
            c.name = expect(TokKind::Identifier, "a union case name").text;
            if (accept(TokKind::LParen)) {
                if (!at(TokKind::RParen)) {
                    do {
                        Param p;
                        p.pos = peek().pos;
                        p.name = expectMemberName("a field name").text;
                        expect(TokKind::Colon, "':'");
                        p.type = parseType();
                        c.params.push_back(std::move(p));
                    } while (accept(TokKind::Comma));
                }
                expect(TokKind::RParen, "')'");
            }
            d.cases.push_back(std::move(c));
            accept(TokKind::Comma);
            if (idx_ == caseStart) advance(); // a token no case parse consumed (`union U { 1 }`) — skip it
        }
        expect(TokKind::RBrace, "'}'");
        return d;
    }

    static ExprPtr mk(ExprKind kind, SourcePos pos) {
        auto e = std::make_unique<Expr>();
        e->kind = kind;
        e->pos = pos;
        return e;
    }

    // P45 D17 (issue #117): the return type of a declaration that must have a body. `fn f(): (i32, i32) => (a + 1, a)`
    // is a tuple type and an expression body, but reads as one function type; `fn f(): (i32) => i32 => …` and
    // `fn f(): (i32) => i32 { … }` do return a function. The arrow is the type's only when a body still follows it.
    TypeRef parseReturnType(bool needsBody) {
        const bool outer = std::exchange(returnTypeOfBody_, needsBody);
        TypeRef t = parseType();
        returnTypeOfBody_ = outer;
        return t;
    }
    // At the `=>` after a parenthesized type: true when what follows is not a type that a body (`{` or `=>`) follows.
    bool arrowStartsBody() const {
        const std::size_t end = skipTypeAtom(idx_ + 1);
        return end == kNoType || (toks_[end].kind != TokKind::LBrace && toks_[end].kind != TokKind::Arrow);
    }
    // The index after the type at `j` (without a trailing `=> R`), or kNoType when the tokens are not a type.
    std::size_t skipTypeAtom(std::size_t j) const {
        const auto kind = [&](std::size_t i) { return i < toks_.size() ? toks_[i].kind : TokKind::End; };
        if (kind(j) == TokKind::LParen) {
            ++j;
            while (kind(j) != TokKind::RParen) {
                j = skipTypeAtom(j);
                if (j == kNoType) return kNoType;
                if (kind(j) == TokKind::Arrow || kind(j) == TokKind::Comma) ++j;
                else if (kind(j) != TokKind::RParen) return kNoType;
            }
            ++j;
        } else if (kind(j) == TokKind::Identifier) {
            ++j;
            if (kind(j) == TokKind::Lt) { // generic arguments: balance the angles, `>>` and `>>>` close two and three
                int open = 0;
                do {
                    switch (kind(j)) {
                        case TokKind::Lt:   ++open; break;
                        case TokKind::Gt:   --open; break;
                        case TokKind::Shr:  open -= 2; break;
                        case TokKind::UShr: open -= 3; break;
                        case TokKind::Identifier: case TokKind::Comma: case TokKind::Question: case TokKind::Arrow:
                        case TokKind::LParen: case TokKind::RParen: case TokKind::LBracket: case TokKind::RBracket:
                            break;
                        default: return kNoType;
                    }
                    ++j;
                } while (open > 0);
                if (open < 0) return kNoType;
            }
        } else {
            return kNoType;
        }
        for (;;) { // the postfix modifiers of parseType
            if (kind(j) == TokKind::Question) ++j;
            else if (kind(j) == TokKind::LBracket && kind(j + 1) == TokKind::RBracket) j += 2;
            else return j;
        }
    }

    TypeRef parseType() {
        const SourcePos start = peek().pos;
        TypeRef t = parseTypeCore();
        t.pos = start;
        // Postfix type modifiers, applied left-to-right: `?` (nullable) and `[]` (fixed-size array, sugar for
        // the core `Array<T>`). So `Node?[]` is `Array<Node?>` (array of nullable) and `i32[]?` is a nullable
        // array — the position of each modifier is preserved by wrapping/flagging in order.
        for (;;) {
            if (accept(TokKind::Question)) { t.nullable = true; continue; }
            if (at(TokKind::LBracket) && peek(1).kind == TokKind::RBracket) {
                advance(); advance();
                TypeRef arr;
                arr.kind = TypeRef::Kind::Named;
                arr.name = "Array";
                arr.pos = start;
                arr.args.push_back(std::move(t));
                t = std::move(arr);
                continue;
            }
            break;
        }
        return t;
    }
    TypeRef parseTypeCore() {
        if (at(TokKind::LParen)) {
            advance();
            std::vector<TypeRef> elems;
            const bool tail = std::exchange(returnTypeOfBody_, false); // an arrow inside the parentheses is a type's
            if (!at(TokKind::RParen)) {
                do { elems.push_back(parseType()); } while (accept(TokKind::Comma));
            }
            returnTypeOfBody_ = tail;
            expect(TokKind::RParen, "')'");
            if (at(TokKind::Arrow) && !(returnTypeOfBody_ && arrowStartsBody())) { // function type (A, B) => C
                advance();
                TypeRef f;
                f.kind = TypeRef::Kind::Function;
                f.args = std::move(elems);
                f.ret.push_back(parseType());
                return f;
            }
            if (elems.size() == 1) return elems[0]; // parenthesized grouping
            TypeRef tup;
            tup.kind = TypeRef::Kind::Tuple;
            tup.args = std::move(elems);
            return tup;
        }
        TypeRef t = namedType(expect(TokKind::Identifier, "a type name").text);
        if (accept(TokKind::Lt)) { // generic args (nested `>>` split via acceptAngleClose)
            // Guard the comma with `pendingAngles_ == 0`: after a nested `List<f64>>` consumes `>>` and
            // lends a `>` to close THIS level (pendingAngles_ > 0), the next token is a caller's separator
            // comma, not another type-arg. Consuming it here parsed `b` as a third arg — the issue #9 Bug 3
            // failure on `init(a: List<List<f64>>, b: List<List<f64>>)`. The two states are exclusive.
            do { t.args.push_back(parseType()); } while (pendingAngles_ == 0 && accept(TokKind::Comma));
            expectAngleClose();
        }
        return t;
    }

    // ---- declarations & statements (statement grammar widens in a later P3 increment) ----

    FunctionDecl parseFunction(bool wantBody = true) {
        FunctionDecl fn;
        fn.pos = peek().pos;
        expect(TokKind::KwFn, "'fn'");
        Token nameTok = expect(TokKind::Identifier, "a function name");
        fn.name = nameTok.text;
        fn.namePos = nameTok.pos;
        fn.generics = parseGenericParams();
        expect(TokKind::LParen, "'('");
        fn.params = parseParamList();
        expect(TokKind::RParen, "')'");
        if (accept(TokKind::Colon)) fn.returnType = parseReturnType(wantBody);
        if (!wantBody) return fn; // `expect fn` — signature only, no body

        if (accept(TokKind::Arrow)) {
            auto ret = std::make_unique<Stmt>();
            ret->kind = StmtKind::Return;
            ret->pos = peek().pos;
            ret->value = parseExpr();
            fn.body.push_back(std::move(ret));
            fn.bodyEnd = peek().pos;
        } else {
            fn.body = parseBlock();
            fn.bodyEnd = lastBlockEnd_;
        }
        return fn;
    }

    // `async` precedes `fn`/`expect`/`actual` at top level (mirrors the method modifier position).
    FunctionDecl parseAsyncFunction() {
        expect(TokKind::KwAsync, "'async'");
        FunctionDecl fn = at(TokKind::KwExpect) ? parseExpect()
                        : at(TokKind::KwActual) ? parseActual()
                        : parseFunction();
        fn.isAsync = true;
        return fn;
    }

    // `expect fn name(params): ret` — a capability signature with no body (an `actual` supplies it).
    FunctionDecl parseExpect() {
        expect(TokKind::KwExpect, "'expect'");
        FunctionDecl fn = parseFunction(/*wantBody=*/false);
        fn.isExpect = true;
        return fn;
    }
    // `actual(<target>) fn name(params): ret => body` — a per-target implementation of an `expect`.
    FunctionDecl parseActual() {
        expect(TokKind::KwActual, "'actual'");
        expect(TokKind::LParen, "'('");
        std::string target = expect(TokKind::Identifier, "a target name").text;
        expect(TokKind::RParen, "')'");
        FunctionDecl fn = parseFunction();
        fn.actualTarget = target;
        return fn;
    }

    std::vector<StmtPtr> parseBlock() {
        std::vector<StmtPtr> stmts;
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace) && !at(TokKind::End)) {
            stmts.push_back(parseStmt());
            if (panicked_) {
                while (!at(TokKind::Semicolon) && !at(TokKind::RBrace) && !at(TokKind::End)) advance();
                accept(TokKind::Semicolon);
                panicked_ = false;
            }
        }
        lastBlockEnd_ = peek().pos; // the '}' (or EOF) — a block's end, for scope extents (§4.8)
        expect(TokKind::RBrace, "'}'");
        return stmts;
    }

    StmtPtr parseStmt() {
        DepthGuard guard(*this);
        if (guard.exceeded) { // bail without descending — one error, no stack overflow (G45)
            auto s = std::make_unique<Stmt>();
            s->kind = StmtKind::ExprStmt;
            s->pos = peek().pos;
            s->value = mk(ExprKind::IntLit, peek().pos);
            while (!at(TokKind::End) && !at(TokKind::RBrace)) advance();
            return s;
        }
        // §3.B: `lock`/`unsafe` are unspeakable (no grammar), but a C#-habituated author will still try them.
        // Catch the statement form and refuse out loud with a targeted message instead of a confusing parse
        // error, then skip the whole construct (its trailing `{ … }` block, brace-balanced) so no cascade
        // errors follow. Not routed through error()/panic — the balanced skip leaves the cursor correctly
        // positioned, so the enclosing block resumes cleanly.
        if (atContextual("lock") || atContextual("unsafe")) {
            SourcePos sp = peek().pos;
            diags_.error(sp, peek().text == "lock"
                ? "Polyglot refuses threads and locks — it targets single-threaded async only, so there is no `lock` statement (PRD §3.B)"
                : "Polyglot refuses `unsafe` — no unsafe blocks, pointers, or stackalloc (PRD §3.B)");
            advance(); // the lock/unsafe keyword
            while (!at(TokKind::End) && !at(TokKind::LBrace) && !at(TokKind::Semicolon)) advance(); // skip any `(expr)`
            if (at(TokKind::LBrace)) { // skip the balanced `{ … }` body
                int depth = 0;
                do {
                    if (at(TokKind::LBrace)) ++depth;
                    else if (at(TokKind::RBrace)) --depth;
                    advance();
                } while (depth > 0 && !at(TokKind::End));
            } else {
                accept(TokKind::Semicolon);
            }
            auto s = std::make_unique<Stmt>();
            s->kind = StmtKind::ExprStmt;
            s->pos = sp;
            return s; // discarded: compilation aborts on the diagnostic before sema
        }
        if (at(TokKind::KwLet) || at(TokKind::KwVar)) return parseLet();
        if (at(TokKind::KwIf)) return parseIf();
        if (at(TokKind::KwWhile)) return parseWhile();
        if (at(TokKind::KwDo)) return parseDoWhile();
        if (at(TokKind::KwFor)) return parseFor();
        if (at(TokKind::KwReturn)) return parseReturn();
        if (at(TokKind::KwBreak) || at(TokKind::KwContinue)) {
            auto s = std::make_unique<Stmt>();
            s->kind = at(TokKind::KwBreak) ? StmtKind::Break : StmtKind::Continue;
            s->pos = peek().pos;
            advance();
            accept(TokKind::Semicolon);
            return s;
        }
        if (at(TokKind::KwThrow) || at(TokKind::KwYield)) {
            auto s = std::make_unique<Stmt>();
            s->kind = at(TokKind::KwThrow) ? StmtKind::Throw : StmtKind::Yield;
            s->pos = peek().pos;
            advance();
            s->value = parseExpr();
            accept(TokKind::Semicolon);
            return s;
        }
        if (at(TokKind::KwUse)) return parseUse();
        if (at(TokKind::KwTry)) return parseTry();

        // An expression, optionally the target of an assignment (`=`, `+=`, … on any lvalue).
        SourcePos sp = peek().pos;
        auto e = parseExpr();
        const char* op = assignOp(peek().kind);
        if (op) {
            auto s = std::make_unique<Stmt>();
            s->kind = StmtKind::Assign;
            s->pos = sp;
            s->target = std::move(e);
            s->op = op;
            advance();
            s->value = parseExpr();
            accept(TokKind::Semicolon);
            return s;
        }
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::ExprStmt;
        s->pos = sp;
        s->value = std::move(e);
        accept(TokKind::Semicolon);
        return s;
    }

    // Returns the operator spelling if `k` is an assignment operator, else nullptr.
    static const char* assignOp(TokKind k) {
        switch (k) {
            case TokKind::Assign:             return "=";
            case TokKind::PlusEq:             return "+=";
            case TokKind::MinusEq:            return "-=";
            case TokKind::StarEq:             return "*=";
            case TokKind::SlashEq:            return "/=";
            case TokKind::PercentEq:          return "%=";
            case TokKind::AmpEq:              return "&=";
            case TokKind::PipeEq:             return "|=";
            case TokKind::CaretEq:            return "^=";
            case TokKind::ShlEq:              return "<<=";
            case TokKind::ShrEq:              return ">>=";
            case TokKind::UShrEq:             return ">>>=";
            case TokKind::QuestionQuestionEq: return "??=";
            default:                          return nullptr;
        }
    }

    StmtPtr parseUse() {
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::Use;
        s->pos = peek().pos;
        advance(); // use
        { Token nt = expect(TokKind::Identifier, "a binding name"); s->name = nt.text; s->namePos = nt.pos; }
        if (accept(TokKind::Colon)) { s->declType = parseType(); s->hasDeclType = true; }
        expect(TokKind::Assign, "'='");
        s->value = parseExpr();
        s->thenBody = parseBlock();
        return s;
    }

    StmtPtr parseTry() {
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::Try;
        s->pos = peek().pos;
        advance(); // try
        s->thenBody = parseBlock();
        while (at(TokKind::KwCatch)) {
            CatchClause c;
            c.pos = peek().pos;
            advance(); // catch
            expect(TokKind::LParen, "'('");
            c.name = expect(TokKind::Identifier, "a catch variable").text;
            expect(TokKind::Colon, "':'");
            c.type = parseType();
            expect(TokKind::RParen, "')'");
            if (accept(TokKind::KwWhen)) {
                expect(TokKind::LParen, "'('");
                c.guard = parseExpr();
                expect(TokKind::RParen, "')'");
            }
            c.body = parseBlock();
            s->catches.push_back(std::move(c));
        }
        if (accept(TokKind::KwFinally)) { s->hasFinally = true; s->finallyBody = parseBlock(); }
        return s;
    }

    StmtPtr parseLet() {
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::Let;
        s->pos = peek().pos;
        s->isMutable = at(TokKind::KwVar);
        advance();
        if (at(TokKind::LParen)) {
            // `let (a, b) = t` — tuple destructuring into simple names (#39b). Nested patterns are not
            // supported yet; each element must be a bare identifier.
            advance(); // '('
            do {
                s->tupleNames.push_back(expect(TokKind::Identifier, "a binding name").text);
            } while (accept(TokKind::Comma) && !at(TokKind::RParen));
            expect(TokKind::RParen, "')'");
            s->name = s->tupleNames.empty() ? std::string() : s->tupleNames.front();
            s->namePos = s->pos;
            expect(TokKind::Assign, "'='");
            s->value = parseExpr();
            accept(TokKind::Semicolon);
            return s;
        }
        { Token nt = expect(TokKind::Identifier, "a binding name"); s->name = nt.text; s->namePos = nt.pos; }
        if (accept(TokKind::Colon)) { s->declType = parseType(); s->hasDeclType = true; }
        expect(TokKind::Assign, "'='");
        s->value = parseExpr();
        accept(TokKind::Semicolon);
        return s;
    }

    StmtPtr parseIf() {
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::If;
        s->pos = peek().pos;
        advance();
        const bool prevAllow = allowIsBinding_;
        allowIsBinding_ = true;
        s->value = parseExpr();
        allowIsBinding_ = prevAllow;
        s->thenBody = parseBlock();
        if (accept(TokKind::KwElse)) {
            s->hasElse = true;
            if (at(TokKind::KwIf)) s->elseBody.push_back(parseIf());
            else s->elseBody = parseBlock();
        }
        return s;
    }

    StmtPtr parseWhile() {
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::While;
        s->pos = peek().pos;
        advance();
        s->value = parseExpr();
        s->thenBody = parseBlock();
        return s;
    }

    // `do { … } while (cond)` — a post-tested loop (the body runs at least once). Lowered to the same
    // ir::While with `isDoWhile`, so each backend emits it natively (or a while-true emulation on Python).
    StmtPtr parseDoWhile() {
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::While;
        s->isDoWhile = true;
        s->pos = peek().pos;
        advance(); // 'do'
        s->thenBody = parseBlock();
        expect(TokKind::KwWhile, "'while'");
        s->value = parseExpr(); // parentheses around the condition are optional (a paren group parses fine)
        accept(TokKind::Semicolon);
        return s;
    }

    StmtPtr parseFor() {
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::For;
        s->pos = peek().pos;
        advance(); // for
        s->forBinding = parsePattern();   // `i` or `(a, b)`
        expect(TokKind::KwIn, "'in'");
        s->value = parseExpr();           // iterable
        s->thenBody = parseBlock();
        return s;
    }

    StmtPtr parseReturn() {
        auto s = std::make_unique<Stmt>();
        s->kind = StmtKind::Return;
        s->pos = peek().pos;
        advance();
        if (!at(TokKind::Semicolon) && !at(TokKind::RBrace)) s->value = parseExpr();
        accept(TokKind::Semicolon);
        return s;
    }

    // ---- expressions (precedence climbing, loosest first) ----

    ExprPtr parseExpr() {
        DepthGuard guard(*this);
        if (guard.exceeded) { // bail without descending — one error, no stack overflow (G45)
            auto e = mk(ExprKind::IntLit, peek().pos);
            while (!at(TokKind::End) && !at(TokKind::RParen) && !at(TokKind::RBrace) &&
                   !at(TokKind::Semicolon) && !at(TokKind::Comma))
                advance();
            return e;
        }
        return parseRange();
    }

    // P40 A2: a range is the LOOSEST binary form (Rust-style) — `0..n - 1`, `-2..2`, `i + 1..n` and
    // `0..a ?? 5` read as written — and ranges do not chain. Sema accepts a range only as a `for` iterable,
    // so binding looser only ever turns former errors into valid programs.
    ExprPtr parseRange() {
        auto l = parseCoalesce();
        if (!at(TokKind::DotDot) && !at(TokKind::DotDotEq)) return l;
        const bool inclusive = at(TokKind::DotDotEq);
        auto p = advance().pos;
        auto e = mk(ExprKind::Range, p);
        e->flag = inclusive;
        e->lhs = std::move(l);
        e->rhs = parseCoalesce();
        if (at(TokKind::DotDot) || at(TokKind::DotDotEq)) error("ranges do not chain — 'a..b..c' is not an expression");
        return e;
    }

    ExprPtr makeBinary(ExprPtr l, const char* op, ExprPtr r, SourcePos p) {
        auto e = mk(ExprKind::Binary, p);
        e->text = op;
        e->lhs = std::move(l);
        e->rhs = std::move(r);
        return e;
    }

    ExprPtr parseCoalesce() {
        auto l = parseOr();
        while (at(TokKind::QuestionQuestion)) { auto p = advance().pos; l = makeBinary(std::move(l), "??", parseOr(), p); }
        return l;
    }
    ExprPtr parseOr() {
        auto l = parseAnd();
        while (at(TokKind::PipePipe)) { auto p = advance().pos; l = makeBinary(std::move(l), "||", parseAnd(), p); }
        return l;
    }
    ExprPtr parseAnd() {
        auto l = parseEquality();
        while (at(TokKind::AmpAmp)) { auto p = advance().pos; l = makeBinary(std::move(l), "&&", parseEquality(), p); }
        return l;
    }
    ExprPtr parseEquality() {
        auto l = parseIsAs();
        while (at(TokKind::EqEq) || at(TokKind::NotEq)) {
            const char* op = at(TokKind::EqEq) ? "==" : "!=";
            auto p = advance().pos;
            l = makeBinary(std::move(l), op, parseIsAs(), p);
        }
        return l;
    }
    // P37 B: `x is T [name]` / `x as T` — contextual infix between equality and comparison (C#-style:
    // binds tighter than ==, looser than <). The optional `is` binding name is accepted ONLY while an
    // `if` condition is being parsed (allowIsBinding_): elsewhere a trailing identifier would greedily
    // swallow the next statement's leading name (statements are newline-terminated without a token).
    ExprPtr parseIsAs() {
        auto l = parseComparison();
        while (atContextual("is") || atContextual("as")) {
            const bool isTest = peek().text == "is";
            auto p = advance().pos;
            auto e = mk(isTest ? ExprKind::Is : ExprKind::As, p);
            e->castType = parseType();
            if (isTest && allowIsBinding_ && at(TokKind::Identifier) &&
                !atContextual("is") && !atContextual("as"))
                e->text = advance().text;
            e->lhs = std::move(l);
            l = std::move(e);
        }
        return l;
    }
    ExprPtr parseComparison() {
        auto l = parseBitOr();
        while (at(TokKind::Lt) || at(TokKind::LtEq) || at(TokKind::Gt) || at(TokKind::GtEq)) {
            const char* op = at(TokKind::Lt) ? "<" : at(TokKind::LtEq) ? "<=" : at(TokKind::Gt) ? ">" : ">=";
            auto p = advance().pos;
            l = makeBinary(std::move(l), op, parseBitOr(), p);
        }
        return l;
    }
    ExprPtr parseBitOr() {
        auto l = parseBitXor();
        while (at(TokKind::Pipe)) { auto p = advance().pos; l = makeBinary(std::move(l), "|", parseBitXor(), p); }
        return l;
    }
    ExprPtr parseBitXor() {
        auto l = parseBitAnd();
        while (at(TokKind::Caret)) { auto p = advance().pos; l = makeBinary(std::move(l), "^", parseBitAnd(), p); }
        return l;
    }
    ExprPtr parseBitAnd() {
        auto l = parseShift();
        while (at(TokKind::Amp)) { auto p = advance().pos; l = makeBinary(std::move(l), "&", parseShift(), p); }
        return l;
    }
    ExprPtr parseShift() {
        auto l = parseAdditive();
        while (at(TokKind::Shl) || at(TokKind::Shr) || at(TokKind::UShr)) {
            const char* op = at(TokKind::Shl) ? "<<" : at(TokKind::Shr) ? ">>" : ">>>";
            auto p = advance().pos;
            l = makeBinary(std::move(l), op, parseAdditive(), p);
        }
        return l;
    }
    ExprPtr parseAdditive() {
        auto l = parseMultiplicative();
        while (at(TokKind::Plus) || at(TokKind::Minus)) {
            const char* op = at(TokKind::Plus) ? "+" : "-";
            auto p = advance().pos;
            l = makeBinary(std::move(l), op, parseMultiplicative(), p);
        }
        return l;
    }
    ExprPtr parseMultiplicative() {
        auto l = parseUnary();
        while (at(TokKind::Star) || at(TokKind::Slash) || at(TokKind::Percent)) {
            const char* op = at(TokKind::Star) ? "*" : at(TokKind::Slash) ? "/" : "%";
            auto p = advance().pos;
            l = makeBinary(std::move(l), op, parseUnary(), p);
        }
        return l;
    }
    ExprPtr parseUnary() {
        DepthGuard guard(*this); // unary chains (`!!!…x`) recurse here without passing parseExpr (G45)
        if (guard.exceeded) return mk(ExprKind::IntLit, peek().pos);
        if (isCastAhead()) return parseCast(); // `(i64)expr` binds at unary precedence
        if (at(TokKind::KwAwait)) {
            auto p = advance().pos;
            auto e = mk(ExprKind::Await, p);
            e->lhs = parseUnary();
            return e;
        }
        if (at(TokKind::Not) || at(TokKind::Minus) || at(TokKind::Tilde)) {
            const char* op = at(TokKind::Not) ? "!" : at(TokKind::Minus) ? "-" : "~";
            auto p = advance().pos;
            auto e = mk(ExprKind::Unary, p);
            e->text = op;
            e->lhs = parseUnary();
            return e;
        }
        return parsePostfix();
    }
    ExprPtr parsePostfix() {
        auto e = parsePrimary();
        for (;;) {
            if (at(TokKind::Dot) || at(TokKind::QuestionDot)) {
                bool nullSafe = at(TokKind::QuestionDot);
                advance(); // '.' / '?.'
                Token nameTok = expectMemberName("a member name");
                auto m = mk(ExprKind::Member, nameTok.pos); // anchor at the member name (tooling + diagnostics)
                m->flag = nullSafe;
                m->lhs = std::move(e);
                m->text = nameTok.text;
                e = std::move(m);
            } else if (at(TokKind::Lt) && (e->kind == ExprKind::Name || e->kind == ExprKind::Member) &&
                       genericCallAhead()) {
                // Generic construction / call: Name<TypeArgs>(args), e.g. List<i32>().
                auto call = mk(ExprKind::Call, e->pos);
                advance(); // '<'
                // Same pending-angle guard as parseTypeCore: a `>` borrowed to close this generic list
                // (pendingAngles_ > 0) must not be preceded by consuming a caller's separator comma.
                do { call->typeArgs.push_back(parseType()); } while (pendingAngles_ == 0 && accept(TokKind::Comma));
                expectAngleClose();
                expect(TokKind::LParen, "'('");
                call->lhs = std::move(e);
                if (!at(TokKind::RParen)) {
                    do { call->args.push_back(parseExpr()); } while (accept(TokKind::Comma));
                }
                expect(TokKind::RParen, "')'");
                e = std::move(call);
            } else if (at(TokKind::LParen) && idx_ > 0 && peek().pos.line == toks_[idx_ - 1].pos.line) {
                // P40 review r4: a call's `(` must start on the SAME LINE as its callee, like a subscript's `[`
                // (below) — a next-line `(…)` is a new statement. Before, `print(a)` followed by a line starting
                // `((x: i32) => print(x))(8)` was parsed as one call chain `print(a)(…)(8)`.
                auto p = advance().pos;
                auto call = mk(ExprKind::Call, p);
                call->lhs = std::move(e);
                if (!at(TokKind::RParen)) {
                    do { call->args.push_back(parseExpr()); } while (accept(TokKind::Comma));
                }
                expect(TokKind::RParen, "')'");
                e = std::move(call);
            } else if (at(TokKind::LBracket) && idx_ > 0 && peek().pos.line == toks_[idx_ - 1].pos.line) {
                // A subscript `[` must start on the SAME LINE as the expression it indexes: statements are
                // newline-terminated without a token, so a next-line `[…]` is a new statement (P37 D8: an
                // attribute list after an expression-bodied decl would otherwise be swallowed as an index).
                auto p = advance().pos;
                auto ix = mk(ExprKind::Index, p);
                ix->lhs = std::move(e);
                do { ix->args.push_back(parseExpr()); } while (accept(TokKind::Comma));
                expect(TokKind::RBracket, "']'");
                e = std::move(ix);
            } else if (at(TokKind::Not)) {
                auto p = advance().pos;
                auto na = mk(ExprKind::NullAssert, p);
                na->lhs = std::move(e);
                e = std::move(na);
            } else {
                break;
            }
        }
        if (at(TokKind::KwWith)) {
            auto p = advance().pos;
            auto w = mk(ExprKind::With, p);
            w->lhs = std::move(e);
            expect(TokKind::LBrace, "'{'");
            if (!at(TokKind::RBrace)) {
                do {
                    FieldInit fi;
                    fi.name = expectMemberName("a field name").text;
                    expect(TokKind::Assign, "'='");
                    fi.value = parseExpr();
                    w->fields.push_back(std::move(fi));
                } while (accept(TokKind::Comma) && !at(TokKind::RBrace));
            }
            expect(TokKind::RBrace, "'}'");
            e = std::move(w);
        }
        return e;
    }

    // Close a generic argument/parameter list, splitting `>>`/`>>>` so nested generics close correctly.
    bool acceptAngleClose() {
        if (pendingAngles_ > 0) { --pendingAngles_; return true; }
        if (at(TokKind::Gt)) { advance(); return true; }
        if (at(TokKind::Shr)) { advance(); pendingAngles_ = 1; return true; }
        if (at(TokKind::UShr)) { advance(); pendingAngles_ = 2; return true; }
        return false;
    }
    void expectAngleClose() { if (!acceptAngleClose()) error("expected '>'"); }

    // Lookahead: starting at a `<` after a name, is this `< types... > (` — i.e. a generic construction/
    // call — rather than a less-than comparison? Scans balanced angle/paren depth without consuming.
    bool genericCallAhead() const {
        int angle = 0, paren = 0;
        for (std::size_t i = idx_; i < toks_.size(); ++i) {
            switch (toks_[i].kind) {
                case TokKind::Lt: ++angle; break;
                case TokKind::Gt:
                    if (paren == 0 && --angle == 0) return next(i) == TokKind::LParen;
                    break;
                case TokKind::Shr:
                    if (paren == 0) { angle -= 2; if (angle <= 0) return next(i) == TokKind::LParen; }
                    break;
                case TokKind::UShr:
                    if (paren == 0) { angle -= 3; if (angle <= 0) return next(i) == TokKind::LParen; }
                    break;
                case TokKind::LParen: ++paren; break;
                case TokKind::RParen: if (paren == 0) return false; --paren; break;
                case TokKind::Identifier: case TokKind::Comma: case TokKind::Dot:
                case TokKind::Question:    case TokKind::Arrow:
                    break; // tokens that can appear inside a type argument list
                default:
                    return false; // anything else => this `<` is a comparison
            }
        }
        return false;
    }
    TokKind next(std::size_t i) const { return i + 1 < toks_.size() ? toks_[i + 1].kind : TokKind::End; }

    static bool isPrimitiveTypeName(const Token& t) {
        if (t.kind != TokKind::Identifier) return false;
        const std::string& n = t.text;
        return n == "i8" || n == "i16" || n == "i32" || n == "i53" || n == "i128" || n == "i64" || n == "u8" || n == "u16" ||
               n == "u32" || n == "u64" || n == "f32" || n == "f64" || n == "bool" || n == "char" ||
               n == "string";
    }
    static bool beginsExpr(TokKind k) {
        switch (k) {
            case TokKind::Identifier: case TokKind::IntLit: case TokKind::FloatLit: case TokKind::CharLit:
            case TokKind::StringLit: case TokKind::InterpStart: case TokKind::KwTrue: case TokKind::KwFalse:
            case TokKind::KwNull: case TokKind::KwThis: case TokKind::KwSuper: case TokKind::LParen:
            case TokKind::LBracket: case TokKind::Minus: case TokKind::Not: case TokKind::Tilde:
            case TokKind::KwIf: case TokKind::KwMatch: case TokKind::KwAwait:
                return true;
            default: return false;
        }
    }
    // A primitive-type cast `(i64)expr`: primitive type names are reserved (never variables), so this is
    // unambiguous.
    // P42 D22: `(Name)expr` too (an enum cast `(Color)4`; it used to parse as `(Color)` plus a stray statement
    // `4`). C#'s rule settles the `(a) - b` ambiguity: a cast only when the token after `)` begins an operand
    // and cannot continue an expression — so `-`, `+`, `[`, `.` and the postfix `!` keep `(a)` a parenthesized
    // value. Unlike C#, a `(` keeps it one too: `(twice)(4)` calls a function value (P40 review r5), and sema
    // turns `(Color)(n)` — the same call node as `Color(n)` — into the cast, as it does for `i32(n)`.
    // The operand must start on the `)`'s own line: statements are not separated by a token, so
    // `let y = (x)` followed by a line starting with a name stays two statements. Sema refuses a target that
    // is not a scalar or an enum, and says so when `Name` is a value (`(x) y`).
    // P43 #92: one exception to the `(` rule. `(Flags)(i32)(u16)x` — a named type followed by a group that is itself
    // a cast — is a cast over a cast: `(f)(i32)x` cannot be a call (a cast group is never an argument list's end:
    // the operand `x` would be left over), so the only reading is the cast. `(f)(x)` stays a call.
    bool isCastAhead() const { return castAheadAt(0); }
    bool castAheadAt(std::size_t k) const {
        if (peek(k).kind != TokKind::LParen || peek(k + 2).kind != TokKind::RParen) return false;
        if (isPrimitiveTypeName(peek(k + 1))) return beginsExpr(peek(k + 3).kind);
        // `is`/`as` are contextual infix keywords: `(x) is Foo` stays a test on a parenthesized value.
        const Token& next = peek(k + 3);
        if (next.kind == TokKind::Identifier && (next.text == "is" || next.text == "as")) return false;
        if (peek(k + 1).kind != TokKind::Identifier || next.pos.line != peek(k + 2).pos.line) return false;
        if (beginsCastOperand(next.kind)) return true;
        return next.kind == TokKind::LParen && castAheadAt(k + 3);
    }
    static bool beginsCastOperand(TokKind k) {
        switch (k) {
            case TokKind::Identifier: case TokKind::IntLit: case TokKind::FloatLit: case TokKind::CharLit:
            case TokKind::StringLit: case TokKind::InterpStart: case TokKind::KwTrue: case TokKind::KwFalse:
            case TokKind::KwNull: case TokKind::KwThis: case TokKind::KwSuper: case TokKind::Tilde:
            case TokKind::KwAwait:
                return true;
            default: return false;
        }
    }
    ExprPtr parseCast() {
        auto p = peek().pos;
        expect(TokKind::LParen, "'('");
        TypeRef ty = parseType();
        expect(TokKind::RParen, "')'");
        auto e = mk(ExprKind::Cast, p);
        e->castType = ty;
        e->lhs = parseUnary();
        return e;
    }

    // Is the upcoming `( ... )` a lambda parameter list (followed by `=>`)?
    bool isLambdaAhead() const {
        int depth = 0;
        std::size_t j = idx_;
        for (; j < toks_.size(); ++j) {
            TokKind k = toks_[j].kind;
            if (k == TokKind::LParen) ++depth;
            else if (k == TokKind::RParen) { if (--depth == 0) break; }
            else if (k == TokKind::End) return false;
        }
        return j + 1 < toks_.size() && toks_[j + 1].kind == TokKind::Arrow;
    }

    // `x => expr` / `x => { … }` — a single untyped parameter without parentheses. A typed or
    // multi/zero-parameter lambda still requires parens (`(x: T) => …`, `(a, b) => …`, `() => …`).
    ExprPtr parseBareLambda() {
        auto p = peek().pos;
        auto e = mk(ExprKind::Lambda, p);
        Param param;
        param.pos = peek().pos;
        param.name = expect(TokKind::Identifier, "a parameter name").text;
        e->params.push_back(std::move(param));
        expect(TokKind::Arrow, "'=>'");
        if (at(TokKind::LBrace)) { e->flag = true; e->block = parseBlock(); }
        else { e->flag = false; e->lhs = parseExpr(); }
        return e;
    }

    ExprPtr parseLambda() {
        auto p = peek().pos;
        auto e = mk(ExprKind::Lambda, p);
        expect(TokKind::LParen, "'('");
        if (!at(TokKind::RParen)) {
            do {
                Param param;
                param.pos = peek().pos;
                param.name = expect(TokKind::Identifier, "a parameter name").text;
                if (accept(TokKind::Colon)) param.type = parseType();
                e->params.push_back(std::move(param));
            } while (accept(TokKind::Comma));
        }
        expect(TokKind::RParen, "')'");
        expect(TokKind::Arrow, "'=>'");
        if (at(TokKind::LBrace)) { e->flag = true; e->block = parseBlock(); }
        else { e->flag = false; e->lhs = parseExpr(); }
        return e;
    }

    ExprPtr parseIfExpr() {
        auto p = peek().pos;
        expect(TokKind::KwIf, "'if'");
        auto e = mk(ExprKind::IfExpr, p);
        e->lhs = parseExpr();
        expect(TokKind::LBrace, "'{'");
        e->rhs = parseExpr();
        expect(TokKind::RBrace, "'}'");
        expect(TokKind::KwElse, "'else'");
        if (at(TokKind::KwIf)) {
            e->extra = parseIfExpr();
        } else {
            expect(TokKind::LBrace, "'{'");
            e->extra = parseExpr();
            expect(TokKind::RBrace, "'}'");
        }
        return e;
    }

    Pattern parsePattern() {
        Pattern pat;
        pat.pos = peek().pos;
        switch (peek().kind) {
            case TokKind::Identifier: {
                if (peek().text == "_") { advance(); pat.kind = PatKind::Wildcard; return pat; }
                std::string name = advance().text;
                // P43 #95 (D7): a case qualified by its union (or enum) — `Shape.Circle(r)`, `Shape.Dot`, `Mode.in`.
                if (at(TokKind::Dot)) {
                    advance();
                    pat.qualifier = std::move(name);
                    pat.qualifierPos = pat.pos;
                    const Token caseTok = expectMemberName("a case name after '.'");
                    pat.pos = caseTok.pos;
                    pat.kind = PatKind::Ctor;
                    pat.name = caseTok.text;
                    if (accept(TokKind::LParen)) {
                        if (!at(TokKind::RParen)) {
                            do { pat.sub.push_back(parsePattern()); } while (accept(TokKind::Comma));
                        }
                        expect(TokKind::RParen, "')'");
                    } else {
                        pat.noParens = true;
                    }
                    return pat;
                }
                if (at(TokKind::LParen)) {
                    pat.kind = PatKind::Ctor;
                    pat.name = name;
                    advance();
                    if (!at(TokKind::RParen)) {
                        do { pat.sub.push_back(parsePattern()); } while (accept(TokKind::Comma));
                    }
                    expect(TokKind::RParen, "')'");
                } else if (accept(TokKind::Colon)) {
                    pat.kind = PatKind::Binding;
                    pat.name = name;
                    pat.hasType = true;
                    pat.type = parseType();
                } else {
                    pat.kind = PatKind::Binding;
                    pat.name = name;
                }
                return pat;
            }
            case TokKind::LParen: {
                advance();
                pat.kind = PatKind::Tuple;
                if (!at(TokKind::RParen)) {
                    do { pat.sub.push_back(parsePattern()); } while (accept(TokKind::Comma));
                }
                expect(TokKind::RParen, "')'");
                return pat;
            }
            case TokKind::IntLit:  case TokKind::FloatLit: case TokKind::StringLit:
            case TokKind::CharLit: case TokKind::KwTrue:   case TokKind::KwFalse:
            case TokKind::KwNull:
                pat.kind = PatKind::Literal;
                pat.literal = parsePrimary();
                return pat;
            case TokKind::Minus: // P42 D22: a negative number (`-1 =>`) — enum values may be negative, and
                                 // `E.isDefined(n)` desugars to a match over them in this same shape
                if (peek(1).kind == TokKind::IntLit || peek(1).kind == TokKind::FloatLit) {
                    pat.kind = PatKind::Literal;
                    auto neg = mk(ExprKind::Unary, advance().pos);
                    neg->text = "-";
                    neg->lhs = parsePrimary();
                    pat.literal = std::move(neg);
                    return pat;
                }
                error("expected a pattern");
                pat.kind = PatKind::Wildcard;
                return pat;
            default:
                error("expected a pattern");
                pat.kind = PatKind::Wildcard;
                return pat;
        }
    }

    ExprPtr parseMatch() {
        auto p = peek().pos;
        expect(TokKind::KwMatch, "'match'");
        auto e = mk(ExprKind::Match, p);
        e->lhs = parseExpr(); // scrutinee
        expect(TokKind::LBrace, "'{'");
        while (!at(TokKind::RBrace) && !at(TokKind::End)) {
            const std::size_t armStart = idx_;
            MatchArm arm;
            arm.pattern = parsePattern();
            if (accept(TokKind::KwIf)) {
                const bool save = suppressLambda_;
                suppressLambda_ = true; // the guard's trailing `=>` is the arm arrow, not a lambda (#39d)
                arm.guard = parseExpr();
                suppressLambda_ = save;
            }
            expect(TokKind::Arrow, "'=>'");
            if (at(TokKind::LBrace)) { arm.bodyIsBlock = true; arm.block = parseBlock(); }
            else { arm.body = parseExpr(); }
            e->arms.push_back(std::move(arm));
            // P40 S8: progress guard. A token no arm sub-parser consumes (`Fail => throw …`: parsePrimary
            // reports and stops AT `throw`) used to spin this loop forever. On an arm error, skip to the next
            // top-level `,` or the match's closing `}` (balanced over nested brackets) so the parse always
            // advances, then resume with the next arm (the skip is bracket-balanced, so the cursor is exactly
            // re-synchronized and the panic can end here, like a statement's in parseBlock).
            if (panicked_ || idx_ == armStart) {
                if (idx_ == armStart && !at(TokKind::End)) advance();
                int depth = 0;
                while (!at(TokKind::End)) {
                    if (depth == 0 && (at(TokKind::Comma) || at(TokKind::RBrace))) break;
                    if (at(TokKind::LParen) || at(TokKind::LBrace) || at(TokKind::LBracket)) ++depth;
                    else if ((at(TokKind::RParen) || at(TokKind::RBrace) || at(TokKind::RBracket)) && depth > 0) --depth;
                    advance();
                }
                panicked_ = false;
            }
            accept(TokKind::Comma); // optional separator
        }
        expect(TokKind::RBrace, "'}'");
        return e;
    }

    ExprPtr parsePrimary() {
        SourcePos p = peek().pos;
        switch (peek().kind) {
            case TokKind::IntLit:    { auto e = mk(ExprKind::IntLit, p);    e->text = advance().text; return e; }
            case TokKind::FloatLit:  { auto e = mk(ExprKind::FloatLit, p);  e->text = advance().text; return e; }
            case TokKind::CharLit:   { auto e = mk(ExprKind::CharLit, p);   e->text = advance().text; return e; }
            case TokKind::StringLit: { auto e = mk(ExprKind::StringLit, p); e->text = advance().text; return e; }
            case TokKind::InterpStart: {
                auto e = mk(ExprKind::InterpString, p);
                e->chunks.push_back(advance().text); // leading chunk
                for (;;) {
                    e->args.push_back(parseExpr());   // a `${ ... }` hole
                    if (at(TokKind::InterpMid)) { e->chunks.push_back(advance().text); continue; }
                    e->chunks.push_back(expect(TokKind::InterpEnd, "end of interpolated string").text);
                    break;
                }
                return e;
            }
            case TokKind::KwTrue:    { advance(); auto e = mk(ExprKind::BoolLit, p); e->boolVal = true;  return e; }
            case TokKind::KwFalse:   { advance(); auto e = mk(ExprKind::BoolLit, p); e->boolVal = false; return e; }
            case TokKind::KwNull:    { advance(); return mk(ExprKind::NullLit, p); }
            case TokKind::KwThis:    { advance(); return mk(ExprKind::This, p); }
            case TokKind::KwSuper:   { advance(); return mk(ExprKind::Super, p); }
            case TokKind::KwExtern:  { // extern("<raw target code>") — the FFI escape hatch
                advance();
                expect(TokKind::LParen, "'('");
                auto e = mk(ExprKind::Extern, p);
                e->text = expect(TokKind::StringLit, "a raw target-code string").text;
                expect(TokKind::RParen, "')'");
                return e;
            }
            case TokKind::Identifier:
                if (!suppressLambda_ && peek(1).kind == TokKind::Arrow) return parseBareLambda(); // `x => …`
                { auto e = mk(ExprKind::Name, p); e->text = advance().text; return e; }
            case TokKind::KwIf:      return parseIfExpr();
            case TokKind::KwMatch:   return parseMatch();
            case TokKind::LBracket: {
                advance();
                auto e = mk(ExprKind::ListLit, p);
                if (!at(TokKind::RBracket)) {
                    do { e->args.push_back(parseExpr()); } while (accept(TokKind::Comma) && !at(TokKind::RBracket));
                }
                expect(TokKind::RBracket, "']'");
                return e;
            }
            case TokKind::LParen: {
                if (!suppressLambda_ && isLambdaAhead()) return parseLambda();
                advance();
                auto first = parseExpr();
                if (at(TokKind::Comma)) {
                    auto e = mk(ExprKind::TupleLit, p);
                    e->args.push_back(std::move(first));
                    while (accept(TokKind::Comma) && !at(TokKind::RParen)) e->args.push_back(parseExpr());
                    expect(TokKind::RParen, "')'");
                    return e;
                }
                expect(TokKind::RParen, "')'");
                return first;
            }
            default:
                // `throw` is a statement: there are no throw-expressions (P40 D12), so `Fail => throw …` gets
                // a targeted message rather than a bare "expected an expression".
                if (at(TokKind::KwThrow))
                    error("'throw' is a statement, not an expression — it cannot be a match arm or an operand");
                else
                    error("expected an expression");
                { auto e = mk(ExprKind::IntLit, p); e->text = "0"; return e; }
        }
    }
};

} // namespace

CompilationUnit parse(const std::vector<Token>& tokens, DiagnosticBag& diags) {
    Parser parser(tokens, diags);
    return parser.parseUnit();
}

} // namespace mintplayer::polyglot
