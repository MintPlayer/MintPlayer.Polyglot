# P43 — Issue batch #85–#99: implementation plan

This plan goes with [PRD.md](./PRD.md). The evidence for each issue, with file:line references, is in
[ANALYSIS.md](./ANALYSIS.md). **One branch (`issue-85-99-batch`), one PR (#100).** Decisions D1–D18 are locked (see the
decision log below).

**Discipline (CLAUDE.md):**
- Nothing is built or tested locally. Implement every slice, commit, push, and let GitHub Actions verify.
- A spike that needs the compiler runs as a test or flag committed on the branch, and CI runs it. Only S4 runs
  locally, because it needs nothing but `python`.
- When CI is red, read `--log-failed` first, then fix only that.
- The `.expected` goldens carry weight for D1/D2, D13 and D18. When every target is wrong in the same way, the
  pairwise differential cannot see it.

## Spikes (slice 0)

| S | Question | How it runs | Exit criterion → what it decides |
|---|---|---|---|
| S1 | Where do the 50-top build's 41 s (C#) and 32 s (TS) go? | A permanent `--timings` flag: scoped timers around the `compileImpl` phases, plus `parseCacheStats()`. The CI `scale /` legs print it for the 1-top and 50-top shapes. | A percentage table: link and copy, sema, scope check, capability check, lower, emit, sink. **D14 stop point:** if link + sema + lower take less than ~70 %, fix the dominant phase first and revisit D14(c). |
| S2 | Does one check per component reach the target? | The first cut of slice 14, without component grouping, on the branch. The scale leg measures it. | The 50-top build takes ≤ ~8 s per target, and the list of `compileImpl`'s one-root assumptions is written down. If it misses: stop and revisit D14. |
| S3 | Do clashing free functions get different link names from different roots? (ANALYSIS F, blocker 2) | A unit test: two roots, a shared module declaring `show(Shape)`, and one root also declaring `show(Disk)`, on C# and PHP. | Records the bug as it stands before D15/D18. After slice 10 it becomes D16's regression test, with stable names. |
| S4 | The Python package layout (D13) | **Local, throwaway, Python only** (no repo build), under `spikes/python-packages/`: `pkg_a` and `pkg_b`, each with `util.py`, a std copy and `__init__.py`, imported in one process. | Confirm that `-m` works and that running the file directly fails, that `..io.reader` works across nested directories, what climbing above the top package does, and how an entry deep in the tree is run. |
| S5 | The shared directory from the config (D11) | Read the include-rule routing (`routeIncludeOutput`, pgconfig.hpp) and add a unit test that extracts the leading directory part over the real template shapes. | The extraction rule, including several rules per target, an empty leading part, and `%(TargetLanguage)` inside it. |
| S6 | Bounded generics at the edges (D9, D10) | Unit and golden tests: | The list of cases slices 6–7 must handle. |
| | | • the `Option<X>` to native `X?` boundary when `X` is a type parameter; | |
| | | • C# `T?` under `where T : class, IFoo` and under `where T : Named`; | |
| | | • an operator a bound declares (the sema.cpp:5171 comment versus `refuseTypeParamOperator`, 5172). | |
| S7 | How big is the module-scoping change? (D15) | A read-and-annotate pass over sema.cpp's 41 name tables, plus a throwaway prototype that keys `types_` and `fns_` by (module, name) on one small two-module closure with a duplicate name, run as a unit test on CI. | A table of every name table → a module key, a global key, or a visibility filter. The overload-set rule across modules. What the LSP semantic model needs. A size estimate. If the estimate is above L, take the slice plan back to the maintainer before slice 8. |

Record the results in `spikes/README.md`, as P42 did.

## Slices (dependency order)

| # | Slice | Closes | Main code | Size |
|---|---|---|---|---|
| 0 | **Spikes S1–S7.** `--timings` stays as a feature. | — | compiler.cpp, main.cpp, sema.cpp, tests | M |
| 1 | **Merged import statements.** `scopeVisible` accumulates over all edges; every statement is validated; `buildImports` merges per module. | #98 | compiler.cpp:2169–2187, 2527, 3261 | S |
| 2 | **Casts and names.** `castAheadAt(k)`. Keywords allowed as member, field and enum-case names and after `.`. The reserved-word message in `Parser::expect`. Each target escapes keyword-named members (verified on all four). | #92 | parser.cpp:128, 398, 1158, 1298–1312; four manifests' identifier rules | M |
| 3 | **Runtime globals checked against bindings only.** Binding/Member tags; union cases follow `unboundImports`; each case reported at its own position; the Python class-body check. | #99 | capability.cpp:353–524 | S |
| 4 | **Contextual literal typing.** `retypeIntLiteral` and `unifyArms`, with a lossless join or an error. The C# `Cond`/coalesce/switch rules cast through `wrapInt`. | #89, #97 | sema.cpp:2860–3053, 4614, 4634–4651, 5239–5260, 6428–6441; csharp json:54–58, 564 | M |
| 5 | **Scope legalizer for every binder**, on one generic IR walker. | #96 | lower.cpp:2152–2266 | M |
| 6 | **`genericBounds_`, the `class` marker** (parser, sema, C# where-clause) **and `isReferenceTypeParam`.** `satisfiesBound` refuses value-type and nullable arguments. | #93 | parser bound list; sema.cpp:1095, 1797–1819, 2123–2146, 5563; csharp json:127 | S–M |
| 7 | **Member lookup through bounds** (`resolveMemberReceiver`): members, method calls, operators, indexers. A member on an unbounded `T` is an error. `T` is assignable to its bound. LSP hover works through `T`. Needs slice 6 and S6. | #94 | sema.cpp:5084–5172, 5293, 5363, 5820–5862, 6001–6122 | M |
| 8 | **Module-scoped names (D15).** Declarations keyed by (module, name). Resolution through the module's visible set. Duplicates reported only where one module sees both. Overload sets per visibility. `uniqueName`/`linkName` module-local. The SPEC :1578 text is replaced. Needs S7. | #86 (semantics), D16 | sema.cpp (the name tables, 1440–1710, `assignLinkNames` 675–716), compiler.cpp `ScopeChecker` | L–XL |
| 9 | **Union cases across modules.** Case names exported; importing a union brings its cases; qualified `Shape.Circle(…)` in expressions and in patterns (parser and grammar); an ambiguous bare case is an error; no empty import line. Needs slice 8. | #95 | compiler.cpp:2122–2137, 2197–2210, 2399–2401; sema.cpp:4736, 5820, 6268; parser.cpp:1399–1403; grammar.ebnf:370 | M |
| 10 | **C# and PHP layout (D18, D12, D3).** Directory = namespace under the target-wide root `namespace`. A per-module static/final class for functions and lets. Cross-module `using`/`use` from the import edges. The same-folder type refusal as a manifest fact. The C# entry hosted in its module's class. `PolyglotProgram` and `using static` removed. All C# and PHP goldens regenerated. Needs slice 8. | #91 | csharp json:6–15, 402–440, 704–711, 3036–3081, 3200–3217; php json:6, 3755–3787; emitter_base.cpp; capability/option scope | L |
| 11 | **The shared directory (D11, D12).** `sharedDir[target]` from the config (S5) and the `sharedOutput` key. Std origins pass through compiler.cpp:3617–3623. The C# prelude goes there, and std files take the root namespace. Needs slice 10. | #90 | compiler.cpp:3545–3623, 3795–3821; main.cpp:492–499, 591–730; pgconfig.hpp:511, 851–888 | M |
| 12 | **The Python package, and cross-directory imports for Python and PHP (D13).** The relative-specifier style property; dotted relative imports; `__init__.py` from the shared directory down, recorded and owned by `build --check`; the identifier rule; PHP relative `__DIR__`; the runner uses `-m`; goldens. Needs slice 11 and S4. | #85 | python json:1395–1460; php json:3787; compiler.cpp:3161–3231; main.cpp; tests/conformance/run-conformance.ps1:261, 347 | M–L |
| 13 | **The LSP loop.** Reader thread and queue; 200 ms debounce; flush on every model-reading request; importers-only analysis; buffer map; parse-cache eviction and prune; the `sources_` leak; CMake `Threads`. | #86 (LSP) | main.cpp:1977–1983, 2050–2077, 2392–2480; parse_cache.cpp:198–250; CMakeLists.txt | M |
| 14 | **`compileMany` per connected component.** Per-root lower and emit; per-root error attribution; the per-root facts from the module graph; byte equality with N independent compiles; the 50-top row tightened to 30 s. Optional: share the front end across targets, if S1 shows it pays. Needs S1, S2, and slices 8 and 11. | #86 (CLI) | compiler.cpp:2943–2985, 3420–3825; main.cpp:615–634, 1221–1247 | L |
| 15 | **Docs.** SPEC.md and grammar.ebnf (PRD §4), the PRD §3.C note, docs/plugin-authoring.md, the docs/prd/PLAN.md P43 entry, the CLAUDE.md status line, release notes (PRD §5). | — | docs | M |

**Hard ordering:**
- 6 → 7, because both use `genericBounds_`.
- S7 → 8 → 9, because qualified cases exist to resolve module-scoped ambiguity.
- 8 → 10 → 11 → 12. The C# and PHP layout needs module scoping, and the shared directory needs the root namespace
  and the layout. The Python package root is the shared directory.
- S1/S2 and 8, 11 → 14, because `compileMany` is semantics-preserving only under D15.
- 1 lands before 9, because both change `scopeVisible`.
- 5 lands before 10, because both touch lower.cpp's binder handling.

## Progress (kept current while building)

| Slice | State | Settled while building |
|---|---|---|
| 0 | S1, S3, S4 done; S5–S7 open (read at their slices); S2 is slice 14's first cut | S1: the front end that every root repeats is 77–82 % of the 50-top build; **D14(c) proceeds** (spikes/README.md). S3: C# and PHP emit a shared module differently per root (`show` vs `show__string`), so D16 is required. |
| 1 | code done | Re-importing an already-loaded module validates its names against an export set cached per canonical path (`ScopeRec::exports`), so the second statement gets "has no export" too. `buildImports` merges edges per module, so one target import is emitted; a bare statement makes the merged import bare. |
| 2 | code done | `castAheadAt(k)` recurses only through a group that is itself a cast, so `(f)(x)` stays a call. Keywords as names go through one helper, `expectMemberName`, at the member, constant, method, field, enum-case, `.`-member and `with`-field sites. Union **case** names and every binding site stay reserved. All four `Member` rules already escape through `ident`; C# uses an `@` prefix, Python and PHP a `_` suffix, and TS needs none for property names. |
| 3 | code done | `NameCollector` tags each name Binding / Member / UnionCase; a UnionCase binds only where `unboundImports` lacks `unionCase` (C#, PHP). The Python class-body nuance needs no rule: the class body holds only literal-initialized statics and `def`s, and the manifest qualifies its decorators (`@builtins.property`, `@builtins.staticmethod`), so no member can capture a global there. Record fields and enum/union cases are now reported at their own positions. |
| 4 | code done | **Wider than the analysis said:** before this slice an unsuffixed literal never narrowed into a slot — `let x: i16 = 5` was refused ("cannot implicitly convert i32 to i16"; checked with the October CLI), and only i64/u64 (G3) and i53 (R7) retyped. `retypeIntLiteral` now covers every integer width, as D1's first sentence says; binary operators keep their promotion (`k + 1` on an `i16` is still `i32`), because D1 never covered them. The slot-less join (`unifyArms`, least lossless common type via `joinNumeric` over the pair plus i16/i32/i64/f64) marks its widening casts `armJoin`; `checkConvert` unwraps them so a slot judges the arms as written (an `f64` slot accepts `i32`/`u32` arms whose join is `i64`), then restamps the conditional with the slot's type. A nullable typed arm is never widened, because no target casts a maybe-null number alike. `intLiteralFits` now also checks a nullable slot's base range (`u8? = 300` was accepted). C#: `Cond` and the expression `Match` go through `wrap` on their type, guarded by a new generic accessor `node.typeNullable` and by i53. The same guard now keeps `Binary` from casting a nullable `??` (`(short)(a ?? b)` threw on a null `b`). SPEC §"Integer literals take their context's type" is written. |
| 5 | code done | **Extended (D4):** Python and PHP scope locals per function, so a true shadow (`let x = 10; if … { let x = 20 }; return x`) silently returned 20 there, and a shadowing `catch (e)` left Python with a deleted `e`. No pass handled it. The legalizer now runs per the manifest trait `localScoping` (`lexical` TS / `noShadow` C# / `function` Python+PHP), replacing the boolean `forbidsShadowedLocals`, which now fails the load with its replacement named. noShadow renames a binder whose name is declared anywhere in an enclosing scope (`__cs<N>`); function renames one whose name is bound and live in an enclosing scope (`__sh<N>`), leaving sequential reuse (sibling loops) as written. A lambda or local function is a fresh declaration space: C# 8 lets its parameters and locals shadow, and Polyglot's C# already needs C# 9. The `nested_shadow` conformance program checks this on CI. The pass is built on the new `ir::forEachChild` (ir.cpp), which visits every child of all 30 expression and 15 statement kinds, `With.ctorArgs` and match pattern literals included. It also covers expression-bodied methods, property setters, constructor base-call arguments, field and module initializers, and a call of a local function value (`Call.callee`), which the old pass skipped. **CI round 2 (escaping binders):** `nested_shadow` crashed on TS: a `use` variable is emitted as `<decl> = init; try … finally …` in the *enclosing* block on every target, and an `if x is T name` binding is a `let` hoisted above its `if`, while Polyglot scopes both to one statement. So two sibling `use s` blocks, or `use s` then `let s`, redeclared `s` (TS SyntaxError, C# CS0128), and an `is` binding that shadows a live `d` silently captured later reads of `d` on every target. The legalizer now runs on every target (TS included) and renames such an escaping binder when it shadows a live binding or a module value, or, block-scoped, when its block declares the name again. Sema's "pick another name (the emitted binding outlives the branch)" refusal is deleted. Function-scoped targets also rename a local that shadows a module value (Python would make the name local to the whole function). |
| 6 | code done | **S6 done by reading** (spikes/README.md). **Extended (D9):** lifting the extern refusal alone left #93's repro returning `Option<T>` (every type parameter's `T?` was normalized). So one predicate, `referenceParam` (a record/class/union bound, or the `class` marker), now decides both: a reference type parameter's `T?` stays native, and its extern `V?` reads are allowed. `genericBounds_` (a stack per name, pushed with `genericsInScope_`, which also fixes a method `<T>` popping its class's `T`). `unifyGeneric` binds a native `T?` parameter to the argument's non-null form. Argument rules (`referenceArgRefusal`): a nullable argument for any reference T, and a value type (numeric, bool, char, enum, tuple) or an unmarked forwarded type parameter for a `class` T (C# CS0452). The redundant `class & Named` (CS0450) and `class & INumber/IMapKey` (CS0449) are refused. The C# where-clause spells the marker first (`generics.classMarker`); TS/Python/PHP erase it. A forwarded type parameter against a *nominal* bound stays unjudged (pre-existing leniency, unchanged). Pinned by `generic_ref_nullable` (conformance) and three refusal fixtures. |

## Acceptance-test matrix

| Issue | Conformance (all four targets unless noted) | Unit / golden (`tests/MintPlayer.Polyglot.Tests/src`) | Refusals (`tests/refusals`) |
|---|---|---|---|
| #89 #97 | `literal_context.pg`: `if` of `i8`/`u8`/`i16`/`u16` literals, the argument shape, `i64? ?? 0`, `?? -1`, `i16? ?? 0i16`, a slot-less `match` and a list | C# and TS text goldens: `((short)(…))`, `0n`, `-1n` | `i64` with `u64` arms |
| #91 | `module_let_cross/`: a module without lets reads another module's `let` from a free function **and** from a class method | `<ModuleClass>.greeting`; no `PolyglotProgram`, no `using static` | — |
| #96 | `nested_shadow.pg`: an `if` `let` followed by an outer `let`, plus while, try/catch, use, block lambda, match arm and `is` binders | `__cs` renames; code without a collision is byte-identical | — |
| #99 | `enum_global_names.pg`: enum `None`/`String`, record field `Math`, method `Array` | diagnostic position at the case | a function, `let`, parameter or type named `String` is still refused |
| #93 | `registry_bounded_map.pg`: a class bound, and `class & ITableEntry` | C# `where T : class, ITableEntry`; TS `T \| null` | unbound `T` (kept); interface-only bound without `class`; `INumber` bound; `Registry<Named?>`; `Cache<i32>` for `T: class` |
| #94 | `generic_bound_members.pg`: a field, a method with defaults, a std extension on a member, a bound operator, class-over-interface member precedence | receiver-rewrite golden; LSP hover and go-to-definition on `entry.name` | a member no bound declares; a member on an unbounded `T`; conflicting interface members |
| #92 | `enum_cast_chain.pg`; `keyword_members.pg` (`file.open()`, `fn with()`, `var in`) on all four targets | parse tests next to the P42 `(Color)` tests: `(f)(x)`, `(f)(i32 …)`, multi-line `let y = (x)` | `fn f(actual: i32)` gives the reserved-word message |
| #95 | `union_cross_module/`: `import { Shape }` with bare and qualified construction and patterns; `import { Shape, Circle }`; two unions sharing a case name, used qualified | no empty import line on TS or Python | an ambiguous bare case; a case that no import brings in |
| #98 | `import_split/`: two named imports, plus one bare and one named | scope across statements; "no export" on the second statement | — |
| D15 | `module_scoped_names/`: two modules declaring `fn main()`, `class Foo` and a `let x`, each used by its own importer | overload sets across modules; stable link names (S3) | one module importing both `Foo`s |
| D18 | covered by every C# and PHP conformance program | namespace per folder; per-module class; cross-module `using`; the entry in its module's class | two modules in one folder declaring `class Foo` (C# and PHP only); a non-identifier folder name |
| #90 | — | one std file per target; an added import edge does not move it; `sharedOutput`; an empty leading part; std in the root namespace | a root-folder type named like a used std type (C# and PHP) |
| #85 | tests/cli: two output packages, each `util.pg` exporting a different `f`, loaded into one Python process; the same for two std copies | `__init__.py` set; dotted specifiers; `build --check` owns `__init__.py` | a non-identifier directory name (Python) |
| #86 | the scale leg: 50 tops ≤ 30 s on C# and TS | `compileMany` output equals N independent compiles, byte for byte (4 targets); per-root error attribution; eviction and prune | — |
| #86 LSP | — | tests/lsp scripted session: a burst gives one publish per affected document; a hover after a change sees the new text; only importers are refreshed; `didClose` evicts and clears `sources_` | — |

## End gate

1. Push the finished branch.
2. CI (`ci.yml`) runs the build, the unit tests, every gate leg, the differential conformance, the two blocking
   `scale /` legs and the ubuntu POSIX build. The POSIX build is required here: slice 13 adds the CLI's first thread,
   and slices 10–12 touch paths.
3. Read `gh pr checks`. On red, read `gh run view <run> --job <job> --log-failed` and fix only that.

## Decision log

| D | Answer | How | Date |
|---|---|---|---|
| D14 | A: the LSP work, `--timings` and `compileMany` per component, with a stop point after S1 | grilled ("the most robust solution") | 2026-11-30 |
| D15 | Module-scoped names (the analysis's option B); no "one namespace per component" rule | grilled ("the semantically correct option") | 2026-11-30 |
| D18 | Directory = namespace, file = class, on C# and PHP; same-folder type collisions refused there | delegated to the agent | 2026-11-30 |
| D7 | Bare and qualified union cases, in expressions and in patterns | grilled | 2026-11-30 |
| D11 | The shared directory comes from the config (the template's leading directory part); `sharedOutput` overrides; an empty part means the pgconfig directory | grilled (the empty-part sub-question was delegated) | 2026-11-30 |
| D13 | Python package with relative imports and explicit `__init__.py`; identifier rule; Python and PHP get `crossDirImports` | grilled ("most robust, not quickest") | 2026-11-30 |
| D6 | Keywords allowed as member names and after `.`; reserved in binding positions, with a clear message | grilled | 2026-11-30 |
| D9 | Reference-type bounds plus an explicit `T: class` marker; no blanket C# `class` constraint, because of possible future structs | delegated to the agent | 2026-11-30 |
| D12 | `namespace` becomes target-wide; std files take the root namespace under D18's same-folder rule | grilled | 2026-11-30 |
| D1–D5, D8, D10, D16, D17 | As written in PRD §2 | resolved by the agent (one semantically correct answer each) | 2026-11-30 |
| D14 stop point | Passed: the repeated front end (link, sema, scope check, target checks) is 61–66 % without lower and 77–82 % with it; the dominant phase is sema run 50×, which only (c) removes. The shared front end covers all four phases | S1 on CI (spikes/README.md) | 2026-11-30 |
| D16 | Confirmed required: S3 shows C# and PHP emit a shared module differently per root | S3 on CI | 2026-11-30 |
| D4 (extended) | The legalizer covers function-scoped targets too (`localScoping: function`, Python and PHP), fixing a silent shadowing miscompile found in slice 5; `localScoping` replaces `forbidsShadowedLocals` | the agent, under "robust over quick" and the §3 never-miscompile rule | 2026-11-30 |
| D1 (scope) | `retypeIntLiteral` covers every integer width (a plain `let x: i16 = 5` was refused before); binary operators keep their promotion | the agent, from D1's first sentence | 2026-11-30 |
| D9 (extended) | A reference type parameter's user-written `T?` is a native nullable, not an `Option<T>` (the same predicate that lifts the extern refusal); #93's `fn get(): T?` is then `Layer?` to a caller | the agent, from #93's ask and S6 | 2026-11-30 |
