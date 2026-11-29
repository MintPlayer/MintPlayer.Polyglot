# P42 — Library-scale port support (issue #83) — implementation plan

> Design contract: `PRD.md`. Evidence: `ANALYSIS.md`. Spike scripts and results: `spikes/`. Issue: #83.
> **Status (2026-11-29):** investigated (six agents) and designed. **D1–D20 are proposals awaiting the
> maintainer** (log at the bottom). Slice 0 spikes S1–S12 not yet run. Nothing built.

**Build discipline (the maintainer's standing rule).** Do **not** build or run tests locally. Implement every
slice, commit per slice, push, and read CI (`gh pr checks` / `gh run view --log-failed`). The most a slice may
get locally is a single compile when it truly cannot be avoided. Slice 0 spikes compile **tiny standalone
snippets** with `csc`/`tsc`/`node`/`python`/`php`, or run the **already-built** `x64\Debug` exe; they never build
the solution. The spikes that need a Release CLI (S10–S12) run on a GitHub runner through a throwaway
`workflow_dispatch` job on a scratch branch, as P41 S9 did.

**The POSIX leg is CI's job.** Every slice touches Core, plugin manifests, embedded std `.pg` or harness
scripts; slice 2 adds a generated `.cpp` and slice 8 a parse cache (no `#ifdef`, no filesystem forks).
`ci.yml`'s ubuntu build is the floor. `scripts/check-buildfile-parity.ps1` guards every new `.cpp` in
`.vcxproj` + `.vcxproj.filters` + `CMakeLists.txt`.

**One PR** (D1, to confirm). Every slice lands in the one PR: Core, IR, the four manifests, std modules, the
encoding generator, tests, the CI leg, docs and the `docs/prd/PLAN.md` entry. Nothing is deferred to a
follow-up. Slices are ordered by the consumer's blockers (R1, R2, R3 first) and committed in order.

**Tests are written in the slice that builds the feature.** §T lists every test file, what it pins and where
its golden comes from. None of them runs locally.

---

## Slice 0 — spikes (throwaway, minutes each, no project build)

| ID | Question | How | Decides |
|---|---|---|---|
| S1 | Can an extension declare its **own** type parameter (`fn List<T>.map<U>(f: (T) => U): List<U>`), and does inference bind `U` from the lambda on all four targets? | Debug exe on a snippet, `--target` each; run the outputs with `dotnet`/`node`/`python`/`php` | D13: extension methods vs static `Seq.map(xs, f)` |
| S2 | Does a `List<T>` receiver bind an extension declared on `Iterable<T>`? Does an extension on `T[]` work? | same | D13: which receivers get the operations |
| S3 | (a) `xs.count(pred)` against the bound `count` property: which wins, and is the message clear? (b) A std class named `Set` / `Queue` in TS output: does it shadow the global `Set` that TS runtime helpers or user code use? Python `set`, PHP `Set` | Debug exe + `tsc --noEmit --strict` on the output | D13 (`countWhere`), D14 (final names) |
| S4 | May an `extern class` declare `operator fn get/set` (SPEC §6.2), and can a manifest bind it to native `b[i]` on TS (not the user-class `.get()`/`.set()` spelling) with a bounds check? | Debug exe on an extern-class snippet + a hand-edited manifest copy in the scratchpad | D2: `b[i]` vs `b.get(i)`; the size of the Core change |
| S5 | `Meta.members` ergonomics: hand-desugar options **F** (value union) and **D** (visitor) for ACadSharp `Line`, `Circle`, `Layer`/`TableEntry` and the `DimensionLinear` chain; write the reader-fallback and writer-flag consumer for each; count enum cases and the `DxfSubClass` handling | `.pg` in the scratchpad, compiled with the Debug exe to C# and TS and run | D8 (F or D), D9 (group shape), the enum rule |
| S6 | Python: `super(C, C).p.fset(self, v)` when `p` is defined two levels up and overridden one level up; `super(C, self).m()` inside a lambda. PHP: `parent::m()` and `parent::p()` (emulated property) in a 3-level chain and inside a closure | `python -I -c`, `php -r` | D11: whether `super.p = v` needs the `super:propertySet` gate |
| S7 | Checked-`number` arithmetic (`Number.isSafeInteger` after each `+ - *`) vs unchecked `number` vs `bigint` in Node; repeat the C7 Map benchmark in a browser (`playwright_node` MCP, a Worker) | extend `spikes/int64/bench.js` | D15: whether `i53` is worth a new scalar |
| S8 | Encoding table packing: packed size per page (base64 + run-length vs delta coding); MSVC string-literal limits (16,380 bytes per piece, C2026; ~64 KB total, C1091) vs a `char[]` initializer; how `tsc`, `csc`, `python` and `php` handle a 100 KB string constant | the S-B dump + a small packer script; one `cl` compile of a generated test `.cpp` | D6: the table format and how the generated `.cpp` embeds it |
| S9 | Does ACadSharp's hand-written `TextEncoding.Windows1252` differ from .NET cp1252, and which read/write paths call which? | diff the C# table against the dump; grep call sites | B9: whether the port needs its own table (library data, not std) |
| S10 | Release-CLI scale: N = 100/200/400/800 modules, one root and 50 roots, cold build and no-change rebuild; a `perf` profile at N = 400 | throwaway `workflow_dispatch` job running `spikes/scale/gen.ps1` + `run.sh` against the CI build artifact | D16 (fix order), D17 (absolute budget) |
| S11 | Startup cost: the Debug CLI spends 5.6 s on 10 modules. Manifest load + validation, prelude parse, or plugin discovery? | `--version` vs one-module build vs ten-module build, same job as S10 | D16 item 4 priority |
| S12 | Is the .NET encoding dump identical on Linux and Windows? | run `spikes/encodings/Program.cs` in the S10 job; compare hashes with the Windows dump | D6: whether the generator's `-Verify` runs in the Linux CI leg |

S1–S6 and S9 run on the local Debug exe or plain interpreters. S7 is Node plus one browser run. S8 needs one
`cl` compile of a generated test file (not the solution). S10–S12 share one GitHub job.

## Slice 1 — bug fixes + the constructor rule (D10, D12)

- **One constructor per class (D12).** Sema rejects a second `constructor` in a class or record, at the
  declaration, naming both lines: *"a class has at most one constructor (line N); use default parameters, or a
  named `static fn` factory"*. Lowering keeps a single-constructor assert, and the concatenation path in
  `lower.cpp:838-855` goes away.
- **`Meta.member` exact lookup (D10).** `sema.cpp`'s `Meta.member` check uses the exact-type member lookup
  that lowering uses. An inherited member is refused: *"`Meta.member` is exact-type; `name` is declared on
  `Base`: query `Base`, or use `Meta.memberGroups`"*.
- Tests: T5.1–T5.6, T3.10 (§T).

## Slice 2 — R1: `Bytes`, `std.binary`, bit casts, hex text, file bytes (D2–D5)

- New embedded module `std.binary`: `extern class Bytes` (S4 decides the indexer). Out-of-range index or
  range throws the same `Error` text on every target (the `std.strings` rule, SPEC §8), so the TS binding
  checks bounds.
- `BinaryReader`/`BinaryWriter` in `.pg`: LE + BE for `u8 i8 u16 i16 u32 i32 u64 i64 f32 f64`, `readBytes`,
  `position`, `seek`, `length`, `remaining`; the growable writer doubles and back-patches.
- Bit casts on the scalar extern blocks (`f64.toBits/fromBits`, `f32.toBits/fromBits`), one binding per
  manifest: C# `BitConverter.DoubleToInt64Bits`/`SingleToInt32Bits`, TS a shared `DataView` helper, Python
  `struct.pack/unpack`, PHP `pack('e')`/`unpack('q')` (and `'g'`/`'l'`).
- Hex text: `toHex()` on every integer scalar, `parseHex`/`tryParseHex` written in `.pg` (one strict grammar,
  like `__pgParse`).
- `std.io`: `readBytes(path): Bytes`, `writeBytes(path, b)` as `expect`/`actual`, one binding each.
- Manifests: the four `polyglot-plugin.json` gain the `Bytes.*`, bit-cast and `std.io` bytes keys; the
  load-time contract proves every key exists on every target.
- Tests: T1.1–T1.12.

## Slice 3 — R2: `std.encoding` (D6, D7, D20)

- `scripts/gen-encoding-tables.ps1` + `scripts/gen-encoding-tables/` (a small .NET 10 console program, the
  `spikes/encodings/Program.cs` dump grown up). Outputs, all committed:
  - `src/MintPlayer.Polyglot.Core/src/std_encoding_tables.cpp`: one `.pg` source string per page module
    (`std.encoding.cp874` … `cp1258`, `cp932/936/949/950`), the format S8 picks, a header line naming the
    .NET version;
  - the `.expected` goldens for the encoding conformance programs (T2.x), computed by **native .NET**;
  - `-Verify`: regenerate in memory and fail on any difference (S12 decides where it runs in CI).
- `std.encoding` (embedded `.pg`, in `compiler.cpp`'s std registry next to the others): `Encoding` with
  `decode`, `decodeRange`, `encode`, `skipBom`, `withReplacementFallback`; `Encoding.utf8()`,
  `Encoding.utf16le()`, `Encoding.ascii()`; the single-byte and DBCS algorithms over a page's tables;
  best-fit by default.
- `std.encoding.windows`: `windowsCodePage(cp: i32): Encoding?` over the 14 pages (D7).
- Registration: the std registry learns the generated modules (one table, no new mechanism); reachability
  must keep an unimported page out of the output (T2.11).
- Tests: T2.1–T2.12.

## Slice 4 — R3: `Meta.members` / `Meta.memberGroups` (D8, D9)

The design below is option F; if S5 picks D, this slice builds `Meta.forEachMember` instead, with the same
tests reshaped.

- Core prelude: `class MetaMember<T, A, V>` (`name`, `attr`, `get: (T) => V`, `set: ((T, V) => unit)?`) and
  `class MetaGroup<T, A, V>` (`typeName`, `members`), in `.pg`.
- Sema: `Meta.members<T, A, V>()` / `Meta.memberGroups<T, A, V>()` are accepted only with concrete `T`, an
  attribute `A`, and a union `V` whose cases each carry exactly one payload. Every member of `T` carrying `A`
  must match exactly one case's payload type (the enum rule from S5 applies). Then the call is **rewritten in
  sema** into an ordinary list literal of `MetaMember(...)` constructions with lambdas; a `let` or getter-only
  member gets `null` for `set`, and a setter given the wrong case throws one `Error` text.
- `memberGroups`: one group per class from the root base down to `T`, extern bases skipped, empty groups kept,
  a generic base refused.
- Nothing reaches lowering that lowering does not already handle (lambdas, PHP property-method stamping, the
  block-lambda capability).
- Tests: T3.1–T3.12.

## Slice 5 — R4: `super.m()` / `super.prop` (D11)

- AST → IR: `super.m(args)` and `super.p` produce a `SuperRef` receiver (carrying the current class) on
  `MethodCall` / `Member`; `super.p = v` on the assignment target.
- Manifests: `superCall`, `superMember`, `superMemberSet` templates per target (C# `base.`, TS `super.`,
  Python `super(C, self).` / the S6 setter form, PHP `parent::`). The Core picks the template; it compares no
  target name.
- Sema: refuse bare `super`, `super` in a static member, `super` to an abstract member, a member missing from
  the base chain, and `super.field` on a stored field. If S6 rules the Python setter out, add
  `super:propertySet` to the closed capability vocabulary (`backend.cpp`, `capability.cpp`) and declare it
  unsupported in the Python manifest; PHP's existing property-setter gate already covers it.
- `tests/refusals/fixtures/super_method.pg` moves to `tests/conformance/programs/super_method.pg` with a
  real program.
- Tests: T4.1–T4.11.

## Slice 6 — R6: `std.sequences`, `Set`, `Queue` (D13, D14)

- `std.sequences` (embedded `.pg`): the v1 extensions on `List<T>` (and the receivers S2 allows), eager,
  results in a new `List`; `sortWith` is a stable top-down merge sort written once, so the comparer call
  sequence is identical on every target; `min`/`max` on an empty list throw one `Error` text.
- `std.collections`: `Set<T: IMapKey>` over `Map<T, bool>`; `Queue<T>` over `List<T>` with a head index and
  compaction when the head passes half the list. Final names per S3.
- PHP: the extension names go through the existing builtin-collision renaming (`count`, `sort` → `_pg`);
  T6.9 pins it.
- Tests: T6.1–T6.12.

## Slice 7 — R7: `i53` (D15; skipped if S7 says the gain is marginal)

- Core: a numeric kind with width 53 and a `checked` flag. Widening: `i8`..`i32`, `u8`..`u32` → `i53`
  implicit; `i53` → `i64` implicit; every narrowing explicit. `i53` is an `IMapKey`. Bitwise operators and
  shifts on `i53` are refused with *"cast to `i64` or `u64` for bit operations"*.
- Manifests: `scalarType` (`long` / `number` / `int` / `int`) and a `checkInt53` template per target; every
  `+ - * ++ --` result and every narrowing cast into `i53` goes through it. `/` truncates toward zero and `%`
  takes the dividend's sign, as for the other integers.
- Scalar extern block: `i53.parse`, `tryParse`, `parseHex`, `tryParseHex`, `toHex`, `toString`.
- Tests: T7.1–T7.8.

## Slice 8 — R8: scale fixes + the guard (D16, D17, D18)

- **Per-root facts:** the `crossModuleReferences` name index and owner/declaredIn maps are built once per root
  beside the other whole-closure facts; the per-file call takes the prebuilt index (`compiler.cpp:1816-1818`,
  `reachability.cpp:433-470`).
- **Bucketed slices:** decls bucketed by `originModule` once per root; `ModuleSlice` reads its bucket.
- **`loadImports`:** check `visited` before resolving and reading (`compiler.cpp:1025-1050`).
- **Parse cache:** the std core, std modules, lib prelude and user modules parsed once per process, keyed by
  canonical path + content hash; each compile gets an immutable shared AST or a cheap clone. Used by the CLI
  across roots (the D16 many-roots answer, keeping P41 D4's per-root compiles) and by the LSP across analyses.
- **The guard:** `tests/scale/gen-scale-project.ps1` and `tests/scale/run-scale.ps1` (T8.1–T8.4), a `scale`
  leg in `ci.yml` on the existing build artifact with `timeout-minutes: 5`, and an `nx` target
  `polyglot:scale`. The leg is non-blocking (`continue-on-error: true`) until the budget is agreed from S10
  data, then blocking.
- File the LSP incremental-analysis issue (D18); link it from the PRD.
- Tests: T8.1–T8.6.

## Slice 9 — docs

- SPEC: §3 (scalars: `i53`, bit casts, hex), §4.2 (one constructor), §4.7 (`Meta.members`, `memberGroups`,
  exact-type `Meta.member`), §6.2 (indexers on extern classes, if S4), §7 (`super`), §8 (`std.binary`,
  `std.encoding`, `std.sequences`, `Set`, `Queue`), §9 (rows: bit-cast NaN payloads, `i53`, encodings follow
  .NET 10; remove the two-word `Long` row), §10 / §10.1 (the new refusals; `super_method` leaves the list).
- `docs/for-csharp-devs.md` and `docs/for-typescript-devs.md`: constructors → defaults + factories; LINQ →
  `std.sequences`; `base.` → `super.`; `Encoding.GetEncoding` → `windowsCodePage`.
- `docs/prd/PLAN.md` P42 entry (status, decisions, release notes); CLAUDE.md "Next step".
- Release notes: two constructors in one class are now an error (they miscompiled); `Meta.member` on an
  inherited member is now an error (it returned `null`).

## Slice 10 — end gate (CI)

Push; `ci.yml` is the gate. Read failures with `--log-failed`; fix only that. If the new conformance
programs push the `conformance` leg past ~4 minutes, shard it into two matrix legs (`-Shard 1/2`, `-Shard
2/2` in `run-conformance.ps1`). That is the P41 D14 rule: parallelize, never drop a check.

---

## §T — Test matrix

Locations: conformance programs in `tests/conformance/programs/` (`.pg` + `.expected`, run on all four
targets by `run-conformance.ps1`); refusals in `tests/refusals/fixtures/` (header `// REFUSED (P42 Dn): …`,
run by `run-refusals.ps1`); unit tests in `tests/MintPlayer.Polyglot.Tests/src/tests_p42_<area>.cpp` (the P41
split convention: one `run_p42_<area>()` per file, registered in `tests_main.cpp`, `.vcxproj`, `.filters` and
`CMakeLists.txt`). A program that legitimately refuses on PHP goes into the runner's pinned
`$expectedRefusers` (G28) with a comment naming its gate.

**Golden sources.** Most `.expected` files are hand-written from the specified behaviour; the differential run
checks the four targets against each other. The encoding goldens (T2.x) come from **native .NET** through the
generator, because the four targets share one `.pg` table set and would agree with each other even when wrong.

### R1 — binary data (slice 2)

| ID | File | Pins |
|---|---|---|
| T1.1 | `bytes_basic.pg` | `alloc` zero-fills; index get/set; `length`; `slice` is a copy (writing it leaves the source unchanged); `copyTo` with **overlapping** ranges in one buffer (memmove semantics) both directions; `fill`; `fromList`/`toList` |
| T1.2 | `bytes_bounds.pg` | index `-1`, `length`, `slice` and `copyTo` out of range each throw the same `Error` text (caught and printed) |
| T1.3 | `binary_reader_le.pg` | every width LE at 0, 1, −1, min, max; `position` advances; `seek`; `remaining` |
| T1.4 | `binary_reader_be.pg` | the same for BE (`u16 i32 u64` …) |
| T1.5 | `binary_reader_eof.pg` | a read that crosses the end throws one `Error` text and leaves `position` unchanged |
| T1.6 | `binary_writer_roundtrip.pg` | write every width LE and BE, `toBytes`, hex-dump, read back equal; growth across several doublings (1,000 writes); `seek` back-patch of a length prefix; writing past the end grows with zero fill; `toBytes` is a copy |
| T1.7 | `float_bits.pg` | `toBits` printed with `toHex` for 0.0, −0.0, 1.0, −1.0, 0.1, ±∞, `f64` max, min subnormal; `f32` likewise; `fromBits(toBits(x)) == x` for each; a NaN payload asserted only through `isNaN` |
| T1.8 | `hex_text.pg` | `toHex` on every width incl. negatives (two's complement at the width: `(i8)-1` → `FF`, `(i64)-1` → 16 × `F`), 0 → `0`; `parseHex` upper/lower case, each width's max; `tryParseHex` → `null` for overflow, empty, `0x` prefix, sign, whitespace, a non-hex digit; `parseHex` throws one text |
| T1.9 | `file_bytes.pg` | `writeBytes` then `readBytes` of all 256 byte values in the runner's work dir (the `file_io.pg` precedent) |
| T1.10 | unit `tests_p42_binary.cpp` | per-target emitted spelling of `b[i]` read/write (S4's answer), `Bytes.alloc`, the bit casts: four goldens |
| T1.11 | unit, same file | a manifest copy missing one `Bytes.*` or bit-cast key fails load naming the key (anti-silent-drop) |
| T1.12 | unit, same file | `std.binary` emits nothing when not imported (reachability) |

### R2 — encodings (slice 3)

| ID | File | Pins | Golden |
|---|---|---|---|
| T2.1 | `encoding_utf8.pg` | ASCII, BMP, astral; a lone surrogate encodes to `EF BF BD`; invalid input (overlong, truncated, `ED A0 80`, `F4 90 80 80`, a stray continuation) decodes with maximal-subpart U+FFFD counts; the BOM is kept by `decode`, dropped by `skipBom` | .NET |
| T2.2 | `encoding_utf16le.pg` | an astral pair; lone surrogates both ways → U+FFFD; an odd trailing byte → one U+FFFD; `FF FE` kept by `decode` | .NET |
| T2.3 | `encoding_ascii.pg` | bytes ≥ 0x80 → `?`; non-ASCII chars → `?` | .NET |
| T2.4 | `encoding_sbcs_decode.pg` | for 874 and 1250–1258: an FNV-1a hash of the code points from decoding all 256 bytes, plus the bytes .NET maps to C1 or PUA, listed | .NET |
| T2.5 | `encoding_sbcs_encode.pg` | for the same pages: hashes of best-fit and strict encodes of every BMP scalar; explicit vectors (`Ā` → `A` on 1252, `€` → `0x80`) | .NET |
| T2.6 | `encoding_cp932.pg` … `encoding_cp950.pg` (4 programs) | per DBCS page: the hash of decoding every lead × trail pair, the hash of best-fit encoding every BMP scalar; explicit vectors: an invalid pair with an ASCII trail consumes both bytes and yields the page substitute (U+30FB on 932, `?` elsewhere); a lone lead byte at the end; 932 half-width katakana; an EUDC pair → PUA; `¥` → `0x5C` on 932 | .NET |
| T2.7 | `encoding_bestfit_vs_strict.pg` | an astral char → `??` (best-fit), a lone surrogate → `?`, the same strings through `withReplacementFallback()` | .NET |
| T2.8 | `encoding_decode_range.pg` | `decodeRange` with offsets; a DBCS pair split by the range end; out-of-range arguments throw one `Error` text | .NET + hand |
| T2.9 | `encoding_lookup.pg` | `windowsCodePage` for each of the 14 pages returns an encoding that round-trips a sample; 437 and 0 → `null` | hand |
| T2.10 | generator `-Verify` in CI | the committed tables and goldens equal a fresh .NET dump (S12 picks the leg) | .NET |
| T2.11 | unit `tests_p42_encoding.cpp` | a program importing only `std.encoding` emits no page table; importing `std.encoding.cp932` emits exactly one | — |
| T2.12 | unit, same file | every generated module name resolves through the std registry; the generated `.cpp` header names the .NET version | — |

The four DBCS programs are separate so the parallel runner spreads them; S8's table format and the measured
leg time decide whether a sweep samples or covers every pair.

### R3 — `Meta.members` (slice 4; slice 1 for T3.10)

| ID | File | Pins |
|---|---|---|
| T3.1 | `meta_members_roundtrip.pg` | a class with `f64`, `i32`, `bool`, `string` and a record member under one attribute with array arguments; the list is in declaration order; `get` → printed case; `set` then `get`; a `let` member has `set == null`; a setter given the wrong case throws one `Error` text |
| T3.2 | `meta_members_properties.pg` | attributed properties (getter + setter, getter only), so PHP's emulated-property call path runs; a getter-only property gets `set == null` |
| T3.3 | `meta_members_groups.pg` | a depth-3 chain: groups base first, `typeName` per group, an empty middle group kept, each group only its own declarations |
| T3.4 | `meta_members_enum.pg` | the S5 enum rule (e.g. an enum member under an integer case) round-trips |
| T3.5 | refusal `meta_members_unmatched_case.pg` | a member whose type matches no case in `V`; the message names the member and its type |
| T3.6 | refusal `meta_members_ambiguous_case.pg` | two cases of `V` with the same payload type |
| T3.7 | refusal `meta_members_type_param.pg` | `T` is a type parameter (M6) |
| T3.8 | refusal `meta_members_not_attribute.pg` | `A` is not an attribute |
| T3.9 | refusal `meta_members_bad_union.pg` | `V` is not a union, or a case has 0 or 2 payloads |
| T3.10 | refusal `meta_member_inherited.pg` | `Meta.member<Derived, A>("baseField")`: refused, pointing at `memberGroups` (the D2 bug fix) |
| T3.11 | refusal `meta_member_groups_generic_base.pg` | a generic base in `memberGroups` |
| T3.12 | unit `tests_p42_meta.cpp` | C# and TS goldens of the desugared table for a two-member class; a module using `Meta.members` emits identical bytes compiled alone and through a root (P41 G1); an attribute never queried still emits nothing (P37 regression) |

### R4 — `super` (slice 5)

| ID | File | Pins |
|---|---|---|
| T4.1 | `super_method.pg` (moved from refusals) | an override calls `super.m(x)` and adds to its result |
| T4.2 | `super_chain3.pg` | A > B > C, each override calling `super.m()`; the middle class not overriding one method, so C's `super` reaches A's |
| T4.3 | `super_property_read.pg` | an override getter `get => super.flags \| 4` (ACadSharp `PolyLine3D`) |
| T4.4 | `super_property_write.pg` | an override setter `set { super.flags = v \| 1 }`; pinned in `$expectedRefusers` for PHP (no property setters); Python per S6 |
| T4.5 | `super_in_lambda.pg` | `super.m()` inside a lambda inside an override (Python needs the explicit `super(C, self)` form) |
| T4.6 | `super_generic_base.pg` | `class B : A<i32>` calling `super.m()` |
| T4.7 | refusal `super_value.pg` (kept) | bare `super` |
| T4.8 | refusal `super_static.pg` | `super.m()` in a static member |
| T4.9 | refusal `super_abstract.pg` | `super.m()` where the base declares `m` abstract |
| T4.10 | refusals `super_no_member.pg`, `super_field.pg` | a member absent from the base chain; `super.x` on a stored field (TS would read `undefined`) |
| T4.11 | unit `tests_p42_super.cpp` | per-target spelling goldens for call, read and write; `super:propertySet` is marked only when a write exists (if gated); a Python-configured build refuses the write, a C#+TS build accepts it |

### R5 — constructors (slice 1)

| ID | File | Pins |
|---|---|---|
| T5.1 | `ctor_default_params.pg` | the prefix-chain replacement: `constructor(a: XYZ? = null, b: XYZ? = null)` with `??` in the body, called with 0, 1 and 2 arguments |
| T5.2 | `ctor_static_factory.pg` | a same-arity overload replaced by a named `static fn` factory |
| T5.3 | refusal `ctor_two_ctors.pg` | two constructors in a class; the message names both lines |
| T5.4 | refusal `ctor_two_ctors_record.pg` | the same in a record |
| T5.5 | unit `tests_p42_ctor.cpp` | the diagnostic text; a one-constructor class lowers to exactly its own parameter list |
| T5.6 | unit, same file | an inherited class with no constructor still gets the base's (no regression) |

### R6 — sequences and collections (slice 6)

| ID | File | Pins |
|---|---|---|
| T6.1 | `seq_ops.pg` | every v1 operation on an empty and a non-empty list |
| T6.2 | `seq_call_order.pg` | lambdas that append to a log: call order and count for `map`, `filter`, `any` (stops at the first `true`), `all` (stops at the first `false`), `firstOrNull` |
| T6.3 | `seq_sort_stable.pg` | records with equal keys keep their input order; the source list is unchanged; the comparer call count is printed (one algorithm everywhere) |
| T6.4 | `seq_sort_inconsistent.pg` | an inconsistent comparer gives the same output and call count on every target |
| T6.5 | `seq_sum_wrap.pg` | an `i32` `sum` that overflows wraps identically (§3.C), unlike LINQ's checked `Sum` |
| T6.6 | `seq_min_max_empty.pg` | `min`/`max` on an empty list throw one `Error` text |
| T6.7 | `set_basic.pg` | `add` returns `true`/`false`; insertion order survives remove + re-add (re-added goes last); `has`, `count`, `clear`, `toList`; `string` and `i64` keys |
| T6.8 | `queue_basic.pg` | FIFO across the compaction threshold (10,000 interleaved operations); `dequeue`/`peek` on empty → `null` |
| T6.9 | `seq_names_collide.pg` | a user function named `count` and one named `map` beside the std extensions (PHP renaming, Python builtins) |
| T6.10 | `extension_own_typeparam.pg` | a user extension `fn List<T>.pairWith<U>(…)` (S1) |
| T6.11 | refusal `set_key_f64.pg` | `Set<f64>` fails the `IMapKey` bound |
| T6.12 | unit `tests_p42_sequences.cpp` | the TS emitted name of `Set`/`Queue` does not shadow the global `Set` (S3); `std.sequences` emits nothing when unused |

### R7 — `i53` (slice 7)

| ID | File | Pins |
|---|---|---|
| T7.1 | `i53_arith.pg` | `+ - * / %` near ±(2⁵³−1): `MAX - 1 + 1` fine, `MAX + 1` throws one `Error` text (caught and printed); `-7 / 2 == -3`, `-7 % 2 == -1`; `++`/`--` at the edge |
| T7.2 | `i53_casts.pg` | `i32` → `i53` and `i53` → `i64` implicit; `(i53)u64` above the range throws; `(i32)i53` wraps as the other narrowing casts do; `(f64)` exact |
| T7.3 | `i53_text.pg` | `parse`, `tryParse`, `parseHex`, `toHex`, `toString` at the edges |
| T7.4 | `i53_map_keys.pg` | `Map<i53, string>` and `Set<i53>`: insertion order, `has`/`get`, keys print as plain integers |
| T7.5 | `u64_exact.pg` | exact `u64` stays: handle arithmetic, hex round-trip, a CRC64-style multiply-and-mask, all below 2⁶³ so PHP's published caveat does not apply |
| T7.6 | refusal `i53_bitwise.pg` | `&` on `i53`, with the cast hint |
| T7.7 | unit `tests_p42_i53.cpp` | widening and narrowing rules; `IMapKey` admits `i53`; every manifest has `checkInt53` (anti-silent-drop); the TS golden of a checked `+` |
| T7.8 | unit, same file | the emitted text for CRC64 constants above 2⁶³ (C#/TS/Python), since the four-target program avoids them |

### R8 — scale (slice 8)

| ID | File | Pins |
|---|---|---|
| T8.1 | `tests/scale/gen-scale-project.ps1` | deterministic generator (seeded): N modules, depth-5 hierarchies, ~5 imports per module, a few 5–10k-line modules, a `-Roots 1` or `-Roots 50` variant; writes into a temp dir, nothing committed but the script |
| T8.2 | `tests/scale/run-scale.ps1` | cold CLI build, no-change rebuild, one-file-touched rebuild (through the MSBuild package when `-NuGet` is given); prints a table; exits non-zero when t(400)/t(200) > 2.6 or a budget from D17 is exceeded |
| T8.3 | `ci.yml` leg `scale` | runs T8.2 at N = 200 and 400, one root and 50 roots, on the Release build artifact, under `timeout-minutes: 5`; non-blocking until the budget is set |
| T8.4 | unit `tests_p42_scale.cpp` | through a counting resolver (`test_support`): every module's source is requested **once** per root, however many importers it has |
| T8.5 | unit, same file | two compiles of the same program in one process give identical output (the parse cache shares nothing mutable); an edited module invalidates its cache entry |
| T8.6 | unit, same file | the output of a 30-module, 3-root generated project is byte-identical with and without the per-root index (P41 determinism holds) |

---

## Decision log (proposals, 2026-11-29 — none locked yet)

| ID | Decision | Status |
|---|---|---|
| D1 | **One PR** for all eight requests (rule 8), slices committed in order. Alternative, if the maintainer prefers: R1–R3 + the two bug fixes first | proposed — ask |
| D2 | A dedicated `Bytes` extern type (C# `byte[]`, TS `Uint8Array`, Python `bytearray`, PHP `\ArrayObject`); numeric `T[]` never lowers to typed arrays | proposed |
| D3 | `BinaryReader`/`BinaryWriter` written once in `.pg` over bound `Bytes` primitives; the DWG bit reader stays library code | proposed |
| D4 | Signed bit casts (`f64` ↔ `i64`, `f32` ↔ `i32`), as the issue proposes; NaN payloads unspecified (a §9 row) | proposed |
| D5 | Hex text: `toHex()` (uppercase, no padding, two's complement at the width), `parseHex`/`tryParseHex` with one strict grammar | proposed |
| D6 | Encodings: one `.pg` algorithm over tables generated from .NET 10, embedded through a generated Core `.cpp`; .NET semantics (best-fit by default, strict option, the invalid-pair rule); conformance goldens from native .NET; no native codec on any target | proposed |
| D7 | `std.encoding.windows` `windowsCodePage(cp)` over the 14 pages, plus per-page modules | proposed |
| D8 | `Meta.members<T, A, V>()` with a **user-declared value union** `V` (option F), desugared in sema; option D (visitor) if S5 favours it | proposed — S5 |
| D9 | `Meta.memberGroups<T, A, V>()`: a separate intrinsic, base first, empty groups kept, extern bases skipped, generic bases refused | proposed — S5 |
| D10 | `Meta.member` uses the exact-type lookup; an inherited member is refused (fixes the silent `null`) | proposed |
| D11 | `super.m()` / `super.p` / `super.p = v` through a `SuperRef` IR receiver and manifest templates; bare/static/abstract/missing/field `super` refused; Python write gated by `super:propertySet` if S6 fails | proposed — S6 |
| D12 | One constructor per class or record, as an error; default parameters + named `static fn` factories documented; N-constructor lowering rejected | proposed |
| D13 | `std.sequences` in `.pg`, eager, returning `List`; `countWhere` instead of `count(pred)`; v1 list in PRD §3.6; `flatMap`, `distinct`, `groupBy`, `toMap`, `skip`/`take` deferred | proposed — S1–S3 |
| D14 | `Set<T: IMapKey>` over `Map<T, bool>`, `Queue<T>` over `List<T>` with compaction; final names per S3 | proposed — S3 |
| D15 | `i64`/`u64` stay exact `bigint` on TS; the two-word `Long` is rejected and its §9 row removed; a new checked `i53` (bitwise refused in v1), dropped if S7 shows a marginal gain | proposed — S7 |
| D16 | Scale: per-root index, bucketed slices, visited-before-read, a per-process content-hashed parse cache shared across roots (keeps P41 D4) and LSP analyses | proposed — S10, S11 |
| D17 | Scale guard: generator + runner + a `ci.yml` `scale` leg; the ratio t(400)/t(200) ≤ 2.6 asserted; the absolute 800-module budget set from S10's Release numbers; non-blocking until then | proposed — S10 |
| D18 | MSBuild stays all-or-nothing (P28); LSP incremental analysis is a separate issue | proposed |
| D19 | New std modules bind on all four targets (the anti-silent-drop contract), so PHP is correct but slow; the DWG library targets C# and TS; PHP's u64 caveat stands | proposed |
| D20 | Code pages: the 14 named + UTF-8, UTF-16LE, ASCII; others data-only later through the same generator | proposed |
