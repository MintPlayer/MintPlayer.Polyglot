#pragma once

#include <array>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "mintplayer/polyglot/backend_spec.hpp"
#include "mintplayer/polyglot/ir.hpp"

// A code-generation backend turns the typed IR (ir::Module) into target source. This is the seam the P9
// declarative-plugin API grows from: today the C# and TS backends are first-party implementations selected
// through a registry by name, instead of an `if/else` on the target. Adding a target becomes "register a
// Backend"; at P9 a downloaded declarative spec becomes another Backend over this same interface.
//
// (Build-dependency declaration — NuGet PackageReferences, npm deps — attaches here at P10; for now a
// backend just turns IR into a source string.)

namespace mintplayer::polyglot {

// A §3.A language feature that a backend may or may not be able to emit on its target (PRD §3.E). The set
// is deliberately finite and closed — one flag per supported-surface feature whose availability genuinely
// varies across SDKs. The usable surface for a build is the *intersection* of the configured backends'
// supported features; using a feature a target lacks is refused at compile time (capability.hpp), distinct
// from a §3.B global refusal. C# and TS both support all of these today, so nothing is gated yet.
enum class Feature {
    ExtensionMethods,    // `extension fn T.m()` keeping `x.m()` call syntax (impossible on Java/Go/C++/PHP)
    OperatorOverloading, // `operator fn plus(...)`
    Properties,          // computed properties / indexers
    Iterators,           // `yield` sequences
    PatternMatching,     // `match` + discriminated unions
    Closures,            // lambdas
    Exceptions,          // throw / try / catch / finally
    Disposal,            // `use` deterministic disposal
    Inheritance,         // class `: Base` + `super`
    Async,               // `async fn` + `await` (single-threaded coroutines); a future PHP-like target may lack it
    BlockLambdas,        // statement-bodied lambdas `x => { … }` (Python lambdas are expression-only)
    WithExpressions,     // record update `expr with { f = v }` (until a target has a ctor-rebuild emission)
    // P26 slice 0 — the second-wave capability vocabulary (PRD §3.E / §4.11). All three are `native` (or
    // absent) on C#/TS/Python, so they gate/warn nothing today; they exist so a second-wave target that
    // lacks one refuses or warns instead of silently miscompiling — the no-retrofit discipline.
    MutableRefClasses,   // a mutable reference class (`var` field / object identity) — absent on Haskell/Elixir
    FixedWidthIntegers,  // sub-64-bit or unsigned int widths (i8/i16/i32/u8/u16/u32/u64) — emulated on Dart's single int
    Utf16Strings,        // `char` / UTF-16 code-unit strings — emulated on grapheme-string targets (Swift)
    PropertySetters,     // a property accessor-block SETTER (`var x: T { get …; set(v) {…} }`) — C#/TS/Python
                         // have native accessors; PHP (< 8.4) has no property setters, so it refuses (#39c)
};
const char* featureName(Feature f); // stable lowerCamel id for diagnostics, e.g. "extensionMethods"

inline constexpr Feature kAllFeatures[] = {
    Feature::ExtensionMethods, Feature::OperatorOverloading, Feature::Properties, Feature::Iterators,
    Feature::PatternMatching, Feature::Closures, Feature::Exceptions, Feature::Disposal, Feature::Inheritance,
    Feature::Async, Feature::BlockLambdas, Feature::WithExpressions,
    Feature::MutableRefClasses, Feature::FixedWidthIntegers, Feature::Utf16Strings,
    Feature::PropertySetters,
};

// P37 slice 0 — the keyed capability vocabulary. A capability is addressed by a string key: either a
// bare parent (`"operatorOverloading"` — the 16 Feature names plus the coverage-only entries like
// `"interfaces"`), or a `parent:child` refinement (`"operatorOverloading:eq"`,
// `"attributes:target.param"`). The vocabulary stays CLOSED and load-validated (PRD §3.E / P37 H5):
// sub-keying a fixed entry into a small set of grades is refinement, not per-feature growth, and a
// manifest declaring a key outside the vocabulary is a LOAD ERROR — never silently ignored. Stance
// lookup applies the umbrella rule: a `parent:child` key with no explicit manifest entry inherits the
// bare parent's stance (so PHP's `"operatorOverloading": false` covers every sub-key it doesn't
// override), and an absent parent is "native" (supported) as before.
bool isKnownCapabilityKey(const std::string& key);

// The plugin manifest schema version this compiler reads (P40). The loader refuses any other value —
// including a manifest with no `schema` at all — naming this one, so version skew between a plugin and
// the engine is loud instead of a silent misread.
inline constexpr int kPluginSchemaVersion = 2;

// One std overlay arm (P40 §0): the template, plus the manifest prelude keys it requires. The manifest
// spells it either as a plain string (no requirements) or as `{ "template": "...", "requires": [...] }`;
// the loader validates every required key against the declared `preludes`.
struct StdBinding {
    std::string tmpl;
    std::vector<std::string> preludeKeys;
    // P42: the object form's optional `"simple"` template — the spelling used where every placeholder it names
    // more than once is an operand that reads the same twice at no cost (a local, `this`, a literal, a plain field
    // chain). It lets a hot member inline a check (TS `Bytes.get`: `(($0 >>> 0) < $this.length ? $this[$0]! : …)`)
    // without evaluating an operand twice; any other use takes `tmpl`. Empty = no such form.
    std::string simpleTmpl;
};

// One target option a plugin declares in its manifest `options` block (P40 B1). A consumer sets it under
// pgconfig `targetOptions.<target>.<name>` (project level or per `include` rule), `--target-option
// <target>.<name>=<value>`, or an MSBuild property; rules read the resolved value as `option.<name>`.
//   defaultValue  — used when nothing sets it (must itself match `pattern`)
//   pattern       — an ECMAScript regex the WHOLE value must match; empty = any string
//   closureScope  — `"scope": "closure"`: every file of one import closure must resolve the same value
//                   (a namespace/wrapper name that differs between files that reference each other cannot link)
//   reserve       — the resolved value is claimed by the generated code, so a user identifier spelled the
//                   same is refused like an `identifiers.reserved` entry (the C# wrapper class name)
struct TargetOptionDecl {
    std::string name;
    std::string defaultValue;
    std::string pattern;
    bool closureScope = false;
    bool reserve = false;
};

class Backend {
public:
    virtual ~Backend() = default;
    virtual std::string name() const = 0;                 // stable id, e.g. "csharp" / "typescript"
    virtual std::string emit(const ir::Module& module) const = 0;
    // P38/issue #69: emit, and also report where each emitted line came from. `origins` is filled with
    // (outputLine, fileId, sourceLine) triples — empty unless the module asked for origin info and this
    // target declares an `originMapping`. The default ignores them, so a backend that does not record
    // origins needs no change at all.
    virtual std::string emitWithOrigins(const ir::Module& module,
                                        std::vector<std::array<int, 3>>& origins) const {
        origins.clear();
        return emit(module);
    }
    // The tri-state stance for a capability KEY (PRD §4.11 / P37 slice 0): "native" | "emulated" | "false".
    // supports() is the coarse gate (anything but "false"); the stance additionally lets the compiler WARN
    // on "emulated" — the "we rewrote your call site, here's why" surface. Implementations answering from a
    // declared map must apply the umbrella rule (see isKnownCapabilityKey): exact key, else the bare parent
    // of a `parent:child` key, else "native". The default supports everything.
    virtual std::string capabilityStance(const std::string& key) const {
        (void)key;
        return "native";
    }
    // Convenience overloads over the keyed source of truth (kept so the 16 legacy features stay typed at
    // call sites). Derived classes overriding the string virtual should `using Backend::capabilityStance;`
    // if they also call the Feature form on a derived-typed object.
    std::string capabilityStance(Feature f) const { return capabilityStance(std::string(featureName(f))); }
    bool supports(const std::string& key) const { return capabilityStance(key) != "false"; }
    bool supports(Feature f) const { return capabilityStance(f) != "false"; }
    // P37 D: how this target spells the compile-time constants LOWERING bakes into pre-rendered text
    // (Tier 1 attribute lines). Plugin-spec DATA (trueLit/falseLit/enumMemberOp/constArray*): the Core
    // is a pure engine and never compares target names — it cannot know what languages exist.
    struct ConstSpelling {
        std::string trueLit = "true";
        std::string falseLit = "false";
        std::string enumMemberOp = ".";
        std::string arrayOpen = "[";
        std::string arrayClose = "]";
    };
    virtual ConstSpelling constSpelling() const { return {}; }
    // Target trait flags (plugin spec data — see BackendSpec): modules link by compilation (no import
    // statements); nested-scope locals may not shadow outer ones (scope legalization); lambdas are
    // expression-only (block lambdas hoist to local functions).
    virtual bool linksWithoutImports() const { return false; }
    // Review r7: declaration kinds with no runtime binding — imported as `typeNames` / dropped (BackendSpec).
    virtual std::vector<std::string> typeOnlyImports() const { return {}; }
    virtual std::vector<std::string> unboundImports() const { return {}; }
    virtual LocalScoping localScoping() const { return LocalScoping::Lexical; }
    virtual NamespaceGranularity namespaceGranularity() const { return NamespaceGranularity::Closure; } // P43 D15
    virtual const ModuleLayout& moduleLayout() const { static const ModuleLayout none; return none; } // P43 D18
    // P43 D13: how a crossDirImports target spells a relative specifier, and the package-marker stem (BackendSpec).
    virtual const RelativeImports& relativeImports() const { static const RelativeImports esm; return esm; }
    virtual std::string packageMarker() const { return {}; }
    virtual std::string stdPackage() const { return {}; } // P47 D19
    virtual bool expressionOnlyLambdas() const { return false; }
    // A native compound assignment on a built-in scalar slot is faithful to the Binary rule (see
    // BackendSpec::nativeCompoundAssign); otherwise lowering expands it with single evaluation.
    virtual bool nativeCompoundAssign() const { return false; }
    // A variable operand is read late (BackendSpec::operandSnapshot non-empty, review r4 #9).
    virtual bool lateOperandReads() const { return false; }
    // A native `t ??= v` (BackendSpec::nativeCoalesceAssign); otherwise lowering expands it to an if-null store.
    virtual bool nativeCoalesceAssign() const { return false; }
    // A plain `t = v` evaluates the value before the target's parts (BackendSpec::assignValueFirst, review r5 #23).
    virtual bool assignValueFirst() const { return false; }
    // The plugin's rules check a `List<T>`/`T[]` index (BackendSpec::indexCheck "rule", P45 D15); else the target does.
    virtual bool checksElements() const { return false; }
    // The emitted file's extension (plugin manifest `fileExtension`, e.g. ".cs") — the build driver is
    // target-agnostic; what a target's output is CALLED is its plugin's business.
    virtual std::string fileExtension() const { return ".txt"; }
    // P40 review (#75): the target's line-comment token (plugin manifest `lineComment`, e.g. "//" or "#").
    // With it, Polyglot's ownership key for this target's outputs is the exact header LINE
    // `<lineComment> Generated by Polyglot.` (generatedHeaderLine()) — not a phrase found anywhere, so a
    // hand-written file that merely mentions the phrase is never mistaken for an output. Load-validated:
    // a declared token must match a header line some rule emits, and a manifest that emits the header
    // without declaring its token is refused. Empty = the target emits no header, so the CLI never
    // deletes, and never overwrites an unrecorded file, for it.
    virtual std::string lineComment() const { return {}; }
    std::string generatedHeaderLine() const {
        const std::string t = lineComment();
        return t.empty() ? std::string() : t + " " + kGeneratedByPolyglot;
    }
    static constexpr const char* kGeneratedByPolyglot = "Generated by Polyglot.";
    // Whether this target's emitted cross-module import specifiers may span directories (plugin
    // manifest `crossDirImports`, P30 slice 8). True: the compiler hands the import rule a FULL
    // relative specifier ("./name" or "../shared/name") computed from routed output dirs, and the
    // host may spread one closure across directories. False (default): specifiers are bare
    // basenames and the host must keep a closure in one directory (the CLI refuses a split).
    virtual bool crossDirImports() const { return false; }
    // P39/issue #71: WHERE the shared prelude (Option/Some/None + the program wrapper) goes in a
    // multi-file project build. Two independent knobs, because they gate two different things:
    //
    //   sharedPreludeFile — hoist it into one reserved `__polyglot_prelude` file instead of inlining it,
    //                       so N independent link roots don't each emit it (C#: CS0101/CS8863 in one
    //                       assembly). Only consulted when the host asked for a shared prelude.
    //   preludePerFile    — inline it into EVERY emitted file. Targets whose modules don't share a link
    //                       root (TS/Python/PHP) need their own copy; C# does not.
    //
    // These replace two `target.name() == "csharp"` comparisons in the compiler (issue #14's prelude
    // hoist). That was never a stylistic point: prelude prepending SHIFTS every recorded origin line
    // (EmitterBase, style-agnostic), Python is the only target that declares preludes, and P39 gives
    // Python a source-map sink — so correct line numbers would have depended on a string comparison.
    // Both default false: prelude in the entry file only, not split.
    virtual bool sharedPreludeFile() const { return false; }
    virtual bool preludePerFile() const { return false; }
    // P38/issue #69: how (and whether) this target records where each emitted line came from, so a
    // coverage tool can attribute generated code back to the `.pg` source. Plugin manifest
    // `originMapping`; absent = this target says nothing about origins and emits exactly as before.
    // The Core never asks "is this C#?" — `#line` is C# syntax and a v3 map is a TS convention, and BOTH
    // are carried here as data.
    virtual const OriginMapping& originMapping() const {
        static const OriginMapping kNone;
        return kNone;
    }
    // The names this target's GENERATED code claims (`identifiers.reserved` — scaffolding, synthesized
    // temps; trailing `*` = prefix family) and its runtime globals (`identifiers.globals`). A user
    // identifier colliding with either refuses at compile time (checkReservedNames, P19 §7).
    virtual const std::vector<std::string>& reservedIdentifiers() const {
        static const std::vector<std::string> kEmpty;
        return kEmpty;
    }
    virtual const std::vector<std::string>& globalIdentifiers() const {
        static const std::vector<std::string> kEmpty;
        return kEmpty;
    }
    // P40 review r6: user class/record names refused on this target -> the reason (`identifiers.classNames`).
    virtual const std::unordered_map<std::string, std::string>& refusedClassNames() const {
        static const std::unordered_map<std::string, std::string> kEmpty;
        return kEmpty;
    }
    // The target's std overlay arms (P19 slice 9b): the FFI templates its plugin ships for the std
    // SKELETONS embedded in Core — keyed "<Class>.<member>" / "<Class>.type" / "<Class>.constructor" /
    // "<receiver>.<extension>" / "<expectFnName>", flattened across std modules. The compiler injects
    // them onto the skeleton decls before capability-checking/lowering; a used member with no overlay
    // entry refuses (§3.E). Empty for a backend without std support.
    // P40 §0: each arm is a template plus the manifest prelude keys it `requires` (the binding's object
    // form); a plain-string binding requires nothing.
    virtual const std::unordered_map<std::string, StdBinding>& stdOverlays() const {
        static const std::unordered_map<std::string, StdBinding> kEmpty;
        return kEmpty;
    }
    // P40 B1: the options this target accepts (manifest `options`), in declaration order. Empty = none — any
    // option set for this target is then refused as unknown.
    virtual const std::vector<TargetOptionDecl>& options() const {
        static const std::vector<TargetOptionDecl> kEmpty;
        return kEmpty;
    }
};

// P40 B1: resolve the options a consumer set for `backend` against its declared `options`: every declared
// option gets a value (the given one, else its default). Returns false with `error` naming the problem on an
// option the target does not declare, or a value that does not match the option's `pattern` — never a silent
// ignore (a typo'd option would otherwise leave the default in force with no hint why).
bool resolveTargetOptions(const Backend& backend, const std::map<std::string, std::string>& given,
                          std::map<std::string, std::string>& resolved, std::string& error);

// The registered backend with this name, or nullptr if none.
const Backend* findBackend(const std::string& name);

// Names of all registered backends (for diagnostics / a future `--list-targets`).
std::vector<std::string> backendNames();

// Load a backend from its plugin artifact (`polyglot-plugin.json` bytes — Core stays IO-free, the host
// reads the file) and register it so findTarget()/findBackend() resolve it. The ENTIRE backend is data:
// the spec + rule tables interpreted by the shared emitter, plus the capability map `supports` answers
// from (a feature absent from the map is supported; `"blockLambdas": false` gates). Returns false and
// fills `error` on a malformed artifact — a plugin that fails validation is never partially registered.
// `replaceExisting` lets a config-pinned plugin SHADOW a same-named registration (P30: a pgconfig
// dependency wins over the in-box copy). The displaced backend stays alive for the process lifetime —
// BackendHandle holds raw pointers — but findBackend()/backendNames() see only the replacement.
bool loadBackend(const std::string& artifactJson, std::string& error, bool replaceExisting = false);

// Validate an artifact WITHOUT registering it (`polyglot install` checks a manifest before caching it —
// possibly for a target already loaded in this process). Same checks as loadBackend minus the name clash.
bool validateBackend(const std::string& artifactJson, std::string& error);

} // namespace mintplayer::polyglot
