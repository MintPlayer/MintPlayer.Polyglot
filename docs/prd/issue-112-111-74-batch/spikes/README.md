# P45 spikes

Run on 2026-12-28 with the released 0.10.11 CLI, Node 24, Python 3.13, PHP 8.5 and .NET 10. No compiler build was needed.

| File | What it is |
|---|---|
| `polyfill/money.pg`, `mathx.pg`, `collx.pg` | The proposed std bodies as plain user modules. `money.pg` is meant to become `STD_MONEY`. |
| `redgreen.mjs` | Runs the new conformance programs on four targets, as committed (`red`) or over the polyfills (`polyfill`). |
| `stress.py`, `stress-run.mjs` | S1, S2: random values against Python's unbounded integers. |
| `helpers.py` | S4, S5: the native helpers per target against C#. |
| `i128_expected.py` | The expected output of the `i128_checked` test, computed apart from the implementation. |
| `i128.py` | S9: an `i128` on PHP without an extension, against Python's unbounded integers. |
| `bench.mjs`, `bench2.mjs` | The V8 measurements in ANALYSIS C. |

```
node redgreen.mjs <polyglot.exe> <work dir> red
node redgreen.mjs <polyglot.exe> <work dir> polyfill
python helpers.py <work dir>
```

For the stress run: copy `polyfill/*.pg` into a folder, run `python stress.py gen <dir>`, build `stress.pg` once per target
into `<dir>/out_<target>`, run `node stress-run.mjs <dir>`, then `python stress.py check <dir>/*.out`.

## Results

- **S1, S2:** 6,200 lines per target, **0 wrong on C#, TS, Python and PHP**. They hold 2,800 `mulDivRound` inputs in all four
  modes, 3,000 `compareProducts` and 400 `allocate`. The inputs include products past 2^63, exact ties, results that do
  not fit, and near-equal products.
- **S3:** `list_members` prints the same on C#, Python and PHP. TS stops at its last line: `List.removeAll` spreads 400,000
  items into `splice` (`RangeError: Maximum call stack size exceeded`), a bug that is already in 0.10.11.
- **S4:** `i64`/`u64` → `f32` by rounding to odd first: 0 of 6,014 integers differ from C#. Rounding to a double and then to
  a single gets 1,000 of them wrong.
- **S5:** the `min`/`max` helpers match .NET on all 98 pairs. TS can use the native `Math.min`/`Math.max` for numbers.

**Red on 0.10.11: 26 of 28** program/target pairs. C# passes `cast_f32_rounds` and `math_min_max_special`, because it is the
reference for both.

**Polyfill: 10 of 28 still fail**, all for bugs a module cannot reach: `cast_f32_rounds` and `math_min_max_special` on TS,
Python and PHP; `math_round_modes` on TS, Python and PHP; `list_members` on TS.
