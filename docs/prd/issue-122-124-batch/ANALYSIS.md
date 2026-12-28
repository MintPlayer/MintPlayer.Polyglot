# P46 — #122–#126: investigation evidence

Three agents plus follow-up checks, 2026-12-28, at `7f54fb4` (= the released 0.11.0). "Run" means executed with the released CLI;
"estimate" means computed from measurements; "read" means from the source only.

## A. TypeScript types (#122, #123, #125, #126)

**Both issues reproduce** (run) with their own commands: two TS2345 in `__polyglot_std_math.ts`, seven TS7017 in
`__polyglot_std_io.ts`.

**A sweep over all 302 conformance programs** (run, `tsc` 6.0.3, the library leg's flags):

| Pass | 0.11.0 | Patched manifests |
|---|---|---|
| Node (`lib` ES2022, a `process` declaration) | 28 errors: 26 in `std.math`, 1 each in `seq_map_not_null` and `seq_ops` | 0 |
| Browser (ES2022 + DOM, `types: []`) | 2,100 errors: the same 28, and 2,072 in `std.io` | 0 |

**The generic arrow that #122 suggests fails** (run): its body gives TS2322; a literal argument makes `T` the literal type, so
`Math.sign(5) == 1` gives TS2367; and a user's `T: INumber` is emitted as a bare `T`, which gives TS2345.

**`std.math` over a type parameter** (run):

| | C# | TypeScript | Python, PHP |
|---|---|---|---|
| `min`, `max`, `abs`, `clamp`, `round` on a `T` | CS1503, CS0019 | runs, fails `tsc` | correct, except `round` on a large integer |
| `sign` on a `T` | CS0019, CS0030 | runs, typed `any` | correct |
| `round` on an `i32` | CS0121 | correct | correct |
| `round(9007199254740993i64)` | CS0121 | TypeError | `9007199254740992` |

One agent reported that C# prints `(long)Math.Round(5L)`. It does emit that, but the call is ambiguous and does not compile.

**A match that builds a union** (run). Two causes, which #126 describes:
- `xs.map((x) => match x { 2 => Just("two"), _ => Nothing })` emits `new Nothing<T>()` on C#. With a function that has a declared
  result type it emits `new Nothing<string>()`, and with another argument that fixes `U` it does too.
- `tsc` merges `{ tag: "Some", value }` and `{ tag: "None" }` into one shape with an optional `value`. An annotation on the lambda
  or on the inner function fixes it; both were tried against an unchanged control.

**Every std module's members** (run, one program per module): with the DOM library, the only errors were those above. Without DOM and without
Node types, `print` also fails, because `console` is unknown.

**The file functions** (run): `__pgFs()` type-checks with and without `@types/node` and works in Node. `requires` helpers
are written only into files that use them, but a shared std file is written whole. So a program that only prints still gets
all seven file functions.

## B. Tests and CI

- **No workflow runs `tests/library/run-library.ps1`** (`ci.yml`, `release.yml`). It runs in the local full tier and in
  `nx conformance` only. P44's analysis says it runs in CI; that is wrong.
- Its Node pass declares `process` itself, and its browser pass skipped programs that use the file functions. Neither hid #123
  completely: every program that only prints fails the browser pass.
- **It had two stale checks** (run), both from P42 and P43: the barrel case counted the shared std files as library modules, and the PHP
  case built two namespaces into one shared std file and called functions that had moved into module classes. Both are
  repaired on this branch.
- Also in no workflow: fidelity, samples, nullable, floor, numfmt, culture. Their state is **unknown**.
- The std modules live in two registries: `STD_MODULES` (compiler.cpp:2566, nine modules) and `kGeneratedStdModules`
  (std_encoding_tables.cpp:587, the code pages). No CLI flag lists them.

## C. The scale check (#124)

**CI data** (47 scale jobs since P43; `spikes/ci-scale-rows.csv`, whose first two commits predate it and took up to 55.7 s). The scaled ratio, where 2.0 is linear and 2.3 is the limit:

| Shape | Jobs | Mean | Standard deviation | Highest | Over 2.3 |
|---|---|---|---|---|---|
| C#, 1 top | 25 | 2.20 | 0.031 | 2.27 | 0 |
| **C#, 50 tops** | 25 | 2.11 | **0.093** | **2.33** | **1** |
| C#, 50 tops, P45 only | 12 | 2.16 | 0.101 | 2.33 | 1 |
| TS, 1 top | 22 | 2.09 | 0.025 | 2.14 | 0 |
| TS, 50 tops | 22 | 1.94 | 0.026 | 1.99 | 0 |

- **The runner is a large part of it.** For C# with 50 tops, builds within a job differ by about 3 %, and jobs differ by about 4 %
  more on top. Faster runners give a higher ratio (correlation −0.66 over 12 jobs). More rounds cannot remove that part.
- Start-up time is not the cause (about 0.06 s). The CLI's own `--timings` are no steadier than the stopwatch.

**Options for the time-based check** (estimate, resampled from the 12 P45 jobs, C# with 50 tops):

| Design | Fails a good compiler | Catches n^1.3 | Catches a 10 % quadratic share |
|---|---|---|---|
| Today: best of 2, limit 2.3 | 7.6 % | 96 % | 69 % |
| Best of 5, 2.3 | 8.7 % | 95 % | 68 % |
| Median of 5, 2.3 | 3.4 % | 99 % | 73 % |
| Median of 5, 2.4 | 0.2 % | 89 % | 32 % |

**Instruction counts** (run: cachegrind 3.22, `--cache-sim=no`, the released Linux CLI under WSL, `csharp`):

| Fixture | Closure lines | Instructions | Repeated |
|---|---|---|---|
| 100 modules, 1 top | 18,547 | 2,035,330,790 | 2,035,412,096 (0.004 %) |
| 200 modules, 1 top | 31,202 | 3,540,565,985 | 3,540,695,931 (0.004 %) |
| 200 modules, 50 tops | 766,798 | 5,212,657,356 | 5,212,262,839 (0.008 %) |
| 400 modules, 1 top | 62,417 | 7,554,643,909 | — |
| 400 modules, 50 tops | 1,979,472 | 11,686,275,877 | — |

- One top, 200 → 400: ×2.134 for ×2.000 the work, so **2.13**.
- What 50 tops add: 1.672 → 4.132 billion, ×2.471 for ×2.582 the work, so **1.91**.
- The machine was loaded with other work during these runs, and the counts still agreed.
- Not measured: the TypeScript target's ratio (only 200 modules was read back, 4.05 billion), and the time on a GitHub runner.
- An agent had ruled valgrind out for its slowdown without trying it. At 200 and 400 modules it fits (S3 confirms on a runner).
