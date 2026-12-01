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

*Pending.*

## S4 — option 2's fit and size for #103 (PR C gate)

*Pending.*
