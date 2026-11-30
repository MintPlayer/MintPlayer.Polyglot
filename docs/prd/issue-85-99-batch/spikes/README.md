# P43 spikes (slice 0)

The questions, how each spike runs and its exit criterion are in `../PLAN.md` (Spikes). The results are recorded
here as they come in. Per CLAUDE.md, nothing that needs the compiler runs locally: S1, S2, S3, S6 and S7 run on CI
and print into its logs. Only S4 needs nothing but Python, and it ran locally.

## S1 — where the 50-top build's time goes (D14 stop point)

`build --timings` (permanent; `main.cpp` `runBuild`, `compiler.cpp` `PhaseTimer`) prints the totals per compile
phase. The phases are link, sema, scope check, target checks, lower, emit, and other (CLI, config, file writes). The
CI `scale /` legs print the table for every cold build.

Result: *pending the first CI run.*

## S3 — link names across roots (D16)

`tests_p43.cpp` `spikeS3LinkNamesAcrossRoots` prints `SPIKE S3 <target>: lib via A ==/!= lib via B` in the unit
leg.

Result: *pending the first CI run.*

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
