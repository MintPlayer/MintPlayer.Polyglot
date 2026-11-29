# P42 spikes — what ran during the investigation

Throwaway scripts from the 2026-11-29 investigation, kept so the numbers in `../ANALYSIS.md` can be
reproduced. None of them is part of the build or the gate. The slice 0 spikes (S1–S12) and their results are
in `../PLAN.md` slice 0; S1–S9 have their own notes in `slice0/`.

Toolchain at the time: Node 24.15, .NET 10.0.15, Python 3.13.3, PHP 8.5.8 (no `mbstring`), the
already-built `x64\Debug` CLI from `c58fbbf`.

## `int64/` — `bigint` vs `number` on TS (ANALYSIS C7)

- `bench.js`: Map insert + lookup with 1M keys spread over 53 bits, as `number`, `bigint`, a `"hi:lo"` string
  and a nested `Map`; then additions as `number` vs `bigint`, and the cost of `BigInt.asIntN` wrapping. Two
  repetitions. Run: `node bench.js`.
- `results.txt`: the output. Map: number 433/398 ms, bigint 569/541 ms (~1.3×). Additions: bigint ~10×.
- **Caveat:** the later lines use different iteration counts (100M `number` additions, 10M `bigint`
  additions), so compare only lines with the same `N`. The ANALYSIS figures use the 1M lines.
- Not measured: a browser or Worker (S7 does that), checked-`number` arithmetic (S7).

## `encodings/` — .NET's code pages vs every target's native codecs (ANALYSIS B2–B6)

- `Program.cs` + `encodings.csproj`: dumps .NET 10's decode of every single byte and every DBCS lead × trail
  pair, and its encode of every BMP scalar, for the 14 pages, into `<outDir>/dec<cp>.tsv` and
  `<outDir>/enc<cp>.tsv`. Also reports the encoder and decoder fallback types (best-fit on all 14).
  Run: `dotnet run -- dump`. The dump is ~12 MB and is not committed.
- `run.results.txt`: the console summary of that run: fallback types per page, the number of characters per
  page whose best-fit encode differs from `?` (4,135 in total), and the UTF-8/UTF-16LE edge cases (B6). The
  C1/PUA decodes and the invalid-pair substitutes (B3) come from reading the dump itself.
- `diff.mjs` / `diff2.mjs`: compare Node's `TextDecoder` against `dump/dec*.tsv` (all pages, then a DBCS
  detail pass). Results in `node.results.txt` and `node2.results.txt`: single-byte 1250/1251/1252/1254/1256/1258
  match; 874/1253/1255/1257 differ in 2–10 bytes; DBCS differs in 8.4k–23.8k pairs per page.
- `pydiff.py`: the same against Python's `codecs`, both directions. Results in `py.results.txt` (up to 6,481
  encode differences on 950). Run with `python -I pydiff.py`.
- PHP was not diffed: `mbstring` is missing locally, and `iconv` depends on the platform's libc.
- `s12-hashes.txt` (S12): the SHA-256 of each dump file with CRLF removed. `ubuntu-22.04`, `windows-latest` and
  the local Windows machine (all .NET 10.0.15) produce exactly these 28 hashes.

## `scale/` — scale and startup (ANALYSIS F8; PLAN slice 0 S10, S11)

- `gen.ps1 -N <n> -Out <dir> [-Tops <t>]`: a deterministic synthetic project (seeded `System.Random`). N
  modules, class hierarchies five deep, each module importing its base's module plus four earlier ones, ~120
  lines each. `-Tops 1` (default) is one `root.pg` over the whole graph; `-Tops T` spreads the chain tails over
  T top files whose closures overlap (ANALYSIS F3).
- `run.sh <n> [target] [tops]`: generates, then times one cold `polyglot build --only <target>` and one
  no-change rebuild. Appends one line per build to `res.txt` (wall ms, peak RSS, emitted files). `EXE` overrides
  the CLI path, `TIMEOUT` the per-build limit.
- `startup.sh` (S11): `--version`, a one-module build and a ten-module build, seven runs each, into
  `startup.txt`.
- `results.txt`: the first run, on the **Debug** CLI on a developer machine: N = 100 (12,142 lines) 30.9 s
  cold, 25.8 s rebuild; N = 400 (48,622 lines) killed at 180 s both times (`rc=124`).
- `runner-job.yml`: the throwaway workflow that ran S10–S12 on the scratch branch `spike/p42-s10-s12` (run
  46308974876). It builds the Release CLI the way `ci.yml` does, plus a `-g -fno-omit-frame-pointer` copy
  for `perf`.
- `runner-results.txt`, `runner-startup.txt`, `runner-profile.txt`: that run's numbers (Release CLI,
  `ubuntu-22.04`). The summary and what follows from it are in PLAN slice 0.
- `tests/scale/` (slice 8) replaces these scripts with the gate's generator and runner.
