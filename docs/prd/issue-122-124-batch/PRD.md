# P46 — The generated TypeScript type-checks, and a scale check that doesn't guess: #122–#126 (PRD)

> **GitHub:** #122, #123, #124, plus #125 and #126, which the investigation found. #127 was also found; whether it joins is
> question 2 in §6.
> **Maintainer request (2026-12-28):** a team investigation, then a PRD and plan with spikes and red/green tests.
>
> Evidence is in [ANALYSIS.md](./ANALYSIS.md); slices, spikes and tests are in [PLAN.md](./PLAN.md).

- **Status:** v1.0, 2026-12-28. Investigated, red tests written. The compiler work has not started.
- **Branch:** `issue-122-124-batch`, from `7f54fb4` (= v0.11.0). One pull request.

## 1. Problem

| Issue | Symptom on 0.11.0 | Cause |
|---|---|---|
| #122 | `__polyglot_std_math.ts` fails `tsc --strict` in every program that imports `std.math` | `Math.sign` is typed `any`, and `any * any` is a `number` |
| #123 | `__polyglot_std_io.ts` has seven errors in a browser project, also when the program only prints | The file functions read `globalThis.process`, which only `@types/node` declares |
| #124 | `scale / csharp` failed and then passed on the same commit | The verdict divides wall-clock times, and that ratio depends on the runner |
| #125 | `Math.round` of an integer: does not compile on C#, throws on TS (`i64`), wrong last digit on Python and PHP. Six `Math` functions on a `T: INumber` do not compile on C# | The templates assume a float, and `System.Math` has no generic methods |
| #126 | A lambda whose body is a `match` that builds a generic union loses its type | The compiler leaves `U` unknown; separately, `tsc` infers `U \| undefined` |

**Why CI missed #122 and #123.** One leg runs `tsc` over the emitted TypeScript, `tests/library`, and **no workflow runs
it**. The conformance leg strips the types before it runs the code. Run by hand on 0.11.0, that leg reports 28 errors in its
Node pass and 2,100 in its browser pass. It had two stale checks of its own as well.

**Where the issues are incomplete:**
- #122 suggests a generic arrow, as `Math.clamp` has. It does not type-check, and `Math.clamp` is broken in the same way:
  `Math.clamp(5, 0, 10) == 3` fails, because `T` becomes the literal types.
- #124 expects more rounds to help. They remove only part of the noise: runners differ from each other, not just builds.

## 2. Decisions

| D | Issue | Decision |
|---|---|---|
| D1 | #122, #125 | **`sign`, `abs`, `clamp` and `round` on TS become module-level helpers with overloads** for `number`, `bigint` and an unbounded `T`, through `requires`, as `__pgMin` already is. `min` and `max` get the same third overload, because an `INumber` bound is erased. **Rejected:** a generic arrow (see §1); a cast to `any` at the call. |
| D2 | #125 | **An integer rounds to itself, exactly, on every target.** TS returns a `bigint` as it is, Python and PHP return an int as it is. **Rejected:** refusing an integer argument, because a `T: INumber` function could then not call `round`. |
| D3 | #125 | **C# calls a generic helper: `__PgRt.Round<float>(x)`** (the maintainer's suggestion, 2026-12-28). .NET's own `Math.Round` is not generic, so the plugin emits the helper, for all six functions. It tests `typeof(T)`, which is a constant for a value type: spike S1 measured native speed and no allocation. It needs no `where` clause, so it compiles inside a user's generic function, and no .NET 7 `INumber<T>`. |
| D4 | #123 | **The seven file functions go through one typed helper, `__pgFs()`.** It declares the part of Node's `fs` that it uses, so it type-checks with and without `@types/node`. In a browser it throws `std.io: file access needs Node.js 20.16 or later` instead of `Cannot read properties of undefined`. **Rejected:** `(globalThis as any).process`, which is shorter but keeps the `any` and the unclear error. |
| D5 | #126 | **On TS, a `match` that builds a union states its result type:** `((): Maybe<string> => { … })()`. This needs one new template property, `node.typeIsUnion`, for every union and not just `Option`. Every other `match` prints as before. |
| D6 | #126 | **The checker takes a payload-free case's type argument from the other arms.** `match x { 2 => Just("two"), _ => Nothing }` is a `Maybe<string>`. If no arm fixes the argument, the checker reports it instead of emitting `Nothing<T>`. |
| D7 | #122, #123 | **`tests/library` joins CI as a leg, and covers every std module.** A new CLI flag, `--list-std`, names the modules, so a new one cannot be forgotten: a hand-written module without a member program fails the leg. No program is exempt from the browser pass any more. |
| D8 | #124 | **The growth verdict counts instructions instead of seconds.** Cachegrind (`--cache-sim=no`) builds the 200- and 400-module fixtures. Its count repeats to within 0.01 %, where the time ratio moves by up to 10 %. The limit stays **2.3**. Details in §3. |
| D9 | #124 | **The verdict is a pure function** (`tests/scale/scale-verdict.ps1`) with its own test, fed with the real timings of `be9e40c` and with compilers that grow too fast. |

## 3. The scale check (D8)

- **One top:** instructions(400) / instructions(200), scaled to the source lines. v0.11.0 reads **2.13**.
- **50 tops:** only what the 50 tops *add* (50 tops minus one top), scaled to the closure lines. v0.11.0 reads **1.91**. The
  plain ratio reads 1.74, because most of the work is shared, and would hide a slow linker.
- **The time limits stay as they are:** an 800-module cold build within 60 s, or 30 s with 50 tops. The slowest
  build in the 47 jobs since P43 took 6.6 s.
- **What it catches:** any quadratic share above roughly 9 % of the work at 200 modules, every time. Today's check catches a
  10 % share about 69 % of the time, and fails a good compiler in about 8 % of the runs at P45's level (estimates).
- **What it cannot see:** time lost to cache misses or disk. The time limits remain for that.
- **On Windows** there is no cachegrind. The runner prints the time ratio there and doesn't judge it.

**If the CI spike (S3) shows it does not fit,** the fallback is five rounds, the median per size, and a limit of 2.4 for C#. That
fails a good compiler in about 0.2 % of the runs (estimate), so it meets the issue's first acceptance point only nearly.

## 4. Specification and documentation changes

- **SPEC, `std.math`:** an integer rounds to itself; the six functions accept a `T: INumber`.
- **SPEC, `std.io`:** the file functions need Node 20.16 (or 22.3) on TS, and throw a clear error in a browser.
- **SPEC, unions:** how a payload-free case gets its type argument.
- **docs/plugin-authoring.md:** `node.typeIsUnion`. **README or the CLI help:** `--list-std`.
- **CLAUDE.md:** the instrument table gains "does the TypeScript type-check?", with the library leg as the answer.

## 5. Out of scope

- `print` without the DOM library **and** without Node types: `console` is then unknown to `tsc`. Neither issue asks for it.
- Arithmetic operators on a `T: INumber` in C#. Only the `std.math` functions are covered.
- The message for two roots with different PHP namespaces says "route them to different output directories". Within one
  build that does not help, because the shared std file goes to their common parent. Noted, not filed.

## 6. Questions for the maintainer

1. **#124: instruction counts (D8), or more rounds and a higher limit?** Recommended: instruction counts. It is the only option
   that gives the same verdict every time, and it leaves your 2.3 (P42 D17) alone. It does add valgrind to the CI job.
2. **Does #127 join this pull request?** `s.bogus` on a string is not reported. Recommended: yes, it is a small change in the
   checker. It is **breaking** for a TypeScript-only project that uses `s.length`, which happens to work today.
3. **Six more legs run only locally:** fidelity, samples, nullable, floor, numfmt and culture. The library leg had rotted in the
   same situation. Recommended: put them in CI in this pull request if spike S4 finds them green or cheap to repair;
   otherwise an issue.

## 7. Risks

| Risk | Mitigation |
|---|---|
| The library leg breaks the five-minute wall | S2 measures it in CI. It runs beside conformance, not in it. Fallback: transpile in parallel, as conformance does. |
| Cachegrind is too slow on a runner | S3 measures it. The builds are about 25 times slower and run side by side. Fallback in §3. |
| D6 changes the type of programs that compile today | Only a case whose argument was unknown changes. The conformance goldens pin the rest. |
| A user's own function is called `__pgSign` or `__pgFs` | Names starting with `__` are reserved for the compiler. |
