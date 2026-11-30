# P43 — Issue batch #85–#99: thirteen issues, one PR (PRD)

> **GitHub:** #85, #86, #89, #90, #91, #92, #93, #94, #95, #96, #97, #98, #99. Almost all of them came from porting
> ACadSharp to `.pg` for Mercator's DWG library (MintPlayer.Spark), on Polyglot 0.10.8.
> **Maintainer request (2026-11-30):** fix them in as few PRs as possible, preferably one. The language spec may
> change: Polyglot has two real consumers, so there is no backward-compatibility constraint. In the grilling round,
> the maintainer asked for **the most robust and semantically correct option over the quickest one**.
> **Provenance:** a 6-agent read-only investigation, with the evidence in [ANALYSIS.md](./ANALYSIS.md), and then a
> grilling round on 2026-11-30 that locked every decision (§2). Slices, spikes and the test matrix are in
> [PLAN.md](./PLAN.md).

- **Status:** v2.0, 2026-11-30. **Decisions D1–D18 are locked** (§2).
- **Branch:** `issue-85-99-batch`, PR #100. **One PR.** It is large: the grilling round brought in module-scoped
  names (D15) and a new C#/PHP output layout (D18), which together are the PR's largest change.

---

## 1. Problem

Twelve of the thirteen issues share one shape: **a valid `.pg` program builds with exit code 0, and the generated
code then does not compile or misbehaves.** That crosses the PRD §3 line "never a miscompile". The thirteenth (#86)
is about performance:
- An 800-module library with 50 roots builds in 41 s on C# and 32 s on TS, against #83's 30 s acceptance.
- The language server re-analyzes everything on every keystroke.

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

## 2. Decisions — locked 2026-11-30

The grilling round answered D6, D7, D9, D11, D12, D13, D14, D15 and D18. The rest are the recommendations, which have
one semantically correct answer each.

| D | Issue | Decision |
|---|---|---|
| D1 | #89 #97 | An unsuffixed integer literal takes the type of its **context**. That now also covers the other arm of `if`/`match`, the left side of `??`, and the sibling elements of a list literal. A suffixed literal keeps its own type. Non-literal arms of different widths **widen losslessly** (`i16` with `i32` gives `i32`). When no lossless common type exists (`i64` with `u64`), it is an error. |
| D2 | #89 | C# casts a narrow-int `Cond`, native `??` or switch expression **as a whole**, on its IR type: `((short)(c ? 1 : 0))`. This is manifest data (the `wrapInt` table). |
| D3 | #91 | A module-level `let` is read through **its module's class** (D18), qualified whenever the reader is another module. The conditional `using static` line goes away. |
| D4 | #96 | The legalizer renames **every** nested binder that collides, on one generic IR walker. It renames only on a collision, so code without one emits byte-identical output. *Extended while building (slice 5):* the collision rule is the target's manifest trait `localScoping` — `noShadow` (C#: a name declared anywhere in an enclosing scope, CS0136) or `function` (Python, PHP: a binding still in scope, which a function-scoped target would overwrite — a latent silent miscompile found by the slice) — replacing the boolean `forbidsShadowedLocals`. |
| D5 | #99 | The runtime-global check applies to **scope bindings only**. A union case name counts as a binding only on a target that binds it (one without `unionCase` in `unboundImports`). Each case is reported at its own position. |
| D6 | #92 | **A keyword is a valid name wherever a name is the only possible meaning:** after `.` (`file.open()`), and as the name in a member, field or enum-case declaration (`fn open()`, `var in: i32`). It stays reserved in binding positions (parameters, locals, top-level names), and `Parser::expect` reports "`'actual'` is a reserved word". Separately, `(Name)` followed by a primitive cast group (`(i32)x`) is a cast, and `(f)(x)` stays a call. Every target must escape a keyword-named member (Python `in_`, C# `@in`). |
| D7 | #95 | **Importing a union brings its cases**, which may be written **bare (`Circle(r)`) or qualified (`Shape.Circle(r)`)**, in expressions and in patterns. A case is also importable by name. A bare case that two visible unions share is an error that asks for the qualified form. |
| D8 | #98 | Several import statements from one module **merge their names**. Every statement's names are validated. The emitter writes one import per module. |
| D9 | #93 | Native `T?` from an extern binding is allowed when `T` is **known to be a reference type**: a bound is a class, abstract class, record or union, or the bound list carries the new **`class` marker** (`T: class`, `T: class & ITableEntry`). C# emits `where T : class, …`; TS, Python and PHP erase it. `satisfiesBound` refuses a value-type argument (a primitive or an enum) for a `class`-marked `T`, and a nullable argument (`Registry<Named?>`) for any reference-bound `T`. It stays refused for an interface-only bound without the marker, and the diagnostic suggests `class`. *Extended while building (slice 6):* the same predicate decides `T?`'s representation — a reference type parameter's user-written `T?` stays a native nullable instead of becoming `Option<T>`, so #93's `fn get(name): T?` is a `Layer?` to its caller; `class` beside a class bound, `INumber` or `IMapKey` is refused (C# CS0450/CS0449). The marker is chosen so that a future `struct` feature changes nothing. |
| D10 | #94 | **A bounded `T` exposes its bounds' members, operators and indexers** inside a generic body. Reading a member on an unbounded `T` is an error. `T` is assignable to its bound. With `T: A & IB`, the member class `A` declares wins over the same member in `IB`. Only two interfaces declaring it with conflicting types is an ambiguity error. *Refined in slice 7: two interfaces reaching different declarations of it are ambiguous even with equal types (C# CS0121); see §3.3.* |
| D11 | #90 | **One copy of each std file (and of the C# shared prelude) per target per build**, in the target's **shared directory**. That directory comes **from the config, never from the module graph**: the output template's leading directory part, up to the first macro that varies per module (`%(Filename)`, `%(Directory)`, `%(RecursiveDir)`; `%(TargetLanguage)` is allowed). With several include rules, it is the common directory of their leading parts. Without a pgconfig, it is `--out`. A new top-level `sharedOutput` key overrides it. An empty leading part means the pgconfig's own directory. By construction it is an ancestor of every output. |
| D12 | #90 | The C#/PHP **`namespace` option becomes target-wide**: it is the root namespace. Std files are emitted in the root namespace and, for namespace purposes, act as modules in the root source folder. A root-folder type that has the same name as a std type the build uses is refused by D18's same-folder rule. A std file depends only on target-wide options. |
| D13 | #85 | **Python output is a package.** Every output directory from the shared directory down gets an empty `__init__.py`. Imports are dotted relative (`from .util import f`, `from ..io.reader import R`). The entry runs as `python -m <pkg>.main`. Every name that appears **inside** an emitted import (each subdirectory below the shared directory, and every module stem) must be a Python identifier, which a manifest-declared rule enforces as a build error. The shared directory itself is the top package; it never appears in an emitted import, and `-m` accepts any name for it (spike S4). **Python and PHP declare `crossDirImports`**. For PHP this is required by D11: a subfolder module has to reach the std files. |
| D14 | #86 | (a) **LSP:** debounce, importers-only analysis, an O(1) buffer map, parse-cache eviction, the `sources_` leak. (b) **`--timings`**. (c) **`compileMany`:** one link and check per *connected component* of roots that share modules, then lower and emit per root. **Stop point:** if spike S1 shows the time is not in link, sema and lower, revisit before building (c). The per-module checked-state cache (ANALYSIS F option B) is not in this PR. **Amended at the S2 gate (2026-11-30, maintainer: "go for ~8 s in this PR", then "module-local, then share"):** lowering and emission are shared too — one link, check and lower for all the roots of a build, every module file emitted once — which first needs every output decision made module-local (D16's rules R1–R3, PLAN slice 14). |
| D15 | #86 | **Names are module-scoped.** A declaration is visible only in its own module and in the modules that import it. Two modules may declare the same name, and it is an error only where **one module sees both**. That replaces "the modules of one closure share one namespace" (SPEC.md:1578, sema.cpp:1448). D14(c) therefore needs no new language rule: checking a component once is purely a speed-up. |
| D16 | #86 | Link names become **module-local** (D15 + D18), so they are stable whichever root emits a shared module. Spike S3's case becomes a regression test. **Widened at the S2 gate (2026-11-30) to every output decision:** **R1** — a module's emitted text depends only on the module, what it imports (downward, transitively), the target and the config, never on importers, siblings or other roots; **R2** — a clash between a module's own emitted name and one it imports is resolved in the importer (TS/Python import the name under an alias, `twice as twice$geom`); **R3** — a refusal about two declarations applies where one module sees both. The one exception is attribute-record materialization, which stays query-driven (SPEC §9, "unqueried emits nothing") and becomes a build-level fact (a record is emitted when any root's query needs it). |
| D17 | #86 | LSP debounce: 200 ms of quiet, fixed on the server. Every request that reads the model first flushes the dirty documents it depends on, so a stale model is never served. Incremental text sync is not in this PR. |
| D18 | D15 on C# and PHP | **Directory = namespace, file = class** (Kotlin's `FileNameKt` approach). Types go into `<root namespace>.<Relative.Source.Dir>`. Module-level functions and lets go into **a static class per module** (PHP: a final class with static methods and static properties), named after the file. A cross-module reference gets a `using`/`use` line or the qualified name, derived from the import edges. The only refusal left is **two modules in one folder declaring the same type name**, and only on C# and PHP, through a manifest fact. The per-module class's exact spelling is settled in the slice; it must never collide with a type in its folder. The shared `PolyglotProgram` class, and its CS0102 collisions, disappear. |

## 3. Design by machinery

### 3.1 Contextual literal typing (D1, D2) — #89, #97

- **`retypeIntLiteral(expr, ty)`.** Extract the G3/R7 in-place retype out of `checkConvert`. It applies to unsuffixed
  literals, including under a unary minus, and falls back to `coerce()`.
- **`unifyArms(arms)`.** Used by `IfExpr`, `match`, the native `??` and a slot-less `ListLit`:
  1. If some arms are unsuffixed literals and the others have a type, retype the literals to that type.
  2. Join the rest with `joinArmType`/`isLosslessWiden`. If no lossless join exists, report an error.
  3. Stamp the result on the node.
- **#97.** The native `??` branch calls `checkConvert(e.rhs, res, "'??' fallback")`, keeping the nullable chain for
  `a ?? b ?? 0`. TS then gets `0n` and `-1n` through the existing `Int` rule.
- **C# manifest.** The `Cond`, coalesce and switch-expression rules wrap in `wrapInt` when `node.type` is a narrow
  int.

### 3.2 Legalizer and runtime globals (D4, D5) — #96, #99

- **#96.** `CsScopeLegalizer` becomes `ScopeLegalizer`, a scope-stack pass gated on the `localScoping` trait (`noShadow`, `function`; `lexical` runs nothing):
  - Each scope's directly declared names are collected regardless of declaration order, seeded with the parameters.
  - Every nested binder that collides gets `name__cs<N>` (noShadow: its name is declared in an enclosing scope) or
    `name__sh<N>` (function: its name is bound in an enclosing scope and still live), and a rename map over its scope.
  - A lambda or local function is a fresh declaration space (C# 8; its own function on Python/PHP).
  - The walker covers every construct listed in ANALYSIS B (#96), `LocalFunc` included.
  - It replaces the pass's four hand-written visitors with `ir::forEachChild` (ir.cpp).
- **#99.**
  - `NameCollector` tags each name as a Binding or a Member, and only Bindings are checked against `globals`.
  - Union case names follow `unboundImports`.
  - Diagnostics use `EnumCase.pos`/`UnionCase.pos`.
  - The keyword-as-member-name escaping from D6 is verified in the same slice.

### 3.3 Bounded type parameters (D9, D10) — #93, #94

- **`genericBounds_`.** A map from a type-parameter name to its resolved bounds plus the `class` marker. It is pushed
  and popped with `genericsInScope_`, so method-level parameters shadow class-level ones.
- **Parser.** A bound list accepts `class` as one of its `&`-joined items.
- **`isReferenceTypeParam(T)`.** True when a bound is a class, abstract class, record or union, or when the `class`
  marker is present. `nullableTypeParamIn`/`memberTypeOf` refuse only a `T` for which it is false.
- **C# manifest.** The `generics` where-clause emits `class` first when the marker is present.
- **`resolveMemberReceiver(recv)`** (#94). It maps a bounded `T` to the bound that declares the member, the class
  bound first. It is used in:
  - `checkMember`;
  - the method branch of `checkCall`;
  - the binary, unary and compound operator paths;
  - indexers.

  The receiver stays typed `T`, and only the result takes the member's type. A member on an unbounded `T` is an
  error. The `refuseTypeParamOperator` path is reconciled with the comment at sema.cpp:5171 (spike S6).
- **As built (slice 7, D10 refined).** The function is `memberViaBound`; sema stamps the chosen bound on the
  receiver (`Expr::viaBound`) and lowering reads it where it read the receiver's type name. Operators resolve on the
  class bound only (C#'s effective base class), and the IR's `opOwner` names it for TS's static-on-type call.
  Ambiguity is decided by *declaration*, not signature: C# rejects two interface constraints that both declare a
  member even when the signatures agree (CS0121). The class bound is moved first in every bound list (`&` commutes;
  C# CS0406 wants it first), and a second class bound is refused. A compound operator into a `T` slot is refused,
  since the result has the bound's type.

### 3.4 Front end (D6, D7, D8) — #92, #95, #98

- **#92, the cast.** `isCastAhead` becomes `castAheadAt(k)`. `(Name)` followed by a `(` is a cast when
  `castAheadAt(3)` holds.
- **#92, names.**
  - The member-name sites (parser.cpp:398 for declarations, 1158 after `.`, field and enum-case declarations) accept
    any keyword token as a name.
  - The binding sites keep `Identifier`, and `Parser::expect` adds the reserved-word message.
  - Every target's member-name rendering must escape a target keyword; verify this per target.
- **#95** (after D15):
  - Case names are exported.
  - Importing a union makes its cases visible, for construction and for patterns.
  - Sema rewrites `Shape.Circle(…)` and `Shape.Dot` to the plain case. In patterns, the parser accepts a qualified
    constructor pattern (grammar.ebnf:370).
  - A bare case that two visible unions share is an error that asks for the qualified form.
  - An import that names only a case emits no empty import line on TS or Python.
- **#98.**
  - `scopeVisible` accumulates over all edges to the same file before it refuses.
  - `validateImportNames` runs for every statement.
  - `buildImports` merges per module.

### 3.5 Module-scoped names (D15, D16) — #86's semantics, and the base for D7 and D18

- **Today.** Sema is one flat namespace per closure: 41 tables keyed by bare name (`types_`, `fns_`, `values_`, …;
  ANALYSIS F). The P40 D16 `ScopeChecker` already knows which names each module may see, through its own
  declarations, its import edges, the lib prelude and `std.core`.
- **The change.** Declarations are keyed by (declaring module, name). Name resolution in a module looks only at the
  declarations visible to that module. A duplicate is an error at the point where one module sees two declarations of
  the same name in the same space (types, values or functions). For functions, two declarations from different
  modules are one overload set only where both are visible.
- **Link names.** `uniqueName`/`linkName` become functions of the declaring module and its own visible set (P41 D4),
  which closes D16.
- **Spike S7** maps the blast radius before the slice starts: which tables need module keys, how `fns_` overload sets
  and `types_` change, and what the LSP's semantic model needs.
- This is the PR's largest single change (L–XL).
- **As decided after S7 (maintainer, 2026-11-30: "the semantically correct, robust solution" — identity everywhere).**
  - **Identity is a declaration key.** Every user declaration (types, union cases, module values; functions and
    extensions see below) carries the key `Name` + `\x01` + its file id + `\xFF` as its internal name
    (`declkey.hpp`), in the declaration and in every reference: `TypeRef`, every name field of the AST and IR, every
    table. Builtins, std and core keep bare names (the compiler names them). So all 86 tables and every name
    comparison tell two same-named declarations apart *by construction*: nothing has to remember to compare a
    separate module field, and a missed spot cannot silently conflate two declarations. `\x01` sorts below every
    printable character, so orders keyed by name are unchanged; `\xFF` never occurs in valid UTF-8, so
    `\x01<digits>\xFF` cannot occur in a source identifier or a string the lexer accepts, which makes stripping exact.
  - **A pre-sema resolver** (after linking) assigns the keys and rewrites each reference to the key of the one
    declaration its module sees (the D16 `scopeVisible` rule), walking scopes lexically so a local that shadows a
    module value is left alone. Two visible declarations is the D15 error; one declared but not imported is the D16
    message, reported there.
  - **Functions and extensions** stay overload sets by bare name, filtered by the caller's visibility (P40 A8); the
    chosen declaration's identity (name + file) keys their tables, and two same-signature declarations are an error
    only for a module that sees both.
  - **Source names return at the boundaries only:** each finished output file (`finishEmit`), diagnostics
    (`DiagnosticBag`) and the LSP model. A key rides through the emitter to the finished text, so the last step can
    still tell declarations apart: a file that prints two different declarations — or a user one and an imported std
    one — under one spelling is refused there, naming both modules. The spelling rules see the source name: `ident`,
    `identType`, `identFn` (`specIdent*`) peel the key, escape the name and put the key back; `specLiteral` strips
    keys from a string built from a declaration name (a record's printed form, a `Meta` query). A key byte left
    after stripping means a rule mangled a key: an internal error, never a silent spelling. Checks on literal names
    (`main`, reserved and forbidden identifiers, refused class names, runtime globals) compare the source name.
    (Stripping at the template engine's value read, as first sketched, would have lost exactly the identity the
    per-file clash check needs.)
  - **Sema re-checks the resolver** at every plain name (`checkName`): a key where sema finds a local, or a bare name
    where the module sees a user value or case, is an internal error. A bare arm name that is a case of the
    scrutinee's union (`None =>`) is keyed by sema, the only pass that knows the scrutinee.
  - **Name scopes per target** (manifest `namespaceGranularity`): `"file"` — TS and Python name things per file, so
    an output file that would print two declarations under one source name is refused (`finishEmit`);
    `"closure"` — C# and PHP put every module's types in one namespace and every module's functions and values in
    one class until slice 10's layout (`"directory"`), so two user declarations of one source name, a user type
    beside a std type of the closure, or two modules' same-signature functions are refused before emitting
    (`checkReservedNames`).

### 3.6 C# and PHP output layout (D18, D12, D3) — #91, and D15 on the flat-namespace targets

- **The namespace** of a module is `<root namespace>.<Relative.Source.Dir>`. Its segments come from the folder names,
  and a segment that is not a valid identifier on the target is a build error.
- **Functions and lets** of a module go into its per-module static class. A call from another module is qualified,
  or reached through a `using static`/`use function` derived from the import edge. A module `let` read is
  `<ModuleClass>.<name>`, which closes #91.
- **A new manifest fact** (for example `namespaceGranularity: "directory"`) tells the Core that two same-named types in
  one folder collide. The Core refuses that, by data only.
- **The C# entry** (`isEntry`, lower.cpp:639) is hosted in the entry module's class.

**Settled with the maintainer, 2026-11-30 (slice 10, after surveying the consumers MintPlayer.AI and MintPlayer.Spark):**
- **The module class is `<Stem>Module`**, the file stem PascalCased: `color.pg` → `ColorModule`,
  `blockdude_solver.pg` → `BlockdudeSolverModule`. A bare stem was ruled out: 37 Mercator.Cad modules declare a type
  with their own name (`color.pg` declares `Color`), and PHP class names ignore case. The `class` option is removed
  (no backward compatibility); `namespace` becomes the target-wide root.
- **The relative directory is taken from the pgconfig's directory** (without a pgconfig, the entry file's directory).
  A module outside it is a build error.
- **Segments are PascalCased**: each word's first letter is uppercased, words split on `_` and `-`
  (`io/dwg` → `Io.Dwg`). A dot in a folder name separates segments, as .NET maps a dotted folder
  (`MintPlayer.AI.Environments` → three segments). A segment that is still not an identifier is an error.
  - *Amended 2026-11-30 (slice 10 CI round):* a segment or class name that **starts with a digit** gets a leading `_`,
    as Visual Studio maps a folder or project name to a default namespace (`3d` → `_3d`, `03_enums.pg` →
    `_03EnumsModule`), so numbered files (`docs/lang/samples/01_functions.pg`) build. A dotted file stem joins its
    parts like a std module's name (`app.helpers` → `AppHelpersModule`). Past ASCII, the manifest's
    `moduleLayout.identifierCharacters` decides: C# takes Unicode identifier characters (`größe.pg` →
    `GrößeModule`, a generated table), PHP any byte from 0x80 up.
- **The collision rule is per namespace, not per folder**: two modules whose types or module classes meet in one
  namespace (`io` and `Io`, or `a.b` and `a/b`, land on one) are refused. PHP compares case-folded (a manifest fact).
- **References across namespaces are fully qualified** (C# `global::Root.Sub.Name`, PHP `\Root\Sub\Name`). A
  `using Root.Sub;` is unsound under D15: another module of that folder may declare a same-named type (CS0104), and
  a folder-mate's type would win over an imported one. The qualification is applied where keys leave the output
  (`finishEmit`), which knows each key's module, so every type, case and module-class reference is covered in one place.

### 3.7 The shared directory and Python packages (D11, D12, D13) — #90, #85

- **The host computes `sharedDir[target]` from the config** (D11), before compiling.
- **Core.** compiler.cpp:3617–3623 passes std origins through to `moduleOutputDir`, and the host answers with
  `sharedDir`. Relative specifiers come from the existing `relativeSpecifier`.
- **PHP manifest.** Declares `crossDirImports` and a relative `require_once __DIR__ . '/<rel>'`.
- **Python manifest.**
  - Declares `crossDirImports`.
  - A new relative-specifier style property (dotted versus slash) keeps target names out of the Core.
  - The identifier rule for the subdirectory names and module stems that appear in emitted imports (S4).
- **The host** writes `__init__.py` from `sharedDir` down, records it in the outputs record (cleanup and
  `build --check` own it), and reserves the `__init__` stem.
- **The conformance runner** runs Python with `-m`, and its poison check allows `__init__.py`.

### 3.8 Incremental analysis (D14, D17) — #86

**CLI.**
1. `--timings` puts scoped phase timers into `compileImpl` and prints `parseCacheStats()`.
2. `compileMany(roots, target)` (as built, after the S2 gate): a synthetic entry imports every root, so the roots
   link as modules; one front end, one lowering, and every module file emitted once. The synthetic entry sees
   nothing, so it never makes two roots' declarations "seen together". One `EmitResult` per root, shaped like
   `compile(root)`: its own file, its closure's modules (one an earlier root emitted comes back `produced`), its std
   files, its prelude reach and its warnings. A root importing no module is compiled alone.
3. Roots that cannot share one compile get an empty result and the CLI compiles each alone, which also keeps the
   diagnostics exact: any error, roots that disagree on a closure-scoped option, or a module layout (C#/PHP) with no
   source root and roots in different folders.
4. Each module's text is the same from every root (D16's R1), so a shared module is the same file whichever root
   emits it. Unit tests compare `compileMany` with `compile`, file for file, on all four targets.
5. The 50-top scale leg is tightened to 30 s.

**LSP.**
- A reader thread feeds a queue, and all state stays on the main thread.
- A 200 ms debounce, with a flush before every request that reads the model.
- Importers-only re-analysis.
- A canonical-path buffer map.
- `evictParseCache`/`pruneParseCache` on `didClose` and on watched-file deletes.
- `sources_` is erased on `didClose`.

## 4. Spec and documentation changes

- **SPEC.md:**
  - Contextual literals (near :38 and :73).
  - Casts; keywords as member names; the reserved-word list.
  - **Module-scoped names**, which replace the "one namespace" text at :1578. The SPEC promised them as "a later
    step", and this is that step.
  - Union cases across modules, bare or qualified (near :1587).
  - Merged imports.
  - A bounded `T` and the `class` marker (near :547–564).
  - Runtime globals checked against bindings only.
  - §11: the shared directory.
  - C# and PHP namespaces and per-module classes.
  - Python packages.
- **PRD §3.C:** a note that the #93 refusal is narrowed. Nothing is relaxed.
- **docs/plugin-authoring.md:**
  - `localScoping` (`lexical` / `noShadow` / `function`) replaces `forbidsShadowedLocals` and covers every binder.
  - `identifiers.globals` applies to bindings only.
  - Keyword-named member escaping.
  - The relative-specifier style property.
  - `crossDirImports` on Python and PHP.
  - The namespace-granularity fact.
  - The `class` marker in `generics`.
- **grammar.ebnf:** the bound list (`class`), member names, and qualified constructor patterns.
- **docs/prd/PLAN.md:** the P43 entry. **CLAUDE.md:** the status line.

## 5. Release notes (draft)

**For `.pg` authors.**
- Two modules may now declare the same name. It is an error only where one module sees both.
- Union cases can be constructed and matched in any module that imports the union, bare or as `Shape.Circle(…)`.
- `T: class` declares a reference-type parameter.
- A keyword can name a member (`file.open()`, `fn open()`).
- Two modules may each declare the same extension (`i32.twice`); a call binds the one its module sees.
- A module may import two modules' same-named functions side by side; overload resolution picks per call.
- A multi-file build compiles its roots together: one link, check and lowering, and every module emitted once
  (the 50-top scale fixture is bound to 30 s).

Some code that was silently accepted now fails to compile:
- reading a member through an **unbounded** type parameter;
- a member that no bound declares;
- two modules in one folder declaring the same type name, when building for C# or PHP;
- an imported module redeclaring a core type (`class Error`), which was refused only in the entry file.

**For consumers of the output.**
- **C# and PHP:**
  - Namespaces follow source folders under a target-wide root `namespace`; the per-include `namespace` override is
    gone. Folder names are PascalCased (`shapes/round` → `Root.Shapes.Round`).
  - Module functions and lets live in a static class per module, named after the file: `disk.pg` → `DiskModule`
    (a dotted stem joins its parts; a leading digit gets `_`, `03_intro.pg` → `_03IntroModule`).
  - The shared `PolyglotProgram` class and its `using static` line are gone; the core and std live in `PolyglotStd`
    in the root namespace. Host code calls `DiskModule.area(d)`; extensions are still `d.scale(2)`.
  - C#: an extension that shares its name with a value, type or function of its module is declared under its
    signature name (`twice__i32`); one that differs from another only by receiver stays an overload.
  - PHP: module lets are static properties (`DiskModule::$x`), no more `global $x;`.
  - C#: two overloads of one module that a single call could both apply to get signature link names
    (`show__string`) whether or not a call needs them — a module's text no longer depends on who imports it.
- **TS and Python:** a file that binds one name twice (its own and an import's, or two imports') imports the
  second under an alias, `import { twice as twice$m2 }` (Python `twice__m2`). Python used to rebind it silently.
- **Every target:** a module's emitted text depends only on the module, what it imports, the target and the config
  (D16's R1), so a shared module is the same file whichever root reaches it. The one exception is an attribute
  record: emitted when any root of the build queries it.
  - Consumer impact we know of: MintPlayer.AI's `PolyglotProgram.*` calls and `Pg*` types move to namespaces
    (about 23 files); Mercator can drop the #95 per-case factories.
- **TS, Python and PHP std files, and the C# prelude,** live in the shared directory: the output template's leading
  directory part, or `sharedOutput`. One copy per target per build.
- **Python output is a package:** an `__init__.py` in every output folder up to the shared directory, relative
  imports (`from .util import f`), and the entry run with `python -m <pkg>.main` — `python main.py` no longer works
  once the program imports anything. Folder and file names must be Python identifiers.
- **PHP** requires files across output folders (`require_once __DIR__ . '/../a/x.php'`), so an include layout may
  split a closure over folders on PHP too.

**For plugin authors.**
- New manifest properties: `relativeImports` (`style`, `identifierCharacters`, `reserved`), `packageMarker`,
  `namespaceGranularity`, `moduleLayout` (with `identifierCharacters`), and the `class` marker in `generics`.
  Import rules may read `item.package` and `item.module`.
- `localScoping` replaces `forbidsShadowedLocals`; the legalizer renames every colliding binder, and Python and PHP
  no longer let a shadowing nested binder overwrite a live one.
- `identifiers.globals` is checked against bindings only.
- Member names must escape target keywords.

## 6. Out of scope, filed separately if wanted

- **A per-module checked-state cache** (#86 option B). It is the long-haul destination for the LSP, and it builds on
  D15 and D14(c). It needs the maintainer's word, because the one-PR rule forbids a silent "phase 2".
- **Incremental text sync** in the LSP.
- **Value types (`struct`).** D9's `class` marker is designed to stay correct once they exist.

## 7. Risks

- **D15 and D18 are the largest changes.** They touch sema's name tables and change the shape of every C# and PHP
  output, so every C# and PHP golden is regenerated. Mercator's C# code needs `using` lines per folder. Spike S7
  bounds D15 before the slice starts.
- **D10 turns Unknown into real checks.** A corpus program that reads members through a `T` may now be refused. CI
  re-checks every `.pg` program at the end gate.
- **D14(c)** was gated on S1 and S2. Both passed through the maintainer (2026-11-30); the cost is D16's R1 audit
  (PLAN slice 14a), which changes some output: C# link names of overlapping overloads are mangled even when no call
  needs it, extension free names are renamed only on a clash inside their own module, and an importer binding two
  modules' same-named functions imports one under an alias.
- **D13** changes how every Python program runs. The runners and goldens change in the same slice.
- **The LSP reader thread** is the CLI's first `std::thread`. The POSIX CI leg must link it (CMake `Threads`).
