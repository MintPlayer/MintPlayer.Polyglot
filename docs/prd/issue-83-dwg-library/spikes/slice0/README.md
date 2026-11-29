# P42 slice 0 — spike results (S1–S9)

Run 2026-11-29 on the already-built `x64\Debug` CLI (sources at `50ab7a3`), Node 24.15 (V8 13.6), Chrome 158
(one dedicated Worker via `playwright_node`), .NET 10.0.15, Python 3.13.3, PHP 8.5.8, MSVC 14.52 and 14.44.
Nothing here builds the solution or runs a test suite. `spk.sh <dir> <entry.pg>` transpiles one `.pg` to all
four targets and runs each output (`csrun/` compiles the C# output). S10–S12 need a Release CLI on a GitHub
runner and have not run.

The question each spike answers, and the decision it feeds, are in `../../PLAN.md` slice 0.

## Summary

| ID | Answer | Consequence |
|---|---|---|
| S1 | An extension may declare its own type parameter, but `U` is **not inferred from a lambda's return type**, neither for an extension (`s1.pg`) nor for a free generic function (`s1c.pg`). Explicit call type arguments are refused (`s1b.pg`). With an annotated target (`let ys: List<string> = xs.mapTo(…)`) it runs on all four (`s1d.pg`) | D13 keeps extension methods. `map<U>` needs a **new Core capability: bind a type parameter from a lambda body's type** (the principled fix, like the 2026-06-29 TypeArg inference). Added to slice 6 |
| S2 | An extension on `Iterable<T>` binds neither `List<T>` nor `T[]` (`Iterable`, `List` and `Array` are unrelated extern classes). An extension on `T[]` runs on all four | D13: the v1 operations are declared on **`List<T>` and `T[]`**. Iterable receivers stay out of v1 |
| S3 | (a) **Silent miscompile on all four targets**: an extension `count(pred)` next to the bound `List.count` property emits `xs.length` / `xs.Count`; the argument is dropped and the extension never runs (prints 3, not 2). Without the extension, `xs.count(5)` is a clear error (`s3d`), and a user-class property called with arguments is too (`s3c`). Cause: sema resolves extensions **before** members (`sema.cpp:4728`), lowering resolves the bound member **first** (`lower.cpp:1196-1199`). (b) User classes named `Set` and `Queue` next to `Map`, unions and exceptions run identically on all four; no manifest emits a global `Set`/`Map` | (a) New bug, fixed in slice 1: **refuse an extension whose name collides with a member of the receiver type**, so the two passes cannot disagree. D13's `countWhere` stays. (b) D14 keeps `Set` / `Queue` |
| S4 | An extern class may declare `constructor(n)`, `count` and `operator fn get/set`, and their per-target templates validate. But **`b[i]` ignores the bound templates**: `Index` / `IndexAssign` lowering (`lower.cpp:1276-1289`, `1355-1390`) only checks `indexerTypes_`, so TS/Python/PHP emit the user-indexer spelling `b.get(i)` / `b.set(i, v)`. On TS that calls the real `Uint8Array.prototype.set(source, offset)`: `b[0] = 2` silently does nothing, and `b[0] = 7` on a 4-byte array throws. C# works only because its user indexers are native `b[i]` | D2 keeps `b[i]`. New bug, fixed in slice 1: `Index`/`IndexAssign` lowering uses the bound `get`/`set` templates of an extern receiver (three sites, no target names), pinned by a conformance program |
| S5 | The hand-desugared `Meta.memberGroups` for `Line`, `Layer` (`TableEntry` is an `IsEmpty` level) and the `DimensionLinear` chain, with a generic writer (`100` marker per marked level) and reader (`100` selects a level's map, `IsEmpty` folds into the next level), prints the same 24 lines on all four targets (`Circle` is declared but not desugared: it adds nothing over `Line`). Generic library code over `List<MetaGroup<T, A, V, C>>` infers `T`; `classAttr: C?`, `m.attr.codes[0]` and calling a narrowed nullable setter all work | D8/D9 hold. Two desugaring constraints: **`throw` is a statement**, so a setter is a block lambda (nullable match, then a statement-level throw); a case with a **nullable payload** (`Obj(o: CadObject?)`) cannot use a null sentinel and needs a case test first |
| S6 | Python: `super(C, C).p.fset(self, v)` reaches the property whether it is overridden one level up or defined two levels up; `super(C, self).p` reads it. Zero-argument `super()` inside a lambda raises `RuntimeError`; the two-argument form works. PHP: `parent::m()` and `parent::p()` / `parent::set_p()` work in a 3-level chain, in a closure and in an arrow function; only a `static function` closure fails, and no manifest emits one | D11: **no `super:propertySet` gate** — all four targets support `super.p = v`. The Python emitter always spells the two-argument `super(C, …)` |
| S7 | See the tables below. Handles: an `i53` checked by a range compare costs nothing measurable; `bigint` costs ~2× (Node) to ~2.5× (Chrome). Byte reads: a checked `readU8` costs +35–41 % on Node and ~1.4–3× on Chrome; a helper call is as fast as an inline compare | D15: **R7 stays in P42**; the `i53` check is `x > MAX \|\| x < -MAX` (the operands are integers, so `Number.isSafeInteger`'s integrality test is redundant and costs +20 % on Chrome). D2: the TS bounds check is a **helper call** (`b[i]` → `__pgByteAt(b, i)`, one evaluation of each operand, no template temporaries); `BinaryReader`'s multi-byte reads take the per-width `DataView` path (one native check per value) |
| S8 | Packed size of all 41 pages: 369 KB of base64 (single-byte pages 0.5–3.2 KB, cp932 43 KB, cp936 62 KB, cp949 73 KB, cp950 76 KB, Johab 60 KB). MSVC 14.44 rejects a single literal over 16,380 bytes (C2026); adjacent raw-literal pieces of ≤ 16,000 chars compile on 14.44 and 14.52 and keep every byte (the objects carry the full 76.5 KB), and C1091 does not fire even at 379 KB per TU. A 76 KB `.pg` string literal passes the lexer, all four emitters and all four runtimes | D6: per page, one base64 string of delta-coded decode runs + the exact-encode exceptions + the best-fit extras. The generated `std_encoding_tables.cpp` emits each page module as adjacent `R"PG(…)PG"` pieces of ≤ 16,000 chars |
| S9 | ACadSharp's hand-written `TextEncoding.Windows1252` decodes exactly like .NET cp1252 (0 of 256 differ) and encodes exactly like .NET's **replacement-fallback** cp1252 encoder (0 of 63,488 BMP scalars differ); it differs from .NET's default best-fit encoder on 441 scalars (U+0100 → `?`, not `A`). The DXF reader/writer and `CadUtils` call `Encoding.GetEncoding(code)` (best-fit); the fixed-1252 DWG paths call the hand table: `DwgWriter.cs:391`, `DwgFileHeaderWriterAC18.cs:335,374`, `DwgPreviewWriter.cs:19`, `DwgReader.cs:664,779`, `DwgSummaryInfoReader.cs:117` | B9 closed: the port needs **no table of its own**. The hand table is `codePage(1252)!.withReplacementFallback()`, already in PRD §3.2; each path keeps the fallback ACadSharp uses |

## S7 numbers

Median of ≥ 5 runs (each ≥ 200 ms in total, result consumed). Run-to-run spread is wide (min–max about ±25 %
on Node, up to 2× in the Worker), so differences under ~20 % are noise.

**(a) Handle pattern**, 1M entities, per entity: assemble 3 handles from up to 8 bytes (`h * 256 + b`), apply
`+1 / -1 / +off / -off`, 1 `Map.set` + 2 `Map.get`. Keys: dense `1..N`, 1 in 997 above 2³⁰, 1 in 99,991 above 2⁴⁰.

| Variant | Node (ms) | Chrome Worker (ms) |
|---|---:|---:|
| `number`, unchecked | 1,206 | 650 |
| `number`, checked `Number.isSafeInteger` after each op | 1,214 | 777 |
| `number`, checked range compare after each op | 1,201 | 498 |
| `bigint` | 2,231 | 1,600 |
| `bigint` + `BigInt.asUintN(64)` after each op (faithful `u64`) | 2,522 | 1,648 |

**(b) Byte loops** over 16 MB:

| Variant | Node (ms) | Chrome Worker (ms) |
|---|---:|---:|
| raw loop, plain `b[i]` | 18.5 | 20.1 |
| raw loop, inline compare | 49.7 | 20.4 |
| raw loop, helper `at(b, i)` | 61.9 | 118.1 |
| `reader.readU8()`, plain | 45.5 | 43.9 |
| `reader.readU8()`, inline compare | 61.3 | 149.3 (min 73.7) |
| `reader.readU8()`, helper | 64.2 | 122.9 (min 60.7) |
| `reader.readU8()`, read then test `undefined` | 79.9 | 122.8 |
| write loop, plain | 20.3 | 17.3 |
| write loop, helper `atPut` | 78.8 | 84.4 |

Unchecked, `b[L]` and `b[-1]` read `undefined` and a write past the end is dropped, so an unchecked default would
be a silent miscompile. The checked helper throws `RangeError` for both.

## S8 detail

`pack.txt` has every page. Columns: decode entries kept (real lead rows only: cp932's A0–DF and FD–FE and Johab's
81–83 are single bytes), raw u16 vs delta-coded size (base64), the exact-encode exceptions (where .NET's
replacement-fallback encode is not the first-wins inverse of decode: 374 on cp932, 6 on cp950, 0 elsewhere),
the best-fit extras (35–731 per page), and the total. Delta coding saves 0–32 % on the DBCS pages; zlib would
halve them but needs an inflater written for every target, which the size does not justify.

`native.txt`: WHATWG `TextDecoder` (Node and browsers) supports 26 of the 41 pages (no DOS pages, no Johab), maps
`iso-8859-1` to windows-1252 (byte 0x80 → U+20AC, .NET 28591 gives U+0080) and `iso-8859-9` to windows-1254, and
`TextEncoder` encodes UTF-8 only. A browser has no native legacy encoder at all.

`clx.log` / `cl44.log`: the probes from `s8gen.py` + `s8ext.py` (`extern` linkage, so the literals are emitted;
the first run used internal linkage and every object was discarded, which hid the limits). `result_str.txt`:
the 76 KB literal through every target.

## Files

`s1/`–`s9/` hold each spike's sources and its raw output (scratchpad paths replaced by `<spikes>`). Not
committed: the 41-page dump (`s8/dump41`, `dotnet run -c Release -- <outDir>`, ~45 MB), the packed blobs and
the generated probes (`s8pack.py` and `s8gen.py` recreate them).
