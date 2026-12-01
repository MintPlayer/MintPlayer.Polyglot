# P44 — Mercator batch #101–#104, #106–#108: implementation plan

This plan goes with [PRD.md](./PRD.md). The evidence for each issue, with file:line references at `5fee917`, is in
[ANALYSIS.md](./ANALYSIS.md). The plan was **three PRs** (D10), merged in order, each auto-tagging the next patch.
**As it went (2026-12-01):**
- PR B was folded into PR A, on the maintainer's "new changes on this pull-request are still allowed".
- PR C goes ahead on the maintainer's "we could/should do #103 anyway", after S4.

| PR | Branch | Issues | Release |
|---|---|---|---|
| A = **#109** | `issue-101-108-batch` | #108, #106, #107, #101, #102, **#104** | v0.10.10 (patch, as the task asked; the Mercator review noted 0.11.0 would follow 0.x semver, and that is the maintainer's `release:minor` label to add) |
| ~~B~~ | — | (#104 is in A) | — |
| C | `issue-103-meta-setters` (from master after A merges) | #103 | the release after A |

**Discipline (CLAUDE.md):**
- Nothing is built or tested locally. Implement every slice of a PR, commit, push, and let GitHub Actions verify. When
  CI is red, read `--log-failed` first, then fix only that.
- A spike that needs the compiler runs as a test committed on the branch, and CI runs it. S1–S4 need only the released
  0.10.9 CLI, `node`, `tsc` and `esbuild`, or reading files, so they run locally, as P43's S4 did.
- Mercator (MintPlayer.Spark) is **read only**. The spikes may read its sources and its emitted TS, never edit them.
- **Keep these docs current.** The conversation compacts, so record each spike result and slice status here as it
  lands.

## Spikes

| S | PR | Question | How it runs | Exit criterion → what it decides |
|---|---|---|---|---|
| S1 | A | What values must `(T)(operand)` give for every narrow width and every operand shape? (#108) | **Local, node and Python only.** For i8, i16, u8, u16, u32, i32 crossed with `&`, `\|`, `^`, `??` (both sides null and non-null), `a & b \| c`, `if`, `a + 1`, `a << b`, `~a` and unary `-`: compute the C# value by two's-complement arithmetic (Python), and confirm that correctly parenthesized JS gives the same value (node). Include the issue's rows (61152 & 0xFFFF → -4384, …). | The rows of `tests/conformance/programs/int_cast_operands.pg` and its `.expected`. Any row where the two disagree under correct parentheses is a second bug, and it is reported before slice A1. |
| S2 | A | What do the stricter rules (D3, D4) break, and which extern types do all targets iterate? (#107, #106) | **Local, read only.** Grep every `.pg` in the repo (the std sources embedded in src/compiler.cpp, tests/conformance/programs, tests/library, tests/scale's generator, docs/lang/samples) and Mercator's 89 sources (`C:\Repos\MintPlayer.Spark\libs\mercator\cad`) for a `for` over anything other than a range, a `List`, an array or an `Iterable`, and for a match arm after an unguarded `_` or binding. List the extern classes with `operator fn get` (e.g. `Bytes`) and check each target's emitted loop over them. Read the std string API for the hint `for c in s` should give. | The D4 allow-list; the string hint text; the in-repo sources to fix in PR A; Mercator's affected sites for the PR description. |
| S3 | B | Which spelling? (#104; D8 is locked, so this spike is not a gate) | **Local:** a `tsc --strict` matrix (left side widened vs. literal side widened) over number, bool, string, numeric and string enums, bigint, `T \| null` against `null`, `switch`, `?.`, and the early-return form. **One more row (maintainer):** a `var` local that a lambda assigns, compared, then the lambda called. tsc keeps that narrowing too. Record whether valid `.pg` of that shape gives TS2367; D8 keeps locals plain, so a hit goes back to the maintainer. Then count, for the record, the compares in Mercator's emitted TS (`libs/mercator/cad/src/generated`, read only) that D8 widens. | The spelling, the lambda-local result, and the count. |
| S4 | C | Does option 2 fit, and what does it save? (#103) | **(a) Local measurement:** a node script rewrites a scratch copy of Mercator's `src/generated/io/dxf/dxfmaps.ts` into the option-1 and option-2 shapes, minifies all three with esbuild, and reports the minified **and** gzipped bytes. **(b) Design read:** what `desugarMetaTable`/`metaEntry` need to synthesize one module-private function per (union, case, payload type): the name under D15, the visibility, the LSP model, and the placement on Python and PHP. Estimate the size. | **Go** if option 2 is at most M and saves at least ~40 % **minified** (the gzipped size is reported but not gated). Otherwise there is no PR C, and #103 gets a comment with the table and the reason. |

Record the results in [spikes/README.md](./spikes/README.md).

## PR A slices (dependency order)

| # | Slice | Closes | Main code | Size |
|---|---|---|---|---|
| A0 | **Spikes S1, S2.** | — | scratch only; results in spikes/README.md | S |
| A1 | **TS cast operands (D1).** Both cast sites use `emitChild side:"unary"`. The `wrap` operand rule goes into docs/plugin-authoring.md. | #108 | typescript json:972–979, 1110–1118 | S |
| A2 | **Match arms (D3, then D2).** Sema refuses an arm after an unguarded catch-all. The C# statement branch prints `default:` / `case var _ when`. | #106 | src/sema.cpp ~6990–7030; csharp json:1111–1148 | S–M |
| A3 | **`for` iterability (D4).** A positive rule in `StmtKind::For`, with S2's allow-list. `refuseNonIterableExtern` → `refuseNonIterable`. In-repo sources from S2 are fixed. SPEC §5 and §8. | #107 | src/sema.cpp:3846, 3912–3930, 4856 | S–M |
| A4 | **Interpolation holes (D5).** The key-aware `parenIfContains`. | #101 | src/emitter_base.cpp:629 | S |
| A5 | **`sourceRoot` (D6).** The key, the validation, `sourceRootOf`, the reworded refusal, README and SPEC. | #101 | pgconfig.hpp ~249/514–603; main.cpp:485; src/compiler.cpp:4464 | S |
| A6 | **Unemitted attributes leave the imports (D7).** Lowering records the skipped records, and `unboundByCanon` marks them `'u'`. | #102 | lower.cpp:537; src/compiler.cpp ~4032–4175, ~5296 | S |
| A7 | **Docs and close-out.** SPEC, README, plugin-authoring, a `## P44` section in docs/prd/PLAN.md, the CLAUDE.md status line (P43 merged, P44 in flight), and the PR description with `Closes #101 #102 #106 #107 #108` and Mercator's S2 list. | — | docs | S |

Order: A3 after S2. A2 before A7's SPEC text. Everything else is independent.

## PR B slices

| # | Slice | Closes | Main code | Size |
|---|---|---|---|---|
| B0 | **Spike S3** (the spelling; D8 is already locked). | — | scratch | S |
| B1 | **The widening fact and trait (D8).** The `Binary` fact (ir.hpp), set in lower.cpp next to `snapshotLhs` and gated on the trait. `node.widenLhs` and `node.lhsType`. The TS `Binary` arm and `switch`. | #104 | ir.hpp:134–150; lower.cpp ~1363–1371; src/emitter_base.cpp:96–108; typescript json:39–41, 4202 | M |
| B2 | **Docs.** plugin-authoring (the trait), PLAN.md, CLAUDE.md. | — | docs | S |

## PR C slices (go: the maintainer, after S4; branch `issue-103-meta-setters` from `642d7d6`)

| # | Slice | Closes | Main code | Size |
|---|---|---|---|---|
| C0 | **Spike S4.** | — | scratch | S |
| C1 | **Helper synthesis (D11–D13).** `metaHelper` in sema: key, name (D12), line-0 identity (D13), `FnSig` registration, deferred body check; `metaEntry` calls it. `OriginScope`: line 0 has no origin. | #103 | sema.cpp (`metaEntry`, `run`), emitter_base.hpp | M |
| C1b | **Module-private (D14, D15).** `FunctionDecl::{modulePrivate,synthesized}`, `ir::Function::modulePrivate`, `decl.isModulePrivate`; spec key `modulePrivate` (required, validated); TS/C#/Python/PHP manifests; capability walker and scope pass skip; `allNamesByCanon` leaves it out. | #103 | ast.hpp, ir.hpp, lower.cpp, emitter_base.cpp, backend_spec*.cpp/hpp, backend.cpp, capability.cpp, compiler.cpp, plugins | M |
| C1c | **Tests.** tests_p42_meta.cpp assertions; a new `c1MetaSetterHelpers` (one helper per case and module, private on every target, R1: the same text alone and in a build, messages unchanged, spec-key validation); a conformance program with two modules that share a union. | #103 | tests | S |
| C2 | **Docs.** | — | docs | S |

## Test matrix

Unit tests go in a new `tests/MintPlayer.Polyglot.Tests/src/tests_p44.cpp`, with `run_p44()`. It needs a `<ClCompile>` in
the Tests `.vcxproj` and `.filters`, a declaration in test_support.hpp, and the call in tests_main.cpp. CMake globs
the folder. Value and compile checks go in `tests/conformance/programs`: the csc oracle compiles C#, and the library leg
runs strict `tsc` over the TS output.

| Issue | Unit test (tests_p44.cpp) | Conformance (runs on CI) |
|---|---|---|
| #108 | TS: `((f & 0xFFFF) << 16 >> 16)` and `((a ?? b) \| 0)`; an atom stays bare (`(f << 16 >> 16)`); C#, Python and PHP output unchanged. | **`int_cast_operands.pg` + `.expected`** (S1's rows): the C# oracle, node, Python and PHP must all print the same values, and the `.expected` pins them (-4384, -1, 255, 4294967295, 1, …). |
| #106 | C#: no `case _`, `default:` present, `case var _ when` for a guarded arm, the expression form still has `_ =>`. Sema: an arm after `_` and after a binding is an error, in both forms. | `match_statement_wildcard.pg` + `.expected`: a statement match with `_`, a guarded `_`, a binding arm and nested `_`. csc must compile it. |
| #107 | Sema: `for` over `Set`, `Queue`, `Map`, `string`, `i32`, a class or an indexer class is refused with its hint; a range, a `List`, an array, a `yield` result and `s.toList()` pass. | — (a refusal; the unit test covers it) |
| #101 | C#: `{(global::App.Geo.ShapesModule.name(v))}` and no `{global::`. `sourceRoot`: the key is parsed and validated, namespaces are relative to it, and an outside module is refused with the new text. | `interp_cross_namespace/` (an entry plus a sub-folder module) + `.expected`: csc compiles the qualified hole. |
| #102 | TS and Python: the model module does not import `NeverQueried`; every imported name is exported; the aliased and only-unqueried variants; C# and PHP byte-identical. | `meta_unqueried_attr/` (attrs, model, main): strict `tsc` and Python's import must both pass. |
| #104 | TS: `(cursor.code as number) === 100` (S3's spelling) and a widened `!= null` on a field; a `let` field, a local and a parameter stay plain; C#, Python and PHP unchanged. | `narrow_after_call.pg`: the `Cursor` shape plus the bool, string and `null` variants. Strict `tsc` must accept it, and all targets print the same values. **Acceptance (maintainer):** strict `tsc` over Mercator's generated TS, regenerated by PR B's CLI into a scratch folder (Mercator stays untouched), gives zero errors. |
| #103 | The helper is called; there is one helper per (union, case); messages unchanged. | The existing `meta_members_*` programs. |

## Release (each PR)

1. Push, then read CI with `gh pr checks`.
2. The maintainer queues the PR (`/queue`, posted from the PowerShell tool so Git Bash does not rewrite the leading
   `/`; read the comment back). The queue merges once every check is green.
3. `auto-tag.yml` tags the next patch. Make sure the PR has no `release:minor`/`release:major` label. `release.yml`
   then publishes the CLI, the npm plugins, NuGet and the VS Code extension.
4. Confirm with `gh run list --workflow release.yml --limit 1`. On a failure, re-dispatch with
   `gh workflow run release.yml --ref v0.10.1x`.
5. Close-out: the issues close through `Closes #…`. Any issue left open gets a comment with the reason.

## Status

| Item | State |
|---|---|
| Investigation (4 agents) | ✅ 2026-12-01, ANALYSIS.md |
| PRD / PLAN | ✅ v1.1, 2026-12-01: D1–D10 locked (D8, D9, D3/D4 confirmed by the maintainer) |
| S1, S2 | ✅ 2026-12-01 (spikes/README.md): S1's 23 rows are pinned; S2 keeps `Bytes` iterable and expects no Mercator sites |
| PR A slices A1–A7 | ✅ **PR #109, CI green in round 2 (2026-12-01); waiting for the maintainer's `/queue`.** A1 built: a new `emitChild` side `"primary"` (keeps the operand bare only when its printed text is lexically primary), on the TS cast's `else` branch. `side:"unary"` would have doubled the parentheses of an operand that already prints parenthesized (`(a + 1 \| 0)`). The `i64` cast site is a call argument and needs nothing. A2 built: D3 in sema, D2 in the C# manifest, `match_statement_wildcard.pg` + `.expected`. D3 has its own flag, because a typed binding (`d: Disk`) is a type test, not a catch-all. The stray `;` was dropped from D2 (Core-wide, cosmetic). A3 built: `refuseNonIterable` (positive rule, string hint, Map text unchanged), SPEC §4/§5/match. A4 built: key-aware `parenIfContains`, `interp_cross_namespace/` + `.expected`. A5 built: the `sourceRoot` key; `sourceRootOf` moved from main.cpp into pgconfig.hpp, so the tests can call it; the outside-root message names the key; README and SPEC. A6 built: the skipped attribute records are classified `'u'` from the linked unit (no new IR field); `meta_unqueried_attr/` + `.expected`. 0.10.9 also failed on Node, which could not link the module (the missing export is a SyntaxError at link time). A7: pushed; PR #109 opened with `Closes #101 #102 #106 #107 #108`, the #108 value table and the breaking-rule notes. CI round 1: the P41 acceptance loop flagged `meta_unqueried_attr` (D16 L3, see PRD D7); fixed by querying beside the attribute. Mercator census: 0 errors (spikes/README.md S2). |
| S3 | ✅ done 2026-12-01: spelling L (widen the read). Enum cases stay plain on TS (no narrowing). Count 168 (upper bound). **The lambda-local row hits on valid `.pg`: back to the maintainer, with a recommendation.** |
| #104 (was PR B) | ✅ 2026-12-01: folded into #109. Built: `widenComparedRead` (TS `({0} as {type})`), `stableRead`/`textIsReference`/`isUnitLiteral` in emitter_base.cpp, `Member::fieldImmutable` (lower.cpp), `Var::assignedInLambda` (capture analysis), `b1WidenComparedReads`, conformance `narrow_after_call` (0.10.9: 10 × TS2367). The maintainer accepted S3's three recommendations; the probe added properties, bound reads and `let` fields of unstable receivers. **CI green (round 2; round 1 was a raw-string delimiter in the test).** **Acceptance met:** Mercator (`git archive` at Spark `339faada3`) built by the CI-built CLI gives 164 widened compares in 21 files, and strict `tsc` with Mercator's own options reports **0 errors**. |
| S4, D9 gate | ✅ measured 2026-12-01: option 2 saves 47.0 % minified (13.4 % gzipped), so size passes. The cost is M–L (a new module-private declaration fact across four plugins), so the go/no-go is the maintainer's. |
| PR A merge | ✅ **#109 merged 2026-12-01 as `642d7d6`** (the maintainer's `/queue`); auto-tag made **v0.10.10**. The CLI release run's macOS x64 job got no runner for 15 min and was cancelled, so `github-release`/`nuget` were skipped; its failed jobs were re-run. **Attempt 2 green: v0.10.10 is published** (GitHub release with 5 assets, NuGet, npm target plugins, VS Code extension). |
| PR C | ✅ **PR #110, CI green in round 2** (round 1: a test helper missing in tests_p44.cpp). Built on `issue-103-meta-setters` (from `642d7d6`): D11–D15 (PRD §3.3), `c1MetaSetterHelpers`, conformance `meta_setter_helpers/` (golden checked against 0.10.9's inline setters on TS, Python and PHP). **Mercator acceptance** with the CI-built CLI (`git archive` at Spark `339faada3`): `dxfmaps.ts` is 438,062 → 243,823 bytes minified (**−44.3 %**; raw −42.6 %, gzip −12.5 %), with 16 helpers. Strict `tsc` over all 137 files: **0 errors**. S4 estimated −47.0 %; the difference is the 166 downcast setters, which keep their checked `as` inline instead of S4's TS-only generic downcast helper. Waiting for the maintainer's `/queue`. |
