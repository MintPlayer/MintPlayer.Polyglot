# P44 spikes

The questions, how each spike runs and its exit criterion are in `../PLAN.md` (Spikes). Results are recorded here as
they come in. S1–S4 need no compiler build: they use the released 0.10.9 CLI, `node`, `tsc`, `esbuild`, Python, or
reading files. Mercator (MintPlayer.Spark) is read only.

## S1 — values of a narrowing cast per width and operand shape (#108, PR A)

**Done, 2026-12-01.** The program is `tests/conformance/programs/int_cast_operands.pg`, and its 23 rows are pinned in
`int_cast_operands.expected`. Every row takes its operands as parameters, so nothing is constant-folded.

How it was checked:
1. Python computed each row's C# value by two's-complement arithmetic.
2. Node evaluated the same row with the operand parenthesized the way D1 emits it. **All 23 agree.**
3. The program was built with the released 0.10.9 CLI (`build --lib io`, as the conformance runner does) and run on
   all four targets:
   - Python and PHP print all 23 expected values; their templates already parenthesize `$x`.
   - **TS prints 10 wrong values**, exactly the rows the analysis predicted: -4384 → 61152, -1 → 511, 255 → 511,
     4294967295 → -1, 1 → 65537, -1 → 4294967295, 4294967294 → -2, -32765 → 98307, 15 → 65551, 127 → 383.
   - The other 13 rows are controls that were already right:
     - a conditional operand, which prints as an atom;
     - `??` whose masked side is the null one;
     - `&` under an `& mask`;
     - arithmetic operands;
     - unary `~` and `-`;
     - the i64 path, which narrows inside a call (`Number(BigInt.asIntN(32, …))`);
     - a compound `+=`, whose outer wrap masks the inner split, since addition is modular.

No row disagrees under correct parentheses, so there is no second bug behind #108.

## S2 — what the stricter `for` and match-arm rules break (#107, #106, PR A)

**Done, 2026-12-01** (0.10.9 CLI, plus reading the sources).

**The D4 allow-list:** a range, `List<T>`, `T[]`, `Iterable<T>`, and an **extern class with `operator fn get`**.
- An extern binding promises that its native type iterates its elements. The only std extern with an indexer is
  `Bytes` (src/compiler.cpp:440).
- It maps to C# `byte[]`, TS `Uint8Array`, Python `bytearray` and PHP `\ArrayObject` of ints, and all four iterate
  natively.
- Verified: summing `for x in b` over `[200, 7, 255]` prints 462 on TS, Python and PHP. C# `foreach` over a `byte[]`
  gives the same bytes.

So `Bytes` stays iterable, and nothing in Mercator needs an index loop.

**Refused:**
- `Set`, `Queue`, `Map` (already refused) and any non-extern class, including one with `operator fn get`;
- scalars;
- **`string`**. On 0.10.9, `for c in "a😀b"` counts 3 on TS and Python, while C# iterates UTF-16 units and would count
  4, and PHP warns ("foreach() argument must be of type array|object") and iterates nothing.

**The hints:**
- the checker's existing snapshot hint for a class with a zero-arg method returning a `List`: `.toList()` for `Set` and
  `Queue`, `.keys()`/`.values()` for `Map`;
- for `string`: "index it: `for i in 0..s.len()` with `s.charAt(i)` or `s.codePointAt(i)`", which counts UTF-16 units
  the same way on every target (SPEC §8).

**In-repo census.** No conformance program can contain such a loop: a `for` over `Set`, `Queue` or a class fails the
csc oracle, and a `for` over a string fails PHP's output. The same holds for an arm after a catch-all, which C#
rejects. What can remain is `.pg` text inside unit tests, which only check emitted text. CI's unit leg finds those.

**Mercator census (read only).**
- 170 non-range `for` loops in 89 files. Its C# builds, so none iterates a `Set`, `Queue` or plain class (CS1579).
- `Set<i53>` and `Set<string>` are used only through `add`/`has`.
- A name heuristic over the loops found no `string` or `Bytes` iteration; the iterables are lists (`codes`, `lines`,
  `extendedData`, `…Templates`).
- **Expected Mercator sites: none**, for both rules. The exact list comes from running PR A's CI-built CLI as
  `polyglot check` over Mercator's pgconfig, without writing into Spark. The PR description records the result.

## S3 — the #104 spelling and its noise (PR B)

**Done, 2026-12-01** (tsc 5.8.3, `--strict --target es2022 --module esnext --moduleResolution bundler`). The files
are in `spikes/s3/`:
- `matrix.ts`: the hand-written TS matrix;
- `probe.pg`: the same shapes in `.pg`, built with the 0.10.9 CLI;
- `count.js`: the counter run over Mercator's emitted TS.

**The matrix.** Each shape compares a field with one literal, calls `advance(c)`, which may change the field, then
compares it with another literal.

| Shape | Plain (0.10.9) | L: the read widened `(c.code as number) === 100` | R: the literal widened `c.code === (100 as number)` |
|---|---|---|---|
| number, bool, string, bigint field | TS2367 | clean | clean |
| a TS-native enum, numeric or string | TS2367 | clean | clean |
| `switch (c.code) { case 100: … }` | TS2367 | clean: `switch (c.code as number)` | every `case` label would need widening |
| `c?.code === 100` | TS2367 | clean | — |
| early return (`if (c.code !== 100) return`) | TS2367 | clean | clean |
| static field, element `arr[0]` | TS2367 | clean | — |
| `T \| null` field `=== null`, then `!== null` | **clean** | clean | clean |
| `=== null`, then `c.next!.code` | **clean** | clean | — |
| truthiness `if (c.flag)`, then `c.flag === false` | TS2367 | clean, once the second compare is widened | — |
| **maintainer's row:** a `let` local a lambda assigns, compared, the lambda called | TS2367 | — | — |
| the same with a parameter the lambda assigns | TS2367 | — | — |

**The spelling: L, widen the read.**
- A type assertion is not a narrowing reference, so the read is never narrowed. That is exactly the language's rule
  for fields (SPEC 414–417).
- One rule at the read covers `==`, `!=`, a `switch` discriminant and `?.`. R needs a widening per `case` label.

**What tsc actually trips on.** Only a compare can fail, with TS2367:
- tsc exempts `null` from TS2367;
- a property access on a value narrowed to `never` is allowed;
- a narrowed value passed where its declared type is wanted is fine.

So widening a `!= null` compare is for agreement with the language only. It is kept, as the maintainer decided (D8).

**Enum cases need no widening on TS.** Polyglot emits an enum as `type Kind = number` plus a plain object, so
`Kind.A` is a `number` and `c.kind === Kind.A` never narrows. `probe.pg`'s `enumField` is clean on 0.10.9.
Recommendation: D8 widens compares with a number, string, bool or bigint literal, or with `null`, and leaves enum
cases plain. That removes 62 compares of pure noise from Mercator's output. TS-native enums would need it, but
Polyglot does not emit them.

**The maintainer's row hits: valid `.pg` gives TS2367.** `probe.pg`'s `lambdaLocal` fails on 0.10.9 (`probe.ts:11`):

```
var code = 100
let adv: () => i32 = () => { code = 200
  return 0 }
if code == 100 { adv()
  if code == 200 { return 1 } }
```

tsc narrows a captured local the same way it narrows a field: a call does not reset it. D8 keeps locals and parameters
plain, so, per the plan, this goes back to the maintainer.
- **Recommended:** treat a local or parameter that a lambda **assigns** as a mutable location for D8. The checker
  already resolves captures, so the rule stays local and sound: exactly the locals whose value a call can change.
- Every other local and parameter stays plain, so the language's own narrowing of locals is untouched.
- The alternative, leaving it, is a strict-tsc failure on valid `.pg`.

**The count (for the record, not a gate).** Mercator's emitted TS (`libs/mercator/cad/src/generated`, 89 files, read
only), counted by text, so an upper bound: it cannot tell a `var` field from a `let` field or a getter.

| Compare of a member read with | Count |
|---|---|
| a number literal | 137 |
| a string literal | 12 |
| a bool literal | 3 |
| `null` | 16 |
| **D8 widens (upper bound)** | **168, in 35 files** |
| an enum case (recommended: plain) | 62 |
| a union `.tag` (immutable discriminant: plain) | 2216 |
| `.length` (a getter: plain) | 43 |

None of them uses `switch` on a member, or puts the literal on the left.

## S4 — option 2's fit and size for #103 (PR C gate)

*Pending.*
