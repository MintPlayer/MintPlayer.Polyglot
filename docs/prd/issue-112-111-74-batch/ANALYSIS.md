# P45 — #112, #111, #74 F1: investigation evidence

Four read-only investigators, 2026-12-28, against the released 0.10.11 CLI (master `5e560a6`). **Ran** means that emitted
code or a native probe was executed; **read** means source only; **inferred** means neither.

## A. Numerics (#112, #111.4–6)

### A.1 #112: the dropped cast
- Lowering builds the cast at lower.cpp:1317–1324 (`ir::Cast`, ir.hpp:156). emitter_base.cpp:263–270 exposes `castSame` and
  `from*`. The `Cast` rule of each manifest runs: typescript :900, python :2825, php :1270, csharp :795 (correct).
- Lowering also creates casts of its own (:1023, :1248, :1275, :2212). A rule on the type alone would round those too.
- Rounding exists today only for `f32.parse`: `Math.fround`, `_pg_f32` (python manifest :72, via `requires`), and
  `unpack('g', pack('g', …))` (php :558). All three give an infinity on overflow and keep −0 and NaN (ran). Python's
  `struct.pack('<f', 1e39)` raises, so the issue's `fromBits(toBits(x))` workaround fails there.
- No path avoids the cast site: casts are not folded, and `const`, static and field initializers keep it. An implicit
  `f64` → `f32`, and `as f32`, are refused.
- No committed golden changes. The emitted **text** changes in `f32`, `float_bits`, `cast_under_unary`,
  `binary_writer_roundtrip` and `seq_min_max_empty` (read).

| Expression (ran) | C# | TS, Python, PHP |
|---|---|---|
| `(f32)(1.0/3.0)`, `(f64)(f32)x`, a `const` | 0.3333333432674408 | 0.3333333333333333 |
| `(f32)±1e39` | ±Infinity | ±1e+39 |
| `(f32)` of i32 16777217 | 16777216 | 16777217 |
| `(f32)` of u32 4294967295 | 4294967296 | 4294967295 |
| `(f32)` of i64 9007199791611905 | 9007200328482816 | 9007199791611904 |
| `(f32)` of u64 9223372586610589697 | 9223373136366404000 | 9223372586610590000 |

The two 64-bit rows would still be wrong with a plain `fround`: via a double they land on a tie.

### A.2 #111.4: rounding
- `Math.round` is half-to-even on every target (SPEC §9, `round_half.pg`). The comment above it in compiler.cpp is stale.
- **Edges (ran):** Python's `round`, `floor`, `ceil` and `trunc` raise on NaN and ±∞ and lose −0 (`builtins.float(int)`).
  TS gives +0 for `round(-0.5)`. PHP's `trunc` is `(float)(int)x`: 1e19 becomes -8446744073709552000 and 1e300 becomes 0,
  and PHP 8.5 prints a warning **to stdout**.

### A.3 #111.5: `min` and `max` (ran by two investigators independently)

| Call | C# | TS | Python | PHP |
|---|---|---|---|---|
| `min(NaN, 1)` / `min(1, NaN)` | NaN / NaN | 1 / NaN | NaN / 1 | 1 / NaN |
| `1/min(0, -0)` / `1/min(-0, 0)` | −∞ / −∞ | +∞ / −∞ | +∞ / −∞ | −∞ / +∞ |
| `1/max(0, -0)` / `1/max(-0, 0)` | +∞ / +∞ | +∞ / −∞ | +∞ / −∞ | +∞ / −∞ |

SPEC promises NaN propagation only for the `min`/`max` of `std.sequences`.

### A.4 #111.6: a wide product
No 128-bit or arbitrary-precision type exists (grep). A `(hi: i64, lo: u64)` result is medium-sized and of little use alone;
a real `i128` is large. An orientation test needs only a sign.

## B. Collections (#111.1–3)

- `List` (compiler.cpp:68–84) has `count`, `add`, `clear`, `removeAll`, `removeAt`, an indexer and `for`. `std.sequences`
  adds `toList` (the copy the issue asks for), `toArray`, `contains` for scalars, `firstOrNull` and more, so "nothing
  else" and "a `T[]` comes only from a literal" are true of the class only.
- **Bad indices today (ran):**

| | C# | TS | Python | PHP |
|---|---|---|---|---|
| `removeAt(-1)` | throws | removes the last | removes the last | removes the last |
| `removeAt(10)` | throws | ignored | throws | ignored |
| `a[7]` read | throws | `undefined` | throws | null and a warning |
| `a[5] = 9`, length 2–3 | throws | grows the array | throws | appends |

- **Native calls that do not agree:** `splice` clamps; `push(...xs)` overflows the stack at 200,000 items (ran); a TS
  `indexOf` never finds NaN and compares records by reference; a negative `new Array(n)` throws where Python gives `[]`.
- PHP's `removeAt` copies the array. `offsetUnset` of the last item and then `[]=` leaves a hole (keys 0, 1, 3; ran).
- **`Map`** is `OrderedDictionary` on C# because `Dictionary` does not promise insertion order after a remove
  (issue-83 ANALYSIS). Its keys are `string` and the integer scalars; SPEC §4.1 refuses the rest.
- **Factories:** `List<i32>(a)` is refused, one constructor per class (sema.cpp:1742). `List<i32>.filled(…)` does not parse.
  A generic static on a **user** class works on all four targets, and extern statics with `.pg` bodies exist
  (`string.fromCodePoint`). The combination on a generic extern class has no precedent: spike S6.
- A missing manifest arm refuses only where the member is used (capability.cpp:300–326), so a test must use every member
  on every target.

## C. Performance (#111.5, .7, .8)

Node 24.15, warm medians, about ±25 % (`spikes/bench.mjs`, `bench2.mjs`).

| Case | ns/op |
|---|---|
| `min`: lambda per call (today) / module function / ternary / `Math.min` | 10.5 / 2.4 / 2.2 / 2.8 |
| grid key: four checks (today) / one outer check / none | 15.5 / 12.7 / 2.45 |
| grid key with `Map.get`: four checks / none | 67.5 / 52.5 |
| tuple returned and destructured / record / module scratch slots | 10.5 / 9.7 / 16.4 |

- **One outer check is not equivalent** (inferred). `(MAX + 1) - 1` passes it, and so does an oversized product plus a
  negative term. Checking a single operation is exact.
- **The `f64` form prints one check** (ran): `(i53)(((f64)cx + 33554432.0) * 67108864.0 + ((f64)cy + 33554432.0))`. An
  oversized product that a negative term brings back in range is inexact, so it suits bounded coordinates only.
- **`unchecked`** (inferred): out of range, TS rounds while C# `long` and Python stay exact.
- **Tuples:** C# prints a value tuple, which is allocation-free. V8's escape analysis removes the array on TS; with
  inlining off it costs 28 ns.
- **`struct`** would touch the parser, the IR, sema (recursive layout, `class` constraints), C# records, and `T?` becoming
  `Nullable<T>`. Large.

## D. Triage (#74, #105, #64, #63) and tests

- **#74:** none of F1–F5 exists (grep). F2 and F4–F5 are large, F3 medium to large. A naive F1 agrees on ordinary values but
  gives `-1611686018427387904` for `mulDivRound(4e18, 3, 4)` on C#, TS and Python, and a `TypeError` on PHP (ran).
- **#105:** `expect`/`actual` and `targetOptions` are the existing routes for per-target code. `#language` is P20.
- **#64:** PR #66 is a draft with one added file, mergeable, 15 commits behind.
- **#63:** all six operators verified on C#, TS and Python; PHP refuses by design. Closed.
- **Tests:** C# is the conformance oracle, and a `.expected` pins every target. The only opt-out is the PHP refuser list
  (run-conformance.ps1:85). CI runs on pull requests and master, one build followed by parallel legs.
- `Core` has no enum in any embedded std module: spike S7.
