# P43 — Issue batch #85–#99: thirteen issues, one PR (PRD)

> **GitHub:** #85, #86, #89, #90, #91, #92, #93, #94, #95, #96, #97, #98, #99. Almost all of them came from porting
> ACadSharp to `.pg` for Mercator's DWG library (MintPlayer.Spark), on Polyglot 0.10.8.
> **Maintainer request (2026-11-30):** fix them in as few PRs as possible, preferably one. The language spec may
> change: Polyglot has two real consumers, so there is no backward-compatibility constraint (see the memory note
> "no backward compat").
> **Provenance:** a 6-agent read-only investigation. The evidence, with file:line references, is in
> [ANALYSIS.md](./ANALYSIS.md). Slices, spikes and the test matrix are in [PLAN.md](./PLAN.md).

- **Status:** Draft v1.0, 2026-11-30. Investigation complete. **Decisions D1–D17 (§2) gate coding.** ⚑ marks the
  ones that need the maintainer's call; the others are recommendations to ratify.
- **Branch:** `issue-85-99-batch`, off `master` at `5e40f0d`. **One PR.** It is large but cohesive: the 13 issues
  reduce to nine pieces of shared machinery (§3).

---

## 1. Problem

Twelve of the thirteen issues share one shape: **a valid `.pg` program builds with exit code 0, and the generated
code then does not compile or misbehaves.** That is the "never a miscompile" line of PRD §3. The thirteenth (#86) is
performance: an 800-module library with 50 roots builds in 41 s (C#) and 32 s (TS), against #83's 30 s acceptance,
and the language server re-analyzes everything on every keystroke.

| # | Symptom | Class |
|---|---|---|
| #89 | `if c { 1i16 } else { 0i16 }` → C# `(c ? 1 : 0)`, CS0266 / CS1503 | invalid C# |
| #97 | `handle ?? 0` on `i64?` → TS `handle ?? 0`, a runtime TypeError | runtime crash on TS |
| #91 | an imported module `let` read in a lets-less file → C# CS0103 | invalid C# |
| #96 | a nested `let` reused later in the enclosing block → C# CS0136 | invalid C# |
| #99 | enum member `String` refused as shadowing a TS global | over-refusal |
| #93 | `Map<string, T>.get` refused for `T: Named` | over-refusal |
| #94 | `entry.name.toUpper()` with `entry: T` emitted unlowered on C# and TS | invalid C# and TS |
| #92 | `(Flags)(i32)(u16)x` does not parse; a reserved-word parameter gives a bare error | parse gap + diagnostic |
| #95 | union cases cannot be built outside their module; three contradictory errors | over-refusal |
| #98 | a second `import … from "./a"` is ignored | over-refusal |
| #85 | Python modules collide in `sys.modules` across output directories | wrong code bound at run time |
| #90 | std helper files follow the import graph: duplicate classes, churn | duplicate identity + churn |
| #86 | cross-root sema repeated; the LSP has no debounce, no importers-only analysis, no eviction | performance |

## 2. Decisions — ratify before coding

| D | Issue | Decision | Recommendation |
|---|---|---|---|
| D1 | #89 #97 | How an unsuffixed integer literal gets its type when there is no slot | **One Core rule:** an unsuffixed literal takes the type of its *context*, which now also covers the other arm of `if`/`match`, the left side of `??`, and the sibling elements of a list literal. A suffixed literal keeps its own type. Non-literal arms of different widths widen losslessly; otherwise it is an error. |
| D2 | #89 | How C# spells a narrow-int conditional | Cast the whole expression on its IR type: `((short)(c ? 1 : 0))`. This applies to `Cond`, the native `??`, and a switch expression whose type is `i8`/`u8`/`i16`/`u16`. It is manifest data (the existing `wrapInt` table). The alternative, casting each literal, is noisier. |
| D3 | #91 | How C# reaches a module `let` | **Always qualify it:** `Lib.greeting`, using a new `node.isModuleGlobal` IR fact. Delete the conditional `using static` line. Qualifying always (not only across files) also removes member-versus-global mis-binding. |
| D4 | #96 | The C# scope legalizer | Rename **every** nested binder that collides with a name declared anywhere in an enclosing scope (the C# rule), not just `for` binders. Rebuild it on one generic IR walker. Rename only on a collision, so code without one emits byte-identical output. |
| D5 | #99 | What the runtime-global check applies to | **Scope bindings only.** Members are always qualified: enum cases, record fields, class and interface members, union case parameters. A **union case name** counts as a binding only on a target that binds it, which is existing manifest data (a target that lists `unionCase` in `unboundImports` does not bind it). Report each case at its own position. |
| D6 ⚑ | #92 | `(Name)(…)` and reserved words | Parser: `(Name)` followed by a group that is itself a primitive cast (`(i32)x`) is a cast. `(f)(x)` stays a call. `Parser::expect` reports "`'actual'` is a reserved word" at every identifier site. **⚑ Also make `expect`/`actual` contextual keywords** (they appear only in modifier position, and `actual` is a natural parameter name). That is a spec change. The fallback is a better message only. |
| D7 ⚑ | #95 | Union cases across modules | **Importing a union brings its cases**, for construction and for patterns. A case is also importable by name, which fixes "no export 'Circle'". **⚑ No qualified `Shape.Circle(…)` spelling** in this PR: emission is flat on every target, and a qualified form would also need pattern grammar. Instead, `Shape.Circle` gets a diagnostic that names the bare spelling. |
| D8 | #98 | Several import statements from one module | Their names are **merged**. Every statement's names are validated. The emitter merges them into one import per module (deterministic output). |
| D9 | #93 | Native `T?` from an extern binding | **Allowed** when `T` has at least one bound that is a reference-type declaration: a class, abstract class, record or union. It stays refused for an unbound `T`, and for a `T` whose bounds are only an interface, an enum or a marker (`INumber`/`IMapKey`). `satisfiesBound` also refuses a nullable type argument for a class-bound `T` (`Registry<Named?>`), because native `T?` would then hide absent versus present-null. |
| D10 | #94 | A bounded `T` in a generic body | **A bounded `T` exposes the members, operators and indexers of its bounds.** It is an error when no bound declares the member, or when two bounds of `A & B` declare it ambiguously. `x.anything` on an **unbounded** `T` is an error. `T` is assignable to its bound. This turns silent Unknowns into checks, so the end gate re-checks the corpus. |
| D11 ⚑ | #90 | Where the std files (and the C# shared prelude) go | **One copy per target per build**, in the target's **shared directory**. By default that is the common directory of all the outputs that target writes in the build. It can be overridden by a new top-level pgconfig key, `"sharedOutput"`, a template that accepts `%(TargetLanguage)`. The C# `__polyglot_prelude` moves there too. **⚑ The key name and the default.** |
| D12 | #90 | Std file content | A std file may depend only on **target-wide** options. A per-include option that would change a std file's bytes (today: the PHP namespace) is a build error that names the option. The sink's byte-compare stays as the guard. |
| D13 ⚑ | #85 | Python output becomes a package | Every output directory, from the shared directory down, gets an empty `__init__.py`. Imports are dotted relative (`from .util import f`, `from ..io.reader import R`). The entry runs as `python -m pkg.main`. **⚑ Python and PHP both declare `crossDirImports`** (PHP gets a relative `__DIR__` path template). D11 then holds on all three std-file targets, and the "closure split across directories" refusal disappears for them. |
| D14 ⚑ | #86 | What #86 delivers in this PR | (a) **LSP:** debounce, importers-only analysis, an O(1) buffer map, parse-cache eviction, the `sources_` leak. (b) `--timings`. (c) **CLI cross-root reuse:** one check per *connected component* of roots that share modules, then lower and emit per root (ANALYSIS F option A), gated on spikes S1/S2. The per-module checked-state cache (option B) is **not** in this PR; it is filed as its own issue if wanted. Incremental text sync is not in this PR. |
| D15 ⚑ | #86 | Namespace of one build | Roots that **share a module** are checked as one namespace. Two such roots may then not each declare an unrelated top-level `Foo`. That is already true on C#, where everything lands in one assembly; it becomes a rule on TS, Python and PHP too. Roots that share nothing stay independent. Each error is attributed to the roots whose closure contains the file. |
| D16 | #86 | Link names across roots | If spike S3 confirms that clashing free functions get different link names from different roots (ANALYSIS F blocker 2), D14(c) fixes that by construction, and it ships as a miscompile fix with a regression test. |
| D17 | #86 | LSP debounce policy | 200 ms of quiet, fixed on the server. Every request that reads the model (definition, hover, references, rename, completion, semantic tokens, document symbols) **first flushes** the dirty documents it depends on. That way a stale model is never served. |

## 3. Design by machinery

### 3.1 Contextual literal typing (D1, D2) — #89, #97

- **`retypeIntLiteral(expr, ty)`.** Extract the G3/R7 in-place retype out of `checkConvert`. It applies to unsuffixed
  literals, including under a unary minus, and falls back to `coerce()`.
- **`unifyArms(arms)`.** Used by `IfExpr`, `match`, the native `??` and a slot-less `ListLit`:
  1. If some arms are unsuffixed literals and the others have a type, retype the literals to that type.
  2. Join the rest with `joinArmType`/`isLosslessWiden`.
  3. Stamp the result on the node.
- #97 by itself is the native `??` branch calling `checkConvert(e.rhs, res, "'??' fallback")`, which keeps the
  nullable chain for `a ?? b ?? 0`. It then gets `0n` and `-1n` on TS through the existing `Int` rule.
- **C# manifest.** The `Cond`, coalesce and switch-expression rules wrap in `wrapInt` when `node.type` is a narrow
  int. No target names go into the Core.

### 3.2 Names in the emitted code (D3, D4, D5) — #91, #96, #99

- **#91.** Add `ir::Var::isModuleGlobal`, set where `liveModuleRead` is copied (lower.cpp ~1209–1223) and exposed to
  templates. The C# `Var` rule emits `<option.class>.<name>`. The `using static` line is deleted.
- **#96.** `CsScopeLegalizer` becomes a scope-stack pass, still gated on `forbidsShadowedLocals`:
  - Each scope's directly declared names are collected regardless of declaration order, seeded with the parameters.
  - Every nested binder whose name appears in an enclosing set gets `name__cs<N>` and a rename map over its scope.
  - The walker covers every construct listed in ANALYSIS B (#96), `LocalFunc` included.
  - It replaces the four hand-written visitors.
- **#99.** `NameCollector` tags each name as a Binding or a Member. Only Bindings are checked against `globals`.
  Union case names follow `unboundImports`. Diagnostics use `EnumCase.pos`/`UnionCase.pos`. The reserved and
  forbidden checks are unchanged.

### 3.3 Bounded type parameters (D9, D10) — #93, #94

- **`genericBounds_`.** A map from a type-parameter name to its resolved bounds. It is pushed and popped with
  `genericsInScope_`, so method-level parameters shadow class-level ones.
- **#93.** `nullableTypeParamIn`/`memberTypeOf` refuse only a `T` with **no reference bound**. No manifest change is
  needed, because every binding is already faithful under a class bound (ANALYSIS C).
- **#94.** `resolveMemberReceiver(recv)` maps a bounded `T` to the bound that declares the member, keeping that
  bound's type arguments. `findMemberOn` substitutes them as it does today. It is used in:
  - `checkMember`;
  - the method branch of `checkCall`;
  - the binary, unary and compound operator paths;
  - indexers.

  The receiver stays typed `T`, and only the result takes the member's type. Extension lookup still comes first.
  The `refuseTypeParamOperator` path is reconciled with the comment at sema.cpp:5171 (spike S6).

### 3.4 Front end (D6, D7, D8) — #92, #95, #98

- **#92.**
  - `isCastAhead` becomes `castAheadAt(k)`. It returns true for `(Name)` when `peek(3)` is `(` and `castAheadAt(3)`
    holds.
  - `Parser::expect(Identifier, what)` adds "`'<text>'` is a reserved word" when the current token is a keyword.
  - If D6 is ratified, `expect`/`actual` move to the contextual set, next to `from`/`as`/`is`.
- **#95.**
  - `validateImportNames` exports case names.
  - `ScopeChecker`/`scopeVisible` treat a case as visible when its union is imported (through a case-to-owner map),
    for both construction and patterns.
  - The diagnostic at sema.cpp:4736 names the bare case spelling.
  - The slice checks that an import naming only a case emits no empty import line on TS or Python.
- **#98.**
  - `scopeVisible` accumulates over all edges to the same file before refusing.
  - `validateImportNames` runs for every statement.
  - `buildImports` merges the edges for the same module.

### 3.5 Shared output directory and Python packages (D11, D12, D13) — #90, #85

- **The host computes `sharedDir[target]` before compiling.** It is the `sharedOutput` template, or else the common
  directory of every routed output of that target. The include-rule routing already works without compiling.
- **Core.** compiler.cpp:3617–3623 stops collapsing a std origin to `""`. It passes the std origin through to
  `moduleOutputDir`, and the host answers with `sharedDir`. Relative specifiers then come out of the existing
  `relativeSpecifier`.
- **PHP manifest.** Declares `crossDirImports` and a relative `require_once __DIR__ . '/<rel>'`.
- **Python manifest.**
  - Declares `crossDirImports` and a dotted relative specifier style. A new manifest property says how a relative
    path is spelled (slash or dotted), so no target name enters the Core.
  - The host writes `__init__.py` into every output directory from `sharedDir` down, records them in the outputs
    record (cleanup and `build --check` own them), and reserves the `__init__` stem.
- **Runners.** The conformance runner runs Python as `python -X utf8 -m <pkg>.<entry>`, with the working directory set
  to the package's parent.
- **Ownership.** One pgconfig owns its shared directory. If two configured projects write the same file with
  different bytes, the build fails, as the sink does today.
- **Synergy with D14(c).** Once a build knows all its roots and checks components together, emitting each std module
  once per target follows by construction.

### 3.6 Incremental analysis (D14–D17) — #86

**CLI.**
1. `--timings` puts scoped phase timers into `compileImpl` (link, sema, scope check, capability check, lower, emit,
   sink) and prints `parseCacheStats()`.
2. `compileMany(roots, target)`:
   - groups the roots into connected components over the shared-module graph;
   - links one unit per component, then runs one `check` and one `ScopeChecker`;
   - lowers and emits per root, slicing by origin;
   - recomputes the per-root facts (import graph, imported std, user origins, file options, prelude reach) from the
     module graph.
3. **Proof of equivalence.** Golden tests compare the output with N independent compiles, byte for byte, on all four
   targets. The only allowed difference is the link-name fix (D16).
4. The 50-top scale leg is tightened to the 30 s acceptance.

**LSP.**
- A reader thread parses framed messages into a mutex-guarded queue. All state stays on the main thread, which uses
  `wait_for` for the debounce.
- `didChange` marks the document dirty. A flush re-analyzes the dirty documents and the open documents whose closure
  (`sources_[uri].files`) contains them.
- A canonical-path-to-buffer map replaces the `fs::equivalent` scan.
- `didClose` and a watched-file delete evict parse-cache entries that no open closure still uses, through new
  `evictParseCache`/`pruneParseCache` functions. `didClose` also erases `sources_`.

## 4. Spec and documentation changes

- **SPEC.md:**
  - The contextual-literal rule (near :38 and :73).
  - The cast disambiguation, and the reserved-word list (contextual `expect`/`actual` if D6).
  - Union cases across modules (near :1587).
  - Merged import statements.
  - A bounded `T` in a generic body (near :547–555).
  - The native-`T?` rule (:557–564): "refused while V is a type parameter with no reference bound".
  - Runtime-global shadowing applies to scope bindings only.
  - §11: the std files live in the shared directory.
  - Python output is a package.
  - One namespace per connected component of roots (D15).
- **PRD §3.C:** a note that the #93 refusal is narrowed. Nothing is relaxed.
- **docs/plugin-authoring.md:**
  - `forbidsShadowedLocals` now covers every binder.
  - `identifiers.globals` applies to bindings only.
  - The new relative-specifier style property.
  - `crossDirImports` on Python and PHP.
  - `node.isModuleGlobal`.
- **docs/prd/PLAN.md:** the P43 entry. **CLAUDE.md:** the status line.

## 5. Release notes (draft)

**For `.pg` authors.** Code that used to emit broken output now compiles. Some code that was silently accepted now
fails to compile:
- A member read or call through an **unbounded** type parameter is an error. Through a bounded one it is checked
  against the bound (D10).
- Two roots of one build that share a module may not each declare an unrelated top-level name of the same spelling
  (D15).
- If D6 is ratified, `expect` and `actual` become usable as names.

**For consumers of the output.**
- TS, Python and PHP std files, and the C# shared prelude, move to the shared directory: by default the common
  directory of the target's outputs, or the `sharedOutput` setting.
- Python output is a package: every output directory has an `__init__.py`, imports are relative, and the entry runs
  with `python -m`.
- C# reads module lets as `Lib.x`; the `using static` line is gone.

**For plugin authors.**
- A new relative-specifier style property.
- `forbidsShadowedLocals` renames every colliding binder.
- `identifiers.globals` is checked against bindings only.

## 6. Out of scope, filed separately if wanted

- **Per-module checked-state cache** (#86 option B). It is the long-haul destination for the LSP, and is built on
  D14(c)'s front-end/back-end seam. This needs the maintainer's word: the one-PR rule forbids a silent "phase 2".
- **Incremental text sync** in the LSP. Its value is low once debounce and importers-only analysis exist.
- **Name collisions in the shared C# `Lib` class** (CS0102 for same-named lets or functions in two modules). This
  bug already exists.
- **Case names unique per closure** (a case name declared twice anywhere is an error). This would be needed only if
  a qualified `Shape.Circle` spelling is adopted later.

## 7. Risks

- **D10 turns Unknown into real checks.** A corpus program that reads members through a `T` may now be refused. The
  end gate re-checks every `.pg` program on CI.
- **D14(c) is the largest slice** (L). It is gated on S1, which shows where the 41 s goes, and on S2, the prototype.
  If S1 shows emit or the sink dominating, the plan changes before any code is written.
- **D13 changes how every Python program runs.** The runners and goldens change in the same slice.
- **The LSP reader thread** is the first `std::thread` in the CLI. The POSIX CI leg must link it (CMake `Threads`).
