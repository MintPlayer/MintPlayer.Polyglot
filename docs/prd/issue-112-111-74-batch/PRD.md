# P45 — The same result on every target: #112, #111 and #74 F1 (PRD)

> **GitHub:** #112 (whole), #111 (items 1–5 whole, item 6 in part, items 7–8 answered with measurements), #74 (F1 only).
> **Maintainer request (2026-12-28):** one pull request for up to three prominent issues, chosen by a team
> investigation, on a new branch, with a PRD and plan, spikes, and red/green tests.
>
> **Provenance:** a 4-agent read-only investigation against the released 0.10.11 CLI (= master `5e560a6`). The evidence
> is in [ANALYSIS.md](./ANALYSIS.md), the slices, spikes and tests are in [PLAN.md](./PLAN.md), and the spike results are
> in [spikes/README.md](./spikes/README.md).

- **Status:** v1.1, 2026-12-28. The maintainer answered the five questions (§7), which widened the scope: `i128`, a `Fixed`
  type, and the new bugs #113–#117 are in (§7a, D13–D17). The compiler work has not started.
- **Branch:** `issue-112-111-74-batch`. One pull request.

---

## 1. Why these three

All three ask for the same thing: **one `.pg` source computes one result on every target.** They also share code. Clipper's
orientation test (#111.6) and money scaling (#74 F1) both need an exact product of two `i64`.

| Issue | Verdict | Reason |
|---|---|---|
| **#112** | **in** | A silent wrong value on three of the four targets. |
| **#111** | **in** | It blocks readable PCB kernels in Mercator. Investigating it exposed five more silent divergences. |
| **#74** | **F1 in**, F2–F5 stay open | F1 has priority High and is medium-sized. F2–F5 are each a milestone of their own. |
| #105 | later | A syntax sketch without a design. `#if` per target works against "same source, same behaviour"; it needs a scope decision first. |
| #64 | needs PR #66 merged | The comparison is written; there is nothing to build. |
| #63 | **closed 2026-12-28** | Implemented in P37 and shipped since v0.9.8. |

## 2. Problem

Every row was run on 0.10.11.

| # | Symptom | C# | TS | Python | PHP |
|---|---|---|---|---|---|
| #112 | `(f32)(1.0 / 3.0)` | 0.3333333432674408 | not rounded | not rounded | not rounded |
| #112 | `(f32)1e39` | Infinity | 1e+39 | 1e+39 | 1e+39 |
| #111.5 | `Math.min(NaN, 1)` / `Math.min(1, NaN)` | NaN / NaN | **1** / NaN | NaN / **1** | **1** / NaN |
| #111.5 | sign of `Math.min(0, -0)` | − | **+** | **+** | − |
| new | `xs.removeAt(-1)` | throws | **removes the last item** | **removes the last item** | **removes the last item** |
| new | `xs.removeAt(10)` | throws | **ignored** | throws | **ignored** |
| new | `Math.trunc(1e300)` | 1e+300 | 1e+300 | 1e+300 | **0, plus a warning on stdout** |
| new | `Math.floor`/`ceil`/`trunc`/`round` of NaN or ±∞ | passes through | passes through | **crashes** | passes through (`trunc`: **0**) |
| new | `xs.removeAll(…)` on 400,000 items | fine | **RangeError** (spreads into `splice`) | fine | fine |
| #74 F1 | `4e18 * 3 / 4` in `i64` | wrong (wraps) | wrong (wraps) | wrong (wraps) | **throws** |

**Where the issues are incomplete or wrong** (ANALYSIS):
- **#112** covers `f64` sources. An `i64` or `u64` must also round **once**: `9007199791611905` is `9007200328482816` as
  an `f32`, but through a double it becomes `9007199254740992`. And an `f32` source is not a no-op, because `f32`
  arithmetic is held in a double.
- **#111.4** says half-way cases of `Math.round` differ. They don't: it has been half-to-even on every target since wave
  2 (`round_half.pg`). The prelude comment the issue quotes is stale.
- **#111.2** asks for a copy constructor. `toList()` in `std.sequences` already copies.
- **#111.8** assumes tuples allocate. V8 removes a returned tuple that is destructured at once, and the proposed scratch
  slots measured **slower** (16.4 ns against 10.5 ns).

## 3. Decisions

| D | Issue | Decision |
|---|---|---|
| D1 | #112 | **An `(f32)` cast the author wrote always rounds.** `ir::Cast` gains `explicitCast`, set only where lowering visits a source cast (lower.cpp:1317–1324). Each manifest's `Cast` rule reads it **before** its `castSame` arm, so an `f32` source rounds too. TS `Math.fround`, Python `_pg_f32`, PHP `unpack('g', pack('g', …))`: the primitives `f32.parse` already uses. C# does not change. Casts the compiler inserts, and `f32` arithmetic, print as today. **Rejected:** rounding every `f32`-typed cast (lowering inserts casts of its own, and a nullable one would turn null into 0); rounding every operation (the relaxation in SPEC §9 is deliberate). |
| D2 | #112 | **`i64` and `u64` round once**, through a helper per target that rounds to odd first: above 2^53 the low 11 bits collapse into one sticky bit, so the later double-to-single step sees which side of a tie the value was on. PHP's `u64` at or above 2^63 is a negative int, so its helper halves first. Spike S4 checked it on 6,014 integers. |
| D3 | #111.5 | **`Math.min`/`Math.max` follow .NET everywhere:** a NaN on either side gives NaN, and −0 is smaller than +0. Each target gets a module-level helper through `requires`, like `__pgCk53`. On TS it uses the native `Math.min` for numbers and compares for `bigint`. That also answers the performance wish: a module function measured 2.4 ns against 10.5 ns for today's lambda per call. **Rejected:** the bare native `Math.min` (no `bigint`); a ternary over temporaries. |
| D4 | #111.4 | **Add `Math.roundHalfAwayFromZero(x: f64): f64`.** `Math.round` stays the half-to-even one, so there is no second name for it. The body is `.pg`. `floor(x + 0.5)` is wrong for 0.49999999999999994 and above 2^52, so it compares the fraction instead. **Also fixed:** `round`, `trunc`, `floor` and `ceil` pass NaN, ±∞, large values and −0 through on every target. The stale comment goes. |
| D5 | #111.2 | **List members with one bounds rule.** New: `insert`, `removeLast(): T`, `removeRange(start, count)`, `addAll(items)`. In `std.sequences`: `indexOf` for scalars (next to `contains`) and `indexWhere(pred)` for everything else. The check and its message are written once in `.pg`, and a `__pg…` primitive per target does the work, as `string.charAt` does. `addAll(xs)` on itself doubles the list. PHP's `add` must keep the array dense after `removeLast`. **`removeAt` gets the same check, which is a breaking change** on TS, Python and PHP: a bad index now throws, as it always did on C#. `removeAll` on TS stops spreading. **Rejected:** `indexOf` for any `T`, because records would compare by reference on TS and by value on C#; and a copy constructor (`toList()` exists, and a class has one constructor, P42 D12). |
| D6 | #111.3 | **`List.filled(n, value): List<T>`**, a static generic with a `.pg` body. A negative `n` throws. A reference is shared by every slot, identically on every target; SPEC says so. For an array, `List.filled(n, v).toArray()`. If S6 shows a static generic on an extern class does not work, it becomes a free function `filled`. |
| D7 | #111.1 | **`HashMap<K: IMapKey, V>` without anything that shows an order:** `count`, `get`, `set`, `has`, `remove`, `clear`; no `keys`, no `values`, no `for`. C# binds `Dictionary<K, V>`, whose `Remove` is O(1). The others reuse `Map`'s bindings, which are O(1) already. The keys are `Map`'s. **Rejected:** an unordered iteration, which differs per target; a first-party linked map on C#, which would change the public C# type of `Map`. |
| D8 | #74 F1 | **A new module `std.money`** over `i64` minor units, the issue's "minimum viable" option: `divRound(a, b, mode)`, `mulDivRound(a, num, den, mode)`, `allocate(total, weights)`. The body is plain `.pg` and **exact**: when `a * num` does not fit, it multiplies bit by bit and keeps the quotient and remainder, so nothing leaves the `i64` range and PHP never falls back to a float. A result that does not fit throws, and so does division by zero, with the same message everywhere. The smallest `i64` is refused as an operand, because it has no magnitude. `allocate` uses the largest remainder, gives ties to the lower index, and refuses negative or all-zero weights. **Later, not now:** a `Fixed` type with a scale. These helpers are what it would be built on. |
| D9 | #74 F1 | **`enum Rounding { HalfEven, HalfAwayFromZero, TowardZero, AwayFromZero }`.** The issue's `HalfUp` is ambiguous: Java's means "ties away from zero", other libraries mean "ties toward +∞". .NET's `AwayFromZero` is a ties-only rule as well. So each name says both what happens to a tie and where it goes. |
| D10 | #111.6 | **`Math.compareProducts(a, b, c, d): i32`**, the sign of `a * b - c * d`, exactly. It is what an orientation test asks for. It compares `a / d` with `c / b` as continued fractions, with only `/` and `%`, so no 128-bit type is needed. **Not built:** `bigMul` or an `i128`. A 128-bit type is a large feature across the type system, and a `(hi, lo)` pair is of little use without 128-bit addition. If the Clipper2 port also needs exact area sums, that becomes its own issue. |
| D11 | #111.7 | **No `unchecked`.** Out of range, TS rounds where C# and Python stay exact: a silent divergence, which PRD §3 forbids. One outer check instead of four is not equivalent either: `(MAX + 1) - 1` passes it. It would save time: the grid key costs 15.5 ns with four checks, 12.7 ns with one and 2.45 ns with none, or 67.5 against 52.5 ns with the `Map.get` it feeds. The silent divergence decides, not the cost. SPEC documents the `f64` form, which prints one check, **for coordinates known to be bounded**. |
| D12 | #111.8 | **No `struct` now.** On TS it gains nothing, and on C# a tuple is already allocation-free. It stays on the post-v0.1 list with the measurements. |

## 4. Specification changes

- **§3 (casts):** an explicit `(f32)` rounds to nearest-even once, from every numeric type; overflow gives an infinity.
- **§4.1:** the new `List` members with their errors, `List.filled`, `HashMap` and why it has no iteration.
- **§8:** `std.money`; `Math.roundHalfAwayFromZero`, `Math.compareProducts`; the NaN and −0 rule for `min`/`max`; the
  edge rules for `round`, `trunc`, `floor` and `ceil`; `indexOf` and `indexWhere`.
- **§9 (relaxation table):** `f32` arithmetic stays relaxed, **an explicit cast does not**. The sentence that promises a
  strict `Math.fround` mode describes something that does not exist: it becomes "planned", or goes.

## 5. Release notes (draft)

- `(f32)x` now rounds on TypeScript, Python and PHP, as it did on C# (#112).
- `Math.min`/`Math.max` agree on NaN and −0 on every target, and no longer create a closure per call on TypeScript.
- **Breaking:** `List.removeAt` throws on a bad index on every target. TypeScript, Python and PHP used to remove the last
  item for -1; TypeScript and PHP ignored an index past the end.
- New: `HashMap`, `List.insert`/`removeLast`/`removeRange`/`addAll`/`filled`, `indexOf`, `indexWhere`,
  `Math.roundHalfAwayFromZero`, `Math.compareProducts`, and `std.money`.

## 6. Out of scope

- #74 F2–F5, #105, a `u128`, `struct`, `unchecked`, and the elision of `i53` checks.

## 7. The maintainer's answers (2026-12-28)

1. **`removeAt` (D5):** it throws at once, without a deprecation.
2. **Closing #111:** left to Claude. **It closes.** Item 6 is now built in full (D13). `unchecked` (D11) and `struct` (D12)
   are declined with the measurements, in a comment.
3. **`Rounding` (D9):** the four names stand. Each plugin may map a mode to its own counterpart where that is exact.
4. **`std.money` (D8):** the full fixed-point type comes now (D14).
5. **Wide integers (D10):** 128-bit support comes now (D13).

And: **file an issue for each new bug, and fix it in this pull request.** They are #113–#117 (D15–D17).

## 7a. Decisions that follow from the answers

These replace the "not built" and "later" parts of D8, D10 and §6.

| D | Issue | Decision |
|---|---|---|
| D13 | #111.6 | **A built-in `i128`, checked like `i53`:** a result or a cast outside ±(2^127 − 1) throws the same `Error` on every target, instead of wrapping. C# `System.Int128` in a `checked` expression, TS `bigint`, Python `int`, PHP a helper (GMP and bcmath are not guaranteed to be installed). Every integer type widens into it, `u64` included. Plus `Math.bigMul(a: i64, b: i64): i128`, which cannot overflow. `Math.compareProducts` (D10) stays as the cheap form for an orientation test. **Spike S9** settles PHP's representation, the literals, and whether `i128` can be a `Map` key. |
| D14 | #74 F1 | **`std.money` also gets `Fixed`,** an immutable decimal: a number of units and a scale chosen at run time (0, 2 or 3 decimals per currency). `+` and `−` and comparison need equal scales; `times`, `div` and `rescale` take the target scale and a `Rounding`; `parse` and the text form are culture-free. Its operations are **named methods**, because PHP refuses arithmetic operators. **Spike S10** checks the draft as a user module and decides between `i64` and `i128` units. |
| D15 | #113 | **An index outside `0..count` throws on every target**, for reads and writes of `List<T>` and `T[]`. It follows `Bytes`: a helper, plus an inline form where the operands are simple. C# does not change. **Spike S11** measures the cost, and whether a loop over `0..xs.count` can skip the check soundly. |
| D16 | #114, #115, #116 | As in D4 and D5. PHP's `round` is written out, because before 8.4 the native one pre-rounds (0.49999999999999994 became 1) and drops −0. |
| D19 | #120 | **`==` uses the field type's own `==`, and answers for a null.** Lowering puts the kind of comparison on each record field (a user `eq`, a record, a union); two nullable values go through a small helper. Found when `Fixed` got its own `eq`. |
| D20 | review of #118 | `Fixed` is a **class** with a value `==`, so its constructor can refuse a scale outside 0..18. `div` answers when the scaled divisor leaves the i64 range: the quotient is then below 1, and only its rounding is left. A `times` or `div` whose scales are more than 18 digits apart is refused. |
| D21 | #111 | **Where `i128` stops:** no literal patterns, defaults or ranges (C#'s `Int128` has no constants), no `f32` cast (.NET rounds it twice), and no `INumber` (PHP's natives would compare a large one through a float). Each is refused with a message that names the alternative. |
| D22 | #121 | **A literal beside a wider operand gets that operand's type.** `reconcileNumeric` put a cast around it instead, which TS rounds above 2^53 and which C# cannot spell for a 128-bit value. It now retypes the literal first, as a slot does. |
| D18 | #119 | **PHP keeps a high `u64` as its bit pattern everywhere.** A literal above the i64 range prints as `(~n)`, `>>` on a `u64` shifts in zeros, and a cast to a float gives the unsigned value. Found by #112's test in CI. |
| D17 | #117 | **A declaration that needs a body gets one.** When a return type parses as a function type and neither `{` nor `=>` follows, the parser goes back and lets the last `=>` start the body. Signatures without a body are not affected. |

## 8. Risks

| Risk | Mitigation |
|---|---|
| `explicitCast` reaches a cast that lowering inserted, and output changes silently | Set at one site only. `a1ExplicitF32Cast` pins the plain cases, and the conformance goldens pin the rest. |
| A `.pg` body on an extern generic class (`List<T>`) hits a gap in the compiler | S6 runs first; the fallback is an `extension fn`, as `std.strings` uses. |
| No embedded std module has declared an enum before | S7 runs first; the fallback is a class of `i32` constants. |
| A consumer already has its own `extension fn List<T>.insert` | S6 checks what wins. A member taking precedence without a word would be a silent change, so it must be a diagnostic. |
| CI's five-minute wall | Seven more programs in the parallel conformance leg. None is slow: the 6,200-line stress run took 0.4–1.7 s outside `dotnet`. |
