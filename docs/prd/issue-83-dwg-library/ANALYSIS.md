# P42 — Library-scale port support (issue #83) — evidence

> Six-agent investigation, 2026-11-29, against `master` at `c58fbbf`. Legs: (1) binary data + 64-bit
> integers, (2) text encodings, (3) `Meta.members` / `super` / constructors, (4) sequences and collections,
> (5) ACadSharp itself at `4ef6c6a` (CSUtilities `07a173b`), (6) compiler and build at 800 modules.
> Nothing was built. Spikes ran throwaway scripts (Node 24.15, .NET 10.0.15, Python 3.13.3, PHP 8.5.8) and
> the **already-built** `x64\Debug` CLI; scripts and raw results are in `spikes/`.
> Design: `PRD.md`. Plan, spikes still to run, tests, decisions: `PLAN.md`.
> **Decision round (2026-11-29):** A3 corrected from the maintainer's reading of ACadSharp; A19, B10, B11, D13,
> D14 and F10 added from probes run while the decisions were settled (.NET 11.0.0, the Debug CLI).
> **Mercator review on #84 (2026-11-29):** C7 and G2 corrected (dense handle keys); D15 added.
> **Slice 0 spikes S1–S9 (2026-11-29):** section H; B9, C7, C10, D7, E3 and E7 point to it. Sources and raw
> output in `spikes/slice0/`.

The issue's counts were taken by grep. Leg 5 re-measured how ACadSharp *uses* each feature, because the
design depends on the use, not on the count. Where the two disagree, this file says so.

---

## A. ACadSharp, measured (leg 5)

852 files, 112,496 lines (795 in `src/ACadSharp` + CSMath 17 + CSUtilities 27 + the rest). 847 top-level
types: 178 enums, 32 interfaces, 12 structs, 21 generic classes. 119 files hold `partial` classes, 1,846
`is`/`as` tests, 876 lambdas.

| # | Finding | Evidence | Consequence |
|---|---|---|---|
| A1 | `[DxfCodeValue]` 1,234 uses in 166 files. 188 carry several codes (almost all XY/XYZ components, index `(code/10)%10-1`), 185 carry a `DxfReferenceType` flag (IsAngle, Handle, Name, Count, Optional) | `Attributes/DxfCodeValueAttribute.cs:6`, `DxfPropertyBase.cs:~165` | The metadata is arrays + an enum flag: Tier 2 already allows both (SPEC §4.7) |
| A2 | Member types under the attribute: double 260, XYZ 148, bool 138, int 85, string 84, short 42, Color 36, XY 30, ~35 enums (~110 uses), lists ~25, Matrix4 7, object refs ~15, byte[]/ushort/int?/ulong ~20 | leg 5 histogram | A per-member getter/setter needs a value type that spans ~45 types. Drives the `Meta.members` typing decision (PRD §3.3) |
| A3 | The map is built by reflection (`GetProperties(DeclaredOnly)` + `GetCustomAttribute`), `Inherited=false`, and the class chain is walked **by hand**, base first. 161 `[DxfSubClass]` uses; the 10 `IsEmpty` levels (8 written `[DxfSubClass(null, true)]`) fold their members into the **next more-derived** level's map. The per-level maps feed the DXF **reader**: a group-code-100 marker selects that level's map. The writer writes the markers by hand and calls `DxfClassMap.Create<T>()` only for statically known types. *(Corrected in the decision round; the first pass said the markers fold into the parent.)* | `DxfMapBase.cs:28-49`, `DxfMap.cs:35-110` (marker selection 55-85, folding 67-76), `DxfClassMap.cs:104-108`, `DxfObjectsSectionReader.cs`, `DxfBlockSectionReader.cs`, `DxfSectionWriterBase.Entities.cs:939` | The map is a pure function of the declared types: transpile-time metadata can produce it. `memberGroups` must deliver every level with its whole marker value; folding is library logic (PRD §3.3, D9) |
| A4 | The **reader** uses the map to set values, as the fallback after ~525 hand-written `case` labels; the **writer** uses it only for the `Optional`/`IsAngle` flags | `DxfSectionReaderBase.cs:659-724`, `DxfStreamWriterBase.cs:36-56` | Setters are needed; writer-side entries can be metadata-only |
| A5 | A second reflection map: 251 `[CadSystemVariable]` on `CadHeader`, read through expression-compiled getters/setters | `Header/CadHeader.cs:3261,3288`, `PropertyReflection.cs` | Same mechanism, one class, no inheritance |
| A6 | 253 `base.` accesses: 219 method calls (`build` 55, `Clone` 48, `Assign/UnassignDocument` 58), 34 property accesses (21 writes, 13 reads), **all inside an override's accessor on a virtual property**; none in a constructor | `PolyLine3D.cs:20` (`get => base.Flags \| …; set => base.Flags = value`), `Layout.cs:128-132` | `super.prop = v` is needed, not only reads |
| A7 | 6 `public new` properties hide a base property with a different type | `Tables/Layer.cs:52`, `CadEntityTemplate.cs:129` | Out of scope: the port rewrites them |
| A8 | 112 of 363 classes declare more than one constructor: 86 are prefix chains (`()`, `(A)`, `(A, B)`) that defaults cover, 21 have same-arity overloads by type (copy/promote constructors, `CadDocument()`/`(ACadVersion)`/`(bool)`), 5 others non-prefix; only 29 `: this(…)` chains; defaults in only 11 constructors | leg 5 `ctors.py` heuristic | Defaults + named factories cover all of them |
| A9 | Constructors calling overridable members: `CadObject()` and `Entity()` are empty. `TableEntry(string)` sets the virtual `Name` (`TableEntry.cs:52-58`); ~30 classes in all set `Name`/`Owner`/`Flags`/`Definition` from a constructor | `Block.cs:77`, `Wipeout.cs:29`, `RasterImage.cs:53` | They hit the existing `ctor_open_call*` refusals. A protected `name` field already exists (`TableEntry.cs:45`): the port writes the field. No language change |
| A10 | Handles (`ulong`): `+`, `-`, `++`, `--`, hex parse (`NumberStyles.HexNumber`), hex format (`ToString("X")`), `Dictionary` keys, `OrderBy`. No masks or shifts on handles | `DwgStreamReaderBase.cs:955-1010`, `DxfTextReader.cs:117`, `DxfAsciiWriter.cs:94` | Handles fit a 53-bit integer; **hex text is needed and Polyglot has none** (no `hex` anywhere in std: `compiler.cpp:354` is the only mention, and it says the parse grammar has no hex) |
| A11 | **True unsigned 64-bit math exists outside handles**: the AC21 (R2007) CRC64 tables with constants above 2⁵³, `seed * 0x1000343FD`, `& 0xFFFFFFFFFFFFFFF8`, `(ulong)high << 32`, varint `<<` | `IO/DWG/CRC.cs:115-260,334`, `DwgChecksumCalculatorAC21.cs:16`, `CrcRandomEncoding.cs:74,99` | `u64` must stay exact (bigint on TS). A 53-bit type cannot replace it |
| A12 | Binary surface: its own `StreamIO` with `LittleEndianConverter` (252 uses) and `BigEndianConverter` (8 uses); `BitConverter` only 14; `ReadByte` 163, `ReadBytes` 49, `ReadDouble` 47, `Position` get/set 179; the DWG bit reader is ACadSharp's own (700+ lines) | `CSUtilities/IO/StreamIO.cs`, `DwgObjectReader.cs:2122` | The std surface is small: a byte buffer + LE/BE reads and writes. The bit reader stays library code |
| A13 | Encodings: ASCII 16, `Encoding.Unicode` (UTF-16LE) 15, a **hand-written** `TextEncoding.Windows1252()` 8, `Encoding.GetEncoding(int)` via `CodePagesEncodingProvider` for `$DWGCODEPAGE` (an ~80-entry lowercase name map, fallback cp1252) | `CadUtils.cs:11-~90,224-226`, `CSUtilities/Text/TextEncoding.Windows1252.cs` | See B2. Leg 5 read "no fallback configured" as "replacement"; leg 2 **measured** that the default of `GetEncoding(int)` is best-fit (B2) |
| A14 | Sequences: ToArray 72, Select 50, Any 50, FirstOrDefault 32, First 26, Contains 24, Where 18, Count 17, Min 16, LastOrDefault 15, ToList 13, Sum 12, OrderBy 12, Last 11, Max 9, Skip 9; zero OfType/Cast/Zip/Take/Aggregate. No side effects in lambdas; 12 finite `yield` generators; `List.Sort` once (`SortEntitiesTable.cs:102,190`, unstable on .NET) | leg 5 scan | An eager set is safe. `contains`, `lastOrNull`, `min`/`max` are used as much as the issue's list |
| A15 | Collections: Dictionary 400+, HashSet ~100, Queue ~30, ConcurrentDictionary 3 (static caches) | leg 5 scan | `Set` and `Queue` are justified by use |
| A16 | Flat namespace: only **2** top-level name clashes (`DimensionAssociation`, `ShadowMode`); ~20 nested types share bare names (`Hatch.BoundaryPath.Arc/Line/…`, three `Vertex`, three `Entry`); no `List`/`Map`/`Set`/`Queue`/`Error` | leg 5 §9 | Not a blocker. Polyglot has no nested types, so the port prefixes ~20 names |
| A17 | Interface type tests: 10 `is`/`as` against one of the 32 interfaces (5 × `IHandledCadObject`) | grep in this session | Refused on a TS build (`interfaces:runtimeIdentity` false). Small port cost, no request |
| A18 | Shape: deepest chain 5 (`CadObject > Entity > Dimension > DimensionAligned > DimensionLinear`), typical 3–4; biggest file `DwgObjectReader.cs` 7,288 lines (a 3-file partial class); ~2 `using`s per file | leg 5 §8 | The scale fixture uses depth 5, a few imports per module, and a few 5–10k-line modules |
| A19 | Enums as integers: 42 `[Flags]` enums, 297 `HasFlag` calls, ~245 int → enum casts (heuristic grep), **0** `Enum.IsDefined`, 7 `DxfReferenceType` `\|` combinations inside `[DxfCodeValue]` arguments | grep in the decision round | C#'s model is needed: unchecked casts both ways, same-enum bitwise operators that fold as constants, `hasFlag` (PRD §3.10, D22) |

---

## B. Leg 2: text encodings

Spike: `spikes/encodings/` (`Program.cs` dumps .NET 10's decode of every byte and DBCS pair and its encode of
every BMP scalar; `diff.mjs`/`diff2.mjs` compare Node's `TextDecoder`; `pydiff.py` compares Python codecs).

| # | Finding |
|---|---|
| B1 | Nothing exists today: strings are UTF-16 everywhere (SPEC §8); no byte ↔ string conversion in std |
| B2 | **.NET's code-page encodings default to best-fit both ways** (`InternalEncoderBestFitFallback`, `InternalDecoderBestFitFallback` on all 14 pages). Best-fit encode adds 4,135 entries across the 14 pages ('Ā'→'A' in 1252, '¥'→0x5C in 932). An astral character encodes as two `?`, a lone surrogate as one |
| B3 | .NET decode quirks: an invalid DBCS pair consumes **both** bytes (even with an ASCII trail) and yields one substitute — U+30FB on 932, U+003F on 936/949/950; unassigned single bytes decode to the C1 control of the same value or to a PUA code point U+F8xx; EUDC ranges decode to PUA |
| B4 | Node `TextDecoder` is faithful only for single-byte 1250/1251/1252/1254/1256/1258. 874/1253/1255/1257 differ in 2–10 bytes. DBCS pairs differ in 8.4k–23.8k of 32,256: gbk is gb18030 (101 different mappings), big5 is HKSCS-wider, Node's `euc-kr` lacks UHC (8,824 pairs), shift_jis permutes 0x1A/0x1C/0x7F. `TextEncoder` writes UTF-8 only |
| B5 | Python: unmapped bytes decode to U+FFFD, no best-fit, encode diffs vs .NET up to 6,481 (950). PHP: `mbstring` absent locally, `iconv` varies by platform |
| B6 | UTF-8 (.NET): maximal-subpart U+FFFD, `GetString` keeps a BOM. UTF-16LE: odd trailing byte → one U+FFFD, lone surrogate → U+FFFD both ways. Node's `Buffer` and `TextDecoder` differ on BOM and odd length |
| B7 | Sizes: DBCS ~69k valid pairs (932 ~9.8k, 936 ~24.1k, 949 ~17.4k, 950 ~17.7k); single-byte ~255 each. Estimated 25–40 KB packed per DBCS page (not measured) |
| B8 | Best-fit matters only when a pre-R2007 file is **written** with characters outside its code page; R2007+ DWG is UTF-16LE and DXF R2007+ is UTF-8 (general format knowledge, not re-verified) |
| B9 | **Closed (H9):** ACadSharp's hand-written `TextEncoding.Windows1252` (A13) is .NET's cp1252 with a replacement fallback; no table of its own |
| B10 | ISO-8859-10 (28600) is the one page in ACadSharp's `$DWGCODEPAGE` map that .NET lacks: `GetEncoding(28600)` throws `NotSupportedException` on .NET 10 and 11. ACadSharp catches it and returns its own `TextEncoding.Windows1252()` (`CadUtils.cs:226-232`) |
| B11 | **.NET 11.0.0's tables are identical to .NET 10's** (checked 2026-11-29): the dumps of the 14 pages (28 files) and the UTF edge cases hash the same. The 27 further pages tested (the 15 DOS pages, ISO-8859-1 to -9, -13, -15, Johab 1361) exist on both runtimes with best-fit, giving D20's 41 pages; 28600 fails on both (B10). The slice 3 review added Mac Roman (10000, the DWG header's index 23), served by .NET 10's provider, for 42 |

## C. Leg 1: binary data and 64-bit integers

| # | Finding | Evidence |
|---|---|---|
| C1 | `T[]` and `List<T>` both erase to `$0[]` on TS, `list` on Python, `\ArrayObject` on PHP; only C# distinguishes them. `Array.type` is one template, with no per-element-type key | `typescript:4722,4807`, `compiler.cpp:328-339` |
| C2 | So `u8[]` → `Uint8Array` would break every generic `T[]` function on TS (a `Uint8Array` is not a `number[]`) and needs a new type-argument-dependent binding mechanism | leg 1 §3 |
| C3 | Integer wrapping per target: TS `wrapInt` masks to the width, i64/u64 via `BigInt.asIntN/asUintN(64, …)`; Python masks all widths; **PHP stops at 32 bits** (published caveat: no i64 wrap, no u64 above 2⁶³−1) | `typescript:187-196`, `python:28-37`, `php:101-108`, SPEC §9 row "PHP 64-bit wrap" |
| C4 | `f32` is a plain `number` on TS, arithmetic relaxed (SPEC §9) | `typescript:28` |
| C5 | Std FFI: an `extern class` member is a stub, each manifest maps `"Class.member"` to a template; a `static fn` with a body in an extern block is plain `.pg` everywhere (the `__pgText` parse grammar is the precedent: written once, one native primitive) | `compiler.cpp:357-385,497-510`, `typescript:4815` |
| C6 | `IMapKey` admits strings and integer scalars, so `i64`/`u64` already work as `Map` keys; JS `Map` compares bigints by value | `sema.cpp:4461-4474` |
| C7 | **Benchmark** (Node 24.15, 1M entries, two runs, noisy). Keys spread over 53 bits (V8 heap numbers): Map insert/lookup **number 433–760/398–572 ms, bigint 569–837/541–732 ms (~1.3×)**, `"hi:lo"` string 1200/1577 ms, nested Map 825/332 ms. **Dense keys 0..N (V8 small integers, the shape of DWG handles allocated upward from `$HANDSEED`): number 313–320/93–154 ms, about 2× faster insert and 5× faster lookup than bigint.** *(Corrected after the Mercator review on #84: the first reading compared only the 53-bit case, the worst one for `number`.)* The addition lines prove nothing yet: the 1M runs finish in 1–4 ms, and the 100M/10M lines run different iteration counts; S7 re-measured with ≥ 200 ms per case (H7) | `spikes/int64/results.txt`, `spikes/int64/bench.js:8-27` |
| C8 | A two-word `Long` class would turn every operator into a call, break bigint-by-value `Map` keys (identity), and gain a constant factor at best | leg 1 §6(a) |
| C9 | Bit casts are exact for ±0, ±∞ and subnormals through `BitConverter` (C#), `DataView` (TS), `struct` (Python), `pack`/`unpack` (PHP; a u64 above 2⁶³ comes out negative, the existing caveat). NaN payloads are not portable | leg 1 §5 |
| C10 | Indexers on user classes already exist (`operator fn get/set`, SPEC §6.2; TS spells them `.get()`/`.set()`), so a byte buffer can offer `b[i]` without a new feature, if an `extern class` may declare them. It may, but lowering ignores the bound templates (H4) | SPEC §6.2 |

## D. Leg 3: `Meta.members`, `super`, constructors

| # | Finding | Evidence |
|---|---|---|
| D1 | `Meta.member<T, A>("name")`: sema allows `has/get/member/param`, two concrete named type args, a string-literal member (`sema.cpp:3548-3649`); lowering builds `ir::New(attrRecord, constArgs)` or a typed null (`lower.cpp:1711-1770`); unqueried attributes emit nothing (`lower.cpp:368`) | |
| D2 | **Bug:** sema validates the member with `findMember`, which walks bases (`sema.cpp:1657-1665`), but lowering looks only at T's own members (`lower.cpp:1730-1735`). `Meta.member<Derived, A>("inheritedField")` type-checks and then **silently lowers to `null`** | reading |
| D3 | No top type (`sema.cpp:180-188`); `TypeRef::Kind` is Named/Tuple/Function (`ast.hpp:32`); no anonymous unions; declared unions emit on all four; a generic function is not a value (SPEC §6.4) | |
| D4 | Call arguments carry no names (`Expr::args` is positional), so `members<T, A>(inherited: true)` is not expressible; a separate intrinsic is | |
| D5 | Reachability prunes only the prelude (`reachability.hpp:5-15`); user members referenced by generated lambdas stay alive | |
| D6 | `super.m()` is refused by P40 D6 "because PHP's `parent::` differs" (`issue-73-library-grade/PLAN.md:326`; `sema.cpp:3889-3894`; fixtures `super_method.pg`, `super_value.pg`). The real gap is a missing IR shape: PHP spells `parent::m()`, and since PHP emulates properties as methods (`php:21` `"properties": "emulated"`), `parent::prop()` too | |
| D7 | `super.prop`: TS accessors live on the prototype (`typescript:1987,2049`), so `super.prop` read and write work; Python `@property` — `super().prop` reads, but **assignment through `super()` raises** (`super(C, C).prop.fset(self, v)` is the known spelling, confirmed in H6); zero-argument `super()` fails inside a lambda; PHP has no instance property setters | |
| D8 | Capabilities are a closed vocabulary (`backend.cpp:148-185`), marked in `capability.cpp:209-249`, refused only when a **configured** target declares them unsupported | |
| D9 | **Bug:** several constructors: the parser accepts any number, the #53 duplicate check covers methods only (`sema.cpp:1505`), and lowering **concatenates every constructor's parameters and body into one `init`** (`lower.cpp:838-855`). A silent miscompile | reading |
| D10 | Default parameters exist but must be constants (SPEC §5, "literal, `null`, enum case, folded float"); no named call arguments; member overloading refused (#53) | |
| D11 | `ctor_open_call*` refuse calling an overridable member, or leaking `this`, from a constructor of a class that can be subclassed (SPEC §4.4) | `tests/refusals/fixtures/ctor_open_call*.pg` |
| D12 | `.pg` has no access modifiers on members and no nested types (SPEC §11 has only a module-level `private` opt-out) | SPEC.md:1139 |
| D13 | **Bug:** `(Color)4` is not a cast. The parser reads `(Color)` as a parenthesized expression and `4` as a separate expression statement, and sema accepts a type name as a value. Every target miscompiles: C# `var c = Color; _ = 4;`, TS `const c = Color;`, Python `c = Color` then `4`, PHP `$c = $Color; 4;` | Debug-exe probe, decision round |
| D14 | **Bug:** `Color.Red \| Color.Blue` takes the user-operator path: TS looks `\|` up in its `opMethod` table and emits `Color.bor(Color.Red, Color.Blue)`, which fails at run time (an enum is a plain `number`). C#, Python and PHP emit `\|`. All four targets store an enum as a plain integer (C# a real `enum`) | `typescript:117` (`"\|": "bor"`), Debug-exe probe |
| D15 | **A match no arm fits behaves differently on each target.** C# appends `_ => throw new InvalidOperationException()`; TS throws `Error("non-exhaustive match")`; PHP's `match (true)` without a default throws `UnhandledMatchError`; Python's ternary chain renders the **last arm unconditionally** (the fold's `seed`), so it silently takes that arm. Unreachable until now, since every enum or union value is a declared case; D22's unchecked `(E)n` makes it reachable | `csharp:1023`, `typescript:1604`, `php:1951`, `python:3073-3105`, `backend_engine.cpp:120-125` |

## E. Leg 4: sequences and collections

| # | Finding | Evidence |
|---|---|---|
| E1 | `std.collections` today: `List` (`add`, `clear`, `removeAll`, `removeAt`, `count`), `IMapKey`, `Map` (`get`/`set`/`has`/`remove`/`keys`/`values`/`count`); `T[]` and `Iterable<T>` in the core prelude with no operations | `compiler.cpp:28-73,324-339` |
| E2 | A generic extension on `List<T>` with a lambda parameter already passes the four-target differential | `tests/conformance/programs/extension_generic.pg:9-22` |
| E3 | An extension may add its own type parameter, but `U` is not inferred from a lambda's return (H1); `List<T>` does not bind an `Iterable<T>` receiver, an extension on `T[]` works (H2) | H1, H2 |
| E4 | Native semantics diverge: C# `List.Sort` is **unstable** (LINQ `OrderBy`, JS ES2019, Python and PHP ≥ 8.0 `usort` are stable); LINQ `Sum` is **checked** (throws) while `.pg` `+` wraps (§3.C); `Select` is lazy, JS `map` eager; `FirstOrDefault` returns 0 for value types; an inconsistent comparer gives different results **and call counts** per target | MS docs (OrderBy stable, List.Sort unstable), ECMA-262, Python docs, php.net |
| E5 | `Map` binds C# `OrderedDictionary` (.NET 9+) so insertion order survives removals; `HashSet` has the same slot-reuse problem as `Dictionary` | `csharp:4074`, `issue-73-library-grade/ANALYSIS.md:374-376` |
| E6 | PHP renames user functions colliding with builtins (`map`, `filter`, `count`, `sort` → `_pg`); Python qualifies its own builtins via `import builtins` | `php:263-283`, `python:63` |
| E7 | `xs.count(pred)` clashes with the bound `List.count` property, and today the clash is a **silent miscompile** (H3) | H3 |
| E8 | The effective PHP floor is 8.0 (the manifest uses `str_contains`, `match`), undocumented | `php:282` |

## F. Leg 6: compiler and build at scale

| # | Finding | Evidence |
|---|---|---|
| F1 | Per root: one parse/check over the merged unit (O(closure)), one lowering (P41 D13), then per emitted file `crossModuleReferences(whole, origin)`, which rebuilds a whole-closure name index and owner/declaredIn maps — **O(files × decls) per root**, string-keyed; C# skips it (`linksWithoutImports`) | `compiler.cpp:1816-1818`, `reachability.cpp:37-59,433-470` |
| F2 | `ModuleSlice(whole, keep)` scans every decl vector per file: O(files × decls), cheap constant | `compiler.cpp:1819,1490-1510` |
| F3 | P41 D4's `producedModules` skips a module **after** `compile()` has parsed, checked, lowered and emitted the whole closure: N roots over a shared closure cost O(N × closure). The CLI already skips an input that another input imports (`main.cpp:1200`), so N counts the **top** modules, not every input | `main.cpp:665-670,1197-1206` |
| F4 | `loadImports` resolves and copies the source **before** the `visited` check: a module with K importers is read K times per root | `compiler.cpp:1025-1050` |
| F5 | The std core and lib prelude are re-lexed and re-parsed on every `compile()` | `compiler.cpp:1000-1030,1138` |
| F6 | LSP: full-text sync; every `didChange` re-analyzes every open document's whole closure, no debounce | `main.cpp:2016,2399-2406` |
| F7 | MSBuild: one stamp output (P28, deliberate), so touching one `.pg` re-transpiles the whole set in one CLI call; the CLI has no cache | `MintPlayer.Polyglot.MSBuild.targets:~205-241` |
| F8 | **Measured** (Debug CLI, TS, one root, depth-5 hierarchy, 5 imports/module, ~121 lines/module; `spikes/scale/`): 10 modules 5.6 s; **100 modules (12.1k lines) 30.9 s cold, 25.8 s no-change rebuild; 400 modules (48.6k lines) > 180 s** (killed). 4× the modules cost > 5.8× the time. **Release CLI on a CI runner (S10, after the investigation):** one top,
C# / TS: 100 modules 0.41 / 0.49 s, 400 modules 3.4 / 3.6 s, 800 modules 9.3 / 25.8 s; 50 tops at 800 modules
50 / 353 s. The ten-module Debug figure was Debug-build cost: the Release CLI builds ten modules in 40 ms (S11) | `spikes/scale/results.txt`, `spikes/scale/runner-results.txt` |
| F9 | Existing scale test: one generated ~1000-line module (`tests/conformance/gen-scale.ps1`) | |
| F10 | On `preludePerFile` targets (TS, Python, PHP) every emitted file carries its own copy of the prelude and of every std declaration it reaches: in a two-module probe both `a.ts` and `b.ts` contain `_pg_i32_parse` and the ~50-line prelude (PHP guards duplicates with `function_exists`). Harmless for helpers and tag-dispatched unions; for P42's std **classes** it would mean bundle bloat and one class identity per file | Debug-exe probe, decision round; PRD §3.9, D21 |

---

## G. Corrections to the issue's premises

1. **Request 4's premise is out of date.** PHP can spell base-member access (`parent::m()`, `parent::prop()`
   through property emulation, D6). What none of the targets but C#/TS spell natively is *assignment* through
   `super` (D7), and ACadSharp needs exactly that (A6).
2. **Request 7 holds for keys: dense handles make `number` keys ~5× faster to look up than `bigint`** (C7,
   corrected: the first reading used keys spread over 53 bits, which are heap numbers in V8, and called the gap
   ~1.3×). The arithmetic gap is not measured reliably yet (S7). And `u64` cannot be replaced wholesale: CRC64
   needs exact u64 (A11).
3. **Request 2 understated the fidelity problem.** No target's native codecs match .NET (B4, B5), and .NET's
   default is best-fit, not `?` (B2).
4. **Request 5 hides a miscompile.** Two constructors today silently merge (D9).
5. **Request 3 needs setters and a value type spanning ~45 member types** (A2, A4), which rules out a
   union synthesized per query (PRD §3.3).
6. **Request 8 is real today**: 400 modules already exceed 3 minutes on the Debug CLI (F8); the dominant
   term is per-file whole-closure work in the emitter (F1), not parsing.
7. **Not in the issue, needed:** hex text for handles (A10).
8. **Not in the issue, found in the decision round:** enum casts and enum `|` miscompile (D13, D14), and
   ACadSharp leans on both (A19); std code is copied into every emitted TS/Python/PHP file (F10); a match no arm
   fits diverges per target (D15), which D22 makes reachable.
9. **Found by slice 0:** two more silent miscompiles, an extension named like a receiver member (H3) and
   `b[i]` on an extern class (H4).

---

## H. Slice 0 spikes (S1–S9, 2026-11-29)

Run on the already-built `x64\Debug` CLI (sources at `50ab7a3`), Node 24.15, Chrome 158 (one dedicated Worker),
.NET 10.0.15, Python 3.13.3, PHP 8.5.8, MSVC 14.52 and 14.44. Sources, raw output and the full S7/S8 tables are
in `spikes/slice0/` (`README.md`). Hn is spike Sn.

| # | Finding | Evidence |
|---|---|---|
| H1 | An extension may declare its own type parameter, but `U` is **not inferred from a lambda's return type**, for an extension or a free generic function; explicit call type arguments are refused. With an annotated target (`let ys: List<string> = …`) it runs on all four | `slice0/s1/` |
| H2 | An extension on `Iterable<T>` binds neither `List<T>` nor `T[]` (`Iterable`, `List`, `Array` are unrelated extern classes); an extension on `T[]` runs on all four | `slice0/s2/` |
| H3 | **Bug:** an extension `count(pred)` next to the bound `List.count` property emits `xs.length` / `xs.Count` on all four targets: the argument is dropped and the extension never runs (prints 3, not 2). Sema resolves extensions **before** members (`sema.cpp:4728`), lowering checks `findBinding` **first** (`lower.cpp:1196-1199`). Without the extension `xs.count(5)` is a clear error, as is a user property called with arguments. User classes named `Set` and `Queue` run identically on all four; no manifest emits a global `Set` | `slice0/s3/` |
| H4 | **Bug:** an extern class may declare `constructor(n)`, `count` and `operator fn get/set`, and the templates validate, but `Index`/`IndexAssign` lowering (`lower.cpp:1276-1289`, `1355-1390`) consults only `indexerTypes_`, so TS/Python/PHP emit `b.get(i)` / `b.set(i, v)`. On TS that is `Uint8Array.prototype.set(source, offset)`: `b[0] = 2` does nothing, `b[0] = 7` on a 4-byte array throws. C# passes only because its user indexers are native `b[i]` | `slice0/s4/` (`emitted_s4a.ts`) |
| H5 | Hand-desugared `Meta.memberGroups` for `Line`, `Layer` (`TableEntry` an `IsEmpty` level) and the `DimensionLinear` chain, with a generic writer and reader, prints the same 24 lines on all four. `T` is inferred over `List<MetaGroup<T, A, V, C>>`. `throw` is a statement, so setters are block lambdas; a nullable-payload case cannot use a `null` sentinel | `slice0/s5/` |
| H6 | Python `super(C, C).p.fset(self, v)` reaches a property overridden one level up or defined two up; zero-argument `super()` in a lambda raises `RuntimeError`, the two-argument form works. PHP `parent::` works in a 3-level chain, a closure and an arrow function (only a `static function` closure fails, which no manifest emits) | `slice0/s6/` |
| H7 | Handle pattern, 1M entities, medians Node / Chrome Worker: `number` unchecked 1,206 / 650 ms, range-checked 1,201 / 498, `isSafeInteger`-checked 1,214 / 777, `bigint` 2,231 / 1,600, `bigint` + `asUintN` 2,522 / 1,648 (spread ±25 %). Byte loops over 16 MB: a checked `readU8` costs +35–41 % (Node) and ~1.4–3× (Chrome); a helper call matches an inline compare. Unchecked, `b[L]` reads `undefined` and an out-of-range write is dropped | `slice0/s7/` |
| H8 | All 41 pages pack to 369 KB of base64 (delta-coded decode runs + exact-encode exceptions + best-fit extras; cp950 76 KB is the largest, cp1252 1.9 KB). MSVC 14.44 rejects one literal over 16,380 bytes (C2026); adjacent pieces of ≤ 16,000 compile on 14.44 and 14.52 with every byte kept, and C1091 does not fire at 379 KB per TU. A 76 KB `.pg` literal passes every emitter and runtime. WHATWG `TextDecoder` knows 26 of the 41 pages (no DOS page, no Johab), maps `iso-8859-1` → windows-1252 and `iso-8859-9` → windows-1254; `TextEncoder` is UTF-8 only | `slice0/s8/` |
| H9 | `TextEncoding.Windows1252` decodes like .NET cp1252 (0 of 256 differ) and encodes like the replacement-fallback cp1252 encoder (0 of 63,488 BMP scalars differ); it differs from .NET's default best-fit encoder on 441 scalars. The DXF paths and `CadUtils` call `Encoding.GetEncoding` (best-fit); the fixed-1252 DWG paths call the hand table (`DwgWriter.cs:391`, `DwgFileHeaderWriterAC18.cs:335,374`, `DwgPreviewWriter.cs:19`, `DwgReader.cs:664,779`, `DwgSummaryInfoReader.cs:117`) | `slice0/s9/` |
