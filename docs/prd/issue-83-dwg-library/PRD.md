# P42 — Library-scale port support: bytes, encodings, member metadata, `super`, sequences, `i53`, 800-module builds (issue #83) — PRD

> **Status:** 📝 investigated + designed (2026-11-29). **Decisions D1–D20 await the maintainer** (`PLAN.md`
> decision log); slice 0 spikes S1–S12 not yet run; nothing built.
> **Issue:** [#83](https://github.com/MintPlayer/MintPlayer.Polyglot/issues/83).
> **Evidence:** `ANALYSIS.md` (six-agent investigation against `c58fbbf`; ACadSharp re-measured at
> `4ef6c6a`; spikes in `spikes/`).
> **Plan, spikes, tests, decision log:** `PLAN.md`.
> **Consumer:** Mercator (MintPlayer.Spark `apps/Mercator`) — a DWG/DXF library written in `.pg` following
> ACadSharp's structure. The TS output reads and writes files in a browser Web Worker; the C# output runs on the
> server. Both must read the S4 corpus (42 samples × 8 versions + public samples) to the same model and write it
> back identically.

## 1. Problem

The issue lists eight requests, measured against ACadSharp (852 files, 112k lines). The investigation confirms
the need for all eight. It also corrects four of their premises (`ANALYSIS.md` §G) and finds two existing
miscompiles that a library this size would hit:

- **Blockers for the first DWG module:** no compact byte buffer or binary I/O (R1), no text encodings (R2), and
  no way to enumerate attributed members at transpile time (R3).
- **Expensive workarounds:** no `super.m()`/`super.prop` (R4, 253 sites); no stated constructor rule (R5,
  112 classes) — and today **two constructors silently merge into one** (`ANALYSIS.md` D9); no sequence
  operations, `Set` or `Queue` (R6); `bigint`-only 64-bit integers on TS (R7).
- **Scale (R8):** on the Debug CLI, a synthetic 400-module project already takes more than 3 minutes
  (`ANALYSIS.md` F8), because every emitted file rebuilds a whole-closure index (F1).
- **Found along the way:** `Meta.member<Derived, A>("inheritedField")` passes the checker and lowers to `null`
  (D2); std has no hex text, which DXF handles need (A10).

## 2. Goals and non-goals

**Goals**
- G1. A `.pg` module can read and write a DWG/DXF byte stream with the same result on C# and TS (and on Python
  and PHP within their published caveats): a byte buffer, little/big-endian reads and writes, float bit casts,
  hex text.
- G2. Text encodings that give **.NET's** results byte for byte on every target, for UTF-8, UTF-16LE, ASCII and
  Windows code pages 874, 932, 936, 949, 950, 1250–1258, decode and encode.
- G3. One attribute declaration is the single source of truth for a DXF group-code map: the compiler turns it
  into a constant table of names, attribute values, getters and setters. Nothing resolves at run time.
- G4. `super.m()` and `super.prop` (read, and write where the target can spell it) work on every target that
  can spell them faithfully, and refuse loudly elsewhere.
- G5. The constructor rule is stated and enforced: one constructor per class, with the replacement pattern
  documented. The silent merge is gone.
- G6. Eager sequence operations, a stable sort, `Set<T>` and `Queue<T>`, with identical results, call order and
  call counts on all four targets.
- G7. A fast integer for handles and offsets on TS, without giving up exact `u64`.
- G8. An 800-module, 100k-line project builds in a budget agreed from a Release measurement, guarded in CI.
- G9. Every new surface has conformance programs that run on all four targets, plus refusal and unit pins.

**Non-goals**
- Porting ACadSharp itself. This milestone delivers the language and std features; the DWG library lives in the
  consumer's repo.
- A per-module transpile cache, incremental MSBuild by subset (P28 stands), and LSP incremental analysis (F6:
  file a separate issue, D18).
- Lazy LINQ-style chains, nested types, partial classes, member hiding with `new`, access modifiers, member
  overloading, named arguments.
- Code pages beyond the fourteen named (DOS 437/850, ISO-8859-x, Johab): the generator makes them data-only
  later.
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

let b = Bytes.alloc(16)            // zero-filled, fixed length
b[0] = (u8)0x41                    // indexer: operator fn get/set (SPEC §6.2; spike S4)
let n = b.length                   // i32
let part = b.slice(2, 4)           // copy: offset, count
b.copyTo(dst, dstOffset, srcOffset, count)
b.fill((u8)0)
let fromList = Bytes.fromList(xs)  // List<u8> <-> Bytes
```

**`BinaryReader` / `BinaryWriter` are written once in `.pg`** (D3), over `Bytes` indexing, the way
`i32.parse` is written once over one native primitive (`ANALYSIS.md` C5). The integer assembly uses the
existing per-target masking, so it is identical by construction:

```pg
let r = BinaryReader(b)            // position 0
r.readU8(); r.readI16(); r.readU32(); r.readI64(); r.readF64()      // little-endian
r.readU16BE(); r.readI32BE(); r.readU64BE()                          // big-endian (ACadSharp uses 8)
r.readBytes(n); r.position; r.seek(p); r.length; r.remaining
// a read past the end throws the same Error text on every target

let w = BinaryWriter()             // growable (doubling)
w.writeU32(x); w.writeF64(d); w.writeBytes(b)
w.seek(p)                          // back-patch section sizes: writes overwrite, length grows past the end
let out = w.toBytes()              // copy of [0, length)
```

Only a few things bind per target: the `Bytes` primitives (`alloc`, index get/set, `length`, `slice`,
`copyTo`, `fill`) and the float bit casts. A per-width native fast path (`DataView`, `BinaryPrimitives`) may
come later for TS/C#, with the `.pg` body as the reference.

**Bit casts** (D4), on the scalar `extern class` blocks that already carry `__pgParse`:

```pg
f64.toBits(x): i64      f64.fromBits(b: i64): f64
f32.toBits(x): i32      f32.fromBits(b: i32): f32
```

Signed results, as the issue proposes: a negative double's bits are a negative `i64`, which PHP can hold, where
a `u64` above 2⁶³ cannot (`ANALYSIS.md` C3, C9). Exact for ±0, ±∞ and subnormals. NaN payloads and the sign of
a computed NaN are unspecified: a new SPEC §9 / §3.D row.

**Hex text** (D5; not in the issue, needed by DXF handles, `ANALYSIS.md` A10): `x.toHex(): string` on every
integer scalar (two's complement at the type's width, uppercase, no leading zeros — .NET's `ToString("X")`),
and `T.parseHex(s): T` / `T.tryParseHex(s): T?` with one strict grammar `[0-9A-Fa-f]+` checked in `.pg`, the
same discipline as `i32.parse` (SPEC §3).

**File bytes:** `std.io` gains `readBytes(path): Bytes` and `writeBytes(path, Bytes)` (`expect`/`actual`,
like `readText`). The DWG library itself takes `Bytes`, so it works in a Web Worker without a file system.

### 3.2 R2 — `std.encoding`: .NET-exact tables, written once

**No native codecs on any target** (D6). Node's `TextDecoder` differs from .NET on 8.4k–23.8k DBCS pairs per
page and has no encoder; Python and PHP differ too (`ANALYSIS.md` B4, B5). So every target runs one `.pg`
algorithm over generated tables:

- The **algorithm** (UTF-8, UTF-16LE, ASCII, single-byte and DBCS decoders and encoders, best-fit, the
  invalid-pair rule) lives in an embedded `std.encoding` module.
- The **tables** are generated from .NET 10's own behaviour by a checked-in script
  (`scripts/gen-encoding-tables.ps1` driving a small `dotnet` program). Each page is a string constant
  (base64 of a run-length-packed table) unpacked once at first use. String constants keep the AST tiny and
  compile fast in all four target compilers. They go into a **generated** Core source file
  (`std_encoding_tables.cpp`), registered next to the std modules, so `compiler.cpp` stays readable. MSVC's
  string-literal limits shape the exact format (spike S8).
- The **semantics are .NET's** (`ANALYSIS.md` B2, B3, B6): best-fit encode by default with a strict `'?'`
  option; an invalid DBCS pair consumes both bytes and yields one page-specific substitute (U+30FB on 932,
  `?` elsewhere); C1/PUA single-byte decodes; maximal-subpart U+FFFD for UTF-8; no BOM stripping in `decode`
  (a separate `skipBom`); UTF-16LE odd trailing byte → U+FFFD. The table header records ".NET 10".

```pg
import { Encoding } from "std.encoding"
import { windowsCodePage } from "std.encoding.windows"      // all 14 pages (D7)

let utf8 = Encoding.utf8()
let s = utf8.decode(bytes)                     // also decodeRange(bytes, offset, count) for fixed-width fields
let back = utf8.encode(s)
let ansi = windowsCodePage(dwgCodePage) ?? windowsCodePage(1252)!   // the file's $DWGCODEPAGE, at run time
let strict = ansi.withReplacementFallback()    // '?' instead of best-fit
```

Per-page modules (`std.encoding.cp932`, …) let a program import one page. The `$DWGCODEPAGE` name map
(`ansi_1252` → 1252, fallback 1252) is library data, not std.

**Fidelity check (the oracle problem).** All four targets run the same `.pg` tables, so a plain differential
run proves agreement but not .NET fidelity. The generator also writes the conformance goldens from **native
.NET** (`System.Text.Encoding`): full sweeps hashed (FNV over code points / bytes) plus explicit edge vectors.
The C# leg then checks the `.pg` algorithm against real .NET, and TS/Python/PHP against the C# leg.

### 3.3 R3 — `Meta.members<T, A, V>()`: a constant table with typed getters and setters

The issue proposes entries `{ name, attr, get: (T) => V, set }`. `.pg` has no top type and no anonymous
unions (`ANALYSIS.md` D3), so the question is what `V` is. The investigation weighed five options; the two that
survive are:

- **F — a user-declared value union (recommended, D8).** The caller names `V`, a union whose cases each carry
  one payload. Each attributed member's type must equal exactly one case's payload type, or the query is a
  compile error naming the member. The library declares `V` once, so one converter serves every class:

  ```pg
  attribute DxfCodeValue(codes: i32[], ref: DxfRef = DxfRef.None)
  union DxfValue { F64(f64), I32(i32), I16(i16), Bool(bool), Str(string), Xyz(XYZ), Xy(XY), Color(Color) }

  let lineMap = Meta.members<Line, DxfCodeValue, DxfValue>()
  // List<MetaMember<Line, DxfCodeValue, DxfValue>>, in declaration order
  for m in lineMap {
    print(m.name + " " + m.attr.codes[0].toString())
    let v = m.get(line)                        // DxfValue.F64(0.25)
    let set = m.set                            // null for read-only members
    if set != null { set!(line, DxfValue.F64(1.0)) }   // a wrong case throws
  }
  ```

  `MetaMember<T, A, V>` is one generic class in the core prelude, written in `.pg` (name, attribute, getter,
  optional setter), so the compiler synthesizes no declarations. The intrinsic desugars **in sema, to ordinary
  AST** (a list literal of `MetaMember(…)` constructions with lambdas), so lambda lowering, capture, PHP's
  property-as-method stamping and the block-lambda capability all apply unchanged. The result is a pure function
  of `T`'s declarations, so P41's per-module determinism holds.

- **D — a visitor** (`Meta.forEachMember<T, A>(visitor)`, unrolled into one generic `visit<V>` call per
  member). No allocation and no union, but no single stored table: the consumer re-erases into its own map.

Rejected: a union **synthesized per query** (the union differs per `T`, so the library cannot write one converter
for ~45 member types, `ANALYSIS.md` A2); a new top type (a scope-line move toward reflection); one list per member
type (loses the declaration order). Enums are the open cost of F: ~35 enum types would need ~35 cases unless a
rule maps an enum onto an integer case. Spike S5 ports four ACadSharp classes under F and D and decides.

**Inherited walk** (D9): a separate intrinsic, because the result type differs and call arguments carry no
names (D4): `Meta.memberGroups<T, A, V>(): List<MetaGroup<T, A, V>>`, one group per class in `T`'s chain,
**base first** (ACadSharp's order), each with `typeName` and its members; empty groups kept (ACadSharp folds
"empty subclass" markers into the parent itself); extern bases skipped; generic bases refused in v1. The 251
`[CadSystemVariable]` header entries use the plain form.

**Bug fix** (D10): `Meta.member` checks members with the base-walking lookup but lowers with the exact one.
SPEC §4.7 says queries are exact-type, so sema switches to the exact lookup and refuses an inherited member with
a message that points at `memberGroups`.

M6 is untouched: the type arguments stay concrete, names are generated by the compiler, and nothing resolves at
run time.

### 3.4 R4 — `super.m()` and `super.prop`

P40 D6 refused base-member access "because PHP's `parent::` differs". PHP does spell it (`ANALYSIS.md` D6).
The missing piece was an IR shape:

- **IR:** a `SuperRef` receiver on `MethodCall` and `Member`, carrying the class whose base is meant. Each
  manifest spells it as data (`superMember` / `superCall` templates); the Core compares no target names.
- **Spellings:**

| | C# | TS | Python | PHP |
|---|---|---|---|---|
| `super.m(a)` | `base.M(a)` | `super.m(a)` | `super(C, self).m(a)` (explicit form: works inside lambdas) | `parent::m($a)` |
| `super.p` (read) | `base.P` | `super.p` | `super(C, self).p` | `parent::p()` (properties are emulated methods) |
| `super.p = v` | `base.P = v` | `super.p = v` | `super(C, C).p.fset(self, v)` (spike S6) | PHP's existing property-setter stance applies |

- **Gating** (D11): if S6 shows the Python setter form is not faithful, `super.p = v` gets a capability
  `super:propertySet`, declared unsupported by that manifest, refused only when such a target is configured
  (the `interfaces:runtimeIdentity` mechanism, `ANALYSIS.md` D8). ACadSharp needs writes (21 sites, A6), so
  a C#+TS build must accept them.
- **Still refused:** bare `super` as a value (`super_value.pg` stays); `super` in a static member; `super` to
  an abstract member (C# CS0205); a member found nowhere in the base chain; `super.field` on a stored field
  (it is `this.field`).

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
- **v1 surface on `List<T>`** (and `Iterable<T>` / `T[]` if spike S2 passes): `map<U>`, `filter`, `any`,
  `all`, `firstOrNull`, `lastOrNull`, `countWhere` (not `count(pred)`: it clashes with the `count` property,
  E7, spike S3), `contains`, `fold`, `sum` / `min` / `max` per numeric type, `sortWith(cmp)` (a stable merge
  sort returning a new list; the comparer returns a negative, zero or positive `i32`), `toList`, `toArray`.
  Chosen from the issue plus ACadSharp's measured use (A14). Deferred, the port writes loops: `flatMap`,
  `distinct`, `groupBy`, `toMap`, `skip`/`take`, `reverse`.
- **`Set<T: IMapKey>`** (D14): a `.pg` class over `Map<T, bool>`, inheriting `Map`'s pinned insertion order
  (C# `OrderedDictionary`), its key restriction and PHP's key-prefix handling. `add(x): bool`, `has`,
  `remove(x): bool`, `clear`, `count`, `toList()`.
- **`Queue<T>`**: a `.pg` class over `List<T>` with a head index and compaction (amortised O(1); TS has no
  native queue). `enqueue`, `dequeue(): T?`, `peek(): T?`, `count`, `isEmpty`, `clear`, `toList()`.
- Whether a class named `Set` may shadow the JS global in TS output decides the final names (spike S3).

### 3.7 R7 — keep exact `i64`/`u64`; add a checked `i53`

- **`i64`/`u64` stay `bigint` on TS** (D15). The AC21 CRC64 needs exact u64 with constants above 2⁵³
  (`ANALYSIS.md` A11), and bigint `Map` keys cost only ~1.3× (C7).
- **The two-word `Long` from SPEC §9 is rejected and the row removed:** every operator becomes a call, and Map
  keys by identity break (C8).
- **New scalar `i53`** (the issue's option b): a plain `number` on TS, `long` on C#, `int` on Python and PHP.
  Range ±(2⁵³−1). Every arithmetic result is checked and **throws the same `Error` on every target** outside
  the range — not a relaxation, a new faithful type (a SPEC §3/§9 row). It is exact on PHP too, the one
  64-bit-ish type that is.
  - **v1 operations:** `+ - * / %`, comparisons, unary `-`, `++`/`--`, casts (`(i53)u64` checks; `i32`→`i53`
    and `i53`→`i64` widen implicitly), `parse`/`parseHex`/`toHex`, and `Map`/`Set` keys (`IMapKey`).
  - **Bitwise operators and shifts are refused on `i53` in v1:** handles never use them (A10), and on JS numbers
    they would need hi/lo shims. The message says to cast to `i64`/`u64`.
- **Manifest data:** a `scalarType` per target plus a `checkInt53` template per target (TS
  `Number.isSafeInteger`-based). The Core gains a numeric kind with width 53 and a `checked` flag — data, not a
  target branch.
- Spike S7 measures checked-`number` arithmetic against bigint and runs the Map benchmark in a browser too,
  before the type is built. If the gain is marginal, D15 falls back to "no new type".

### 3.8 R8 — 800-module builds

Principled fixes, in order of measured weight (`ANALYSIS.md` F1–F5):

1. **Hoist the closure-wide facts out of the per-file loop.** `crossModuleReferences` gets one index and one
   owner/declaredIn map per root, computed with the other whole-module facts (`compiler.cpp:1736-1798`). Per
   file it only walks that file's declarations. O(files × decls) → O(decls).
2. **`ModuleSlice` by origin bucket:** decls are bucketed once by `originModule`, not rescanned per file.
3. **`loadImports` checks `visited` before resolving and reading**: one read per module per root.
4. **Parse the std core, std modules and lib prelude once per process** and share the immutable ASTs (or a
   cheap clone) across compiles, roots and LSP analyses.
5. **Many roots** (D16): N roots over a shared closure cost O(N × closure) front-end work (F3). The options are
   a per-process parse cache keyed by canonical path + content hash (keeps P41 D4's per-root compiles), or
   compiling all roots as one closure (re-opens P41 D4). Recommendation: the cache, which needs no semantic
   change.
6. **Guard** (D17): `tests/scale/gen-scale-project.ps1` (a generated fixture, nothing committed but the
   generator: depth-5 hierarchies, ~5 imports per module, a few 5–10k-line modules, 1 root and a 50-root
   variant) and `tests/scale/run-scale.ps1` (cold CLI build, a no-change rebuild, and a one-file-touched rebuild
   through the MSBuild package). It runs as a `scale` leg in `ci.yml`, reusing the build artifact, under
   `timeout-minutes: 5`. The leg asserts a machine-independent ratio, t(400)/t(200) ≤ 2.6, and reports absolute
   times. It is non-blocking until two weeks of data exist. The absolute 800-module budget is set from a
   **Release** measurement on a CI runner (spike S10), not from the Debug numbers.

MSBuild stays all-or-nothing (P28's correctness argument stands); the CLI gets fast instead. LSP incremental
analysis becomes a separate issue (D18).

### 3.9 Bugs fixed in this milestone

| Bug | Fix | Pins |
|---|---|---|
| Two constructors merge silently (`lower.cpp:838-855`) | §3.5 error | refusal fixtures + unit |
| `Meta.member` over an inherited member lowers to `null` (`sema.cpp:1663` vs `lower.cpp:1730`) | §3.3 exact lookup + refusal | refusal fixture + unit |

## 4. Scope-contract check (PRD §3)

| Feature | Contract | Why it holds |
|---|---|---|
| `Bytes`, `std.binary`, hex | §3.A std surface | Written once in `.pg` over bound primitives; no target branch in Core |
| Bit casts | §3.A + §3.D row | Exact for every non-NaN value; NaN payload published as unspecified |
| `std.encoding` | §3.A, faithful | One algorithm and one table set; .NET is the reference and the oracle |
| `Meta.members` / `memberGroups` | §3.B refuses runtime reflection; Tier 2 allowed | Resolved at transpile time to constants + lambdas; M6 untouched |
| `super` | §3.A (inheritance) | Spelled per manifest; refused where not faithful |
| One constructor | §3.B-style rule | Turns a miscompile into a diagnostic |
| Sequences, `Set`, `Queue` | §3.A | Written once; identical call sequences |
| `i53` | §3.C faithful-by-default | Checked identically on every target; no relaxation |
| Scale | — | Performance only; output bytes unchanged (P41 G1) |

No new refusal is relaxed silently. The SPEC §9 table gains rows for bit-cast NaN payloads, `i53`, and the
encoding semantics, and loses the two-word `Long` row.

## 5. Testing (summary — the full matrix with file names is `PLAN.md` §T)

- **Conformance programs** (`tests/conformance/programs/*.pg` + `.expected`, the four-target differential
  runner): every width at its extremes through reader and writer, bit casts for ±0/±∞/subnormals, hex
  round-trips, encodings (with .NET-generated goldens), `Meta.members` round-trips and group order, the `super`
  chain three deep, the constructor pattern, every sequence operation including sort stability **and comparer
  call counts**, `Set` order after removals, `Queue` across compaction, `i53` edges and Map keys.
- **Refusal fixtures** (`tests/refusals/fixtures/`): two constructors, inherited `Meta.member`, `Meta.members`
  with a member type missing from `V`, a type-parameter `T`, a generic base in `memberGroups`, `super` value,
  static, abstract and missing-member cases, `super.p = v` on a target lacking it (if gated), `i53` bitwise
  operators, `Set<f64>`.
  `super_method.pg` moves from refusals to conformance.
- **Unit tests** (`tests/MintPlayer.Polyglot.Tests/src/tests_p42_*.cpp`, one area file per request, the P41
  split convention): per-target spelling goldens, the manifest anti-silent-drop contract for every new binding
  key, sema rules (`i53` widening, `IMapKey`, the constructor error text), the scale fix's index built once per
  root.
- **Scale leg** (`tests/scale/`): generator + runner + ratio assertion in `ci.yml`.
- **Encoding oracle**: the generator's `-Verify` mode re-derives the tables from .NET and fails on drift.
- CI is the gate (repo rule: no local builds or tests).

## 6. Decisions

D1–D20 with recommendations are in `PLAN.md` (decision log). The ones that change the shape of the work:
**D1** (one PR or split), **D8** (the `Meta.members` value type), **D15** (whether `i53` is worth a new
scalar), **D16** (many-roots strategy) and **D19** (PHP's role for the DWG library).

## 7. Recorded, no request

From the ACadSharp measurement (`ANALYSIS.md` §A). The port handles these without language changes:

- ~30 constructors set an overridable property and hit `ctor_open_call*`: the port writes the backing field.
- 6 `public new` re-typed properties: rewritten.
- ~20 nested types and 2 top-level name clashes: renamed in the flat namespace.
- 119 `partial` files: merged.
- 10 interface type tests: refused on TS, rewritten.
- `ConcurrentDictionary` becomes `Map`, and the one `lock` is dropped.
- `decimal`, `DateTime` and `Guid` follow the issue's own plan.
