# P43 — Issue batch #85–#99: implementation plan

This is the companion to [PRD.md](./PRD.md). The evidence for each issue, with file:line references, is in
[ANALYSIS.md](./ANALYSIS.md). **One branch (`issue-85-99-batch`), one PR.**

**Discipline (CLAUDE.md):**
- Nothing is built or tested locally. Implement every slice, commit, push, and let GitHub Actions verify.
- A spike that needs the compiler runs as a test or flag committed on the branch, and CI runs it. Only S4 runs
  locally, because it needs nothing but `python`.
- When CI is red, read `--log-failed` first, then fix only that.
- The `.expected` goldens carry weight for D1/D2, D3 and D13: when every target is wrong in the same way, the pairwise
  differential cannot see it.

**Before coding:** ratify D1–D17 (PRD §2), especially the ⚑ ones: D6, D7, D11, D13, D14 and D15.

## Spikes (slice 0)

| S | Question | How it runs | Exit criterion → what it decides |
|---|---|---|---|
| S1 | Where do the 50-top build's 41 s (C#) and 32 s (TS) go? | A permanent `--timings` flag: scoped timers around the `compileImpl` phases plus `parseCacheStats()`. The CI `scale /` legs print it for the 1-top and 50-top shapes. | A percentage table (link and copy, sema, scope check, capability check, lower, emit, sink). If link + sema + lower take ≥ ~70 %, slice 13 goes ahead as designed. If emit or the sink dominate, fix that first and revisit D14(c). |
| S2 | Does one check per component reach the target? | The first cut of slice 13, without component grouping, on the branch. The scale leg measures it. | 50 tops ≤ ~8 s per target, and a list of `compileImpl`'s one-root assumptions. If missed: stop, and take D14 back to the maintainer (option C, parallel roots, is the fallback). |
| S3 | Do clashing free functions get different link names from different roots? (ANALYSIS F, blocker 2) | A unit test: two roots, a shared module declaring `show(Shape)`, and one root also declaring `show(Disk)`. C# and PHP. | The bug is confirmed or refuted. If confirmed, the golden becomes D16's regression test. |
| S4 | The Python package layout (D13) | **Local, throwaway, Python only** (no repo build), under `spikes/python-packages/`: `pkg_a` and `pkg_b`, each with `util.py`, a std copy and `__init__.py`, imported into one process. | It confirms that `python -m pkg_a.main` works and `python pkg_a/main.py` fails, that `..io.reader` works across nested directories, what happens when an import climbs above the top package, and how an entry deep in the tree is run. This fixes the runner convention and the specifier rules. |
| S5 | How the shared directory is computed (D11) | Read the include-rule routing (`routeIncludeOutput`, pgconfig.hpp), plus a unit test: can a rule route a non-root module **above** the common directory of the roots? | The rule: the common directory of all routed outputs, not only the roots. Outputs with no common ancestor (different drives) are an error that asks for `sharedOutput`. |
| S6 | Bounded generics at the edges (D9, D10) | Unit and golden tests: | The list of cases slice 9 must handle. |
| | | • the `Option<X>` to native `X?` boundary when `X` is a type parameter; | |
| | | • C# `T?` emission under `where T : Named`; | |
| | | • an operator a bound declares (the sema.cpp:5171 comment versus `refuseTypeParamOperator` at 5172). | |

Record the results in `spikes/README.md`, as P42 did.

## Slices (dependency order: spikes, then independent cheap fixes, then shared machinery, then the large items)

| # | Slice | Closes | Main code | Size |
|---|---|---|---|---|
| 0 | **Spikes S1–S6.** `--timings` stays as a feature. | — | compiler.cpp, main.cpp, tests | S–M |
| 1 | **Merged import statements.** `scopeVisible` accumulates over every edge to the same file. Every statement is validated. `buildImports` merges per module. | #98 | compiler.cpp:2169–2187, 2527, 3261 | S |
| 2 | **Union cases across modules.** Case names are exported. Importing a union makes its cases visible, for construction and for patterns. The `Shape.X` diagnostic names the bare spelling. An import naming only a case emits no empty import line. | #95 | compiler.cpp:2122–2137, 2197–2210, 2399–2401; sema.cpp:4736 | M |
| 3 | **Cast over cast.** `castAheadAt(k)`. Reserved-word diagnostic in `Parser::expect`. Contextual `expect`/`actual` (if D6). | #92 | parser.cpp:128, 1298–1312; lexer.cpp:16–35 | S–M |
| 4 | **Runtime globals checked against bindings only.** Binding/Member tags in `NameCollector`. Union case names follow `unboundImports`. Each case is reported at its own position. Check whether Python's class-body layout needs a flag. | #99 | capability.cpp:353–524 | S |
| 5 | **Contextual literal typing.** `retypeIntLiteral` and `unifyArms` for `if`/`match`/native `??`/list literals. The C# `Cond`/coalesce/switch rules cast a narrow int through `wrapInt`. | #89, #97 | sema.cpp:2860–3053, 4614, 4634–4651, 5239–5260, 6428–6441; csharp json:54–58, 564 | M |
| 6 | **Qualified module lets on C#.** `ir::Var::isModuleGlobal`; the C# `Var` rule emits `Lib.x`; `using static` is deleted. Prove TS, Python and PHP in the same program. | #91 | lower.cpp ~1209–1223; emitter_base.cpp ~83; csharp json:704–711, 3063–3081 | S–M |
| 7 | **Scope legalizer for every binder**, on one generic IR walker. It renames only on a collision. | #96 | lower.cpp:2152–2266 | M |
| 8 | **`genericBounds_` and the reference-bound rule** for native `T?`. `satisfiesBound` refuses a nullable type argument for a class bound. | #93 | sema.cpp:1095, 1797–1819, 2123–2146, 5563 | S |
| 9 | **Member lookup through bounds.** `resolveMemberReceiver` in `checkMember`, in `checkCall`'s method branch, in the operator paths and in indexers. A member on an unbounded `T` is an error. `T` is assignable to its bound. Hover and go-to-definition work through `T`. (Needs slice 8 and S6.) | #94 | sema.cpp:5084–5172, 5293, 5363, 5820–5862, 6001–6122 | M |
| 10 | **The shared directory.** The host computes `sharedDir[target]` (`sharedOutput`, or the common directory). Std origins pass through compiler.cpp:3617–3623. The C# `__polyglot_prelude` moves there. A std file that depends on a per-include option is an error. (Needs S5.) | #90 | compiler.cpp:3545–3623, 3795–3821; main.cpp:492–499, 591–730; pgconfig.hpp:851–888 | M |
| 11 | **Python package and cross-directory imports for Python and PHP.** A relative-specifier style property in the manifest. Dotted relative imports. `__init__.py` from the shared directory down, recorded in the outputs record, with the `__init__` stem reserved. PHP relative `__DIR__` requires. The conformance runner uses `-m`, and its poison check allows `__init__.py`. Goldens are regenerated. (Needs slice 10 and S4.) | #85 | python json:1395–1460; php json:3787; compiler.cpp:3161–3231; main.cpp; tests/conformance/run-conformance.ps1:261, 347 | M–L |
| 12 | **LSP loop.** Reader thread and queue. 200 ms debounce. Flush on every model-reading request. Importers-only re-analysis. Canonical-path buffer map. `evictParseCache`/`pruneParseCache` on `didClose` and watched-file deletes. The `sources_` leak. CMake `Threads`. | #86 (LSP) | main.cpp:1977–1983, 2050–2077, 2392–2480; parse_cache.cpp:198–250; CMakeLists.txt | M |
| 13 | **`compileMany` per connected component.** One link, one check and one scope check per component. Lower and emit per root. Per-root error attribution. The per-root facts come from the module graph. The 50-top scale row is tightened to 30 s. Optional: share the front end across targets, if S1 shows it pays. (Needs S1, S2, S3 and slice 10.) | #86 (CLI) | compiler.cpp:2943–2985, 3420–3825; main.cpp:615–634, 1221–1247 | L |
| 14 | **Docs.** SPEC.md (PRD §4 list), PRD §3.C note, docs/plugin-authoring.md, docs/prd/PLAN.md P43 entry, the CLAUDE.md status line, release notes (PRD §5). | — | docs | S |

**Hard ordering:**
- 1 → 2, because both change `scopeVisible`.
- 8 → 9, because both use `genericBounds_`.
- S5 → 10 → 11, because Python's package root is the shared directory.
- S1/S2/S3 → 13.
- 10 → 13: both restructure the build loop in main.cpp, so the shared directory lands first.
- 6 and 7 are independent, but both touch lower.cpp. Land 6 first.

## Acceptance-test matrix

| Issue | Conformance (all four targets unless noted) | Unit / golden (`tests/MintPlayer.Polyglot.Tests/src`) | Refusals (`tests/refusals`) |
|---|---|---|---|
| #89 #97 | `literal_context.pg`: `if` of `i8`/`u8`/`i16`/`u16` literals, the argument shape, `i64? ?? 0`, `?? -1`, `i16? ?? 0i16`, a slot-less `match` and a list | C# and TS text goldens: `((short)(…))`, `0n`, `-1n` | mixed-width non-literal arms with no lossless widening |
| #91 | `module_let_cross/`: a module without lets reads another module's `let` from a free function **and** from a class method | `Lib.greeting` with no `using static`. Regenerate the goldens that pin `using static` (tests_p40_manifest.cpp, tests_routing_origin.cpp, tests_p41_determinism.cpp) | — |
| #96 | `nested_shadow.pg`: an `if` `let` followed by an outer `let`, plus while, try/catch, use, block lambda, match arm and `is` binders | `__cs` renames (tests_p41_determinism.cpp). Code without a collision is byte-identical | — |
| #99 | `enum_global_names.pg`: enum `None`/`String`, a record field `Math`, a method `Array` | Diagnostic position at the case (tests_engine_p37.cpp:573, tests_p40_strings.cpp:391) | a function, `let`, parameter or type named `String` is still refused |
| #93 | `registry_bounded_map.pg` | C# and TS goldens (tests_p40_nullability.cpp:237) | unbound `T` is kept (`extern_nullable_typeparam.pg`); interface-bound and `INumber`-bound `T`; `Registry<Named?>` |
| #94 | `generic_bound_members.pg`: a field, a method with defaults, a std extension on a member, a bound operator | receiver-rewrite golden; LSP hover and go-to-definition on `entry.name` | a member no bound declares; a member on an unbounded `T`; a wrong argument type |
| #92 | `enum_cast_chain.pg` | parse tests next to the P42 `(Color)` tests: the repro, `(f)(x)` and `(f)(i32 …)`, and the multi-line `let y = (x)` regression | reserved-word parameter message (`actual` if D6 is not ratified; `open` either way) |
| #95 | `union_cross_module/`: one variant with `import { Shape }`, one with `import { Shape, Circle }`. Both construct and match | tests_p40_review.cpp diagnostics; no empty import line on TS or Python | a case not brought in by any import is still refused, with a hint |
| #98 | `import_split/`: two named imports, plus one bare and one named | tests_p40_review.cpp: scope across statements, and "no export" on the second statement | — |
| #90 | — | tests_p42_stdfiles.cpp: roots `deep/er/z.pg` and `a.pg` give one std file, and an added import edge does not move it. tests_routing_origin.cpp. `sharedOutput` override | a std file affected by a per-include option |
| #85 | tests/cli: two output directories, each `util.pg` exporting a different `f`, loaded into one Python process, each getting its own `f`. The same for two std copies | `__init__.py` set, dotted specifiers, `build --check` owns `__init__.py` | — |
| #86 | the scale leg: 50 tops ≤ 30 s on C# and TS | tests_p42_scale.cpp: eviction and prune; `compileMany` output equals N independent compiles byte for byte (4 targets); per-root error attribution; unconnected roots may reuse a name; link-name consistency (S3) | — |
| #86 LSP | — | tests/lsp scripted session: a burst of `didChange` gives one publish per affected document; a hover right after a change sees the new text; editing an imported document refreshes only its importers; `didClose` evicts and clears `sources_` | — |

## End gate

1. Push the finished branch.
2. CI (`ci.yml`) runs the build, the unit tests, every gate leg, the differential conformance, the two blocking
   `scale /` legs and the ubuntu POSIX build. The POSIX build is required here: slice 12 adds the CLI's first thread,
   and slices 10–11 touch paths.
3. Read `gh pr checks`. On red, read `gh run view <run> --job <job> --log-failed` and fix only that.

## Decision log

Answers to D1–D17 go here once the maintainer has given them, together with anything settled while building each slice.

| D | Answer | Date |
|---|---|---|
| D1–D17 | *pending* | |
