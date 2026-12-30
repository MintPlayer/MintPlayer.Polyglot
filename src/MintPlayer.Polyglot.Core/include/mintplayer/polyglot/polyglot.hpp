#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "mintplayer/polyglot/ast.hpp"
#include "mintplayer/polyglot/diagnostics.hpp"
#include "mintplayer/polyglot/semantic_model.hpp"

// MintPlayer.Polyglot core library — public surface.
//
// P2 (walking-skeleton MVP): the pipeline lexer -> parser -> typed tree IR -> C#/TS backends is wired
// end to end for a minimal language subset. `compile()` is the deep facade over all of it; the per-pass
// pieces (lexer/parser/sema/emit) are internal headers. See docs/prd/PLAN.md.

namespace mintplayer::polyglot {

// The compiler facade. `version()` returns the toolchain's semantic version — injected at build time by the
// release pipeline (see polyglot.cpp / -DPOLYGLOT_VERSION), NOT a committed constant. This is the single
// definition point (PRD §4.16): only Core's polyglot.cpp compiles the version in; everything else calls
// version(). The pipeline is exposed via compile() below.
class Compiler {
public:
    static std::string version();
    // The logical name of every first-party std module (`std.io`, `std.encoding.cp1252`), in registry order. The prelude
    // `std.core` is not a module. `polyglot --list-std` prints it, so a check can cover each module (P46 D7).
    static std::vector<std::string> stdModules();
};

class Backend; // internal emit interface (backend.hpp); opaque on the public surface

// A validated, immutable reference to a loaded backend — what compile() emits with (P18, PRD §4.10).
// The compiled-in `Target` enum is gone: a target is a *name*, resolved once via findTarget() for the
// built-in backends today, and by a future loadBackend(specBytes) for installed data plugins — both
// yield this same handle type, so compile()'s signature never changes again. Validation happens at
// resolve time, not at emit: an unknown name yields a !ok() handle carrying the error, and compile()
// with it refuses with that diagnostic (never crashes, never guesses a default).
class BackendHandle {
public:
    BackendHandle() = default;
    bool ok() const { return backend_ != nullptr; }
    const std::string& name() const { return name_; }     // the requested target name (set even when !ok)
    const std::string& error() const { return error_; }   // why resolution failed ("" when ok)
    const Backend* backend() const { return backend_; }

private:
    friend BackendHandle findTarget(const std::string&);
    const Backend* backend_ = nullptr;
    std::string name_;
    std::string error_;
};

// Resolve a target name ("csharp" / "typescript" / "python") to its registered backend. An unknown
// name returns a !ok() handle whose error() lists the known targets.
BackendHandle findTarget(const std::string& name);

// One emitted output file of a multi-module build (§4.5): `basename` is the file's stem (its imported
// module's canonical basename), `code` its emitted source. `basename` is empty for the entry file (the CLI
// names it after the input). `sourcePath` is the module's canonical origin (an absolute file path for
// disk-resolved modules) — the host routes per-file outputs by it (P30 slice 7); empty for the synthesized
// `__polyglot_prelude` file, which has no source.
// P38/issue #69: one emitted line's origin — "output line N came from line `sourceLine` of the source the
// SourceMap calls `fileId`". Line-granular by design (PRD N1): column tracking would mean threading
// positions through the expression rule interpreter, which returns bare strings, and coverage only needs
// lines. Recorded for any target that declares an `originMapping`; the `#line` sink writes the information
// into the source instead, so only the source-map sink actually consumes these.
struct OriginRecord {
    int outputLine = 0; // 1-based line in the emitted file
    int fileId = 0;     // index into the EmitResult's SourceMap
    int sourceLine = 0; // 1-based line in that source
};

struct ModuleFile {
    std::string basename;
    std::string code;
    std::string sourcePath;
    std::vector<OriginRecord> origins; // P38: empty unless origin info was requested
    // P40 §0: this is the hoisted shared prelude (`__polyglot_prelude`, LibConfig::sharedPrelude). Its `code`
    // is this root's share only — empty when the root reaches no prelude. A host compiling several roots
    // writes ONE file from compileSharedPrelude() over the union of their EmitResult::preludeReach instead.
    bool sharedPrelude = false;
    // P42 D21: a std module's shared file (`__polyglot_std_<module>`) on a per-file-prelude target. `sourcePath`
    // is the module's logical name (`std.io`), not a path: the file follows the ENTRY's directory, like the
    // shared prelude. Its bytes depend on the std module and the closure-scoped target options (and on unit-wide
    // naming, e.g. a user overload of a std function), so roots sharing an output directory normally produce the
    // same file. A host writes it through its byte-comparing sink rather than skipping it as already produced,
    // so roots that would need different bytes fail loudly instead of linking against the wrong file.
    bool stdModule = false;
    // P42 R8: not emitted — LibConfig::moduleProduced said the host already produced this file in this build.
    // `code` and `origins` are empty; `basename` and `sourcePath` still name it (the host routes every file).
    bool produced = false;
};

// P42 D21: whether a file stem (no directory, no extension) takes the reserved prefix of the std modules' shared
// files, `__polyglot_std_`. ASCII case-insensitive, because a case-insensitive filesystem (Windows, the macOS
// default) would let `__POLYGLOT_STD_io` overwrite `__polyglot_std_io`. The compiler refuses a user module with such
// a basename; a host refuses an entry or a routed output file with such a name.
bool isReservedStdBasename(const std::string& basename);

// P40 §0 / S15: which prelude declarations a compile reached, and which std modules it linked — the inputs
// to the shared prelude's second phase. `names` holds declaration names (source and mangled spellings).
struct PreludeReach {
    std::vector<std::string> names;
    std::vector<std::string> stdModules;
};

// Maps a SourcePos.fileId to the source it came from, so cross-module positions stay unambiguous after the
// linker merges every module into one unit (§4.8). Index 0 is unknown/synthetic (the always-linked core
// prelude + anything unstamped). analyze() and compile() both assign the entry file id 1 and each
// transitively loaded module the next id. The stored identity is the module's canonical name: an on-disk
// path for resolver-loaded modules (which the LSP turns into a file:// location for cross-module
// go-to-definition), or a logical "std.x" for embedded std modules.
//
// P38/issue #69: the identity is stored VERBATIM — the Core does no IO, so it neither canonicalizes nor
// normalizes separators. Callers that need an on-disk path (the CLI's `#line` directives, the LSP's
// file:// URIs) must pass one in: `FileModuleResolver` already answers `weakly_canonical`, and the CLI
// canonicalizes the entry path at each compile() call site. A canon that is not a path (a logical "std.x")
// is exactly how origin emission recognizes "no resolvable source" and falls back to a hidden directive.
struct SourceMap {
    std::vector<std::string> files{std::string()}; // index 0 reserved for "unknown"
    int add(const std::string& canon) { files.push_back(canon); return static_cast<int>(files.size()) - 1; }
    const std::string& canon(int fileId) const {
        return (fileId > 0 && fileId < static_cast<int>(files.size())) ? files[fileId] : files[0];
    }
};

// Result of compiling one source to one target. On success `ok` is true and `code` holds the emitted
// source; on failure `ok` is false and `diagnostics` explains why (positions are 1-based).
// Module linking (§4.5): `code` is always the entry file. For a multi-module program `modules` additionally
// lists every imported user module's emitted file (each with its own `basename`); it is empty for a
// single-file program (then `code` is the whole output).
struct EmitResult {
    bool ok = false;
    std::string code;
    std::vector<ModuleFile> modules;
    std::vector<Diagnostic> diagnostics;
    // P38/issue #69: names every fileId this compile stamped, so a caller can resolve a position's origin
    // (`#line` directives, source maps, per-module diagnostics). Before P38 the build path passed no
    // SourceMap at all and every token was stamped fileId 0 — meaning a diagnostic from an imported module
    // was reported under the ENTRY file's name. Populated whenever compile() is given an `entryPath`.
    SourceMap sources;
    // P38: per-line origins for `code` (the entry file); each ModuleFile carries its own. Empty unless the
    // build asked for origin info AND the target declares a mapping. The HOST turns these into a sidecar:
    // the Core never learns where a file is routed, so it cannot compute map-relative source paths itself.
    std::vector<OriginRecord> origins;
    // P40 §0: populated when `modules` carries a shared prelude (ModuleFile::sharedPrelude) — what this root
    // reaches, for the host's union across roots.
    PreludeReach preludeReach;
    // P40 B1: the ENTRY file's resolved target options (every declared option, defaults filled in). A host
    // sharing one prelude file between roots compares these: roots that disagree on a closure-scoped option
    // cannot share it (the prelude's types live in that namespace).
    std::map<std::string, std::string> targetOptions;
    // P43 D14(c) (compileMany): this root imports no other module, so its own compile is the single-file one — the
    // host compiles it alone with `compile` (nothing else of the result is set).
    bool compileAlone = false;
};

// Answers "import specifier (+ importer) -> module source text" so the Core can load cross-file `.pg`
// modules WITHOUT doing any IO itself: the CLI implements this over the filesystem, tests over an
// in-memory map. `std.*` modules are served by the Core's embedded registry before a resolver is consulted,
// so an in-memory resolver still gets the std library for free. Resolvers never throw.
// P42 R8: two steps. `locate` names the module — its canonical path, the stable identity used for dedup + cycle
// detection (an absolute file path, or the logical module name) — and must not read it; std::nullopt means "not
// found" (an "unknown module" diagnostic). `read` returns the source of a module `locate` named; std::nullopt
// means it could not be read. The Core locates every import but reads each module once per compile (a module
// with five importers used to be read five times).
class ModuleResolver {
public:
    virtual ~ModuleResolver() = default;
    virtual std::optional<std::string> locate(const std::string& specifier,
                                              const std::string& importerCanonicalPath) = 0;
    virtual std::optional<std::string> read(const std::string& canonicalPath) = 0;
    // P47 D27: why `locate` found nothing, for the "unknown module" diagnostic. Empty = nothing to add. A resolver
    // that wraps another one forwards this.
    virtual std::string explain(const std::string& /*specifier*/, const std::string& /*importerCanonicalPath*/) { return {}; }
    // P47 S6: std modules (`std.math`) that a module sees without importing them, because the library it belongs to has
    // them in its own `lib`. They are visible in that module only. (A project's `lib` is LibConfig::libs.)
    virtual std::vector<std::string> implicitImports(const std::string& /*canonicalPath*/) { return {}; }
};

// P47 (issue #129): a module of ANOTHER Polyglot library, for the target being compiled. It is parsed and checked like any
// module but never emitted: the generated code refers to the library's own package.
struct ExternalModule {
    std::string library;    // the library's name, for messages ("circuits")
    std::string importRoot; // what an import of its package starts with on this target; empty = not published for it
    std::string module;     // the module's path inside the library, without extension ("geo/shapes")
    std::string sourceRoot; // the folder the library's modules are relative to, canonical like a module origin
    std::map<std::string, std::string> options; // the target options the library's package was generated with
    bool generate = false; // P47 D14: not published for this target, so this application generates the module itself
};

// The workspace "prelude": std modules auto-imported into every file (à la tsconfig `lib`). Each name maps
// to a std module (`"io"` -> `std.io`) and is imported whole-module, but is AMBIENT and lowest-priority — a
// lib-provided declaration loses silently to any user declaration or explicit import of the same name.
// Sourced by the CLI (a `--lib` flag now, `pgconfig.json` "lib" later); the Core just receives the names.
// P47 D19/D20 (issue #129): the std types a target emits as its own (Option, Set, …) come from one shared package in a
// library and in a project that uses one, so that a value can go from one library to another. `Use`: the output refers to
// that package and holds no std file. `Build`: the output is that package (compileStdPackage). The host decides once per
// project: two files of one project must agree on what `Option` is.
enum class StdPackage { None, Use, Build };

struct LibConfig {
    std::vector<std::string> libs;
    StdPackage stdPackage = StdPackage::None;
    bool library = false; // P47 D17: this project is a library, so it emits every attribute, queried here or not
    // P47: says that a module (its canonical path) belongs to another library. Asked once per user module and target.
    // Unset, or no value = a module of this project.
    std::function<std::optional<ExternalModule>(const std::string& target, const std::string& origin)> externalModule;
    // P30 slice 8: routes a module ORIGIN ("" = the entry file, else its canonical source path) to
    // its emitted output DIRECTORY — an opaque, consistently normalized key the compiler only ever
    // compares and diffs lexically (Core stays IO-free). Set by the CLI when include rules may
    // spread a closure across directories on a `crossDirImports` target; unset = flat layout
    // (specifiers stay "./<basename>", byte-identical).
    std::function<std::string(const std::string& origin)> moduleOutputDir;
    // pgconfig `forbiddenIdentifiers` (P19 design note 7): (target-or-"*", name) pairs refused by checkReservedNames
    // when compiling for a matching target. Project policy, carried with the lib config for plumbing economy.
    std::vector<std::pair<std::string, std::string>> forbiddenIdentifiers;
    // P40 B1: the target options a consumer set (pgconfig `targetOptions`, an `include` rule's
    // `targetOptions`, `--target-option`), as (target, file origin) -> option -> value. `origin` is "" for the
    // entry file, else a module's canonical source path (the moduleOutputDir convention). The Core calls it
    // once per emitted file with the ACTIVE target's name — a data lookup, like forbiddenIdentifiers; it
    // never compares the name — then validates the answer against the plugin's declared `options` (unknown
    // option / pattern mismatch refuse) and fills in the defaults. Unset = nothing set: every option takes
    // its manifest default (byte-identical output).
    std::function<std::map<std::string, std::string>(const std::string& target, const std::string& origin)>
        targetOptions;
    // §4.5 / issue #14: this compile is one unit of a multi-file C# PROJECT build (the CLI sets it when given
    // 2+ inputs). When set, the C# backend hoists the shared runtime prelude (Option/Some/None + the
    // PolyglotStd class) into a single reserved `__polyglot_prelude` file instead of inlining it, so N
    // independent link roots don't each emit it (which collides as CS0101/CS8863 in one assembly). Off = the
    // single-file behavior (prelude inlined) — byte-identical. C#-only; TS/Python/PHP inline it per file safely.
    // P40 §0: the prelude is pruned to what is reached, so roots no longer agree on its content — the host
    // builds the one file in a second phase (compileSharedPrelude) from the union of every root's reach.
    bool sharedPrelude = false;
    // P38/issue #69: emit origin information so generated code can be attributed back to the `.pg` source
    // (a coverage run then reports against the `.pg`, with `.pg` line numbers). Opt-in — the CLI spells it
    // `--origin-info`, which is what it means for C#; a target expresses HOW it records origins in its
    // plugin manifest's `originMapping`, so this flag stays target-neutral. Off (the default) = every
    // target emits byte-for-byte as before. A build whose targets ALL lack `originMapping` refuses rather
    // than silently doing nothing.
    bool originInfo = false;
    // P40 B7: routes a module ORIGIN ("" = the entry file — and the prelude, which follows it — else its
    // canonical source path) to the CANONICAL directory its emitted file is written into. Origin paths are
    // then emitted relative to that directory (ir::Module::originBaseDir), so committed origin-info output
    // does not depend on where the repository is checked out. Unset = absolute paths.
    std::function<std::string(const std::string& origin)> originBaseDir;
    // P41 D4 / P42 R8 (D16): whether the host has ALREADY produced this user module's file for the active target in
    // this build (an earlier root's closure reached it; the text is a function of the module's own source). The
    // Core then skips emitting it — its ModuleFile comes back `produced`, with no code — so N tops over a shared
    // closure emit each module once instead of N times. Asked once per user module of a partitioned emit, with
    // its canonical source path and emitted basename. Unset = every file is emitted.
    std::function<bool(const std::string& origin, const std::string& basename)> moduleProduced;
    // P43 D18: the directory a module's namespace is relative to on a target with a module layout (C#, PHP): the
    // pgconfig's directory, canonical and forward-slashed like the module origins. Empty = the entry file's directory.
    // A module outside it is a build error on such a target.
    std::string sourceRoot;
};

// Compile Polyglot source text to a single target. Runs lex -> parse -> (link imported + lib modules) ->
// check -> emit, stopping at the first pass that reports errors (no partial/garbage output on failure).
// A !ok() handle (unknown target) refuses immediately with its resolution error as the diagnostic.
// `resolver` loads non-std (`import … from "./x"` / `"a.b"`) modules; nullptr = std modules only.
// `lib` auto-imports the named std modules (the prelude); empty = none.
// `entryPath` names the entry source for the returned `SourceMap` (fileId 1) — pass the canonical on-disk
// path when the caller has one; empty keeps the historical behaviour of an unnamed entry ("<entry>").
EmitResult compile(const std::string& source, const BackendHandle& target, ModuleResolver* resolver = nullptr,
                   const LibConfig& lib = {}, const std::string& entryPath = {});

// `polyglot check` (P40 review r3 item 5): the full compile pipeline — front end, every target's capability
// gate (an `expect fn` with no `actual` for a target), lowering — once per target in `targets`, with the
// diagnostics merged (each distinct one once, in first-seen order). So check refuses exactly what a build
// for those targets refuses. `code` is left empty; `ok` is true only when every target compiles.
EmitResult checkForTargets(const std::string& source, const std::vector<BackendHandle>& targets,
                           ModuleResolver* resolver = nullptr, const LibConfig& lib = {},
                           const std::string& entryPath = {});

// P40 §0 / S15 — phase 2 of the shared prelude. A multi-root project build compiles every root first (each
// reports EmitResult::preludeReach), then calls this ONCE with the union: `code` is the one shared prelude
// file, pruned to exactly what some root reaches. `ok` with an EMPTY `code` means no root reaches any prelude
// declaration — the host then writes no prelude file (and removes a stale one).
EmitResult compileSharedPrelude(const BackendHandle& target, const PreludeReach& unionReach, const LibConfig& lib = {});

// P47 D19: the sources of the shared std package for one target: every std module, complete. Each file is a ModuleFile
// whose `basename` is its path in the package.
EmitResult compileStdPackage(const BackendHandle& target, const LibConfig& lib = {});

// P43 D14(c) (issue #86, slice 14) — several link roots of ONE project compiled together: one link, one check, one
// lowering, and every module file emitted once (each module's text depends only on the module and what it imports,
// PLAN slice 14 rule R1). One result per root, in order, shaped exactly like `compile(root.source, …, root.path)`:
// `code` is the root's own file, `modules` its closure's other files (a module an earlier root of this call — or
// the host, `lib.moduleProduced` — already produced comes back `produced`, with no code), and `diagnostics` the
// warnings positioned in its closure. Every callback of `lib` is asked with canonical paths only, never "".
// Empty = the roots could not share one compile (an error anywhere, roots that disagree on a closure-scoped
// option, a module layout with no source root and roots in different folders): the host compiles each root alone,
// which also reports the exact diagnostics. Attribute records are materialized for the queries of ALL the roots
// (a build-level fact: the shared module holds the record whichever root's query needs it).
struct RootSource {
    std::string path;   // the root's canonical path (its SourceMap entry and every callback's origin)
    std::string source;
};
std::vector<EmitResult> compileMany(const std::vector<RootSource>& roots, const BackendHandle& target,
                                    ModuleResolver* resolver, const LibConfig& lib);

// Re-print source as canonical Polyglot (lex -> parse -> pretty-print). On success `code` holds the
// formatted source. This is the parser-fidelity surface (P3): running it twice is idempotent.
EmitResult format(const std::string& source);

// The non-std `import … from "spec"` specifiers a source declares (lex + parse only — no sema, no resolver).
// The CLI uses this to build a multi-file project's import graph (which inputs are imported by another) so
// it emits each linked module exactly once (§4.5). `std.*` specifiers are excluded (the inlined prelude).
std::vector<std::string> importSpecifiers(const std::string& source);

// The front-end-only result for editor tooling (PRD §4.8): runs lex -> parse -> link -> check and returns
// the checked AST, its diagnostics, a position-indexed `SemanticModel`, and the `SourceMap` naming each
// fileId. This is what `polyglot lsp` queries for diagnostics, go-to-definition, and document symbols.
// Diagnostics are returned even when non-empty; the model is populated when the front end reaches `check`
// (so a file with only type errors still answers go-to-def), and is empty when lex/parse/link fails first.
struct AnalysisResult {
    CompilationUnit unit;                  // the checked (merged) AST — move-only
    std::vector<Diagnostic> diagnostics;
    SemanticModel model;
    SourceMap sources;
};
// `entryPath` names the entry file in the SourceMap (its own definitions get fileId 1); pass the document
// path from the editor. Empty is fine for one-off checks that don't need cross-module locations.
AnalysisResult analyze(const std::string& source, ModuleResolver* resolver = nullptr,
                       const LibConfig& lib = {}, const std::string& entryPath = "");

// The embedded source of a first-party module by logical name ("std.io", "std.math", "std.core", …) — the
// language server serves these as read-only virtual documents so go-to-definition can open a std symbol's
// declaration. Empty when `name` isn't a known embedded module.
std::string embeddedModuleSource(const std::string& name);

// P43 S1 (`build --timings`): wall-clock totals per compile phase, summed over every compile() of the process. Off by
// default (a disabled timer costs one relaxed atomic load). A host enables it before building and reads the totals
// after; the phases are the front end's link, sema and scope check, the target passes, lowering, and the emit.
struct PhaseTiming {
    std::string phase;
    double seconds = 0;
    std::size_t count = 0; // how many times the phase ran
};
void enablePhaseTimings(bool on);
std::vector<PhaseTiming> phaseTimings(); // in first-run order
// A scoped timer a host can use for its own phases (the CLI's file writes); a no-op while timings are off.
class PhaseTimer {
public:
    explicit PhaseTimer(const char* phase);
    ~PhaseTimer();
    PhaseTimer(const PhaseTimer&) = delete;
    PhaseTimer& operator=(const PhaseTimer&) = delete;
private:
    const char* phase_;
    long long startNs_ = -1; // -1 = timings were off when the timer started
};

} // namespace mintplayer::polyglot
