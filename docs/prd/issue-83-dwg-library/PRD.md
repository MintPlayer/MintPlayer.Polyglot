# P42 — Library-scale port support: bytes, encodings, member metadata, `super`, sequences, `i53`, 800-module builds (issue #83) — PRD

> **Status:** 📝 investigated, designed and **decided** (2026-11-29). D1–D20 were answered on #83 by the
> Mercator side and settled in a grilling round (Q1–Q8), which added D21–D23 (`PLAN.md` decision log). The
> Mercator review on PR #84 sharpened S7, the scale fixture and D21, and exposed the match divergence D22 now
> fixes. Slice 0 spikes S1–S9 ran 2026-11-29 (`spikes/slice0/README.md`); their outcomes are folded in below
> and in `PLAN.md`. S10–S12 (Release CLI on a runner) ran the same day (`PLAN.md` slice 0). Slices 1 and 1b
> are built; the rest is being built in `PLAN.md` order.
> **Issue:** [#83](https://github.com/MintPlayer/MintPlayer.Polyglot/issues/83).
> **Evidence:** `ANALYSIS.md` (six-agent investigation against `c58fbbf`; ACadSharp re-measured at
> `4ef6c6a`; spikes in `spikes/`).
> **Plan, spikes, tests, decision log:** `PLAN.md`.
> **Consumer:** Mercator (MintPlayer.Spark `apps/Mercator`) — a DWG/DXF library written in `.pg` following
> ACadSharp's structure, built into **C# and TS only**. The browser does all import and export on the TS build
> in a Web Worker, so TS speed and bundle size weigh most; the C# build serves conformance and batch conversion.
> Both must read the corpus (42 samples × 8 versions + public samples) to the same model and write it back
> identically.

## 1. Problem

The issue lists eight requests, measured against ACadSharp (852 files, 112k lines). The investigation confirms
the need for all eight. It also corrects four of their premises (`ANALYSIS.md` §G) and finds five existing
defects that a library this size would hit:

- **Blockers for the first DWG module:** no compact byte buffer or binary I/O (R1), no text encodings (R2), and
  no way to enumerate attributed members at transpile time (R3).
- **Expensive workarounds:** no `super.m()`/`super.prop` (R4, 253 sites); no stated constructor rule (R5,
  112 classes) — and today **two constructors silently merge into one** (`ANALYSIS.md` D9); no sequence
  operations, `Set` or `Queue` (R6); `bigint`-only 64-bit integers on TS (R7).
- **Scale (R8):** on the Debug CLI, a synthetic 400-module project already takes more than 3 minutes
  (`ANALYSIS.md` F8), because every emitted file rebuilds a whole-closure index (F1).
- **Found along the way:** `Meta.member<Derived, A>("inheritedField")` passes the checker and lowers to `null`
  (D2); std has no hex text, which DXF handles need (A10); `(Color)4` parses as `(Color)` plus a stray statement
  and `Color.Red | Color.Blue` calls a nonexistent `Color.bor` on TS (D13, D14); a match no arm fits throws three
  different errors on C#, TS and PHP and silently takes the last arm on Python (D15); and on TS, Python and PHP every
  emitted file carries its own copy of the std code it reaches (F10), which P42's std classes would turn into
  bundle bloat and split class identity.

## 2. Goals and non-goals

**Goals**
- G1. A `.pg` module can read and write a DWG/DXF byte stream with the same result on C# and TS (and on Python
  and PHP within their published caveats): a byte buffer with native block copies, little/big-endian reads and
  writes, float bit casts, hex text.
- G2. Text encodings that give **.NET's** results byte for byte on every target, decode and encode, for UTF-8,
  UTF-16LE, ASCII and the **42 code pages** ACadSharp maps that .NET supports; plus a per-character
  `canEncode`, so a writer can emit AutoCAD's `\U+XXXX` instead of a best-fit substitute.
- G3. One attribute declaration is the single source of truth for a DXF group-code map: the compiler turns it
  into a constant table of names, attribute values, getters and setters, per class or per inheritance level.
  Nothing resolves at run time.
- G4. `super.m()` and `super.prop` (read, and write where the target can spell it) work on every target that
  can spell them faithfully, and refuse loudly elsewhere.
- G5. The constructor rule is stated and enforced: one constructor per class, with the replacement pattern
  documented. The silent merge is gone.
- G6. Eager sequence operations, a stable sort, `Set<T>` and `Queue<T>`, with identical results, call order and
  call counts on all four targets.
- G7. A fast integer for handles and offsets on TS, without giving up exact `u64`.
- G8. The 800-module, 100k-line fixture transpiles cold in **≤ 60 s per target** on a CI runner, guarded by
  blocking CI legs.
- G9. Enums convert to and from integers and combine as flags, like C#, on every target.
- G10. A std class has one definition and one identity per output directory in TS, Python and PHP output.
- G11. Every new surface has conformance programs that run on all four targets, plus refusal and unit pins.

**Non-goals**
- Porting ACadSharp itself. This milestone delivers the language and std features; the DWG library lives in the
  consumer's repo.
- A per-module transpile cache, incremental MSBuild by subset (P28 stands), and LSP incremental analysis (F6:
  a separate issue, D18 — filed as #86).
- Lazy LINQ-style chains, nested types, partial classes, member hiding with `new`, access modifiers, member
  overloading, named arguments, checked enum conversion.
- ISO-8859-10: .NET has no table for it (`ANALYSIS.md` B10); ACadSharp falls back to its cp1252, and so does the
  library.
- Typed-array lowering of numeric `T[]` (D2 records the rejection).

## 3. Design

### 3.1 R1 — `Bytes`, `std.binary`, bit casts, hex text

**A dedicated `Bytes` type, not `u8[]` → `Uint8Array`** (D2). `T[]` and `List<T>` both erase to a JS array
on TS (`ANALYSIS.md` C1); making `u8[]` a `Uint8Array` would break every generic `T[]` function and needs a
binding that varies by type argument. `Bytes` is an `extern class` in a new `std.binary` module, bound as data:

| | C# | TS | Python | PHP |
|---|---|---|---|---|
| `Bytes` | `byte[]` | `Uint8Array` | `bytearray` | `\ArrayObject` of ints (reference semantics, P31) |

```pg
import { Bytes, BinaryReader, BinaryWriter } from "std.binary"

let b = Bytes(16)                  // zero-filled, fixed length
b[0] = (u8)0x41                    // indexer: operator fn get/set (SPEC §6.2; S4 → §3.11 fix)
let n = b.length                   // i32
let part = b.slice(2, 6)           // a copy of [start, end)
b.copyTo(dst, dstOffset, srcOffset, count)   // C# Buffer.BlockCopy, TS Uint8Array.set(subarray)
b.fill((u8)0)
let fromList = Bytes.fromList(xs)  // List<u8> <-> Bytes
```

The block operations (`copyTo`, `slice`, `fill`) bind natively on every target: DWG pages are decompressed into
fixed buffers and copied between them, so a per-byte `.pg` loop would be the hot path. No views (`Span`);
copies are fine. Every index or range out of bounds throws the same `Error` text on every target (the
`std.strings` rule, SPEC §8), so the TS binding checks bounds. The DWG bit reader reads the whole file byte by
byte through `b[i]`, on phones too, so the shape of that check was chosen from S7 and S7b: **an inline
compare** (`((i >>> 0) < b.length ? b[i]! : __pgByteOob())`) wherever the operands are simple, which in a
Chrome Worker costs about half what the helper call does (raw loop 41–51 ms against 101 ms; S7's own raw loop:
inline free, helper ~6×), and the helper call (`__pgByteAt(b, i)`) where an operand is computed, so it is
evaluated once. The binding spells both, with the inline one as its `"simple"` form. `BinaryReader`'s
multi-byte reads take the per-width native path (TS `DataView`), one native check per value. Unchecked would be
a silent miscompile: `b[L]` reads `undefined` and a write past the end is dropped.

`b[i]` on an extern class needs a Core fix first (S4): today `Index`/`IndexAssign` lowering ignores an extern
class's bound `get`/`set` templates and emits the user-indexer spelling `b.get(i)`/`b.set(i, v)` on TS, Python
and PHP. On TS that is `Uint8Array.prototype.set(source, offset)`, so `b[0] = 2` silently does nothing (§3.11).

**`BinaryReader` / `BinaryWriter` are written once in `.pg`** (D3), over `Bytes`, the way `i32.parse` is
written once over one native primitive (`ANALYSIS.md` C5). The integer assembly uses the existing per-target
masking, so it is identical by construction:

```pg
let r = BinaryReader(b)            // position 0
r.readU8(); r.readI16(); r.readU32(); r.readI64(); r.readF64()      // little-endian
r.readU16BE(); r.readI32BE(); r.readU64BE()                          // big-endian (ACadSharp uses 8)
r.readBytes(n); r.length; r.remaining
r.position = sectionOffset         // settable: DWG section locators jump around
// a read past the end throws the same Error text on every target

let w = BinaryWriter()             // growable (doubling)
w.writeU32(x); w.writeF64(d); w.writeBytes(b)
w.position = sizeSlot              // back-patch: section sizes and the page map follow their content
let out = w.toBytes()              // copy of [0, length)
```

Only a few things bind per target: the `Bytes` primitives and the float bit casts. A per-width native fast path
(`DataView`, `BinaryPrimitives`) may come later for TS/C#, with the `.pg` body as the reference. The DWG bit
reader stays library code.

**Bit casts** (D4), on the scalar `extern class` blocks that already carry `__pgParse`:

```pg
f64.toBits(x): i64      f64.fromBits(b: i64): f64
f32.toBits(x): i32      f32.fromBits(b: i32): f32
```

Signed results, as the issue proposes: a negative double's bits are a negative `i64`, which PHP can hold, where
a `u64` above 2⁶³ cannot (`ANALYSIS.md` C3, C9). Exact for ±0, ±∞ and subnormals. NaN payloads and the sign of
a computed NaN are unspecified: a new SPEC §9 / §3.D row.

**Hex text** (D5; not in the issue, needed by DXF handles, `ANALYSIS.md` A10): `x.toHex(minWidth: i32 = 0):
string` on every integer scalar — two's complement at the type's width, uppercase, no leading zeros beyond
`minWidth` (default: .NET's `ToString("X")`, which DXF group code 5 uses; `minWidth` zero-pads class ids and
GUID text, since `std.strings` has no `padStart`). `T.parseHex(s): T` / `T.tryParseHex(s): T?` use one strict
grammar `[0-9A-Fa-f]+` checked in `.pg`, the same discipline as `i32.parse` (SPEC §3).

**File bytes:** `std.io` gains `readBytes(path): Bytes` and `writeBytes(path, Bytes)` (`expect`/`actual`,
like `readText`). The DWG library itself takes `Bytes`, so it works in a Web Worker without a file system.

**Settled while building slice 2 (2026-11-29)** — the itemized list is `PLAN.md` slice 2; the user-visible rules are
SPEC §3 (hex, bit casts), §8 (std.binary), §9 (NaN payload, PHP u64 bit pattern) and §11:

- Three points differ from the design above, each forced by a target:
  - `position` is a plain field that the next read validates, not a setter that throws (PHP has no property
    setters).
  - TS multi-byte reads assemble bytes and use one scratch `DataView`, not a `DataView` per read.
  - A missing std binding is refused **per use**, not at plugin load (T1.11): no load-time check covers std
    keys.
- The index and length errors use **.NET's own texts**, so C# keeps the native `byte[]` with no helper.
- Bodied extern **instance** methods became a Core capability (`copyTo`, `slice`, `toHex` are `.pg` guards over
  unchecked `__pg…` primitives), the counterpart of slice 1b's bodied statics.
- `std.io` now links `std.binary`, so its three names share every std.io program's namespace. A linked-only std
  module gets no output file.

### 3.2 R2 — `std.encoding`: .NET-exact tables, written once

**No native codecs on any target** (D6). Node's `TextDecoder` differs from .NET on 8.4k–23.8k DBCS pairs per
page and has no encoder; Python and PHP differ too (`ANALYSIS.md` B4, B5). S8 adds: WHATWG `TextDecoder` (Node
and every browser) knows only 26 of the 41 pages (no DOS page, no Johab) and maps `iso-8859-1` to windows-1252,
and `TextEncoder` is UTF-8 only, so a browser has no legacy encoder at all. Installing codecs in a CI container
would not reach a user's browser or change these mappings. So every target runs one `.pg` algorithm over
generated tables:

- The **algorithm** (UTF-8, UTF-16LE, ASCII, single-byte and DBCS decoders and encoders, best-fit, the
  invalid-pair rule, `canEncode`) lives in an embedded `std.encoding` module.
- The **tables** are generated from .NET 10's own behaviour (the LTS that CI pins; .NET 11 produces identical
  tables, `ANALYSIS.md` B11) by a checked-in script (`scripts/gen-encoding-tables.ps1` driving a small `dotnet`
  program). Each page is a string constant (base64 of a run-length-packed table) unpacked once at first use.
  String constants keep the AST tiny and compile fast in all four target compilers. They go into a
  **generated** Core source file (`std_encoding_tables.cpp`), registered next to the std modules, so
  `compiler.cpp` stays readable. Format (S8): per page one base64 string of the decode table as delta-coded
  runs, then the exact-encode exceptions and the best-fit extras: 369 KB for all 41 pages, 1.9 KB for cp1252,
  76 KB for cp950 (the largest). MSVC 14.44 rejects a single literal over 16,380 bytes (C2026), so each page
  module's source is emitted as adjacent escaped-literal pieces of at most 16,000 chars; C1091 does not fire. A
  76 KB `.pg` string literal passes the lexer, the four emitters and the four runtimes.
- **42 pages** (D20): Windows 874, 932, 936, 949, 950, 1250–1258; DOS 437, 720, 737, 775, 850, 852, 855, 857,
  860, 861, 863, 864, 865, 866, 869; ISO-8859-1 to -9, -13 and -15; Mac Roman (10000); Johab (1361). That is
  every page in ACadSharp's `$DWGCODEPAGE` map that .NET supports. ISO-8859-10 is the one .NET lacks (B10).
  Mac Roman is the DWG header's code-page index 23 (`CadUtils._pageCodes` → `CodePage.Macintosh`, 10000); it
  was added after the slice 3 review. ACadSharp's DXF name map sends `"mac-roman"` to `CodePage.Xmacromanian`
  (10010, x-mac-romanian), which we read as an ACadSharp bug. A port's own name map sends it to 10000, so
  10010 is not shipped.
- **Each page is its own module** (`std.encoding.cp932`, …), importing only `std.encoding` and never another
  page (D7). Under D21 each module is emitted as its own file on TS, so a browser loads a drawing's code page on
  demand with a dynamic `import()`, and a 1252 drawing never downloads the CJK tables.
- The **semantics are .NET's** (`ANALYSIS.md` B2, B3, B6): best-fit encode by default with a strict `'?'`
  option; an invalid DBCS pair consumes both bytes and yields one page-specific substitute (U+30FB on 932,
  `?` elsewhere); C1/PUA single-byte decodes; maximal-subpart U+FFFD for UTF-8; no BOM stripping in `decode`
  (a separate `skipBom`); UTF-16LE odd trailing byte → U+FFFD. The table header records the .NET version.
- **`canEncode(codePoint: i32): bool`** (D6) is true when the code point has an exact encoding — best-fit
  substitutions do not count. Astral code points are false on every code page; lone surrogates are false
  everywhere; UTF-8 and UTF-16LE are true for every scalar value. Pre-R2007 DWG/DXF writes a character its
  code page cannot hold as `\U+XXXX`; the writer finds those with `canEncode` and encodes the runs between.

```pg
import { Encoding } from "std.encoding"
import { codePage } from "std.encoding.codepages"   // the 42-page dispatcher (D7; imports every page)

let utf8 = Encoding.utf8()
let s = utf8.decode(bytes)                     // also decodeRange(bytes, offset, count) for fixed-width fields
let back = utf8.encode(s)
let ansi = codePage(dwgCodePage) ?? codePage(1252)!    // the file's $DWGCODEPAGE, at run time
if !ansi.canEncode(0x0151) { /* write "\U+0151" */ }
let strict = ansi.withReplacementFallback()    // '?' instead of best-fit
```

ACadSharp's hand-written `TextEncoding.Windows1252` (used on the fixed-1252 DWG paths) is exactly
`codePage(1252)!.withReplacementFallback()`: S9 compared all 256 decodes and 63,488 BMP encodes and found no
difference, so the port needs no table of its own (B9 closed).

The dispatcher statically imports all 42 pages, so a browser build that wants on-demand loading skips it and
imports one page module per drawing. The `$DWGCODEPAGE` name map (`ansi_1252` → 1252, fallback 1252) is
library data, not std.

**Fidelity check (the oracle problem).** All four targets run the same `.pg` tables, so a plain differential
run proves agreement but not .NET fidelity. The generator also writes the conformance goldens from **native
.NET** (`System.Text.Encoding`): full sweeps hashed (FNV over code points / bytes) plus explicit edge vectors;
`canEncode` goldens come from .NET's replacement-fallback encoder (encodable = does not come out as `?`, or is
`?`). The C# leg then checks the `.pg` algorithm against real .NET, and TS/Python/PHP against the C# leg.

**Settled while building slice 3 (2026-11-30).** The itemized list is in `PLAN.md` slice 3, and the
user-visible rules are in SPEC §8 (std.encoding) and §11.

- **`withReplacementFallback()` affects encoding only.** .NET's replacement-fallback decoder differs from its
  default decoder on some cp932 and cp950 pairs, and the std decoder stays the default one.
- **The astral `??` is page data**, not code: there is one flag bit per encoder, so a .NET change shows up as
  a regenerated table.
- **The generated sources are escaped literals**, not raw ones, so a CRLF checkout cannot change a module's
  text.
- **The only target code is two codec primitives:** a string from code points, and a string's UTF-16 units.

### 3.3 R3 — `Meta.members<T, A, V>()`: a constant table with typed getters and setters

The issue proposes entries `{ name, attr, get: (T) => V, set }`. `.pg` has no top type and no anonymous
unions (`ANALYSIS.md` D3), so `V` is a **union the library declares once** (D8, option F), and one converter
serves every class:

```pg
attribute DxfCodeValue(codes: i32[], ref: DxfReferenceType = DxfReferenceType.None)
union DxfValue { F64(f: f64), I32(n: i32), I16(n: i16), Bool(b: bool), Str(s: string), Xyz(p: XYZ), Xy(p: XY),
                 Color(c: Color), Obj(o: CadObject?) }

let lineMap = Meta.members<Line, DxfCodeValue, DxfValue>()
// List<MetaMember<Line, DxfCodeValue, DxfValue>>, in declaration order
for m in lineMap {
  print("${m.name} ${m.attr.codes[0]}")
  let v = m.get(line)                        // F64(0.25)
  let set = m.set                            // null for read-only members
  if set != null { set!(line, F64(1.0)) }    // a wrong case throws
}
```

The desugared setters are **block lambdas** (S5): `throw` is a statement, not an expression, so a setter
extracts the payload through a nullable `match`, then throws at statement level. A case with a **nullable
payload** (`Obj(o: CadObject?)`) cannot use `null` as the no-match sentinel, so its setter tests the case
first.

**Matching a member to a case of `V`** (D8, settled in the grilling):
- A case whose payload type **equals** the member's type wins.
- Otherwise the member matches the **single** case whose payload is a class the member's type extends; the
  setter downcasts with a checked `as` and throws one `Error` text on a wrong subtype. Zero or several such
  cases is a compile error naming the member.
- **Nullability must match** (a `Layer?` member needs a `CadObject?` case).
- Scalars and generic types (`List<Vertex>`; `List` is invariant) match exactly only.
- An **enum** matches the `i32` case: the getter is `(i32)e`, the setter the unchecked `(E)n` (D22). One case
  serves ACadSharp's ~35 enum types.
- An interface-typed member matches only exactly when a configured target lacks `interfaces:runtimeIdentity`
  (the downcast is impossible there).

`MetaMember<T, A, V>` (`name`, `attr`, `get`, `set`) and `MetaGroup<T, A, V, C>` are generic classes written in
`.pg` in a `std.meta` module, which the desugaring reaches without a user import and which D21 emits once. The
compiler synthesizes no declarations: the intrinsic desugars **in sema, to ordinary AST** (a list literal of
`MetaMember(…)` constructions with lambdas), so lambda lowering, capture, PHP's property-as-method stamping and
the block-lambda capability all apply unchanged. The result is a pure function of `T`'s declarations, so P41's
per-module determinism holds.

Rejected: a union **synthesized per query** (the union differs per `T`, so the library cannot write one converter
for ~45 member types, `ANALYSIS.md` A2); a new top type (a scope-line move toward reflection); one list per member
type (loses the declaration order); a visitor (`Meta.forEachMember`, no stored table — the runner-up). Spike S5
hand-desugared `Line`, `Layer` and the `DimensionLinear` chain, with a generic writer and reader, and printed
the same 24 lines on all four targets: the ergonomics hold.

**Inherited walk** (D9): `Meta.memberGroups<T, A, V, C>(): List<MetaGroup<T, A, V, C>>`, a separate intrinsic
because the result type differs and call arguments carry no names (D4). One group per class in `T`'s chain,
**base first**, each `{ typeName, classAttr: C?, members }`:
- `classAttr` is the **whole** attribute value of that level's class (`[DxfSubClass]` carries `ClassName` and
  `IsEmpty`), or `null` on a level without `C`.
- **Every level arrives**, empty ones and marker-less ones included, in a fixed order. ACadSharp's rules — an
  `IsEmpty` level folds its members into the next more-derived level's map, a marker-less level's members are
  ignored, the root `CadObject` level goes into the top map — are library rules applied over the groups. The
  per-level maps feed the DXF **reader** (a group-code-100 marker selects that level's map, `ANALYSIS.md` A3).
- Extern bases are skipped; generic bases are refused in v1.

The 251 `[CadSystemVariable]` header entries use the plain form. A caller with no class marker is not supported
by the four-argument form; a three-argument form can be added later without breaking anything.

**Bug fix** (D10): `Meta.member` checks members with the base-walking lookup but lowers with the exact one.
SPEC §4.7 says queries are exact-type, so sema switches to the exact lookup and refuses an inherited member with
a message that points at `memberGroups`.

M6 is untouched: the type arguments stay concrete, names are generated by the compiler, and nothing resolves at
run time.

**Settled while building slice 4 (2026-11-30).** The itemized list is in `PLAN.md` slice 4, and the user-visible
rules are in SPEC §4.7 ("Member tables").

- **`std.meta` is linked on demand.** It is linked only when a table appears, so a program without one emits
  nothing new.
- **The rewrite is typed like user code**, with no model recording. It is marked `synthesized`, so the D16 scope
  check judges only the spelled type arguments, and the reserved-name check skips the compiler's `_pg_` locals.
- **More refusals:** static, private and method members carrying `A`, a generic `T` or `V`, a nullable enum
  member, and several exact cases.
- **The interface rule is met by the capability pass.** A settable subtype-fit interface member's setter uses
  `as I`, which needs `interfaces:runtimeIdentity` (TS refuses it). A read-only one needs no test and passes.
- **Python hoists block lambdas at every body node** (a pre-existing gap the tables exposed). A table in a
  module `let` printed an empty Python lambda, because the hoist pass walked statement lists only. Global and
  static-field initializers now hoist into a `__pg_init()` helper; expression-bodied members that hoist become
  block bodies; and a constructor's base-call arguments, field initializers and `init` body share one counter.

### 3.4 R4 — `super.m()` and `super.prop`

P40 D6 refused base-member access "because PHP's `parent::` differs". PHP does spell it (`ANALYSIS.md` D6).
The missing piece was an IR shape:

- **IR:** a `SuperRef` receiver on `MethodCall` and `Member`, carrying the class whose base is meant. Each
  manifest spells it as data (`superCall` / `superMember` / `superMemberSet` templates); the Core compares no
  target names.
- **Spellings:**

| | C# | TS | Python | PHP |
|---|---|---|---|---|
| `super.m(a)` | `base.M(a)` | `super.m(a)` | `super(C, self).m(a)` (explicit form: works inside lambdas) | `parent::m($a)` |
| `super.p` (read) | `base.P` | `super.p` | `super(C, self).p` | `parent::p()` (properties are emulated methods) |
| `super.p = v` | `base.P = v` | `super.p = v` | `super(C, C).p.fset(self, v)` (spike S6) | PHP's existing property-setter stance applies |

- **No gate** (D11, S6): the Python setter form reaches the property whether it is overridden one level up or
  defined two levels up, and PHP's `parent::` works in a 3-level chain, a closure and an arrow function, so
  `super.p = v` is supported on all four targets. Python always spells the two-argument `super(C, …)`:
  zero-argument `super()` raises `RuntimeError` inside a lambda.
- **Still refused:** bare `super` as a value (`super_value.pg` stays); `super` in a static member; `super` to
  an abstract member (C# CS0205); a member found nowhere in the base chain; `super.field` on a stored field
  (an inherited field reads through `this`; TS `super.field` would read `undefined`).

**Settled while building slice 5 (2026-11-30).** The itemized list is in `PLAN.md` slice 5, and the user-visible
rules are in SPEC §4.4 ("Base-member access through `super`") and §6.2 (property overrides).

- **The IR shape is a marked `this`**, `ir::This{isSuper, enclosingClass}`, not a separate `SuperRef` node.
  It is the same object, so the passes that treat `this` as stable stay right without change. The rule keys are
  `SuperCall`, `SuperMember` and `SuperMemberSet` (the last paired with `propertySetters`). A manifest without
  the first two fails to load, so it can never print `this.` for a base access.
- **Computed properties gained `open`/`override`**, which the `super.p` examples need. An override keeps the
  type and the accessor set.
- **Also refused:** a `private` base member, `super?.`, `super` in an operator, a member of an extern base, and
  `super.p ??= v`.
- **The construction rule (P40 r5) follows `super` bodies** instead of refusing them, because the dispatch is
  static.
- **A pre-existing PHP bug was fixed.** An inherited computed property was read as a field (`$sub->p`). Lowering
  now looks a property up through the base chain.

### 3.5 R5 — one constructor per class

- **Rule** (D12): a class or record declares at most one `constructor`. A second one is a declaration-site
  error naming both lines, with the fix in the message. This replaces today's silent merge.
- **Documented pattern:** default parameters (constants only; an object default is `T? = null` plus `??` in the
  body) cover the 86 prefix chains; a named `static fn` factory covers the 21 same-arity overloads (ACadSharp
  `ANALYSIS.md` A8). SPEC §4.2 and both `for-*-devs.md` guides get the rule and an example.
- **Rejected:** lowering N constructors into one target constructor plus factories. It breaks `let`-field
  initialization and `super(…)` into a chosen base constructor, and same-arity overloads cannot be dispatched
  faithfully on TS/Python/PHP.

```pg
class Line : Entity {
  var start: XYZ
  var end: XYZ
  constructor(start: XYZ? = null, end: XYZ? = null) {
    super()
    this.start = start ?? XYZ.zero
    this.end = end ?? XYZ.zero
  }
  static fn fromPoints(a: XY, b: XY): Line => Line(XYZ(a.x, a.y, 0.0), XYZ(b.x, b.y, 0.0))
}
```

### 3.6 R6 — `std.sequences`, `Set<T>`, `Queue<T>`: written once in `.pg`

- **Pure `.pg`, eager, returning a `List`** (D13). Native bindings would bring four semantics: an unstable C#
  `List.Sort`, a checked LINQ `Sum` against `.pg`'s wrapping `+`, lazy `Select`, `FirstOrDefault` returning 0
  (`ANALYSIS.md` E4). Written once, the order and number of lambda calls are identical everywhere. The pattern
  is already proven (`extension_generic.pg`).
- **v1 surface on `List<T>` and `T[]`** (S2: an `Iterable<T>` extension binds neither, so Iterable receivers
  stay out of v1): `map<U>`, `mapNotNull<U>(f: (T)
  => U?)`, `filter`, `any`, `all`, `firstOrNull`, `lastOrNull`, `countWhere` (not `count(pred)`: it clashes with
  the `count` property, E7; S3 showed the clash is today a silent miscompile, §3.11), `contains`, `fold`,
  `sum` / `min` / `max` per numeric type,
  `sortWith(cmp)` (a stable merge sort returning a new list; the comparer returns a negative, zero or positive
  `i32`), `toList`, `toArray`.
  - `mapNotNull` replaces `OfType<T>`/`Cast<T>` (18 + 4 uses), which cannot be generic on TS because there is
    no runtime `T`: `items.mapNotNull(x => x as Line)` does the type test and the cast in one pass.
  - Deferred; the port writes loops: `flatMap`, `distinct`, `groupBy`, `toMap`, `skip`/`take`, `reverse`.
- **`Set<T: IMapKey>`** (D14): a `.pg` class over `Map<T, bool>`, inheriting `Map`'s pinned insertion order
  (C# `OrderedDictionary`), its key restriction and PHP's key-prefix handling. `add(x): bool`, `has`,
  `remove(x): bool`, `clear`, `count`, `toList()`.
- **`Queue<T>`**: a `.pg` class over `List<T>` with a head index and compaction (amortised O(1); TS has no
  native queue). `enqueue`, `dequeue(): T?`, `peek(): T?`, `count`, `isEmpty`, `clear`, `toList()`.
- Named **`Set`** and **`Queue`** (S3: user classes with these names run identically on all four targets, and
  no manifest emits a global `Set`). Both live in `std.collections`, emitted once per D21.
- **`map<U>` needs lambda-return inference** (S1): today `U` is not bound from a lambda's return type, for an
  extension or a free generic function, and explicit call type arguments are refused, so `xs.map(x => "${x}")`
  fails unless the result is annotated. Sema gains the general rule (bind a type parameter from a lambda body's
  type), not a `map`-specific one.

#### Settled while building slice 6

- **Extension specialization.** `sum`, `min` and `max` cannot be one generic body: C# has no `+` or `<` on a type
  parameter, and one body cannot choose each numeric type's §3.C wrap on TS, Python and PHP. So an extension may
  name a concrete receiver (`extension fn List<i32>.sum(): i32`) beside the generic one. Its key is the receiver's
  spelling when the receiver has concrete type arguments, and the type's name otherwise. A call tries its
  receiver's spelling first, then the name (C# overload resolution prefers `this List<int>` the same way). Two
  declarations with one key still collide. The emitted name carries the spelling: std guards are
  `_pg_List_i32__sum` and `_pg_Array_i32__sum`; a user extension that is a free function on TS/Python/PHP is
  `describe$List_i32` (Python `describe__List_i32`); C# keeps the plain name, since its extension methods
  overload. This replaces the earlier "one generic extension per receiver" bullet (PR #84,
  issuecomment-7266509870).
- **The numeric edges are loops, not built-ins** (PR #84 review):
  - `sum` adds left to right and wraps like the element type's `+`. LINQ's `Sum` is checked, and Python 3.12's
    `sum()` compensates float error (Neumaier), so neither is used.
  - On `f32`/`f64`, `min`/`max` return the first NaN they meet (NaN propagates, as JS `Math.min` does; LINQ,
    Python and PHP each follow another rule).
  - On an empty sequence, `min`/`max` throw `Error("min: the sequence is empty")` (or `max:`).
    **`minOrNull()`/`maxOrNull()`** were added: they return `T?` and `null` when empty.
- **`firstOrNull(pred)` and `lastOrNull(pred)` take a predicate.** `lastOrNull` tests from the end.
- **`contains` exists only on the scalars** (numeric, `string`, `bool`, `char`), whose `==` agrees on every
  target. `==` on a type parameter has no faithful form (C# has none on an unconstrained `T`; TS compares a
  record by reference where the others compare structurally). For other element types,
  `xs.any((y) => y == x)` spells the comparison at a concrete type. `Set` keys are bounded by `IMapKey`, and PHP
  `==` is emitted as `===`, so `Set` agrees too. A user generic body comparing two `T` values with `==` is a
  pre-existing gap, listed in SPEC, not refused here.
- **Arithmetic, bitwise and ordering operators on a type parameter are refused** at the `.pg` line (before: C#
  CS0019, and TS printed the operator without the wrap). That covers every path to one: the binary operators,
  unary `-` and `~` (C# CS0023), and compound assignment (`s += x` with `s: T` is the binary `s + x`) (PR #84
  review).
- **A user extension's free name is claimed like a std guard's.** The receiver's spelling as an identifier is not
  injective (`List<A_B>` and `List<A<B>>` are both `List_A_B`), so two specializations can meet on one free
  name: a duplicate function on TS, a silent rebinding on Python. That is refused at the `.pg` line, naming both
  declarations (PR #84 review).
- **`toArray()` is a per-target binding**; the language has no sized array construction.
- **Lambda-return inference covers block lambdas**: the agreed type of the `return` statements, made nullable by
  a `return null`.
- **std.collections now emits a file** on TS, Python and PHP wherever it is imported or linked (§3.9). A user
  type named `Set` or `Queue` collides with them in the closure's shared namespace when std.collections is
  imported; a lib-linked std.collections still yields to a user declaration of the same name. **Yielding is
  transitive:** a lib declaration that mentions a shadowed lib type drops with it (a user `record List` takes
  the lib `Set` and `Queue` along, which are built over `List`), so the lib never refers to the user's type by
  accident. An explicitly imported std type does not shadow.
- **A generic extension's own type parameters bind from its other arguments** before a lambda argument is typed:
  `xs.fold(0, (acc, x) => acc + x)` types `acc` as `i32` from `initial`. One still unbound is bound by the
  lambda's result (`map<U>`) and is never written into a lambda parameter.

### 3.7 R7 — keep exact `i64`/`u64`; add a checked `i53`

- **`i64`/`u64` stay `bigint` on TS** (D15). The AC21 CRC64 needs exact u64 with constants above 2⁵³
  (`ANALYSIS.md` A11).
- **Why `i53` matters for keys:** DWG handles are allocated upward from `$HANDSEED`, so they stay small and dense
  (a 1M-entity drawing stays below about 2²¹). As `number`s they are V8 small integers, and `Map` lookups run
  about 5× faster than with `bigint` keys (C7, corrected after the Mercator review).
- **The two-word `Long` from SPEC §9 is rejected and the row removed:** every operator becomes a call, and Map
  keys by identity break (C8).
- **New scalar `i53`** (the issue's option b): a plain `number` on TS, `long` on C#, `int` on Python and PHP.
  Range ±(2⁵³−1). Every arithmetic result is checked and **throws the same `Error` on every target** outside
  the range — not a relaxation, a new faithful type (a SPEC §3/§9 row). It is exact on PHP too, the one
  64-bit-ish type that is.
  - **v1 operations:** `+ - * / %`, comparisons, unary `-`, `++`/`--`, casts (`(i53)u64` checks; `i32`→`i53`
    and `i53`→`i64` widen implicitly), `parse`/`parseHex`/`toHex`, and `Map`/`Set` keys (`IMapKey`).
  - **Bitwise operators and shifts are refused on `i53` in v1:** handles are assembled as `h * 256 + b`, and on
    JS numbers bit operations would need hi/lo shims. The message says to cast to `i64`/`u64`.
- **Manifest data:** a `scalarType` per target plus a `checkInt53` template per target (TS: a range compare
  against ±(2⁵³−1); the operands are integers already, so `Number.isSafeInteger`'s integrality test is
  redundant, and S7 measured it at +20 % in Chrome where the range compare costs nothing measurable). The Core
  gains a numeric kind with width 53 and a `checked` flag — data, not a target branch.
- **Spike S7 measures Mercator's pattern** before the type is built, in a browser Worker and in Node: assemble a
  handle from up to 8 bytes as `h * 256 + b`, add or subtract an offset (`DwgStreamReaderBase.cs:985-1001`),
  and a `Map` get and set, several times per entity over 1M entities. The `Map` is keyed with dense handles
  (1..N) plus a few above 2³⁰, so V8's slow path is covered too. Every case runs at least ~200 ms and consumes
  its result (the existing 1M addition lines finish in 1–4 ms and prove nothing). If the gain is marginal, R7
  drops out of P42 (D15's own exit; the PR is not split).
- **S7 result: R7 stays.** Medians per 1M-entity run: unchecked `number` 1,206 ms (Node) / 650 ms (Chrome
  Worker), range-checked `number` 1,201 / 498, `bigint` 2,231 / 1,600, `bigint` + `asUintN(64)` 2,522 / 1,648.
  Run-to-run spread is about ±25 %, so the checked and unchecked `number` rows are equal within noise, and
  `bigint` costs ~2× (Node) to ~2.5× (Chrome).

#### Settled while building slice 7

- **`spec.checkInt` replaces the `checkInt53` template.** It is a map keyed by the checked type's name, each entry
  a `template` holding `$x` and the preludes it `requires`. The existing `fn wrap` builtin consults it: a type with
  an entry takes its check, every other integer takes its `wrapInt` row. So the plugins' arithmetic arms did not
  change shape, and a later checked type is one more key. The loader refuses a plugin that lacks an entry for a
  checked type, an entry without `$x` or with an undeclared prelude, and a type with both rows (anti-silent-drop).
- **No `++`/`--` and no `toString`**: the language has neither (the v1 list above named them by mistake). Compound
  assignment covers the step, and on `i53` it always expands so the check applies; interpolation stringifies.
- **Only what can leave the range is checked.** TS checks every `+ - * / %` and negation (its `/` is `Math.trunc`,
  and a `NaN` fails the check). C# checks `+`/`-` and routes `*` through a helper that does `checked(a * b)`; its
  `/`, `%` and negation cannot leave ±(2⁵³−1) from in-range operands, so they print plain. Python and PHP check
  `+ - * / %` through the same arm as the other integers. The thrown text is .NET's overflow message everywhere.
- **Division by zero is not portable** on `i53`, as on the other integers (SPEC §9).
- **Casts into `i53`** check from `i64`, from `u64` (a separate helper on C# and PHP, because PHP holds a large
  `u64` as its negative bit pattern) and from `f64` (NaN, infinities and values at or past ±2⁵³ throw; the rest
  truncate). `i53` → `f64` widens implicitly; it is exact.
- **Hex text on `i53` is 64-bit two's complement**, the same as `i64` and .NET `long.ToString("X")`.
- **A pre-existing miscompile fixed:** `(u64)` of a negative narrower integer did not wrap on TS and Python.

### 3.8 R8 — 800-module builds

The CLI already compiles only the inputs no other input imports (`main.cpp:1200`), so Mercator's
whole-library build compiles the top modules, not 800 roots. The remaining cost is in each compile. Principled
fixes, in order of measured weight (`ANALYSIS.md` F1–F5):

1. **Hoist the closure-wide facts out of the per-file loop.** `crossModuleReferences` gets one index and one
   owner/declaredIn map per root, computed with the other whole-module facts (`compiler.cpp:1736-1798`). Per
   file it only walks that file's declarations. O(files × decls) → O(decls).
2. **`ModuleSlice` by origin bucket:** decls are bucketed once by `originModule`, not rescanned per file.
3. **`loadImports` checks `visited` before resolving and reading**: one read per module per root.
4. **Parse the std core, std modules and lib prelude once per process** and share the immutable ASTs (or a
   cheap clone) across compiles, roots and LSP analyses.
5. **Many tops** (D16): N top modules over a shared closure cost O(N × closure) front-end work (F3). A
   per-process parse cache keyed by canonical path + content hash keeps P41 D4's per-root compiles and needs no
   semantic change.
6. **Guard** (D17): `tests/scale/gen-scale-project.ps1` (a generated fixture, nothing committed but the
   generator: depth-5 hierarchies, ~5 imports per module, a few 5–10k-line modules, a single-top and a 50-top
   variant) and `tests/scale/run-scale.ps1`. The fixture exercises what P42 adds to each build, not only classes
   and functions: a third of the modules declare attributed members with enum-flag arguments
   (`[DxfCodeValue(…, DxfReferenceType.Handle | DxfReferenceType.Optional)]`) and make one `memberGroups` call,
   and import `std.binary` and `std.encoding`. Otherwise the gate could pass while the real library (1,234
   `[DxfCodeValue]`, 161 `[DxfSubClass]`, 42 flags enums) misses it. Two parallel `ci.yml` legs, `scale / typescript` and
   `scale / csharp`, on the build artifact under `timeout-minutes: 5`: each builds the 800-module fixture cold
   and **fails above 60 s**, and runs N = 400 to assert t(800)/t(400) ≤ 2.3 (linear is 2.0). **Blocking from
   P42's own PR on.** Acceptance: the PR's runs show ≤ 30 s per target (2× headroom for runner noise); a
   shortfall goes back to the maintainer (more scale work here, or a looser number), never a silent loosening.
   Spike S10 measured the Release baseline on a CI runner (`PLAN.md` slice 0): 800 modules, one top, take
   9.3 s (C#) and 25.8 s (TS), but t(800)/t(400) is 2.7 and 7.2, and 50 tops take 50 s and 353 s. The profile
   ranks fix 1 first on TS and adds one CLI fix: recording each emitted file re-canonicalizes every file
   recorded before it (O(files²) `weakly_canonical` calls, half of C#'s time at N = 400).

MSBuild stays all-or-nothing (P28's correctness argument stands; Nx skips the unchanged case); the CLI gets fast
instead. LSP incremental analysis becomes a separate issue (D18): #86.

#### Settled while building slice 8

- **The per-root facts are one `ClosureIndex`** (`reachability.hpp`). It is built lazily, once per root, on the
  first file that needs import statements. A target that links without imports (C#) never builds it. Per file,
  `crossModuleReferences` walks only that file's declaration slots. Two rules keep the bytes unchanged:
  - a name a file declares itself never resolves to another module;
  - an owner the whole closure declares twice is dropped from the index, as the per-file maps dropped it.
- **Buckets are slot lists.** `slotsByOrigin` records, per origin, the index of each declaration in the whole
  module's eight lists. `ModuleSlice` moves exactly those slots out of the whole module and back, slot for slot.
  It used to scan every list per file. The index is queried before the slice is taken, while the whole module is
  intact.
  - The two per-file copies (`linkedInterfaceNames` and the source table) are now swapped in and out by a scope
    guard instead of being copied for each file.
- **`ModuleResolver` has two steps: `locate` (name a module) and `read` (its text).** The Core locates every import,
  for cycle detection and the import graph, and reads only a module it has not visited. `ResolvedModule` is gone;
  the CLI's file resolver, the LSP's buffer resolver, watch mode's recording resolver and the tests' map resolver
  implement both steps. This is a clean cutover: there is no one-step adapter.
- **The emit-skip** (`LibConfig::moduleProduced`). P41 D4 already wrote a module shared by several roots once,
  but every root still lowered and emitted it, and the CLI threw the copies away. Now the CLI tells the Core which
  user modules it has produced in this build: the same origin, routed to the same output, for the same target.
  The Core returns those as `produced` placeholders, which carry a basename and a source path but no code. A std
  module file (D21) is never skipped: a host writes it through its byte-comparing sink, so two roots that would
  need different bytes still fail loudly.
- **The output-key fixes.** `SectionOut` keys each recorded output once, and the shared-prelude group lookup is
  keyed. Both used to be quadratic in `weakly_canonical` calls.
- **The parse cache** (`parse_cache.hpp`, D16). It is per process, behind a mutex, and keyed by canonical path:
  a std module by its logical name, `std.core` by `std.core`, the entry by its path or `<entry>`.
  - **A lookup compares the full text, not a hash**, so a changed module misses and replaces its entry, and a
    stale parse is never served. The key only decides which entry an edit replaces; correctness never depends
    on it.
  - **Only clean parses are kept**: a parse that reported nothing, with a real file id. A hit replays no
    diagnostics. `format` and `importSpecifiers` parse at id 0 and bypass the cache.
  - **A hit is a deep copy with the file id rewritten.** `ExprPtr`/`StmtPtr` became `Own<T>`, which is
    `unique_ptr` plus a cloning copy, so a parse is a value. Sema annotates the tree it is given, so the cache
    never hands out its own copy. A `Restamp` walk then rewrites every position that carries the cached
    parse's file id to this compile's id; positions the parser synthesized (id 0) stay 0.
  - `ast.hpp` static-asserts that every node type moves without throwing. A growing vector therefore moves its
    elements instead of copying (cloning) them, and sema's pointers into the tree stay valid.
- **The guard runs the 50-top fixture cold only.** Its gate reads the cold build. Adding the no-change and touch
  phases for 50 tops would double the leg, against the five-minute wall. The one-top fixture runs all three
  phases.
- **The ratio gate is scaled to the work.** The work is the source lines the roots compile: for each root (a
  file no other file imports), the lines of every module in its closure, summed. With one top that is the whole
  project, which doubles with N. With 50 tops it grows ×2.16 from 400 to 800 modules, because each top's closure
  covers a larger share of a larger project. The first CI run read a raw 2.24 (C#) and 2.20 (TS) there: the
  fixture, not the compiler, against the 2.3 limit. The runner now gates the raw ratio × 2 / the work ratio, which
  is 2.0 for a linear build at any top count. It prints both. The limit (2.3) and its meaning ("linear is 2.0")
  are D17's, unchanged. Each side of the ratio is the fastest build measured at that size, over every phase and
  round. At one top, the cold, no-change and touch rows are each a full build, because the CLI keeps nothing
  across processes. A fast run's sub-second small side once read 2.15, and the minimum steadies that.
- **The 50-top shape runs two rounds.** With one timing per size, its scaled ratio read 2.03–2.23 across four
  runs (raw 2.19–2.41), so one slow build on a shared runner came within 0.07 of the limit. The runner now times
  it twice per size, interleaved (400, 800, 400, 800), so a slow stretch lands on both sides, and the ratio
  reads the fastest build of each size. The 60 s gate reads every cold build at 800 modules: the slowest must
  pass. On the first run the two rounds agreed to about 1 % (TS 42.03 s and 42.04 s at 800), and both 50-top
  ratios scaled to 2.07. The second round costs the leg 60–70 s (TS 78 s → 148 s), which made it the
  critical path (4m40s). The `build` job's apt step went too: the image ships cmake and g++, and every leg waits
  on `build`, so that gives back ~17 s.
- **Measured** (four CI runs on `ubuntu-22.04`, cold builds of 800 modules; no commit after `61458dd` touches the
  compiler):

  | Run | C# 1 top | TS 1 top | C# 50 tops | TS 50 tops |
  |---|---|---|---|---|
  | 46351956193 (`4595fd6`) | 3.04 s | 1.83 s | 41.0 s | 32.4 s |
  | 46352524326 (`61458dd`) | 1.70 s | 3.35 s | 31.0 s | 42.1 s |
  | 46353048553 (`347ec51`) | 3.07 s | 1.98 s | 40.2 s | 35.2 s |
  | 46354535767 (`6231839`) | 2.65 s | 2.59 s | 39.4 s | 38.5 s |

  - **The gap between the targets is runner variance.** Which target is slower changes from run to run, and the
    same build moves by up to 30 % between runs (TS at 50 tops: 32.4 s, then 42.1 s).
  - **Ratios.** On `347ec51`, the 50-top raw ratio t(800)/t(400) is 2.19 (C#) and 2.22 (TS) over ×2.16 the
    work, which scales to 2.03 and 2.06. On `6231839`, the same code read 2.41 raw for TS (16.0 s / 38.5 s),
    2.23 scaled: noise alone, 3 % under the limit. That is why the shape now runs two rounds (see above).
  - **Against S10's baseline:**
    - one top went from 9.3 s to 1.7–3.1 s (C#) and from 25.8 s to 1.8–3.4 s (TS);
    - 50 tops went from 50 s to 31–41 s (C#) and from 353 s to 32–42 s (TS).
  - **Gate:** every reading is under the 60 s gate, which has about 1.4× headroom over the worst (42.1 s).
  - **Acceptance:** the one-top shape meets the ≤ 30 s acceptance on both targets. **The 50-top shape does not**
    (31–42 s). Per D17 that shortfall goes to the maintainer; the Mercator session relayed it. Mercator expects
    few roots, so the one-top shape is the one it builds.
  The parse cache removed the re-parsing and the emit-skip the re-emitting; what each root still repeats is
  sema over its closure (not profiled yet). Sharing checked modules across roots is the same question as #86's
  item 3 (reuse a module's checked state), so it is tracked there.
- **The fixture's features.** A third of the modules declare:
  - `[Code(n, DxfRef.Handle | DxfRef.Count)]` members of three value kinds;
  - a `[SubClass]` marker;
  - one `Meta.memberGroups` call;
  - a function using `BinaryReader` and `Encoding.utf8()`.

  One module in 200 is a ~7,200-line module.
- **T8.6 compares against P41 D4, not against the old index.** The per-file index is deleted (no compatibility
  path), so the test checks four things:
  - cold and warm caches give the same bytes;
  - a module reached by several roots is one file;
  - the emit-skip changes nothing but the skipped files;
  - each module is emitted once across the roots.

### 3.9 Std modules as shared output files (D21)

On targets whose modules share no link root (TS, Python, PHP; manifest `preludePerFile`), the prelude and every
std declaration a file reaches are copied into **each** emitted file today (`ANALYSIS.md` F10). That is harmless
for helpers and tag-dispatched unions, but P42 adds the first `.pg`-bodied std **classes** (`BinaryReader`,
`BinaryWriter`, `Encoding`, `Set`, `Queue`, `MetaMember`, `MetaGroup`): copied, they would bloat the bundle
(bundlers do not merge identical code across modules), split class identity (an `Encoding` made in one file
fails `is Encoding` in another), and keep each code page from being its own loadable file.

- **Rule:** on such targets, every **non-core** std module with emitted declarations is written **once per
  output directory** as its own file under a reserved basename (`__polyglot_std_<module>`, e.g.
  `__polyglot_std_binary.ts`, `__polyglot_std_encoding_cp932.ts`) beside the entry, the way the C# prelude file
  follows the entry (P40 B7). User files import it like a user module. A std module with nothing to emit
  (extern bindings only, like `std.math`) produces no file and no import. `std.io` (`print`, the file
  functions), `std.strings` (the `_pg_*` guards, `compareOrdinal`), `std.sequences` and, since slice 6,
  `std.collections` (the `.pg` classes `Set` and `Queue` beside the extern `List` and `Map`) have bodies, so they
  get files.
- **A std file holds its whole module**, not the subset one root reaches. Its bytes are then a function of the
  module alone (P41 G1), so whichever root produces it first produces the same file, and P41 D4's dedupe is
  sound. A per-root subset would make the file depend on the root that wrote it, so a second root could find
  the declarations it needs missing. On TS the bundler's tree-shaking drops what nothing uses.
- **A page reached only by another root.** A browser build's `.pg` reader takes an `Encoding` and never imports
  a page; the host's Worker loads the drawing's page with `import('./__polyglot_std_encoding_cpNNN')`. To have
  the page files written, the build adds a second root that imports `std.encoding.codepages`. Each page file is
  then written once, and it imports the same `__polyglot_std_encoding` file as the first root's files, so its
  `Encoding` is the class they see.
- **A stable contract.** Host code names these files, so SPEC §11 states that the basename
  `__polyglot_std_<module>` and each page module's exported accessor (`cp932()`) are stable; changing either
  is a breaking change with a release note.
- **Unchanged:** the core prelude (`std.core`: `Option`, the wrap and parse helpers) stays copied per file; C#
  keeps std declarations in the entry or its shared prelude file (one link root, no duplication).
- **Driver:** every root's copy of a std file goes through the output sink, which keeps identical bytes and
  refuses different ones (see "Settled" below for why this is not P41 D4's `producedModules` skip). It is
  recorded in the outputs record, so the deletion invariant covers it. Python and PHP cannot import across
  directories, so roots routed to several output directories get one copy per directory.
- **Data, not a target branch:** the reserved basename and the import spelling reuse the user-module import
  path; the trigger is the existing `preludePerFile` trait.

**Settled while building slice 1b (2026-11-29).**

- **The sink compares bytes; it does not skip.** A std file's bytes depend on its module and on two things
  outside it: the entry's closure-scoped target options (the PHP namespace) and unit-wide naming (a user
  overload of a std function changes the std function's mangled name). Skipping a second root's copy as
  "already produced" could therefore leave that root importing a file built for another namespace. Writing
  every copy through the sink proves the bytes equal. When they differ, the build fails with a hint: route the
  roots to different output directories, or give them the same option value.
- **A linked module always gets its file.** A std module linked by `--lib` or pgconfig `lib` is written even
  when this root reaches none of it, because another root or host code may load it (the second-root case
  above).
- **Lowered-IR re-homing.** Sema and lowering still treat every std declaration as prelude: the `_pg_` guard
  naming and the reserved-name checks are unchanged. Only the lowered module's std declarations move to
  their module's file.
- **PHP guards std functions** with `function_exists`, as it guards prelude functions. Copies in two output
  directories can be loaded into one process, and an unguarded second definition is a fatal redeclaration.
  The manifest reads the new `decl.isStd` context path. The std classes of slice 2 take the same guard with
  `class_exists` (built in slice 2).
- **Reserved prefix.** A user module whose basename starts with `__polyglot_std_` is refused.
- **Third-party lib preludes.** A third-party lib's prelude function that calls a std function imports that
  function's std file, as a user file would. A target template that names a std function in raw text does not;
  that is outside the contract.

**Name collisions among the generated files (2026-11-29, maintainer: "make sure all these generated files
don't cause name-collisions").** Std files put std declarations in their own module scope and import them by
name, so every name a file imports or defines must be unique where the files meet. The audit:

- **Already safe.** Overload mangling is decided per declaring module. Imports name only declarations from
  the flat, unit-unique namespace. TS and Python files are module-scoped, and PHP guards every prelude and std
  function. Files for different targets that share a directory differ by extension.
- **Guard names are a function of the declaration alone: `_pg_<Receiver>__<name>`.** The free function a
  bodied std or library extension lowers to was `_pg_<name>`. Same-named guards on two receivers
  (`i32.toHex`, `i64.toHex`, slice 2) would then share one name, defined twice in one file or exported by two
  std files. A .pg-bodied extern static is `_pg_<Type>__<name>`. The **double underscore** separates the
  compiler's names from the plugins' own prelude helpers (`_pg_<name>`, no `__`). Without it, a library's
  `u16.has` would be `_pg_u16_has`, the Python and PHP UTF-16 `contains` helper, and the later definition
  silently wins. `loadBackend` refuses a prelude that spells a `_pg_…__…` name, and user code can declare
  neither shape (the `_pg_` prefix and `__` anywhere are both reserved).
- **Two declarations meeting on one generated name are refused**, never emitted. Examples are a static and an
  extension of one member, or names that themselves hold `__`. The compare is ASCII case-folded: PHP function
  names are case-insensitive and a library compiles for every target, so `Flags.on` beside `FLAGS.on` is refused
  too. It is a user error (`LoweringFailure.message`), not an internal compiler error.
- **File names fold case.** On a case-insensitive filesystem (Windows, the macOS default), `Util` and `util`
  are one file, and `__POLYGLOT_STD_io` is the std file's name. Module basename uniqueness and both reserved
  names (`__polyglot_std_*`, `__polyglot_prelude`) are therefore compared ASCII case-folded, through
  `isReservedStdBasename` (public, so the host uses the same rule). Two std modules mapping to one file
  (`std.a_b` and `std.a.b`) is an internal error, since the registry must never name both.
- **The host refuses reserved output names.** The Core sees only module basenames. The entry is named after
  its input, and an `include` rule's output template can name any file. So `resolveClosureOutputs` refuses a
  source-backed output (the entry or a user module) whose file name is reserved, before anything is written.
  Equal paths with different bytes, and case-only twins, were already refused by the sink (`routedNamesClash`).
- **Not fixed: Python's process-wide module cache.** Python caches modules by name (`sys.modules`), so a
  process that imports from two output directories gets the first `__polyglot_std_strings` it loads, for
  both. Today the two copies are byte-identical or the sink refused them (one directory), so this only bites
  across directories built with different options. It applies to user modules in the same way (`from util
  import …`), because Python output uses top-level imports, not package-relative ones. The principled fix
  is package-relative imports for the Python target, tracked in
  [#85](https://github.com/MintPlayer/MintPlayer.Polyglot/issues/85).

### 3.10 Enums ↔ integers, and flags (D22)

ACadSharp has 42 `[Flags]` enums, 297 `HasFlag` calls, flag combinations inside attribute arguments, and ~245
unchecked int → enum casts with no `Enum.IsDefined` (`ANALYSIS.md` A19). All four targets already store an enum
as a plain integer (D13). `.pg` adopts C#'s model:

- An enum is **`i32` underneath**; explicit values must fit `i32`.
- `(i32)e` and **`(E)n` are real casts**; `(E)n` is **unchecked** and keeps any value, as in C# and ACadSharp.
  `E.isDefined(n): bool` is there for code that wants to validate.
- `| & ^ ~` are defined on two operands of the **same** enum and yield that enum (C#'s rule; no `flags`
  keyword, since `.pg` refuses printing an enum and `[Flags]` would change nothing else). They fold as
  constants, so `DxfReferenceType.Handle | DxfReferenceType.Optional` is a valid attribute argument.
  `e.hasFlag(f)` is `(e & f) == f`.
- **Settled while building slice 1** (each pinned by a test in `PLAN.md` §T):
  - *Cast spellings.* `(Color)n`, `(Color)(n)` and `Color(n)` are the same cast, as `(i32)x` and `i32(x)` are.
    `(Name)` is a cast only when the next token is on the same line and starts an operand that cannot
    continue a parenthesized expression (an identifier, a literal, `this`, `super`, `~`, `await`): C#'s rule
    without `(` and `!`, so the documented `(f)(x)` call and `(x)!` keep their meaning, and `(Color)(n)` is
    a call to the enum's name that sema reads as the cast. A value name in cast position (`(n)m`) is an error.
  - *Only enum ↔ integer.* An enum casts to and from integer types; enum → enum goes through an integer
    (`(B)((i32)a)`), and a nullable source must be narrowed first. A cast that changes width goes through
    `i32` (`(u8)e` is `(u8)((i32)e)`, `(E)big` is `(E)((i32)big)`): TS/Python/PHP narrow by the integer
    types involved, so every target truncates exactly where C#'s unchecked conversion does.
  - *Negative values.* `ByLayer = -1` is allowed (the value must fit `i32`; the next implicit value is the
    previous + 1). A `match` gets negative number patterns (`-1 =>`), which `isDefined` also desugars to.
  - *Operators.* `==`/`!=` and `<`/`<=`/`>`/`>=` take two values of one enum; arithmetic, shifts and unary
    `-` need an explicit `(i32)`; the compound forms are `|=`, `&=`, `^=`.
  - *The enum surface is `isDefined` and `hasFlag` only.* Any other method on an enum type or value is an
    error naming the two. `isDefined` takes an integer that widens into `i32`. `hasFlag` reads its flag twice,
    so the flag must be re-readable (a constant, a name, a field, or `| & ^ ~` over those); a call is refused
    with "hoist this expression into a local first". An extension named `hasFlag` on an enum is refused (S3a).
  - *Aliases.* Two names of one value (`Default = ByDIPs` in ACadSharp) are one case: an arm for the second
    name is refused (C# rejects it, CS8510), and an arm for either name covers the other for exhaustiveness.
    A repeated arm is refused the same way. `isDefined` lists each value once.
  - *Undeclared cases.* `Color.Purple` on an enum without that case is an error; it used to pass and emit a
    read of a missing member.
  - *Attribute arguments.* A flag combination renders as the expression (`(Access.Read | Access.Write)`), not
    a folded number, so a pass-through attribute reads like the source.
- **Miscompiles fixed:** a cast to a type that is neither a scalar nor an enum is an error (today `(Color)4`
  parses as the expression `(Color)` plus a stray statement `4`, on every target); a type name used as a value
  is an error; an enum's bitwise operator lowers as an integer operator, not through the user-operator path
  that makes TS emit `Color.bor`.
- **A match no arm fits throws the same error on every target.** An undeclared value reaching a `match` with no
  `_` arm throws the std `Error` with the text `non-exhaustive match` on all four targets. Until now no value
  could reach that point, and the targets disagree: C# throws `InvalidOperationException`, TS
  `Error("non-exhaustive match")`, PHP `UnhandledMatchError`, and Python silently takes the last arm
  (`ANALYSIS.md` D15). Each manifest's no-match spelling becomes that throw. A `_` arm on a match that already
  covers every case stays legal, so code that wants to guard against unknown values can.
- The trap, accepted: an undeclared value travels silently into an enum field and surfaces later as that
  `non-exhaustive match` error wherever it is matched without a `_` arm, not at the read.

### 3.11 Bugs fixed in this milestone

| Bug | Fix | Pins |
|---|---|---|
| Two constructors merge silently (`lower.cpp:838-855`) | §3.5 error | refusal fixtures + unit |
| `Meta.member` over an inherited member lowers to `null` (`sema.cpp:1663` vs `lower.cpp:1730`) | §3.3 exact lookup + refusal | refusal fixture + unit |
| `(Color)4` parses as `(Color)` + a stray `4`; a type name passes as a value | §3.10 real enum cast; errors otherwise | conformance + refusal fixtures |
| `Color.Red \| Color.Blue` calls a nonexistent `Color.bor` on TS | §3.10 native enum bitwise ops | conformance + unit golden |
| A match no arm fits: three different exceptions, and Python silently takes the last arm (reachable once `(E)n` exists) | §3.10 one `non-exhaustive match` `Error` on every target | conformance program |
| An extension named like a member of its receiver (`count(pred)` next to the bound `List.count`) is silently dropped on all four targets: sema resolves the extension first (`sema.cpp:4728`), lowering the bound member first (`lower.cpp:1196-1199`), so `xs.count(f)` emits `xs.length` (S3) | Refuse the extension at its declaration, naming the member | refusal fixture |
| `b[i]` on an extern class ignores its bound `get`/`set` templates (`lower.cpp:1276-1289`, `1355-1390` only consult `indexerTypes_`): TS/Python/PHP emit `b.get(i)` / `b.set(i, v)`, and on TS `Uint8Array.prototype.set` makes `b[0] = 2` a silent no-op (S4) | `Index`/`IndexAssign`/compound assignment use the receiver's bound templates first (no target names) | conformance program |
| Found while building slice 1: `Meta.member` on a record's **positional field** lowers to `null` (lowering searched only the body members) | Lowering searches the positional fields first | conformance program |
| Found while building slice 1: a compound assignment through a **user** indexer evaluates an impure index twice (`g[next()] += 1` → `g.set(next(), g.get(next()) + 1)`; sema only requires a simple receiver) | The indices are evaluated once first, as for every other compound target | conformance program |
| Found while building slice 1: an undeclared enum case (`Color.Purple`) passes sema; two arms for one enum value (an alias, or a repeated name) pass sema and fail the C# compile (CS8510) | Errors at the source (§3.10) | unit |
| PR #84 review: the S4 fix looked up any bound member named `get`/`set`, so `m[k]` / `m[k] = v` on a `Map` (ordinary methods `get` and `set`) would lower to `Map.get`/`Map.set`. Underneath, sema never refused indexing a type with no indexer: the element type was unknown and a native `m[k]` was emitted (on TS a property of the Map object) | The bound path takes only an `operator fn get`/`set` (its own binding map, inherited through bases). Sema refuses a subscript on a known type with no indexer, naming the `get` method when there is one; a type parameter or an unknown type stays lenient | refusal fixture `map_index.pg` |

## 4. Scope-contract check (PRD §3)

| Feature | Contract | Why it holds |
|---|---|---|
| `Bytes`, `std.binary`, hex | §3.A std surface | Written once in `.pg` over bound primitives; no target branch in Core |
| Bit casts | §3.A + §3.D row | Exact for every non-NaN value; NaN payload published as unspecified |
| `std.encoding` | §3.A, faithful | One algorithm and one table set; .NET is the reference and the oracle |
| `Meta.members` / `memberGroups` | §3.B refuses runtime reflection; Tier 2 allowed | Resolved at transpile time to constants + lambdas; M6 untouched |
| `super` | §3.A (inheritance) | Spelled per manifest; S6 showed all four targets faithful, so nothing is refused |
| One constructor | §3.B-style rule | Turns a miscompile into a diagnostic |
| Sequences, `Set`, `Queue` | §3.A | Written once; identical call sequences |
| `i53` | §3.C faithful-by-default | Checked identically on every target; no relaxation |
| Enum casts and flags | §3.A (enums) | C#'s model; identical integer results on every target; two miscompiles become errors or correct code |
| Std shared files | — | Output layout only; one definition per class restores `is`/`as` across files |
| Scale | — | Performance only; output bytes unchanged (P41 G1) |

No new refusal is relaxed silently. The SPEC §9 table gains rows for bit-cast NaN payloads, `i53`, and the
encoding semantics, and loses the two-word `Long` row.

## 5. Testing (summary — the full matrix with file names is `PLAN.md` §T)

- **Conformance programs** (`tests/conformance/programs/*.pg` + `.expected`, the four-target differential
  runner): every width at its extremes through reader and writer, bit casts for ±0/±∞/subnormals, hex
  round-trips with padding, all 42 pages plus UTF-8/UTF-16LE/ASCII and `canEncode` (with .NET-generated
  goldens), `Meta.members` round-trips, case matching and group order, the `super` chain three deep, the
  constructor pattern, every sequence operation including sort stability **and comparer call counts**, `Set`
  order after removals, `Queue` across compaction, `i53` edges and Map keys, enum casts and flag operations, an
  undeclared enum value hitting a match without `_`, and a multi-module program proving std class identity
  across files. A CLI smoke covers a page reached only by a second root, loaded through `import()`.
- **Refusal fixtures** (`tests/refusals/fixtures/`): two constructors, inherited `Meta.member`, `Meta.members`
  with an unmatched or ambiguous member, a type-parameter `T`, a generic base in `memberGroups`, `super` value,
  static, abstract, missing-member and field cases, `super.p = v` on a target lacking it (if gated), `i53`
  bitwise operators, `Set<f64>`, a cast to a class, a type name as a value, bitwise ops across two enums.
  `super_method.pg` moves from refusals to conformance.
- **Unit tests** (`tests/MintPlayer.Polyglot.Tests/src/tests_p42_*.cpp`, one area file per request, the P41
  split convention): per-target spelling goldens, the manifest anti-silent-drop contract for every new binding
  key, sema rules (`i53` widening, `IMapKey`, the constructor error text, case matching), the std shared-file
  layout, the scale fix's one read per module per root.
- **Scale legs** (`tests/scale/`): generator + runner + two blocking `ci.yml` legs (60 s per target, ratio).
- **Encoding oracle**: the generator's `-Verify` mode re-derives the tables from .NET and fails on drift.
- CI is the gate (repo rule: no local builds or tests).

## 6. Decisions

All locked; the log is in `PLAN.md`. The ones that shaped the work: **D1** one PR (R7 may drop out under D15's
own exit; R8 stays), **D8** a library-declared value union with exact-then-base-class matching, **D15** `i53`
kept pending Mercator's benchmark pattern, **D17** a blocking 60 s per-target budget, **D21** std modules as
shared output files, **D22** C#'s enum model.

## 7. Recorded, no request

From the ACadSharp measurement (`ANALYSIS.md` §A). The port handles these without language changes:

- ~30 constructors set an overridable property and hit `ctor_open_call*`: the port writes the backing field.
- 6 `public new` re-typed properties: rewritten.
- ~20 nested types and 2 top-level name clashes: renamed in the flat namespace.
- 119 `partial` files: merged.
- 10 interface type tests: refused on TS, rewritten.
- `ConcurrentDictionary` becomes `Map`, and the one `lock` is dropped.
- `decimal`, `DateTime` and `Guid` follow the issue's own plan.
