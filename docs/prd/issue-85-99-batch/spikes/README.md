# P43 spikes (slice 0)

The questions, how each spike runs and its exit criterion are in `../PLAN.md` (Spikes). The results are recorded
here as they come in. Per CLAUDE.md, nothing that needs the compiler runs locally: S1, S2, S3, S6 and S7 run on CI
and print into its logs. Only S4 needs nothing but Python, and it ran locally.

## S1 — where the 50-top build's time goes (D14 stop point)

`build --timings` (permanent; `main.cpp` `runBuild`, `compiler.cpp` `PhaseTimer`) prints the totals per compile
phase. The phases are link, sema, scope check, target checks, lower, emit, and other (CLI, config, file writes). The
CI `scale /` legs print the table for every cold build.

Result (CI run 46450347338, 2026-11-30, ubuntu): the cold builds' share per phase.

| Shape | Target | Total | link | sema | scope check | target checks | lower | emit | other |
|---|---|---|---|---|---|---|---|---|---|
| N=800, 1 top | TS | 2.7 s | 17 % (2×) | 16 % | 4 % | 4 % | 9 % | 23 % | 26 % |
| N=800, 1 top | C# | 3.0 s | 20 % (4×) | 18 % | 4 % | 4 % | 10 % | 16 % | 28 % |
| N=800, 50 tops | TS | 41.9 s | 15 % (100×) | **30 %** (50×) | 8 % | 9 % | 16 % | 10 % | 12 % |
| N=800, 50 tops | C# | 46.7 s | 16 % (102×) | **33 %** (51×) | 8 % | 8 % | 17 % | 5 % | 13 % |

The parse cache works: 26 239 hits against 856 misses for 50 tops, so parsing is not the cost.

**The D14 stop point, read against these numbers.** The criterion was "link + sema + lower ≥ ~70 %". Taken
literally, those three are 61 % (TS) and 66 % (C#). The criterion named them as *the work every root repeats over
its closure*, and the table shows two more phases of exactly that kind: scope check and target checks, both run 50×
over the closure. With them the repeated front end is 77 % (TS) and 82 % (C#). Emit and "other" (CLI, config, file
writes) are the only phases that do not repeat per closure, and together they are 22 % and 18 %.

- No phase is slow per module. Sema at 1 top costs 0.44 s for 807 modules. At 50 tops it costs 0.25 s per root, and
  each root's closure is about half the tree. The cost is the **repetition**: 50 roots re-check the same modules.
- So "fix the dominant phase first" has no target outside D14(c) itself. The dominant phase is sema, and the only fix
  for sema run 50× over shared modules is to run it once per component.
- **Decision: D14(c) proceeds** (slice 14), with S2 as its own gate. The shared front end has to cover link, sema,
  scope check and target checks, not just link and sema. Lower stays per root in the first cut. Lowering is 16–17 %,
  and a per-module lower is the follow-up if S2 lands above the target.

## S3 — link names across roots (D16)

`tests_p43.cpp` `spikeS3LinkNamesAcrossRoots` prints `SPIKE S3 <target>: lib via A ==/!= lib via B` in the unit
leg.

Result (CI run 46450347338):

```
SPIKE S3 csharp: lib via A != lib via B; first difference:     public static int show(string x) |     public static int show__string(string x)
SPIKE S3 php: lib via A != lib via B; first difference: function show($x) { | function show__string($x) {
SPIKE S3 typescript: lib via A == lib via B
SPIKE S3 python: lib via A == lib via B
```

**Confirmed: the bug is real today, on the two targets that mangle overloads.** Root B's own generic `show<T>` turns
lib's `show` into an overload set in B's compile, so lib's text depends on which root compiled it. The CLI writes a
shared module once, so the other root links against a name that is not there. TS and Python do not mangle, so their
text agrees. D16 (link names decided per module, from what that module itself declares and sees) is required. The
spike stays as a pin: slice 8 turns its print into a `check` that `lib via A == lib via B` on all four targets.

## S4 — the Python package layout (D13) — done 2026-11-30, locally

`python-packages/run_spike.py` builds two throwaway output packages, `out_a` and `out_b`. Each has `util.py`, a
same-named std file with different content, an `io/` subpackage, and an `__init__.py` in every directory. The output
is in `python-packages/results.txt` (Python 3.13.3).

| Q | Result |
|---|---|
| Two packages in one process | Each sees its own `util` and its own std file. This is #85's acceptance shape. |
| `python -m out_a.main` | Works. |
| `python out_a/main.py` | `ImportError: attempted relative import with no known parent package`. The entry **must** run with `-m`. |
| An entry deep in the tree (`-m out_a.io.reader`, `..` imports) | Works. |
| `...util` from `out_a/io`, climbing above the top package | `ImportError: … beyond top-level package`. The shared directory must therefore be the top package and an ancestor of every output, which D11 guarantees. |
| The package vendored under another name (`vendor.renamed`) | Works: relative imports do not care where the package sits. |
| Two packages both named `out` on `sys.path` | The first one wins **silently**. Top-level names must be unique; this goes in the docs as the consumer's responsibility. |
| `python -m out-py.main` (hyphenated top directory) | **Works.** `-m` does not validate identifiers. |

**What it decides:**
- D13 stands.
- The identifier rule narrows: only the names that appear **inside** an emitted import must be Python identifiers,
  namely the subdirectories below the shared directory and the module stems. `from ..my-dir.x import f` is a syntax
  error.
- The top package (the shared directory itself) never appears in an emitted import, so its name is free. It only has
  to be an identifier if a consumer wants to `import` it with a statement, and the docs say so.
- The runner convention is `python -X utf8 -m <shared-dir-name>.<entry path in dots>`, run from the shared directory's
  parent.

## S5 — the shared directory from the config (D11)

Resolved by reading the code when slice 11 starts. *Pending.*

## S6 — bounded generics at the edges (D9, D10)

Resolved when slices 6 and 7 start. *Pending.*

## S7 — the size of the module-scoping change (D15)

Resolved before slice 8. *Pending.*
