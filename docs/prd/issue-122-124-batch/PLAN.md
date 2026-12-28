# P46 — #122–#126: implementation plan

This plan goes with [PRD.md](./PRD.md). Evidence is in [ANALYSIS.md](./ANALYSIS.md), at `7f54fb4` (v0.11.0). One branch,
`issue-122-124-batch`, and one pull request.

**Discipline (CLAUDE.md):**
- Nothing is built or tested locally. Implement every slice, push, open the pull request, and let GitHub Actions verify.
- Local spikes use the **released** CLI, `node`, `tsc`, `python`, `php` and `dotnet`.
- The Core never compares a target name. Every difference is manifest data.

## Red / green

The tests were written first and are on the branch. "Patched" is the released 0.11.0 CLI with the proposed manifest
changes applied to a copy (`spikes/patch_plugins.py`), so it shows that green is reachable before any compiler work.

| Test | Issue | Red on 0.11.0 | Patched | After |
|---|---|---|---|---|
| Conformance `math_generic` | #122, #125 | C# does not compile; TS throws; Python and PHP: wrong digits | **4 × green** | 4 × green |
| Conformance `match_builds_union` | #126 | C# does not compile; TS, Python and PHP crash | the same (needs D6) | 4 × green |
| `tests/library`, Node pass | #122, #126 | 28 errors over 302 programs | **0 errors** ¹ | green |
| `tests/library`, browser pass | #123 | 2,100 errors | **0 errors** ¹ | green |
| `tests/library/std/*.pg` (ten programs) | #122 | errors in `math`, and in `std.io` for all | **0 errors** | green |
| `tests/library`: `--list-std` | #122 | the flag does not exist | the same (needs D7) | green |
| `tests/scale/test-scale-verdict.ps1` | #124 | 5 of 9 cases wrong; it reproduces CI's 2.33 | — | 9 × green |
| `tests_p46.cpp` | all | **not run**: it needs a build. The emitted text it quotes was compared by hand | — | green in CI |

¹ Without `math_generic` and `match_builds_union`, which were written after this sweep.

**Guards that are green today and must stay green:** two scale cases that already pass for the right reason, a plain `match` that prints
as before (`tests_p46.cpp`), and every existing golden.

**Reproduce:**
```
python spikes/redgreen.py <cli dir> <repo> <work dir>              # conformance programs, four targets
python spikes/patch_plugins.py <released cli dir> <new dir>        # the patched CLI
python spikes/typecheck_sweep.py <cli> <repo> <tsc.js> <work dir>  # every program through tsc, both passes
pwsh tests/scale/test-scale-verdict.ps1
```

**Red in CI:** to show it, open the pull request from the tests-only commit, let that run finish, then push the rest.

## Spikes

| S | Question | How | State → what it decides |
|---|---|---|---|
| S1 | Can one generic C# helper serve every numeric type, without `INumber<T>` and without a cost? | `spikes/GenericRound.cs`, .NET 10, 50 M calls | ✅ Every value right, `9007199254740993`, NaN and −0 included. 1.24 ns against 1.21 ns native, no allocation → D3 |
| S2 | How long does the library leg take in CI? | The first CI run | ⏳ Locally: 20 s to transpile 302 programs, six at a time, and 10–14 s per `tsc` pass. The runner transpiles one at a time. **If the leg takes more than 3 minutes,** transpile in parallel → D7 |
| S3 | Is cachegrind repeatable, and fast enough on a runner? | `spikes/count_instructions.sh` | ✅ repeatable: three fixtures counted twice, within 0.01 %. ⏳ Time on a runner: locally about 25 times slower than a plain build, which suggests about a minute for the largest build (estimate). **If the scale job takes more than 4 minutes,** use 100 and 200 modules → D8 |
| S4 | Are the six other local-only legs still green? | Their first CI run, on the pull request | ⏳ → D11 |
| S5 | Do the manifest fixes clear *every* type error? | `spikes/typecheck_sweep.py` | ✅ 28 and 2,100 errors → 0 and 0 → D1, D4, D5 |
| S6 | Which TS form keeps the arms apart, without naming a type that may not be imported? | `tsc` over a `match` and an `if`, each with a control that fails | ✅ An assertion on the payload-free case. It also holds for a payload of function type → D5 |
| S7 | Where does the checker lose the type argument? | Read `checkMatch` and `joinArmType` | ✅ `joinArmType` keeps the last arm's type, and `unifyArms` handles numbers only → D6 |

## Slices (dependency order)

| # | Slice | Closes | Main code | Size |
|---|---|---|---|---|
| A1 | **TS math helpers (D1, D2).** The four helpers and the wider third overload of `min`/`max`, as in `patch_plugins.py`. | #122 | typescript :103, :4964–4967 | S |
| A2 | **Rounding an integer (D2)** on Python and PHP. | #125 | python :75, php :459 | S |
| A3 | **Generic C# helpers (D3).** The `pgMath` prelude and six templates. Checked at C# 11, .NET 8, nullable, warnings as errors. | #125 | csharp :90, :4360–4371 | S |
| A4 | **`std.io` (D4).** The `pgFs` prelude and seven templates. `tests_lsp_modules.cpp:270` quotes `readFileSync(path`, which stays true. | #123 | typescript :4906–4912 | S |
| B1 | **The checker joins the arms (D6).** S7 first. | #126 | sema.cpp:3413, :7127; lower.cpp:1319 | M |
| B2 | **`node.isBareArm` (D5).** S6 first. Lowering marks the arms of `match` and `if`. | #126 | lower.cpp `markArm`; emitter_base.cpp; typescript `MakeCase` | S |
| C1 | **`--list-std` (D7).** Both registries: the hand-written modules and the generated code pages. Handled before the plugins load, next to `--version`. | #122 | compiler.cpp:2566; std_generated.hpp:15; main.cpp `run` | S |
| C2 | **The library leg in CI (D7).** Already on the branch: the `ci.yml` entry, the std stage, two repaired checks, and `package.json` in the path filter. S2 decides whether it must transpile in parallel. | #122, #123 | ci.yml; run-library.ps1 | S |
| D1 | **The verdict on instruction counts (D8, D9).** Install valgrind in the scale job; build 200 and 400 modules under cachegrind, one and 50 tops, side by side; keep the 800-module cold builds for the time limits; drop the extra rounds. | #124 | scale-verdict.ps1, run-scale.ps1, ci.yml | M |
| C3 | **The other local-only legs in CI (D11).** Two new jobs. | — | ci.yml | S |
| E1 | **An unknown string property (#127, D10),** with a test in `tests/refusals`. | #127 | sema.cpp `checkMember` | S |
| E2 | **Documents and close-out.** PRD §4, the roadmap, the status in CLAUDE.md. | — | docs | S |

A1–A4 are independent. B2 follows B1, C2 follows C1. The pull request body closes #122 to #127.

## Acceptance

| Issue | Its checkbox | Shown by |
|---|---|---|
| #122 | `Math.sqrt` only, and `sign * sign` on `i64` | the library leg: `std/math.pg` and the import-only program |
| #122 | every std module | the library leg's std stage, driven by `--list-std` |
| #123 | a printing program, `"types": []` and DOM | the library leg's browser pass, now over every program |
| #123 | the file functions work under Node | conformance `file_io` and `file_bytes` |
| #124 | the same verdict on every run | the count repeats to within 0.01 %; run the scale job three times on the final commit |
| #124 | a compiler that grows too fast still fails | `test-scale-verdict.ps1`: n^1.3, a 10 % quadratic share, and a slow cost per top |

## Release

As in P45: push, read CI, and the maintainer queues. Most of this fixes bugs, but #127 is breaking for a
TypeScript-only project that uses `s.length`. A `release:minor` label is the maintainer's to add.

## Status

| Item | State |
|---|---|
| Investigation (3 agents), PRD, PLAN, ANALYSIS | ✅ 2026-12-28 |
| New bugs filed | ✅ #125, #126, #127 |
| Red tests | ✅ on the branch. All were seen red, except `tests_p46.cpp`, which needs a build |
| S1, S5, and the repeatability half of S3 | ✅ 2026-12-28 |
| PRD §6, three questions | ✅ yes to all, 2026-12-28 |
| Slices A1–E2 | ✅ built 2026-12-28. A1–A4 ran for real as manifest edits (table above); B1, B2, C1 and E1 are compiler code, which only CI builds |
| D1, the verdict | ✅ `test-scale-verdict.ps1` is 9 × green locally. The counting itself needs Linux and runs in CI |
