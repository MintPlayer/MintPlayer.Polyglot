# P45 — #112, #111, #74 F1: implementation plan

This plan goes with [PRD.md](./PRD.md). Evidence is in [ANALYSIS.md](./ANALYSIS.md), at `5e560a6`. One branch,
`issue-112-111-74-batch`, and one pull request.

**Discipline (CLAUDE.md):**
- Nothing is built or tested locally. Implement every slice, push, open the pull request, and let GitHub Actions verify.
  When CI is red, read `--log-failed` first, then fix only that.
- Local spikes use the **released** CLI, `node`, `python`, `php` and `dotnet`.
- The Core never compares a target name. Every difference is manifest data.
- **Keep these documents current** while the work lands, because the conversation compacts.
- Mercator (MintPlayer.Spark) is read only.

## Red / green

The tests were written first and are on the branch. Each has been seen **red** on 0.10.11.

**How green is known to be reachable.** `spikes/redgreen.mjs` runs each program twice: as committed (red), and with the
new std members replaced by the proposed algorithm as a plain `.pg` module (polyfill). A golden is C#'s output of the
polyfill run. The other targets agree with it, except where the bug is in a manifest or in the compiler, which no module
can fix. **"After" is the state the pull request must reach.**

| Conformance program | Issue | Red on 0.10.11 | With the polyfill | After |
|---|---|---|---|---|
| `cast_f32_rounds` | #112 | TS, Python, PHP: 15 of 16 lines differ | the same (compiler) | 4 × green |
| `math_min_max_special` | #111.5 | TS, Python, PHP: 4 of 17 lines differ | the same (manifests) | 4 × green |
| `math_round_modes` | #111.4 | does not build | C# green; TS 1 line, PHP 20 lines, Python crashes (manifests) | 4 × green |
| `math_compare_products` | #111.6 | does not build | 4 × green | 4 × green |
| `list_members` | #111.2, #111.3 | does not build | C#, Python, PHP green; TS crashes in `removeAll` (manifest) | 4 × green |
| `hash_map` | #111.1 | does not build | 4 × green (`Map` stands in) | 4 × green |
| `money_rounding` | #74 F1 | does not build | 4 × green | 4 × green |

**Unit tests**, `tests/MintPlayer.Polyglot.Tests/src/tests_p45.cpp` (registered; they run in CI):

| Test | Pins | Slice |
|---|---|---|
| `a1ExplicitF32Cast` | the rounding call per target; no double rounding of an `i64`; **guard:** `f32` arithmetic without a cast prints no rounding (green today, must stay green) | A1, A2 |
| `a2MinMax` | no lambda per call on TS | A3 |
| `a3RoundingAndProducts` | the two new `Math` functions compile on all four targets | A4 |
| `b1ListMembers` | every new member on every target (a missing manifest arm refuses only where it is used); no spread on TS | B1, B2 |
| `b2HashMap` | `Dictionary` on C#; `keys()`, `for` and a record key are refused | B3 |
| `c1Money` | an enum and functions from a std module on every target | C1 |

**Red in CI:** the pull request opens when the work is complete, so CI shows green only. To show red there as well, open it
from the tests-only commit, let that run finish (`cancel-in-progress` would stop it), then push the rest.

## Spikes

| S | Question | How | State → what it decides |
|---|---|---|---|
| S1 | Is `mulDivRound`/`allocate` exact in plain `.pg`, PHP included? | Random and edge values on four targets against Python's unbounded integers (`stress.py`). | ✅ 3,200 lines, 0 wrong → D8 |
| S2 | Can `compareProducts` avoid a 128-bit type? | The same run. | ✅ 3,000 lines, 0 wrong → D10 |
| S3 | Do the `List` members and their messages agree? | `list_members` with `polyfill/collx.pg`. | ✅ → D5, D6. Also found the `removeAll` crash, and that `HashMap` must be an extern binding (a generic `.pg` wrapper cannot return `V?`). |
| S4 | Which helper rounds an `i64`/`u64` to `f32` once? | `helpers.py`, C# as the oracle. | ✅ 6,014 integers, 0 wrong; rounding twice gets 1,000 wrong → D2 |
| S5 | Which helpers match .NET's `Math.Min`/`Max`? | `helpers.py`: 98 pairs of NaN, ±∞, ±0 and ordinary values. | ✅ 0 wrong → D3 |
| S6 | Can the extern `List<T>` hold members with a `.pg` body and a **static generic** (`List.filled(3, 0)`)? What happens when a consumer has an extension of the same name? | Needs the compiler: read sema and lower first, then the first commit of B1. | ✅ → D5, D6. Fallbacks: `extension fn`, and a free `filled`. |
| S7 | Can an embedded std module declare an **enum**? | Needs the compiler: read `mergeDecls` and `linkImports`, then the first commit of C1. | ✅ → D8. Fallback: a class of `i32` constants. |
| S8 | Does the TS `min` helper with its `typeof` test stay near 2.4 ns? | Local: extend `bench.mjs` with the exact helper. | ✅ → D3. If not, choose by type in the manifest (`$T`). |

| S9 | How does PHP hold an `i128`, and can it be a `Map` key? How is a literal above `u64` written on C#? | Local: a PHP helper against Python's integers; a C# probe. | ✅ → D13 |
| S10 | Does `Fixed` work as a plain `.pg` class on four targets, and are `i64` units wide enough? | Local: a polyfill module, like S1. | ✅ → D14 |
| S11 | What does a checked index cost, and which loops can skip it soundly (the list may shrink inside the loop)? | Local: `bench.mjs`, plus PHP and Python timings. | ✅ → D15 |

S6 and S7 are answered by reading code before anything is written; CI round 1 confirmed them. They come first in their group.

## Slices (dependency order)

| # | Slice | Closes | Main code | Size |
|---|---|---|---|---|
| A1 | **Explicit `(f32)` rounds (D1).** `ir::Cast::explicitCast`, set at the source cast; `node.explicitCast` in the emitter; the arm before `castSame` in three manifests. | #112 | ir.hpp:156; lower.cpp:1317–1324; emitter_base.cpp:263–270; `Cast` rule: typescript :900, python :2825, php :1270 | S–M |
| A2 | **One rounding for `i64`/`u64` (D2).** A helper per target through `requires`; PHP needs to know signed from unsigned. | #112 | the same rules; helper tables | S |
| A3 | **`min`/`max` (D3).** S8 first. Check that `std.sequences`' `min`/`max` and `Math.clamp` do not change. | #111.5 | typescript :4950, python :4233, php :592 | S–M |
| A4 | **Rounding and products (D4, D10).** The two functions in `STD_MATH`; the edges of `round`/`trunc`/`floor`/`ceil`; the stale comment. | #111.4, #111.6 | compiler.cpp `STD_MATH`; python :4230–4238, php :589, typescript :4955 | S |
| B1 | **List members (D5).** S6 first. Guards in `.pg`, `__pg…` primitives in four manifests, `removeAt` guarded, a dense `add` on PHP, `removeAll` on TS without a spread. Grep the repo's `.pg` sources for `removeAt` calls that relied on the old behaviour. | #111.2 | compiler.cpp:68–84 and `STD_SEQUENCES`; csharp :4265, typescript :4871, python :4154, php :466 | M |
| B2 | **`List.filled` (D6).** | #111.3 | compiler.cpp `STD_COLLECTIONS` | S |
| B3 | **`HashMap` (D7).** | #111.1 | compiler.cpp, after `Map`; four manifests | S |
| C1 | **`std.money` (D8, D9).** S7 first. `polyfill/money.pg` becomes `STD_MONEY`, its helpers renamed `__pg…`; registry entry. | #74 F1 | compiler.cpp `STD_MODULES`; shared std output on four targets | S–M |
| B4 | **Checked list and array indexes (D15).** S11 first. Red test: a new `index_out_of_range` program. | #113 | `Index` and assignment rules of typescript, python, php; lower.cpp:1582 | M |
| B5 | **The parser goes back for the body (D17).** Functions, methods and extensions. Red test: `tuple_expression_body`, plus the seven forms in `tests_p45.cpp`. | #117 | parser.cpp:417, :561, :679–700, :726 | S |
| D1 | **`i128` (D13).** S9 first. The int-type lists in Core, literals, casts, widening, `parse`, text, the checked wrap, and four manifests. Red test: `i128_checked`. | #111.6 | the `i53` sites are the checklist: sema.cpp:123–211, lower.cpp:23–28, lexer.cpp:285, compiler.cpp:1618 and :2060, emitter_base.cpp:26 and :932, ast.hpp:58 | L |
| D2 | **`Fixed` (D14).** S10 first; after C1. Red test: `money_fixed`. | #74 F1 | `STD_MONEY` | M |
| C2 | **Documents and close-out.** SPEC (PRD §4, plus `i128`, `Fixed` and the index rule), docs/plugin-authoring.md (`node.explicitCast`), docs/prd/PLAN.md, the status in CLAUDE.md. The pull request body: `Closes #111 #112 #113 #114 #115 #116 #117`, `Refs #74`. Comments on #111 (the measurements for items 7 and 8) and #74 (F1 done, F2–F5 open). | — | docs | S |

`removeAt` (#114) and `removeAll` (#115) are in B1; the rounding edges (#116) are in A4. Within A, A2 follows A1; D2 follows
C1, and also D1 if S10 picks `i128` units. The rest is independent.

**Acceptance per issue:**
- **#112:** its five checkboxes. The first three are lines of `cast_f32_rounds`, the fourth is the guard in
  `a1ExplicitF32Cast`, and the fifth is SPEC §3 and §9.
- **#74 F1:** the issue asks for 10,000 random cases against `System.Decimal`. S1's reference is an unbounded integer,
  which is stricter, over 2,800 `mulDivRound` inputs × 4 modes = 11,200 results, plus 400 allocations.
- **#111:** a comment that answers each of its eight items.

## Release

As in P44: push, read CI with `gh pr checks`, and the maintainer queues. The merge tags the next patch; a new std module and
a breaking `removeAt` would justify a `release:minor` label, which is the maintainer's to add. If the macOS x64 job gets
no runner, `gh run rerun <id> --failed` publishes, as it did for v0.10.10 and v0.10.11.

## Status

| Item | State |
|---|---|
| Investigation (4 agents), PRD, PLAN | ✅ 2026-12-28 |
| #63 closed with an explanation | ✅ 2026-12-28 |
| Red tests: 7 conformance programs, `tests_p45.cpp` | ✅ on the branch, red on 0.10.11 |
| S1–S5 | ✅ 2026-12-28 |
| PRD §7, five questions | ✅ answered 2026-12-28; scope widened (D13–D17) |
| Issues for the new bugs | ✅ #113–#117, each reproduced on four targets |
| A3, and the edges of `round`/`trunc`/`floor`/`ceil` (#116), `removeAll` (#115) | ✅ built 2026-12-28. Manifest data only, so it ran for real: the released CLI with the edited plugins passes `math_min_max_special`, `math_round_modes` and `list_members` (over the polyfills) on four targets, and the existing math, list and `f32` programs still equal C# |
| A1, A2 (#112), B5 (#117) | ✅ built 2026-12-28; first run in CI round 1 (below) |
| A4 (the two new functions), B1, B2, B3, C1 | ✅ built 2026-12-28; first run in CI round 1 (below). `std.money` is `polyfill/money.pg` with its helpers renamed |
| S6 | ✅ by reading: a `.pg` body on an instance method of a generic extern class is supported (lower.cpp, "P42 slice 2"; `Bytes` does it). The static generic `List.filled` had no precedent; CI round 1 showed that it works |
| S7 | ✅ by reading: `mergeDecls` and the per-module split carry enums from std modules; confirmed in CI round 1 |
| S9 | ✅ `spikes/i128.py`: PHP holds an `i128` as an int while it fits, else as a canonical decimal string. 4,000 pairs × 7 operations against Python: 0 wrong. `===`, the text and `Map` keys work on the value itself, without GMP or bcmath. A small add takes 98 ns, a large multiplication 3.9 µs, a large division 282 µs (digit by digit; improve it if a consumer divides large values in a loop) |
| S11 | ✅ A read costs, in ns (raw / helper / inline): TS 0.90 / 1.71 / 0.87, PHP 52.8 / 103.2 / 39.2, Python 72.1 / 138.4 / 70.0. Inline is `xs[i] ?? fail()` on TS and PHP, and `xs[i] if i >= 0 else fail()` on Python. So the inline form is free, and no loop analysis is needed. `??` also fires on a `null` element, so a nullable or generic element type takes the helper; Python's inline form reads the index twice, so an index with effects does too |
| S10 | ✅ The draft of `Fixed` ran as a user module and printed the same 41 lines on all four targets. `i64` units are enough: `mulDivRound` already computes the product in 128 bits |
| D2 | ✅ `Fixed` in `std.money`: `Fixed.parse`, `rescale`, `plus`, `minus`, `negated`, `times`, `div`, `compareTo`, `split`, `toText` |
| B4 | ✅ Built: the manifest key `indexCheck` (`"native"` on C#, `"rule"` elsewhere), .NET's own texts on every target. Python takes the helper unless receiver and index are plain names, because its inline form also tests the upper bound: that keeps the message the same. A store passes receiver, index and value to a helper, which checks after the value has run, as C# does. A compound store skips the second check when the value has no code of its own |
| CI rounds 3 and 4 | 2026-12-28, both red. Python renames `__name` inside a class body, so `Fixed`'s methods did not find their helpers (the user-module draft had other names, so it had passed). PHP refuses to store through `(a ?? b)`. Nine unit tests quoted the unchecked index text |
| Review of `7e8ad2c` | 2026-12-28: two findings in `Fixed`, both fixed (D20). Making it a class uncovered **#120**, new, fixed as D19 |
| D1 | ✅ Built: `i128`, `Math.bigMul`, seven refusals. The expected output comes from `spikes/i128_expected.py`, not from a target |
| A literal beside a wider operand | The `i128` test found **#121**, an older bug, fixed as D22; test `literal_beside_wide` |
| CI on `i128` | Its test also found that a std static with an `=>` body was called as a bare `Math.bigMul`, and that PHP did not check an `i128` cast to `i53`. Both fixed |
| S8 | ✅ Per call on TS: the `min` helper 6.1 ns, `Math.min` 5.9 ns; on `bigint` 26.6 ns against 30.0 ns for a bare comparison. The `typeof` test costs next to nothing |
| C2 | ✅ SPEC §3, §4.1, §7.1, §7.2 and §9, the plugin guide, the C# and TS guides, the roadmap. SPEC §9 promised an opt-in strict-float mode that never existed; that claim is gone |

**PHP cost note (B1):** `removeLast` copies the array, as `removeAt` always has: `offsetUnset` of the last item leaves a hole
at the next `add`. It is O(n) there and O(1) on the other three. SPEC §4.1 says so.

| | |
|---|---|
| CI round 1 | 2026-12-28: every new unit test passed, and every new conformance program except two on PHP: `round` on PHP before 8.4 (#116) and a `u64` literal above 2^63 (**#119**, new). Five older unit tests failed: two on the names of helper locals, three on facts this pull request changes (`std.math` now has code and gets a file). S6 and S7 are confirmed |
| Draft pull request (#118) | opened 2026-12-28 so that CI can check the compiler slices; B4, D1, D2 and C2 were added after that |
