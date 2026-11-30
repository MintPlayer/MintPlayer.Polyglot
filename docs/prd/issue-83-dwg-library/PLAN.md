# P42 — Library-scale port support (issue #83) — implementation plan

> Design contract: `PRD.md`. Evidence: `ANALYSIS.md`. Spike scripts and results: `spikes/`. Issue: #83.
> **Status (2026-11-29):** investigated (six agents), designed and **decided**: D1–D20 answered on #83
> (comment 7259326399), settled in a grilling round (Q1–Q8) that added D21–D23, then refined by the Mercator
> review on PR #84 (comment 7259994541: S7, the scale fixture, D21's second-root case, the match divergence). Log
> at the bottom. **Slice 0 spikes S1–S9 ran 2026-11-29** (`spikes/slice0/README.md`): two more silent
> miscompiles (S3a, S4), one new Core capability (lambda-return inference, S1), R7 stays (S7), no
> `super:propertySet` gate (S6), no library-owned 1252 table (S9). **S10–S12 ran on a GitHub runner
> 2026-11-29** (run 46308974876): the Release baseline and the fix order for slice 8, startup is not a cost,
> and the code-page dump is identical on Linux and Windows. **Slices 1 and 1b built 2026-11-29**, verified by CI
> only (see each slice for what it settled beyond the plan).

**Build discipline (the maintainer's standing rule).** Do **not** build or run tests locally. Implement every
slice, commit per slice, push, and read CI (`gh pr checks` / `gh run view --log-failed`). The most a slice may
get locally is a single compile when it truly cannot be avoided. Slice 0 spikes compile **tiny standalone
snippets** with `csc`/`tsc`/`node`/`python`/`php`, or run the **already-built** `x64\Debug` exe; they never build
the solution. The spikes that need a Release CLI (S10–S12) run on a GitHub runner through a throwaway
`workflow_dispatch` job on a scratch branch, as P41 S9 did.

**The POSIX leg is CI's job.** Every slice touches Core, plugin manifests, embedded std `.pg` or harness
scripts; slice 3 adds a generated `.cpp` and slice 8 a parse cache (no `#ifdef`, no filesystem forks).
`ci.yml`'s ubuntu build is the floor. `scripts/check-buildfile-parity.ps1` guards every new `.cpp` in
`.vcxproj` + `.vcxproj.filters` + `CMakeLists.txt`.

**One PR** (D1, locked). Every slice lands in the one PR: Core, IR, the four manifests, std modules, the
encoding generator, tests, the CI legs, docs and the `docs/prd/PLAN.md` entry. Nothing is deferred to a
follow-up. R7 may drop out under D15's own exit (S7); that drops the feature, it does not split the PR. R8 stays
in. Slices are ordered by the consumer's blockers (R1, R2, R3 first, after the fixes and the std-file layout
they build on) and committed in order.

**Tests are written in the slice that builds the feature.** §T lists every test file, what it pins and where
its golden comes from. None of them runs locally.

---

## Slice 0 — spikes (throwaway, minutes each, no project build)

| ID | Question | How | Decides |
|---|---|---|---|
| S1 | Can an extension declare its **own** type parameter (`fn List<T>.map<U>(f: (T) => U): List<U>`), and does inference bind `U` from the lambda on all four targets? | Debug exe on a snippet, `--target` each; run the outputs with `dotnet`/`node`/`python`/`php` | D13: extension methods vs static `Seq.map(xs, f)` |
| S2 | Does a `List<T>` receiver bind an extension declared on `Iterable<T>`? Does an extension on `T[]` work? | same | D13: which receivers get the operations |
| S3 | (a) `xs.count(pred)` against the bound `count` property: which wins, and is the message clear? (b) A std class named `Set` / `Queue` in TS output: can it be spelled without shadowing the global `Set` that TS runtime helpers or user code use? Python `set`, PHP `Set` | Debug exe + `tsc --noEmit --strict` on the output | D13 (`countWhere`), D14 (`Set`, else `HashSet`/`OrderedSet`) |
| S4 | May an `extern class` declare a constructor (`Bytes(n)`) and `operator fn get/set` (SPEC §6.2), and can a manifest bind the indexer to native `b[i]` on TS (not the user-class `.get()`/`.set()` spelling) with a bounds check? | Debug exe on an extern-class snippet + a hand-edited manifest copy in the scratchpad | D2: `b[i]` vs `b.get(i)`; the size of the Core change (S7 picks the bounds check's shape) |
| S5 | `Meta.members` ergonomics under the locked rules (D8, D9): hand-desugar ACadSharp `Line`, `Circle`, `Layer`/`TableEntry` and the `DimensionLinear` chain into `.pg`; write the reader (group-code-100 marker selects a level's map, `IsEmpty` levels fold into the next more-derived level) and the writer's value conversion | `.pg` in the scratchpad, compiled with the Debug exe to C# and TS and run | Validates D8/D9; any gap goes back to the maintainer before slice 4 |
| S6 | Python: `super(C, C).p.fset(self, v)` when `p` is defined two levels up and overridden one level up; `super(C, self).m()` inside a lambda. PHP: `parent::m()` and `parent::p()` (emulated property) in a 3-level chain and inside a closure | `python -I -c`, `php -r` | D11: whether `super.p = v` needs the `super:propertySet` gate |
| S7 | (a) Mercator's handle pattern (`DwgStreamReaderBase.cs:985-1001`): assemble a handle from up to 8 bytes as `h * 256 + b`, add or subtract an offset, a `Map` get and set — several times per entity over 1M entities, as checked `number` (`Number.isSafeInteger` after each op) vs unchecked `number` vs `bigint`. The `Map` keys are **dense handles 1..N plus a few above 2³⁰** (V8's small-integer limit), not keys spread over 53 bits. (b) A byte-by-byte read loop through a checked `b[i]` (inline compare, and a helper call) against a plain `Uint8Array` loop. Every case runs ≥ ~200 ms and consumes its result; all of it in Node **and** in one browser Worker run (`playwright_node` MCP) | extend `spikes/int64/bench.js` | (a) D15: whether R7 stays in P42; (b) D2: the TS bounds check's shape |
| S8 | Encoding table packing for the **41 pages**: packed size per page (base64 + run-length vs delta coding); MSVC string-literal limits (16,380 bytes per piece, C2026; ~64 KB total, C1091) vs a `char[]` initializer; how `tsc`, `csc`, `python` and `php` handle a 100 KB string constant | the S-B dump + a small packer script; one `cl` compile of a generated test `.cpp` | D6: the table format and how the generated `.cpp` embeds it |
| S9 | Does ACadSharp's hand-written `TextEncoding.Windows1252` differ from .NET cp1252, and which read/write paths call which? | diff the C# table against the dump; grep call sites | B9: whether the port needs its own table (library data, not std) |
| S10 | Release-CLI scale: N = 100/200/400/800 modules, one top and 50 tops, cold build and no-change rebuild, per target (C# and TS); a `perf` profile at N = 400 | throwaway `workflow_dispatch` job running `spikes/scale/gen.ps1` + `run.sh` against the CI build artifact | D16 (fix order); the baseline against D17's 60 s budget |
| S11 | Startup cost: the Debug CLI spends 5.6 s on 10 modules. Manifest load + validation, prelude parse, or plugin discovery? | `--version` vs one-module build vs ten-module build, same job as S10 | D16 item 4 priority |
| S12 | Is the .NET encoding dump identical on Linux and Windows? | run `spikes/encodings/Program.cs` in the S10 job; compare hashes with the Windows dump | D6: whether the generator's `-Verify` runs in the Linux CI leg |

S1–S6 and S9 run on the local Debug exe or plain interpreters. S7 is Node plus one browser run. S8 needs one
`cl` compile of a generated test file (not the solution). S10–S12 share one GitHub job.

**Results, S1–S9 (2026-11-29; detail, numbers and sources in `spikes/slice0/`):**

| ID | Outcome | Folded into |
|---|---|---|
| S1 | Own type parameters on extensions work; `U` is **not** inferred from a lambda's return type (extension or free function); explicit call type arguments are refused | Slice 6: bind a type parameter from a lambda body's type (new Core capability) |
| S2 | `Iterable<T>` extensions bind neither `List<T>` nor `T[]`; `T[]` extensions work | Slice 6: v1 receivers are `List<T>` and `T[]` |
| S3 | (a) **Miscompile**: an extension `count(pred)` beside the bound `List.count` emits `xs.length`/`xs.Count` and drops the argument (sema resolves extensions first, lowering resolves the bound member first). (b) `Set`/`Queue` user classes run on all four; no manifest uses a global `Set` | Slice 1 (collision refused); D14 keeps `Set`/`Queue` |
| S4 | An extern class may declare `constructor(n)` and `operator fn get/set`, but **`b[i]` ignores the bound templates**: TS/Python/PHP emit `b.get(i)`/`b.set(i, v)`, and TS reaches `Uint8Array.prototype.set` (a silent no-op for `b[0] = 2`) | Slice 1 (extern indexer lowering); D2 keeps `b[i]` |
| S5 | The hand-desugared `memberGroups` for `Line`, `Layer`/`TableEntry` (`IsEmpty`) and `DimensionLinear`, with a generic reader and writer, prints identically on all four | Slice 4: setters are block lambdas (`throw` is a statement); a nullable-payload case is tested before it is read |
| S6 | Python `super(C, C).p.fset(self, v)` works one and two levels up; zero-argument `super()` in a lambda fails, the two-argument form works. PHP `parent::` works in closures and arrow functions | Slice 5: no `super:propertySet` gate; Python always spells `super(C, …)` |
| S7 | Handles: range-checked `i53` ≈ unchecked `number`; `bigint` ~2× (Node), ~2.5× (Chrome Worker). Checked `readU8`: +35–41 % (Node), ~1.4–3× (Chrome). Raw `b[i]` loop: helper ≈ inline compare in Node (61.9 vs 49.7 ms), but in the Chrome Worker the inline compare is free (20.4 vs 20.1 ms plain) and the helper ~6× (118.1 ms). S7b (slice 2 review, the emitted shapes verbatim, `s7b-worker.txt`): raw loop inline 41–51 ms vs helper 101 ms; reader inline 59–78 vs helper 88–105; write loop inline 73–99, statement-form inline 86–104, helper 72–89 (within noise) | Slice 7 stays; the check is a range compare. Slice 2: the TS bounds check is **inline** over simple operands (the binding's `simple` form) and a helper call otherwise; multi-byte reads use `DataView` |
| S8 | 41 pages = 369 KB of base64 (cp950, the largest, 76 KB). MSVC 14.44 rejects a literal over 16,380 bytes; adjacent pieces ≤ 16,000 chars compile everywhere with no C1091; a 76 KB `.pg` literal runs on all four targets | Slice 3: delta-coded decode runs + exact-encode exceptions + best-fit extras per page, emitted as adjacent `R"PG(…)PG"` pieces |
| S9 | The hand table = .NET cp1252 decode + replacement-fallback encode (0 differences); best-fit differs on 441 scalars. DXF uses `Encoding.GetEncoding` (best-fit), the fixed-1252 DWG paths the hand table | No library table: `codePage(1252)!.withReplacementFallback()` (B9 closed) |

**Results, S10–S12 (2026-11-29, one throwaway job on the scratch branch `spike/p42-s10-s12`, run 46308974876;
the job, the scripts and the raw numbers are in `spikes/scale/` and `spikes/encodings/s12-hashes.txt`):**

S10 — Release CLI (`ci.yml`'s cmake build), `ubuntu-22.04` runner, the `spikes/scale/gen.ps1` project (depth-5
hierarchies, 5 imports per module, ~121 lines per module), wall time of one `polyglot build --only <target>`:

| N (lines) | C#, 1 top | TS, 1 top | C#, 50 tops | TS, 50 tops |
|---|---|---|---|---|
| 100 (12.1k) | 0.41 s | 0.49 s | 3.1 s | 4.1 s |
| 200 (24.3k) | 1.12 s | 1.90 s | 6.1 s | 14.2 s |
| 400 (48.6k) | 3.40 s | 3.60 s | 21.7 s | 54.7 s |
| 800 (97.3k) | 9.30 s | 25.8 s | 49.9 s | 352.6 s |

- A no-change rebuild costs what the cold build costs (within 3 %): the CLI has no cache (F7). Peak RSS at 800
  modules, one top: 301 MB (C#), 312 MB (TS).
- Against D17: the 800-module one-top build is under the 60 s line and the 30 s acceptance on both targets
  today, but t(800)/t(400) is **2.7 (C#) and 7.2 (TS)** against the 2.3 limit, and the 50-top shape costs 50 s
  (C#) and **353 s (TS)**.
- `perf` at N = 400, one top (`spikes/scale/runner-profile.txt`): on TS, `crossModuleReferences` is **33 %**
  inclusive (it rebuilds the closure-wide index for every emitted file: O(files × decls)); on C#, `readlink`
  and `fstatat` are **51 %** (18 % + 5 % on TS). The profile cannot name that syscall storm's caller (glibc has no
  frame pointers). Reading the code does: `SectionOut::add` (`main.cpp:353`) runs `outputKey` (`weakly_canonical`)
  on every output recorded so far for each file it adds, which is O(files²) path canonicalizations, ~80k at N = 400.
  The front end (`runFrontEnd`) is 5 % (TS) and 11 % (C#).

| ID | Outcome | Folded into |
|---|---|---|
| S10 | Superlinear on both targets (above). In order of weight: the per-file `crossModuleReferences` index (TS), the O(files²) `outputKey` loop in `SectionOut::add` (both), the 50-top front-end repeat | Slice 8: fix order below; the `SectionOut` key set is a new item. D17's numbers stand; S10 is their baseline |
| S11 | `--version` 3 ms; a one-module build 15 ms (TS and C#); a ten-module build 40 ms (TS), 37 ms (C#); RSS 3 / 8 / 11.5 MB. The Debug CLI's 5.6 s for ten modules was Debug-build cost, not a fixed one | Slice 8: no startup work. The parse cache (item 4) is for many tops and the LSP, not for startup |
| S12 | The 28 dump files (14 pages × decode/encode), CRLF-normalized, hash **identically** on `ubuntu-22.04`, `windows-latest` and the local Windows machine, all on .NET 10.0.15 | Slice 3: the generator's `-Verify` (T2.10) runs in the Linux CI leg |

## Slice 1 — bug fixes, the constructor rule, enums ↔ integers (D10, D12, D22)

- **One constructor per class (D12).** Sema rejects a second `constructor` in a class or record, at the
  declaration, naming both lines: *"a class has at most one constructor (line N); use default parameters, or a
  named `static fn` factory"*. Lowering keeps a single-constructor assert, and the concatenation path in
  `lower.cpp:838-855` goes away.
- **`Meta.member` exact lookup (D10).** `sema.cpp`'s `Meta.member` check uses the exact-type member lookup
  that lowering uses. An inherited member is refused: *"`Meta.member` is exact-type; `name` is declared on
  `Base`: query `Base`, or use `Meta.memberGroups`"*.
- **Enums (D22).**
  - Parser/sema: `(T)expr` is a cast only when `T` is a scalar or an enum; any other type name in cast position
    is an error (*"cannot cast to class `T`; use `as`"*). A type name used as a value is an error. Both are
    today's `(Color)4` miscompile.
  - Sema: an enum is `i32` underneath; explicit values must fit `i32`. `(i32)e` and the unchecked `(E)n` are
    real casts. `| & ^ ~` accept two operands of the same enum and yield it; mixed enums or enum + integer are
    errors. The constant folder handles them, so they are valid in attribute arguments.
  - Std: `E.isDefined(n): bool` (a generated per-enum check over the declared values) and `e.hasFlag(f)`
    (`(e & f) == f`), desugared in sema; no per-target binding.
  - Lowering: an enum's bitwise operator is an integer operator, not a user-operator call. Today it takes the
    operator-overload path, so TS looks the operator up in its `opMethod` table and emits `Color.bor(…)`; C#,
    Python and PHP happen to spell `|` there already. The C# casts `(Color)n` and `(int)e` get templates;
    TS/Python/PHP pass the integer through.
  - **A match no arm fits** (reachable once `(E)n` exists, `ANALYSIS.md` D15): every manifest's no-match spelling
    throws the std `Error` with the text `non-exhaustive match`. C# replaces `InvalidOperationException()`
    (`csharp:1023`); TS keeps its throw (`typescript:1604`) if it already is the std `Error`; PHP adds a
    `default =>` arm that throws (`php:1951`); Python's fold gets a throwing seed instead of rendering the last
    arm unconditionally (`python:3073-3105`; a throw needs an expression helper, as the prelude's other raises
    do). A `_` arm on a match that already covers every case stays legal.
- **Extension vs member name collision (S3a).** Sema refuses an extension whose name is a member (field,
  property, method or bound extern member) of its receiver type: *"extension `List.count` collides with the
  member `count` of `List<T>`; give the extension another name"*. Today sema resolves the extension first
  (`sema.cpp:4728`) and lowering the bound member first (`lower.cpp:1196-1199`), so the call silently emits the
  property and drops its arguments; refusing at the declaration means the two passes cannot disagree.
- **Indexers on extern classes (S4).** `Index` reads, plain `IndexAssign` writes and the compound-assignment
  read/write pair (`lower.cpp:1276-1289`, `1355-1390`) use the receiver's bound `get`/`set` templates when its
  type has them (`findBinding`, as method calls already do), before the user-indexer path. Today TS/Python/PHP
  emit `b.get(i)`/`b.set(i, v)`, which on TS reaches `Uint8Array.prototype.set`. No target names; the bound
  template decides the spelling.
- Tests: T5.1–T5.6, T3.10, T10.1–T10.9 (§T).
- **Built (2026-11-29).** Beyond the plan, the build settled (PRD §3.10 "Settled while building slice 1"):
  `(E)(n)` and `E(n)` are cast spellings like `i32(x)`, and `(Name)` is a cast only before a same-line operand
  that cannot continue a parenthesized expression (`(f)(x)` stays a call); negative enum values and negative
  number patterns; enum casts only to/from integers, width changes through `i32`; `isDefined`/`hasFlag` are the
  whole enum surface, `hasFlag`'s flag must be re-readable; alias and repeated arms are refused; an undeclared
  case is an error. Four more bugs surfaced and are fixed here (PRD §3.11): `Meta.member` on a record's
  positional field lowered to `null`; a user indexer's compound assignment evaluated an impure index twice; an
  undeclared enum case passed sema; two arms for one enum value passed sema and broke the C# compile.

## Slice 1b — std modules as shared output files (D21)

Before slices 2–6, because their std classes (`BinaryReader`, `Encoding`, `MetaMember`, `Set`, `Queue`) need it.

- **Core:** on a target with the `preludePerFile` trait, partition the emitted std declarations by
  `originModule`. `std.core` stays in the per-file prelude as today. Every other std module with at least one
  emitted declaration becomes its own `ModuleSlice`, emitted as a file named `__polyglot_std_<module>` (dots →
  `_`, e.g. `__polyglot_std_encoding_cp932`) with the manifest's extension. A user file that reaches a
  declaration of that module imports it through the **user-module import path** (the same specifier rules
  P40 B7 uses for the C# prelude file's placement and P29 for cross-directory imports). Std modules
  that import each other (`std.encoding.cp932` → `std.encoding`) import each other's files the same way.
- **Whole module per file:** a std file holds all of its module's emitted declarations, not the subset the
  current root reaches. Its bytes are a function of the module alone (P41 G1), so the first root to produce it
  produces the same file any other root would, and the dedupe below is sound. The per-file prelude keeps its
  per-file pruning; on TS, the bundler tree-shakes the std files.
- **Routing:** the std file goes beside the entry (the root's output directory). Python and PHP cannot import
  across directories, so a build routing roots to several output directories writes one copy per directory.
- **Driver:** each std file is produced at most once per target, path and build (P41 D4's `producedModules`),
  and recorded in the outputs record so the deletion invariant and `--check` cover it.
- **Unchanged:** C# (one link root) keeps std declarations in the entry or its shared prelude file. A std module
  with only extern bindings (`std.math`; `std.collections` until slice 6 added `Set` and `Queue`) emits no file and
  no import. The core prelude stays per file.
- **Data, not a target branch:** the trigger is the existing `preludePerFile` trait; the reserved basename
  prefix is a Core constant beside `__polyglot_prelude`.
- Tests: T9.1–T9.5.
- **Built (2026-11-29).** Settled while building it (PRD §3.9 "Settled while building slice 1b"):
  - The plan's example was wrong. `std.strings` is not extern-only: its `_pg_*` guards, `compareOrdinal` and the
    code-point helpers have bodies, so it gets a file, as does `std.io` (`print`, the file functions). The
    rule is literal: every non-core std module with an emitted declaration (Q, 2026-11-29).
  - **The sink, not `producedModules`, dedupes std files.** A std file's bytes follow the entry's closure-scoped
    options (the PHP namespace) and unit-wide naming (overload mangling), so skipping it as "already produced"
    could leave a second root importing a file built for another namespace. Every root's copy goes through the
    output sink, which keeps identical bytes and refuses different ones, with a hint to route the roots apart or
    agree on the option. The outputs record lists it like any file.
  - A **linked** std module (`--lib`, pgconfig `lib`) gets its file even when this root reaches none of it:
    another root, or host code, may load it (T9.5's shape).
  - The re-homing happens on the **lowered** module: sema and lowering still see every std declaration as
    prelude (the `_pg_` guard naming, the reserved-name checks), so nothing upstream changes.
  - **Name collisions** (PRD §3.9, the maintainer's follow-up):
    - Guards are `_pg_<Receiver>__<name>`, and .pg-bodied statics `_pg_<Type>__<name>`. The double underscore
      keeps them apart from plugin helpers; `loadBackend` refuses a prelude that spells that shape.
    - Two declarations on one generated name, compared case-folded, are refused as a user error.
    - Module basenames and the reserved names compare case-folded.
    - The CLI refuses an entry or `include` output that takes a reserved name.
    - Python's process-wide `sys.modules` cache is a known residual. It needs package-relative imports, which
      is issue #85.
  - **PHP guards std functions** with `function_exists`, like prelude functions (new `decl.isStd` context
    path), because copies in two output directories can be loaded into one process. Std classes (slice 2)
    need the same with `class_exists`.
  - A user module whose basename starts with `__polyglot_std_` is refused.
  - A third-party lib prelude function that calls a std function imports it like a user file does.
  - T9.2/T9.3 pin it with `std.strings`/`std.io` until slices 2/3 add `std.binary`/`std.encoding`. T9.4 and
    T9.5 need slice 3's `Encoding` for their full shape and land with it.

## Slice 2 — R1: `Bytes`, `std.binary`, bit casts, hex text, file bytes (D2–D5)

- New embedded module `std.binary`: `extern class Bytes` with a constructor `Bytes(n)` (zero-filled), `length`,
  the indexer `b[i]` as `u8` (native subscript, through slice 1's extern-indexer lowering), `copyTo(target,
  targetOffset, sourceOffset, count)` (C# `Buffer.BlockCopy`, TS `target.set(this.subarray(…), targetOffset)`,
  Python slice assignment, PHP a loop in the binding), a copying `slice(start, end)`, `fill(value)`,
  `Bytes.fromList`/`toList`. Out-of-range index or range throws the same `Error` text on every target (the
  `std.strings` rule, SPEC §8). TS checks **inline** where every repeated operand is simple (a local, `this`, a
  literal, a plain field chain): get `((i >>> 0) < b.length ? b[i]! : __pgByteOob())`, set
  `(b[i] = v, (i >>> 0) < b.length || __pgByteOob())` — the store comes first so `v` is evaluated before the check,
  as in C#, and a typed array drops an out-of-range store, so nothing is written. Any other operand takes the
  helper call (`__pgByteAt(b, i)`, `__pgByteSet(b, i, v)`), which evaluates it once. The choice is a new binding
  form, `"simple"` (StdBinding::simpleTmpl), picked in lowering. *Settled in the slice 2 review:* the first cut
  used the helper everywhere on "S7 measured it as fast as an inline compare", which held in Node only; in a
  Chrome Worker (where Mercator runs the reader) S7's raw loop paid ~6× for the helper and S7b's emitted helper
  ~2× (`spikes/slice0/s7/s7b-worker.txt`). Python's helper checks negative indices (which `bytearray` would wrap), PHP's the range
  (`\ArrayObject` reads a missing key as `null` with a warning), and C#'s turns `IndexOutOfRangeException`
  into the std `Error`. No views.
- `BinaryReader`'s multi-byte reads (`readU16` … `readF64`) bind per width to the native reader where one exists
  (TS `DataView.getUint32(pos, le)` and friends), so a value costs one native bounds check instead of one
  checked `b[i]` per byte; `readU8` and `readBytes` stay on `b[i]`/`copyTo`.
- `BinaryReader`/`BinaryWriter` in `.pg`: LE + BE for `u8 i8 u16 i16 u32 i32 u64 i64 f32 f64`, `readBytes`,
  a settable `position` (setting it outside `[0, length]` throws on the reader; on the writer past the end it
  grows with zero fill on the next write), `length`, `remaining`; the growable writer doubles and back-patches
  through `position`. `toBytes()` copies `[0, length)`.
- Bit casts on the scalar extern blocks (`f64.toBits/fromBits`, `f32.toBits/fromBits`), one binding per
  manifest: C# `BitConverter.DoubleToInt64Bits`/`SingleToInt32Bits`, TS a shared `DataView` helper, Python
  `struct.pack/unpack`, PHP `pack('e')`/`unpack('q')` (and `'g'`/`'l'`).
- Hex text: `toHex(minWidth: i32 = 0)` on every integer scalar, `parseHex`/`tryParseHex` written in `.pg` (one
  strict grammar, like `__pgParse`).
- `std.io`: `readBytes(path): Bytes`, `writeBytes(path, b)` as `expect`/`actual`, one binding each.
- Manifests: the four `polyglot-plugin.json` gain the `Bytes.*`, bit-cast and `std.io` bytes keys; the
  load-time contract proves every key exists on every target.
- Tests: T1.1–T1.12, T9.1 (first case).
- **Built (2026-11-29).** Settled while building it (PRD §3.9 "Settled while building slice 2"):
  - **Bodied extern instance methods** are a Core capability now (`copyTo`, `slice`, `toHex`): lowering
    redirects them to `_pg_<Type>__<name>(self, …)` like the bodied statics, with defaults filled at the call.
    The guards call unchecked `__pg…` primitives once the range is proven.
  - The **index and length texts are .NET's own** (`Index was outside the bounds of the array.`, `Arithmetic
    operation resulted in an overflow.`). C# keeps the native `byte[]` subscript and `new byte[n]`, whose
    exceptions already are the std `Error`, so it needs no helper; the other three throw the same texts.
  - **`position` is a plain field**, not a validating setter: PHP has no property setters
    (`propertySetters: false`). The reader validates it at the next read and leaves it unchanged on failure;
    `remaining` can go negative. The writer zero-fills a gap. It doubles from at least 16 bytes, up to 2³⁰.
  - **TS multi-byte reads** assemble integers from bytes (`>>> 0` for u32, two u32 halves into a bigint) and
    read floats through one module-level scratch `DataView`, not a `DataView` per call or per buffer: no
    allocation per read, and the reader already proved the range. C# uses `BinaryPrimitives`, Python
    `struct.unpack_from`, PHP shift-or assembly and `unpack('g'/'G'/'e'/'E')`.
  - **Hex text** is members on the scalar extern classes; `parseHex` follows .NET's `HexNumber` (leading zeros
    free, at most width/4 significant digits, the bits reinterpreted at the width). `hex64` uses a counted
    16-nibble loop because PHP shifts a u64 at or above 2⁶³ arithmetically.
  - **PHP u64 at or above 2⁶³** keeps its bit pattern (SPEC §9 row). Its decimal text is the negative int's,
    so the tests print such values through `toHex`.
  - **std.io links std.binary**, so `Bytes`/`BinaryReader`/`BinaryWriter` join the namespace of every std.io
    program (SPEC §11). `extern_indexer.pg`'s own `Bytes` became `ByteCells`, and sema's duplicate-type
    message now names the cause. A std module that is only linked, not imported and not reached, gets no
    output file (std.io alone writes no `__polyglot_std_binary`).
  - **T1.11 is a per-use refusal, not a load failure.** No load-time check covers std keys: capability
    checking refuses each use of a missing binding, naming the key and the target. A plugin can then lag a
    std addition and still build every program that does not touch it.
  - **PHP std classes** get the `class_exists` guard (through a `phpClassBody` helper rule), like the
    functions' `function_exists`.
  - **Python text IO** (found along the way): `readText`/`writeText`/`appendText` used the locale encoding
    and translated newlines. They now encode/decode UTF-8 explicitly with no newline translation (C#'s
    behaviour; `file_bytes.pg` pins it).
  - **The inline store keeps its slot** (Mercator review of ef6ec1b). TS's `simple` set reads the receiver
    and the index again after the value has run. A value that bumped the index made a successful store throw,
    and one that wrapped it dropped an out-of-range store silently. Two rules close this:
    - `boundIndexWrite` hoists the parts an impure value could change into temps on any arm with a `simple`
      form, which is the value-first rule (`valueFirstHoist`, `callStable`). The writer's hot path stays inline.
    - `pickArm` takes the `simple` form only when every operand it reads twice is one no other operand can
      change (`repeatSafe`), or when no operand runs code.

    `bytes_set_order.pg` pins both cases against C#.
  - **Known gap: the cost of an inline read in a Worker.** Even inline, a TS `get` (a conditional expression)
    costs 41–51 ms against 18 ms plain in a Chrome Worker's raw loop. S7's statement form, `if (…) throw …;`
    before the read, measured 20.4 ms against 20.1 ms plain. A binding template is an expression and cannot
    take the statement form. Lowering an index read in statement position to a check before the statement
    would close most of the gap. That is a future lowering change, not a binding change.

## Slice 3 — R2: `std.encoding` (D6, D7, D20, D23)

- `scripts/gen-encoding-tables.ps1` + `scripts/gen-encoding-tables/` (a small .NET 10 console program, the
  `spikes/encodings/Program.cs` dump grown up; .NET 10 is the LTS CI pins, and .NET 11 gives identical tables,
  D23). Outputs, all committed:
  - `src/MintPlayer.Polyglot.Core/src/std_encoding_tables.cpp`: one `.pg` source string per page module
    (`std.encoding.cp874` … `std.encoding.cp28605`, the 42 pages of D20), a header line naming the .NET
    version. Format (S8): per page one base64 string literal holding the decode table as delta-coded runs
    (zigzag varint step, varint run length; real lead rows only), then the exact-encode exceptions (where
    .NET's replacement-fallback encode is not the first-wins inverse of decode: 374 on cp932, 6 on cp950),
    then the best-fit extras (35–731 per page). The encoder's inverse is built at first use. Each page
    module's source is emitted as **adjacent escaped string-literal pieces of at most 16,000 chars** (MSVC
    14.44's C2026 limit is 16,380 per literal; C1091 does not fire at 379 KB per TU on 14.44 or 14.52). Sizes: 369
    KB of base64 for all 41 pages, 0.5–3.2 KB per single-byte page, 43–76 KB per DBCS page;
  - per page, the exact-encodability data `canEncode` needs (from .NET's replacement-fallback encoder);
  - the `.expected` goldens for the encoding conformance programs (T2.x), computed by **native .NET**;
  - `-Verify`: regenerate in memory and fail on any difference. It runs in the Linux CI leg: S12 found the
    dump identical on Linux and Windows.
- `std.encoding` (embedded `.pg`, in `compiler.cpp`'s std registry next to the others): `Encoding` with
  `decode`, `decodeRange`, `encode`, `canEncode(codePoint)`, `skipBom`, `withReplacementFallback`;
  `Encoding.utf8()`, `Encoding.utf16le()`, `Encoding.ascii()`; the single-byte and DBCS algorithms over a page's
  tables; best-fit by default.
- **Page modules** (D7): `std.encoding.cpNNN` each import `std.encoding` only, never another page, and export one
  accessor (`cp932(): Encoding`). Under D21 each is its own file on TS, so `import()` of one page loads one
  table.
- `std.encoding.codepages`: `codePage(cp: i32): Encoding?` over the 42 pages; `null` for anything else
  (28600 included).
- Registration: the std registry learns the generated modules (one table, no new mechanism); reachability
  must keep an unimported page out of the output (T2.11).
- Tests: T2.1–T2.14, T9.1 (`Encoding` case); T9.4 and T9.5 (the smoke checks slice 1b left for `Encoding`).
- **Built (2026-11-30).** Settled while building it (PRD §3.2 "Settled while building slice 3"):
  - **Escaped literals, not raw ones.** The generated sources are ordinary escaped string literals: one adjacent
    piece per `.pg` line, and a long line (a DBCS page's base64) split into pieces of at most 16,000 chars. A
    raw literal would carry a CRLF checkout's line ends into the module text. The generated table
    (`kGeneratedStdModules`, `std_generated.hpp`) is consulted by `stdModuleSource()` after the hand-written
    modules.
  - **Lazy tables.** A page's `Encoding` is a module-level value built by `Encoding._pg_fromTable(cp, blob)`.
    The decode table is unpacked at the first decode. The encode inverse is built at the first `encode` or
    `canEncode`: first-wins over the decode table, then the exact-encode exceptions, then the best-fit extras.
    The unpacked blob is dropped once both exist.
  - **Encoder-only replacement fallback.** `withReplacementFallback()` changes only the encoder. .NET's
    replacement-fallback *decoder* differs from its default decoder on some cp932 and cp950 pairs, and the std
    decoder stays the default one. SPEC §8 states it.
  - **Surrogate pairs are page data.** .NET's best-fit and replacement encoders both write `??` for an astral
    character on every page today. Each page carries this as two flag bits, one per encoder, so a .NET that
    writes a single `?` is picked up by regenerating, with no code change. ASCII writes `?` per UTF-16 unit.
  - **`canEncode` is in the page sweeps.** T2.13's per-page hash is the `can=` field of every T2.4/T2.6 sweep
    line, and `encoding_can_encode.pg` keeps the vectors, so 42 pages are not swept twice.
  - **Two codec primitives per target.** `std.encoding` binds only `__pgCodec.fromCodePoints(List<i32>)` and
    `__pgCodec.units(string)` (a `pgCodec` prelude on each manifest); everything else is `.pg`. TS builds the
    string in 4,096-code-point chunks, because an argument list has a length limit.
  - **One `decodeRange` error text.** It is std's own, the same on every target: .NET's
    `ArgumentOutOfRangeException` text names parameters this API does not have.
  - **CI.** `-Verify` is its own job in `ci.yml` (.NET 10, no compiler binary needed), parallel to the build.
    The smoke leg gets node 22 for T9.5's Node host, which runs the emitted TS by type-stripping.
  - **Two pre-existing compiler bugs, found by the page tables.** The first CI run of e15fc19 decoded every
    table page wrongly on TS, Python and PHP, and T9.5 failed. Both causes predate P42:
    1. *A shift printed its operand bare.* The TS small-int `<<` form, the TS i64 shift form and the Python/PHP
       masked shift forms used `emit` for the operand instead of the precedence-aware `emitChild`. So
       `(x & 127) << s` printed as `(x & 127 << s) | 0`, which all three languages read as `x & (127 << s)`. The
       Python/PHP count `(s | 1) & 31` lost its parentheses the same way. Every varint in the table reader was
       wrong. `shift_operand_parens.pg` pins both operands on i32 and i64.
    2. *A parameter was taken for another module's function.* The reachability walker marked every variable
       read by name. `_pg_fromTable(codePage: i32, …)` therefore "referenced" the codepages dispatcher
       `codePage`. A root that reached the dispatcher gave std.encoding an import of it. That was an ESM cycle
       (each page module read `Encoding` before it was initialized), and it made std.encoding's bytes depend on
       the root, so T9.5's two roots conflicted. The walker now tracks lexical scope, so a name bound in a body
       (a parameter, `let`, loop, catch or pattern binder, lambda parameter or setter value) is never a module
       reference. A unit check in `tests_p42_stdfiles.cpp` pins both the user-module case and the std.encoding
       case on three targets.
  - **Mac Roman is the 42nd page (slice 3 review, Mercator).** ACadSharp's DWG header code-page index 23 maps
    to `CodePage.Macintosh` (10000), and .NET's `CodePagesEncodingProvider` serves it. It is a single-byte page
    with no lead bytes, no exact-encode exceptions and no best-fit extras, 396 base64 chars. It gets its own
    group in the generator (`Pages.Mac`) and its own sweep, `encoding_sbcs_mac.pg`. ACadSharp's DXF name map
    sends `"mac-roman"` to `CodePage.Xmacromanian` (10010). We read that as an ACadSharp bug: a port's own name
    map sends it to 10000, and 10010 is not shipped.

## Slice 4 — R3: `Meta.members` / `Meta.memberGroups` (D8, D9)

- New embedded module `std.meta`: `class MetaMember<T, A, V>` (`name`, `attr`, `get: (T) => V`,
  `set: ((T, V) => unit)?`) and `class MetaGroup<T, A, V, C>` (`typeName`, `classAttr: C?`, `members`), in `.pg`.
  The desugaring reaches it without a user import; D21 emits it once.
- Sema: `Meta.members<T, A, V>()` and `Meta.memberGroups<T, A, V, C>()` are accepted only with concrete `T`,
  attributes `A` (and `C`), and a union `V` whose cases each carry exactly one payload. Every member of `T`
  carrying `A` is matched to a case (PRD §3.3):
  1. a case whose payload type equals the member's type;
  2. else the single case whose payload is a class the member's type extends (setter: checked `as`, one `Error`
     text on a wrong subtype); zero or several such cases is an error naming the member;
  3. nullability must match; scalars and generic types match exactly only;
  4. an enum member matches the `i32` case (getter `(i32)e`, setter the unchecked `(E)n`, D22);
  5. an interface-typed member matches only exactly when a configured target lacks
     `interfaces:runtimeIdentity`.
- Then the call is **rewritten in sema** into an ordinary list literal of `MetaMember(...)` (or `MetaGroup(...)`)
  constructions with lambdas; a `let` or getter-only member gets `null` for `set`, and a setter given the wrong
  case throws one `Error` text. S5 ran the hand-written equivalent on all four targets; two constraints follow:
  `throw` is a statement, so a setter is a **block lambda** (match into a nullable local, then a statement-level
  throw); and a case with a **nullable payload** (`Obj(o: CadObject?)`) cannot use the null sentinel, so the
  setter tests the case before it reads the payload.
- `memberGroups`: one group per class from the root base down to `T`, base first, every level kept (empty and
  marker-less ones included); `classAttr` is the level class's whole `C` value or `null`; extern bases skipped;
  a generic base refused.
- Nothing reaches lowering that lowering does not already handle (lambdas, PHP property-method stamping, the
  block-lambda capability).
- Tests: T3.1–T3.14.
- **Built (2026-11-30).** Settled while building it (PRD §3.3 "Settled while building slice 4"):
  - **std.meta is linked on demand.** After the user and lib modules are linked, a scan looks for a
    `Meta.members`/`memberGroups` call. If one is found and no module imported `std.meta`, the front end links it
    as an implicit std module under its own file id. It is not ambient, so a program without a table neither
    links nor emits it. The merge that libs use (`mergeUnshadowed`) is shared.
  - **The rewrite is typed like user code but marked.** The list literal goes through `checkExpr` and
    `checkConvert` into the explicit result type (an empty table needs it), with model recording off, because
    there is no source text for it. The node is flagged `synthesized` and keeps the intrinsic's spelled type
    arguments. Two passes respect the flag. The D16 scope check judges only those type arguments, so std.meta
    and the case names need no import. The reserved-name check skips the subtree, because the desugaring's own
    locals use the `_pg_` prefix. The inner `Meta.member` and `Meta.get` calls carry `metaPresent`, which makes
    their result `A` rather than `A?`: the compiler wrote them, so the value is known to exist.
  - **Record fields count.** A record's positional fields come first (never settable), then attributed
    `var`/`let` fields and properties in declaration order. Settable means a mutable field or a property with a
    setter.
  - **Refused, beyond the PRD's list:**
    - a static, private or method member carrying `A`;
    - a generic `T`, and a generic `V`;
    - a nullable enum member (the `i32` case cannot carry the null);
    - a member that fits several cases *exactly*.
    Each message names the member, its type and the cases.
  - **Interface members are gated by the capability pass, not by sema.** Rule 5 is met without a target check.
    A settable member that fits by subtype gets a setter with `as I`, and `as` on an interface already needs
    `interfaces:runtimeIdentity`, which TS refuses by name. A read-only interface member has no setter and no
    test, so TS accepts it. The Core compares no target names.
  - **Extern bases end the group walk.** Nothing above an extern class can be `.pg`, so stopping there and
    skipping are the same.
  - **The PHP property setter.** `meta_members_property_setter.pg` is a pinned PHP refuser, because PHP's
    manifest has `propertySetters: false` and the class itself is refused there. `meta_members_properties.pg`
    covers PHP's emulated getter path without a setter.
  - **The setter texts.** A wrong case gives `"<Owner>.<member>: the value is not a <V>.<Case>"`, and a wrong
    subtype gives `"<Owner>.<member>: the <V>.<Case> payload is not a <Sub>"`. `<Owner>` is the declaring level,
    which under `memberGroups` can be a base class.
  - **Block lambdas hoist at every body node (CI, 0dedc63).** A table in a module `let` failed on Python with an
    empty `lambda _pg_o, _pg_v: )` setter. The cause predates P42: Python is the only `expressionOnlyLambdas`
    target, and `hoistBlockLambdas` walked statement lists only, so a block lambda in any other body position was
    left in place. The pass now walks every body:
    - an expression-bodied function, method or getter that hoists anything becomes a block body (`return e`, or
      an expression statement for `unit`);
    - a constructor's base-call arguments, instance-field initializers and `init` body share one `__pg_lam`
      counter, because they emit into the one `__init__` (P41 D3: the counter restarts per target scope);
    - a global or static-field initializer gets its own list (`item.hoisted`, `decl.superHoisted`), which
      Python's manifest wraps as `def __pg_init(): …; return <init>` then `name = __pg_init()`. User names with
      `__` are reserved, so the helper cannot collide.

    The emitter fails with an internal error when a hoisted list was not emitted before its expression, so a
    manifest that forgets one cannot print a broken lambda. `block_lambda_every_body.pg` pins a module `let`, a
    static field, an instance field, a base-call argument, an expression-bodied method and a getter.
  - **The coverage job's sweeps run one process per core (CI).** The serial transpile and diagnostic sweeps took
    2–3 of the job's 5 minutes, and a slow runner crossed the wall on 0dedc63. Each process now writes its own
    arm trace, concatenated before the lcov step (the aggregator takes the max per line). No check was dropped.

## Slice 5 — R4: `super.m()` / `super.prop` (D11)

- AST → IR: `super.m(args)` and `super.p` produce a `SuperRef` receiver (carrying the current class) on
  `MethodCall` / `Member`; `super.p = v` on the assignment target.
- Manifests: `superCall`, `superMember`, `superMemberSet` templates per target (C# `base.`, TS `super.`,
  Python `super(C, self).m()` / `super(C, self).p` / `super(C, C).p.fset(self, v)`, PHP `parent::`). Python
  always spells the **two-argument** form: zero-argument `super()` raises `RuntimeError` inside a lambda (S6).
  The Core picks the template; it compares no target name.
- Sema: refuse bare `super`, `super` in a static member, `super` to an abstract member, a member missing from
  the base chain, and `super.field` on a stored field. No `super:propertySet` gate: S6 ran the Python setter
  form with the property overridden one level up and defined two levels up, and PHP's `parent::set_p()` in a
  3-level chain, a closure and an arrow function.
- `tests/refusals/fixtures/super_method.pg` moves to `tests/conformance/programs/super_method.pg` with a
  real program.
- Tests: T4.1–T4.11.
- **Built (2026-11-30).** Settled while building it (PRD §3.4 "Settled while building slice 5"):
  - **`super` is a marked `this`, not a new receiver node.** It lowers to `ir::This{isSuper, enclosingClass}`.
    `super` is the same object as `this`, so every pass that treats `this` as stable (eval-once, rereadable,
    compound-assignment expansion) is right for it unchanged. The emitter picks the rule key from the marked
    receiver: `SuperCall` and `SuperMember` (expression rules on the `MethodCall`/`Member` paths, plus
    `node.superClass`), and `SuperMemberSet` (a statement rule: `stmt.op`, `stmt.field`, `stmt.superClass`,
    `stmt.target`, `stmt.value`). In the coverage contract the first two have no stance that excuses them, so a
    manifest without them fails to load instead of printing `this.`. `SuperMemberSet` pairs with
    `propertySetters`, so PHP's `false` excuses it. A compound write expands through the existing path on targets
    without native compound assignment to a base member.
  - **Property overrides were added.** D11's examples (ACadSharp `PolyLine3D.Flags`) override a property and
    reach the base's, but computed properties had no `open`/`override`. They do now. An override keeps the exact
    type (CS1715) and declares the same accessors, so a getter-only override of a read-write property is refused
    (it would hide the setter on TS and Python), and so is a setter the base lacks (CS0546). C# emits
    `virtual`/`override` on the property, and TS emits `override get`/`override set`. Refusals:
    `property_override_setter.pg`, `property_override_type.pg`, `property_override_not_open.pg`.
  - **More refusals than D11 listed:** a `private` base member (CS0122, TS2341: `super_private.pg`); `super?.`
    (`super_null_conditional.pg`); `super` in an operator (C# operators are static); a member declared by an
    extern class; a static or operator member; calling a property, reading a method, writing a property without
    a setter; and `super.p ??= v`.
  - **The construction rule follows `super`.** A `super` access before every field is assigned is an early use
    of the object, like `this`. `super.m()` dispatches statically, so it is not refused as overridable; the base's
    body is followed like an own non-open member's, and `super.p = v` follows the base setter's body.
  - **PHP inherited properties (pre-existing bug).** Lowering recognized a computed property only on its declaring
    type, so `sub.p` for a getter inherited from a base printed `$sub->p` (a missing field) on PHP instead of
    `$sub->p()`. `isPropertyOf` now walks the base chain. `super_property_read.pg` found it, and the unit test
    pins `$p->flags()`.
  - **Method overrides are still not signature-checked** (as before P42), so `super_generic_base.pg`'s
    `override fn pick(other: i32)` over `A<T>.pick(other: T)` passes on every target.
  - **Tests.** T4.1–T4.10 as listed, plus `super_static.pg` and `super_private.pg`. `super_property_write.pg`
    also covers a block lambda in a setter and `super.flags += 10`, and it is a pinned PHP refuser. T4.11 is
    `tests_p42_super.cpp`: no gate exists (D11), so it pins the four spellings and PHP's refusal via
    `propertySetters`.

## Slice 6 — R6: `std.sequences`, `Set`, `Queue` (D13, D14)

- **Lambda-return inference (S1).** Sema binds a call's type parameter from a lambda argument's body type when
  no other argument binds it: for `xs.map((x) => "${x}!")`, `T` comes from the receiver, the lambda's parameter
  is instantiated to `T` (the existing #56b bidirectional step), its body is checked, and `U` is bound to the
  body's type; then the return type substitutes as today. It applies to extensions and free generic functions
  alike. Today `U` stays unbound (*"its type parameter was never bound"*), and explicit call type arguments are
  refused, so `map<U>` is unusable without an annotated target. This is the principled fix the 2026-06-29
  TypeArg-inference precedent describes, not a `map`-specific rule.
- `std.sequences` (embedded `.pg`): the v1 extensions on **`List<T>` and `T[]`** (S2: an `Iterable<T>`
  extension binds neither, since the extern classes are unrelated; Iterable receivers stay out of v1), eager,
  results in a new `List`, including `mapNotNull<U>(f: (T) => U?)`; `sortWith` is a stable top-down merge sort
  written once, so the comparer call sequence is identical on every target; `min`/`max` on an empty list throw
  one `Error` text.
- **Extension specialization** (replaces the earlier "one generic extension per receiver type" rule; PR #84,
  agreed in issuecomment-7266509870). An extension on a concrete receiver (`List<i32>.sum`) sits beside the
  generic one (`List<T>.sum` would be a different declaration). The extension's key is the receiver's spelling
  when it has concrete type arguments (`List<i32>`), and the type's name when it is generic (`List`). A call looks
  up the spelling of its receiver's type first, then the name, the way C# overload resolution prefers
  `this List<int>` over `this List<T>`. The emitted name carries the spelling as an identifier: the std guard
  `_pg_List_i32__sum`, and a user extension that needs a free-function name `describe$List_i32` (Python
  `describe__List_i32`). C# keeps the plain name, since its extension methods overload. `sum`, `min` and `max`
  cannot be one generic body: C# has no `+` or `<` on a type parameter (INumber is erased), and a generic body
  cannot pick each type's §3.C wrap on TS, Python and PHP.
- `std.collections`: `Set<T: IMapKey>` over `Map<T, bool>`; `Queue<T>` over `List<T>` with a head index and
  compaction when the head passes half the list. Named `Set` and `Queue` (S3: user classes with these names run
  on all four targets, and no manifest emits a global `Set`/`Map`). D21 emits the module once.
- PHP: the extension names go through the existing builtin-collision renaming (`count`, `sort` → `_pg`);
  T6.9 pins it.
- Tests: T6.1–T6.13.
- **Built (2026-11-30).** Settled while building it (PRD §3.6 "Settled while building slice 6"):
  - **Lambda-return inference covers block lambdas.** The lambda's body type is the agreed type of its `return`
    statements; a `return null` beside a value makes it nullable (`T?`). The same step serves expression bodies.
  - **Every numeric operation is a plain loop**, so no target built-in decides an edge (Spark's review):
    - `sum` adds left to right and wraps like the element type's `+` (LINQ's `Sum` is checked; Python 3.12's
      `sum()` compensates float error).
    - On `f32`/`f64`, `min`/`max` return the first NaN they meet (NaN propagates, like JS `Math.min`).
    - On an empty sequence, `min`/`max` throw `Error("min: the sequence is empty")` (or `max:`), and the added
      `minOrNull()`/`maxOrNull()` return `null`.
  - **`firstOrNull` and `lastOrNull` take a predicate.** `lastOrNull` tests from the end, so it stops at the
    first match from there.
  - **`contains` is declared only for the scalars** (the numeric types, `string`, `bool`, `char`), whose `==`
    agrees on every target. `==` on a type parameter has no faithful form (C# has none on an unconstrained `T`,
    and TS compares a record by reference). For other element types, `xs.any((y) => y == x)` spells the
    comparison at a concrete type. `Set` keys are `IMapKey` (`string` or an integer scalar), and PHP `==` is emitted as
    `===`, so `Set` equality agrees too. A generic body that compares two `T` values with `==` is a known
    pre-existing gap, not new here; SPEC lists it.
  - **Arithmetic, bitwise and ordering operators on a type parameter are refused in sema.** Before, `a + b` on
    `T: INumber` reached csc as CS0019 and printed on TS without the §3.C wrap. Refusal:
    `typeparam_arithmetic.pg`.
  - **`toArray()` is a per-target binding** (C# `ToArray()` / `Clone()`, TS `slice()`, Python `copy()`, PHP a
    new `ArrayObject` over a copy), since the language has no sized array construction.
  - **The sort's range helper is std-reserved** (`__pgSortRange`), so user code cannot call it.
  - **std.collections now emits a file** on TS, Python and PHP wherever it is imported or linked, because `Set`
    and `Queue` are emitted declarations (D21). A user type named `Set` or `Queue` now collides with them in the
    shared closure namespace (SPEC §11) when std.collections is imported.
  - **Tests beyond the list:** `extension_specialization.pg` (a user generic extension beside three
    specializations, and a generic body that takes the generic one). The edge cases Spark asked for are in
    `seq_sum_wrap.pg` (every integer width, `f64` order, `f32`) and `seq_min_max_empty.pg` (NaN first, middle and
    last; empty `min`/`max` and the `OrNull` forms).

## Slice 7 — R7: `i53` (D15; kept: S7 measured `bigint` at ~2× in Node and ~2.5× in a Chrome Worker)

- Core: a numeric kind with width 53 and a `checked` flag. Widening: `i8`..`i32`, `u8`..`u32` → `i53`
  implicit; `i53` → `i64` implicit; every narrowing explicit. `i53` is an `IMapKey`. Bitwise operators and
  shifts on `i53` are refused with *"cast to `i64` or `u64` for bit operations"*.
- Manifests: `scalarType` (`long` / `number` / `int` / `int`) and a `checkInt53` template per target; every
  `+ - * ++ --` result and every narrowing cast into `i53` goes through it. On TS the check is a range compare
  (`x > 9007199254740991 || x < -9007199254740991` → throw), not `Number.isSafeInteger`: the operands are
  already integers, and S7 measured the range compare as free and `isSafeInteger` at +20 % in Chrome. `/` truncates toward zero and `%`
  takes the dividend's sign, as for the other integers.
- Scalar extern block: `i53.parse`, `tryParse`, `parseHex`, `tryParseHex`, `toHex(minWidth)`, `toString`.
- Tests: T7.1–T7.8.
- **Built (2026-11-30).** Settled while building it (PRD §3.7 "Settled while building slice 7"):
  - **The check is a spec map, not a `checkInt53` template.** `spec.checkInt` is keyed by the checked type's
    name (`{ "i53": { "template": "__pgCk53($x)", "requires": ["pgCk53"] } }`), and the existing `fn wrap`
    builtin applies it: a type with a `checkInt` entry takes its check and requires its preludes; every other
    type takes its `wrapInt` row as before. The Core lists the checked types once (`kCheckedIntTypes`). The
    loader refuses a plugin that has no entry for a checked type, an entry whose template lacks `$x`, an entry
    that names an undeclared prelude, and a type with both a `wrapInt` row and a `checkInt` entry
    (anti-silent-drop; `docs/plugin-authoring.md`).
  - **The language has no `++`/`--`**, so the edge cases use the compound forms. On `i53`, `s op= v` always
    expands in lowering (no native compound checks a range). The emitter folds it back to `op=` only when the
    operator printed as plain infix, so C# `h /= d` stays short and `h = __PgRt.Ck53(h + d)` stays expanded.
  - **Integers have no `toString` member**; interpolation (`"${x}"`) and `print` are the stringify path. T7.3
    tests those instead.
  - **What each target checks.** Every `i53` result is either checked or provably in range:
    - TS checks `+ - * / %` and negation of a non-literal: `/` is `Math.trunc(a / b)`, then checked. The check is
      `!(x >= -MAX && x <= MAX)`, which also catches `NaN` (`x / 0` on `0`), and it returns `x + 0` so a `-0`
      result prints as `0` like the other targets.
    - C# checks `+` and `-` through `Ck53`, and `*` through `Mul53` (`checked(a * b)` inside the helper only, so
      a product past `long` throws the same `OverflowException`). `/`, `%` and negation print plain: their result
      cannot leave ±(2⁵³−1) when the operands are in range.
    - Python and PHP check `+ - * / %` through the same `fn wrap` arm as the other integers, and print negation
      plain. On PHP a product past 64 bits becomes a float, and the check refuses any value that is not an `int`.
    - The overflow text is .NET's `"Arithmetic operation resulted in an overflow."` on all four.
  - **Division by zero is not a portable outcome** (C# throws `DivideByZeroException`, TS `NaN` fails the check,
    Python `ZeroDivisionError`, PHP `DivisionByZeroError`). SPEC §9 says so; the conformance programs do not
    divide by zero.
  - **Casts.** `i53` → `f64` is implicit (exact). Into `i53`: from `i64` the value is range-checked; from `u64`
    too, through a separate helper on C# (`Ck53U`) and PHP (`__pg_ck53u`), since PHP holds a `u64` at or above
    2⁶³ as its negative bit pattern; from `f64` a NaN, an infinity or a value at or past ±2⁵³ throws, and
    anything else truncates toward zero.
  - **`toHex`/`parseHex` on `i53` use 64-bit two's complement** (`(-1).toHex()` is `FFFFFFFFFFFFFFFF`), like
    `i64` and .NET `long.ToString("X")`; `parseHex` refuses a bit pattern outside ±(2⁵³−1).
  - **Fixed along the way:** `(u64)` of a negative narrower integer printed the negative value on TS
    (`BigInt(a)`) and Python. It now wraps (`BigInt.asUintN(64, BigInt(a))`, `a & 0xffffffffffffffff`), as C#
    does.
  - **`capability.cpp` is unchanged**: `i53` is not a feature row. Every plugin must declare its check, so no
    target can lack it.
  - **Tests.** T7.1–T7.8 as listed. T7.1 covers `MAX ± 1`, `2³²·2³²`, the largest square
    (94906265² = 9007199136250225, and (94906265+1)² throws), `MIN / 2`, and the sign of `-0` through `1 / (f64)x`.
    T7.2 includes `u64.parseHex("FFFFFFFFFFFFFFFF")` and `(u64)` of a negative `i53` through `toHex`. T7.4 is
    `Map<i53, string>` plus `Set<i53>` (`add`/`has`/`remove`/`count`/`toList`).

## Slice 8 — R8: scale fixes + the guard (D16, D17, D18)

Order from S10's profile: the per-root facts first (TS's dominant cost), then the output-key set (C#'s), then
the rest. The guard legs measure the result in CI; if a profile is needed again, it uses
`perf --call-graph dwarf` so that syscalls show their callers.

- **Output keys (S10):** `SectionOut::add` (`main.cpp:353`) keeps a set of the recorded outputs' keys instead
  of recomputing `outputKey` (a `weakly_canonical`) for every recorded output on each add. The same quadratic
  pattern in the shared-prelude group lookup (`main.cpp:638`) gets the same treatment.
- **Per-root facts:** the `crossModuleReferences` name index and owner/declaredIn maps are built once per root
  beside the other whole-closure facts; the per-file call takes the prebuilt index (`compiler.cpp:1816-1818`,
  `reachability.cpp:433-470`).
- **Bucketed slices:** decls bucketed by `originModule` once per root; `ModuleSlice` reads its bucket (the D21
  std slices included).
- **`loadImports`:** check `visited` before resolving and reading (`compiler.cpp:1025-1050`).
- **Parse cache:** the std core, std modules, lib prelude and user modules parsed once per process, keyed by
  canonical path + content hash; each compile gets an immutable shared AST or a cheap clone. Used by the CLI
  across tops (the D16 many-tops answer, keeping P41 D4's per-root compiles) and by the LSP across analyses.
- **The guard (D17):** `tests/scale/gen-scale-project.ps1` and `tests/scale/run-scale.ps1` (T8.1–T8.2). The
  fixture uses what slices 1–4 add, so the gate measures the real library's shape (T8.1). Two
  parallel `ci.yml` legs, `scale / typescript` and `scale / csharp`, on the existing build artifact with
  `timeout-minutes: 5`, each failing above **60 s** for the 800-module cold build or above **2.3** for
  t(800)/t(400). **Blocking from this PR on.** An `nx` target per output (`polyglot:scale-ts`,
  `polyglot:scale-cs`), each building the whole fixture in one run. Acceptance: ≤ 30 s per target in the PR's
  runs; a shortfall goes back to the maintainer.
- File the LSP incremental-analysis issue (D18); link it from the PRD.
- Tests: T8.1–T8.6.
- **Built (2026-11-30).** Settled while building it (PRD §3.8 "Settled while building slice 8"):
  - The per-root facts are one lazily built `ClosureIndex`.
  - The buckets are per-origin slot lists that `ModuleSlice` moves out and back.
  - `ModuleResolver` is `locate` + `read`.
  - The **emit-skip** (`LibConfig::moduleProduced`): a module the build already produced is not lowered or
    emitted again.
  - The parse cache keeps clean parses, compares the full text, and serves a deep copy (`Own<T>`) with the file
    ids rewritten.
  - The 50-top fixture is timed cold only.
  - The ratio gate is scaled to the work (closure lines over the roots), because the 50-top fixture's work grows
    ×2.16 when N doubles. The limit stays 2.3, read as "linear is 2.0".
  - Measured on three CI runs (cold, 800 modules): one top 1.7–3.4 s, 50 tops 31–42 s, on either target; which
    target is slower is runner variance. All are under the 60 s gate (~1.4× headroom over the worst). The 50-top
    shape misses the ≤ 30 s acceptance; per D17 that goes to the maintainer, and the cross-root reuse it needs
    is #86 item 3.
  - The ratio reads the fastest build of each size, over the phases and rounds a shape measures. At one top, the
    cold, no-change and touch rows are each a full build (the CLI keeps nothing across processes), and a
    sub-second fast run made the plain cold ratio noisy (2.15 once). The 50-top shape runs two interleaved rounds
    (400, 800, 400, 800): with one timing per size, its scaled ratio read 2.03–2.23 across runs. The 60 s gate
    reads every cold build at 800 modules; the slowest must pass.
  - The LSP issue is #86.

## Slice 9 — docs

- SPEC: §3 (scalars: `i53`, bit casts, `toHex(minWidth)`, hex parsing), §4.2 (one constructor), §4.5 (enums
  are `i32` underneath: casts, `isDefined`, same-enum bitwise ops, `hasFlag`; a match no arm fits throws
  `non-exhaustive match` on every target), §4.7 (`Meta.members`,
  `memberGroups`, the matching rules, exact-type `Meta.member`), §6.2 (indexers on extern classes, if S4), §7
  (`super`), §8 (`std.binary`, `std.encoding`, `std.encoding.codepages`, `std.sequences`, `Set`, `Queue`,
  `std.meta`), §9 (rows: bit-cast NaN payloads, `i53`, encodings follow .NET 10; remove the two-word `Long`
  row), §10 / §10.1 (the new refusals; `super_method` leaves the list), §11 (the `__polyglot_std_*` files,
  stated as a **stable contract**: host code names the basename and each page module's accessor `cpNNN()`).
- `docs/plugin-authoring.md`: the `preludePerFile` trait now also routes non-core std modules to shared files;
  the reserved `__polyglot_std_` basename; the new binding keys (`Bytes.*`, bit casts, `superCall`…,
  `checkInt53`, enum casts).
- `docs/for-csharp-devs.md` and `docs/for-typescript-devs.md`: constructors → defaults + factories; LINQ →
  `std.sequences` (`OfType` → `mapNotNull`); `base.` → `super.`; `Encoding.GetEncoding` → `codePage`; enums
  and `[Flags]`.
- `docs/prd/PLAN.md` P42 entry (status, decisions, release notes); CLAUDE.md "Next step".
- Release notes: two constructors in one class are now an error (they miscompiled); `Meta.member` on an
  inherited member is now an error (it returned `null`); a cast to a class and a type name as a value are now
  errors (they miscompiled); TS enum `|` works; a match no arm fits throws `non-exhaustive match` on every
  target (C#, PHP threw other exceptions; Python took the last arm); TS/Python/PHP output gains
  `__polyglot_std_*` files.
- **Built (2026-11-30).** Most of the SPEC, plugin-authoring and SPEC §11 text landed with the slice that built
  each feature; this slice filled the rest:
  - SPEC: the encodings row in §9, `Meta.member` on an inherited member in §4.7, extern indexers in §6.2;
  - `plugin-authoring.md` §3.3 "The P42 bindings": `Bytes.*` and its unchecked primitives, the bit casts,
    `<scalar>.__pgParse`, `i53`, enum casts (no key), `super`;
  - both developer guides: `i53` and the bit casts, `super.`, LINQ / array methods → `std.sequences`, `Set` and
    `Queue`, a binary-data and encodings section; a stale `init(…)` in each became `constructor(…)`;
  - `docs/prd/PLAN.md`'s P42 entry, with release notes for `.pg` authors and plugin authors;
  - CLAUDE.md.
- **Settled while building it.** The release notes add two items the list above missed:
  - `Set`, `Queue`, `Bytes`, `BinaryReader` and `BinaryWriter` became std names;
  - a third-party plugin needs the `SuperCall`/`SuperMember` rules and a `checkInt` entry for `i53` to load.

  The manifest schema stays 2. The `checkInt53` binding key this plan named does not exist: `i53` is a
  `spec.checkInt` entry (slice 7).

## Slice 10 — end gate (CI)

Push; `ci.yml` is the gate. Read failures with `--log-failed`; fix only that. If the new conformance
programs push the `conformance` leg past ~4 minutes, shard it into two matrix legs (`-Shard 1/2`, `-Shard
2/2` in `run-conformance.ps1`). That is the P41 D14 rule: parallelize, never drop a check.

- **Settled while running it (2026-11-30).**
  - `conformance` stayed at ~2.5 minutes, so it is not sharded.
  - `coverage` sets the run's wall. It needed 174–300 s for the same work, depending on the runner; the
    slice 8 head took 303 s in all. Splitting it into jobs would not help: an artifact round trip of the
    instrumented build and a merge job cost more than they save. So the fixed costs were cut instead:
    - the arm-trace fold moved from a per-record PowerShell loop to compiled C# (`scripts/arm-trace-fold.cs`),
      ~35 s → ~2 s, byte-identical lcov;
    - gcovr comes from pip (the same 5.0) instead of an `apt-get update`, ~15 s.
  - No check was dropped.

---

## §T — Test matrix

Locations: conformance programs in `tests/conformance/programs/` (`.pg` + `.expected`, or
`programs/<dir>/entry.pg` for a multi-module program, run on all four targets by `run-conformance.ps1`);
refusals in `tests/refusals/fixtures/` (header `// REFUSED (P42 Dn): …`, run by `run-refusals.ps1`); unit tests
in `tests/MintPlayer.Polyglot.Tests/src/tests_p42_<area>.cpp` (the P41 split convention: one
`run_p42_<area>()` per file, registered in `tests_main.cpp`, `.vcxproj`, `.filters` and `CMakeLists.txt`). A
program that legitimately refuses on PHP goes into the runner's pinned `$expectedRefusers` (G28) with a comment
naming its gate.

**Golden sources.** Most `.expected` files are hand-written from the specified behaviour; the differential run
checks the four targets against each other. The encoding goldens (T2.x) come from **native .NET** through the
generator, because the four targets share one `.pg` table set and would agree with each other even when wrong.

### R1 — binary data (slice 2)

| ID | File | Pins |
|---|---|---|
| T1.1 | `bytes_basic.pg` | `Bytes(n)` zero-fills; index get/set; `length`; `slice(start, end)` is a copy of `[start, end)` (writing it leaves the source unchanged; `slice(n, n)` is empty); `copyTo` with **overlapping** ranges in one buffer (memmove semantics) both directions; `fill`; `fromList`/`toList` |
| T1.2 | `bytes_bounds.pg` | index `-1`, `length`, `slice` with `start > end` or past the end, and `copyTo` out of range each throw the same `Error` text (caught and printed) |
| T1.3 | `binary_reader_le.pg` | every width LE at 0, 1, −1, min, max; `position` advances; setting `position` jumps back and forward; `remaining` |
| T1.4 | `binary_reader_be.pg` | the same for BE (`u16 i32 u64` …) |
| T1.5 | `binary_reader_eof.pg` | a read that crosses the end throws one `Error` text and leaves `position` unchanged; setting `position` to `-1` or past `length` throws |
| T1.6 | `binary_writer_roundtrip.pg` | write every width LE and BE, `toBytes`, hex-dump, read back equal; growth across several doublings (1,000 writes); a length prefix back-patched through `position`; setting `position` past the end then writing grows with zero fill; `toBytes` is a copy |
| T1.7 | `float_bits.pg` | `toBits` printed with `toHex` for 0.0, −0.0, 1.0, −1.0, 0.1, ±∞, `f64` max, min subnormal; `f32` likewise; `fromBits(toBits(x)) == x` for each; a NaN payload asserted only through `isNaN` |
| T1.8 | `hex_text.pg` | `toHex()` on every width incl. negatives (two's complement at the width: `(i8)-1` → `FF`, `(i64)-1` → 16 × `F`), 0 → `0`; `toHex(4)` on 255 → `00FF`, `toHex(2)` on 0xABC → `ABC` (never truncates); `parseHex` upper/lower case, each width's max; `tryParseHex` → `null` for overflow, empty, `0x` prefix, sign, whitespace, a non-hex digit; `parseHex` throws one text |
| T1.9 | `file_bytes.pg` | `writeBytes` then `readBytes` of all 256 byte values in the runner's work dir (the `file_io.pg` precedent) |
| T1.10 | unit `tests_p42_binary.cpp` | per-target emitted spelling of `Bytes(n)`, `b[i]` read/write (native subscript on C#, the checked helper on TS/Python/PHP), `copyTo`, the `DataView` multi-byte reads, the bit casts: four goldens |
| T1.11 | unit, same file | a manifest copy missing one `Bytes.*` or bit-cast key fails load naming the key (anti-silent-drop) |
| T1.12 | unit, same file | `std.binary` emits nothing when not imported (reachability) |

### R2 — encodings (slice 3)

| ID | File | Pins | Golden |
|---|---|---|---|
| T2.1 | `encoding_utf8.pg` | ASCII, BMP, astral; a lone surrogate encodes to `EF BF BD`; invalid input (overlong, truncated, `ED A0 80`, `F4 90 80 80`, a stray continuation) decodes with maximal-subpart U+FFFD counts; the BOM is kept by `decode`, dropped by `skipBom` | .NET |
| T2.2 | `encoding_utf16le.pg` | an astral pair; lone surrogates both ways → U+FFFD; an odd trailing byte → one U+FFFD; `FF FE` kept by `decode` | .NET |
| T2.3 | `encoding_ascii.pg` | bytes ≥ 0x80 → `?`; non-ASCII chars → `?` | .NET |
| T2.4 | `encoding_sbcs_windows.pg`, `encoding_sbcs_dos.pg`, `encoding_sbcs_iso.pg` (3 programs) | per single-byte page (Windows 874, 1250–1258; DOS 437 … 869; ISO-8859-1 … -9, -13, -15): an FNV-1a hash of the code points from decoding all 256 bytes, and hashes of the best-fit and strict encodes of every BMP scalar | .NET |
| T2.5 | `encoding_sbcs_vectors.pg` | explicit vectors: `Ā` → `A` on 1252, `€` → `0x80` on 1252, the bytes .NET maps to C1 or PUA on 874/1255/1256 listed, a DOS box-drawing char round-trip on 437, an ISO-8859-15 `€` at `0xA4` | .NET |
| T2.6 | `encoding_cp932.pg`, `encoding_cp936.pg`, `encoding_cp949.pg`, `encoding_cp950.pg`, `encoding_cp1361.pg` (5 programs) | per DBCS page: the hash of decoding every lead × trail pair, the hash of best-fit encoding every BMP scalar; explicit vectors: an invalid pair with an ASCII trail consumes both bytes and yields the page substitute (U+30FB on 932, `?` elsewhere); a lone lead byte at the end; 932 half-width katakana; an EUDC pair → PUA; `¥` → `0x5C` on 932; a Johab Hangul syllable on 1361 | .NET |
| T2.7 | `encoding_bestfit_vs_strict.pg` | an astral char → `??` (best-fit), a lone surrogate → `?`, the same strings through `withReplacementFallback()` | .NET |
| T2.8 | `encoding_decode_range.pg` | `decodeRange` with offsets; a DBCS pair split by the range end; out-of-range arguments throw one `Error` text | .NET + hand |
| T2.9 | `encoding_codepage_lookup.pg` | `codePage` for each of the 42 pages returns an encoding that round-trips a sample; 28600, 0 and 65001 → `null` | hand |
| T2.10 | generator `-Verify` in CI | the committed tables and goldens equal a fresh .NET 10 dump, in the Linux CI leg (S12) | .NET |
| T2.11 | unit `tests_p42_encoding.cpp` | a program importing only `std.encoding` emits no page table; importing `std.encoding.cp932` emits exactly one page, as its own `__polyglot_std_encoding_cp932` file on TS | — |
| T2.12 | unit, same file | every generated module name resolves through the std registry; the generated `.cpp` header names the .NET version | — |
| T2.13 | `encoding_can_encode.pg` | per page, a hash of the `canEncode` result over every BMP code point, plus vectors: a best-fit-only char (`Ā` on 1252) is `false`; an astral code point is `false` on every code page and `true` on UTF-8/UTF-16LE; a lone surrogate is `false` everywhere; `?` itself is `true` | .NET (replacement-fallback encoder) |
| T2.14 | unit, same file | every `std.encoding.cpNNN` module imports `std.encoding` and nothing else (no page reaches another page); `std.encoding.codepages` imports all 41 | — |

The five DBCS programs are separate so the parallel runner spreads them; S8's table format and the measured
leg time decide whether a sweep samples or covers every pair.

### R3 — `Meta.members` (slice 4; slice 1 for T3.10)

| ID | File | Pins |
|---|---|---|
| T3.1 | `meta_members_roundtrip.pg` | a class with `f64`, `i32`, `bool`, `string` and a record member under one attribute with array arguments, each matched by an exact case; the list is in declaration order; `get` → printed case; `set` then `get`; a `let` member has `set == null`; a setter given the wrong case throws one `Error` text |
| T3.2 | `meta_members_properties.pg` | attributed properties (getter + setter, getter only), so PHP's emulated-property call path runs; a getter-only property gets `set == null` |
| T3.3 | `meta_members_groups.pg` | a depth-4 chain through `memberGroups<T, A, V, C>`: groups base first, `typeName` per group; `classAttr` is the level's whole `C` value (both arguments printed); a level without `C` arrives with `classAttr == null`; an empty level (with and without `C`) is kept; each group holds only its own declarations |
| T3.4 | `meta_members_enum.pg` | an enum member through the `i32` case: `get` gives the integer; `set` with a declared value and with an **undeclared** value both round-trip (unchecked, D22) |
| T3.5 | refusal `meta_members_unmatched_case.pg` | a member whose type matches no case in `V`; the message names the member and its type |
| T3.6 | refusal `meta_members_ambiguous_case.pg` | two base-class cases (`Obj(CadObject?)`, `Entity(Entity?)`) both matching a `Line?` member with no exact case; the message names the member and both cases |
| T3.7 | refusal `meta_members_type_param.pg` | `T` is a type parameter (M6) |
| T3.8 | refusal `meta_members_not_attribute.pg` | `A` (or `C`) is not an attribute |
| T3.9 | refusal `meta_members_bad_union.pg` | `V` is not a union, or a case has 0 or 2 payloads |
| T3.10 | refusal `meta_member_inherited.pg` | `Meta.member<Derived, A>("baseField")`: refused, pointing at `memberGroups` (the D2 bug fix) |
| T3.11 | refusal `meta_member_groups_generic_base.pg` | a generic base in `memberGroups` |
| T3.12 | unit `tests_p42_meta.cpp` | C# and TS goldens of the desugared table for a two-member class; a module using `Meta.members` emits identical bytes compiled alone and through a root (P41 G1); an attribute never queried still emits nothing (P37 regression); an interface-typed member's base-case match is refused when a configured target lacks `interfaces:runtimeIdentity` and accepted otherwise; `std.meta` is emitted once (D21) |
| T3.13 | `meta_members_reference_case.pg` | a `Layer?` member through `Obj(CadObject?)`: `get` gives the case; `set` with a `Layer` works, with `null` works, with a wrong subtype (`LineType`) throws one `Error` text |
| T3.14 | refusal `meta_members_nullability.pg` | a `Layer?` member when `V` only has a non-null `Obj(CadObject)` case |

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
| T4.11 | unit `tests_p42_super.cpp` | per-target spelling goldens for call, read, write and compound write; the property modifiers; PHP refuses a write through its existing `propertySetters` stance (no `super:propertySet` gate, D11) |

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
| T6.5 | `seq_sum_wrap.pg` | an `i32` `sum` that overflows wraps identically (§3.C), unlike LINQ's checked `Sum`; every integer width; `f64` adds left to right (no compensated sum); `f32` |
| T6.6 | `seq_min_max_empty.pg` | `min`/`max` on an empty list throw one `Error` text; `minOrNull`/`maxOrNull` return `null`; a NaN first, in the middle or last is the result |
| T6.7 | `set_basic.pg` | `add` returns `true`/`false`; insertion order survives remove + re-add (re-added goes last); `has`, `count`, `clear`, `toList`; `string` and `i64` keys |
| T6.8 | `queue_basic.pg` | FIFO across the compaction threshold (10,000 interleaved operations); `dequeue`/`peek` on empty → `null` |
| T6.9 | `seq_names_collide.pg` | a user function named `count` and one named `map` beside the std extensions (PHP renaming, Python builtins) |
| T6.10 | `extension_own_typeparam.pg` | a user extension `fn List<T>.pairWith<U>(…)` (S1); `U` inferred from a lambda's return type, for an extension and for a free generic function (`spikes/slice0/s1/s1.pg`, `s1c.pg`), with `string`, `i64` and a class as `U` |
| T6.11 | refusal `set_key_f64.pg` | `Set<f64>` fails the `IMapKey` bound |
| T6.12 | unit `tests_p42_sequences.cpp` | std `Set`/`Queue` live in their own std file (D21), so no other generated TS file loses the global `Set` (S3: no manifest uses it today, and user classes named `Set`/`Queue` run on all four); `std.sequences` emits nothing when unused; a `T[]` receiver gets the same operations as `List<T>` (S2); a call takes the specialization for its element type; arithmetic on a type parameter is refused |
| T6.13 | `seq_map_not_null.pg` | `mapNotNull(x => x as Line)` over a mixed `List<Entity>`: non-`Line` items dropped, order kept, the lambda called once per item (logged) |
| T6.14 | `extension_specialization.pg` | a user `List<T>.describe` beside `List<i32>`, `List<string>` and `i32[]` specializations: each call takes its exact element type's, others the generic one, and a generic body takes the generic one |
| T6.15 | refusal `typeparam_arithmetic.pg` | `a + b` on `T: INumber` is refused at the `.pg` line |

### R7 — `i53` (slice 7)

| ID | File | Pins |
|---|---|---|
| T7.1 | `i53_arith.pg` | `+ - * / %` near ±(2⁵³−1): `MAX - 1 + 1` fine, `MAX + 1` throws one `Error` text (caught and printed); `-7 / 2 == -3`, `-7 % 2 == -1`; `+= 1`/`-= 1` at the edge (the language has no `++`/`--`) |
| T7.2 | `i53_casts.pg` | `i32` → `i53` and `i53` → `i64` implicit; `(i53)u64` above the range throws; `(i32)i53` wraps as the other narrowing casts do; `(f64)` exact |
| T7.3 | `i53_text.pg` | `parse`, `tryParse`, `parseHex`, `tryParseHex`, `toHex`, `print` and interpolation at the edges (integers have no `toString`) |
| T7.4 | `i53_map_keys.pg` | `Map<i53, string>` and `Set<i53>`: insertion order, `has`/`get`, keys print as plain integers |
| T7.5 | `u64_exact.pg` | exact `u64` stays: handle arithmetic, hex round-trip, a CRC64-style multiply-and-mask, all below 2⁶³ so PHP's published caveat does not apply |
| T7.6 | refusal `i53_bitwise.pg` | `&` on `i53`, with the cast hint |
| T7.7 | unit `tests_p42_i53.cpp` | widening and narrowing rules; `IMapKey` admits `i53`; every manifest has a `checkInt` entry for `i53` and a manifest without one is refused (anti-silent-drop); the emitted checks on all four targets |
| T7.8 | unit, same file | the emitted text for CRC64 constants above 2⁶³ (C#/TS/Python), since the four-target program avoids them |

### R8 — scale (slice 8)

| ID | File | Pins |
|---|---|---|
| T8.1 | `tests/scale/gen-scale-project.ps1` | deterministic generator (seeded): N modules, depth-5 hierarchies, ~5 imports per module, a few 5–10k-line modules, a `-Tops 1` or `-Tops 50` variant. A third of the modules use P42's per-build features: attributed members whose arguments combine enum flags, a class marker attribute per level, one `Meta.memberGroups` call, and imports from `std.binary` and `std.encoding` (so the D21 std files are produced). Writes into a temp dir; nothing committed but the script |
| T8.2 | `tests/scale/run-scale.ps1` | `-Target typescript\|csharp`: cold CLI build, no-change rebuild, one-file-touched rebuild (through the MSBuild package when `-NuGet` is given); prints a table; exits non-zero when the 800-module cold build exceeds 60 s or t(800)/t(400), scaled to the work the roots compile, exceeds 2.3 |
| T8.3 | `ci.yml` legs `scale / typescript`, `scale / csharp` | run T8.2 at N = 400 and 800, one top and 50 tops, on the build artifact, in parallel, under `timeout-minutes: 5`; **blocking** from this PR on |
| T8.4 | unit `tests_p42_scale.cpp` | through a counting resolver (`test_support`): every module's source is requested **once** per root, however many importers it has |
| T8.5 | unit, same file | two compiles of the same program in one process give identical output (the parse cache shares nothing mutable); an edited module invalidates its cache entry |
| T8.6 | unit, same file | the output of a 30-module, 3-top generated project is byte-identical with and without the per-root index (P41 determinism holds) |

### D21 — std shared files (slice 1b; T9.1 lands with slices 2 and 3)

| ID | File | Pins |
|---|---|---|
| T9.1 | `std_shared_identity/entry.pg` + `a.pg` + `b.pg` | a `BinaryReader` (slice 2) and an `Encoding` (slice 3) made in `a` pass `is BinaryReader` / `is Encoding` in `b` and in `entry`, on all four targets (one class identity) |
| T9.2 | unit `tests_p42_stdfiles.cpp` | two TS modules reaching `std.binary` emit one `__polyglot_std_binary.ts`, both import it, neither contains `BinaryReader`'s body; the core prelude is still copied per file; on C# no `__polyglot_std_*` file appears |
| T9.3 | unit, same file | a module using only extern-bound std (`std.math`) emits no std file and no import; two roots reaching different parts of one std module write identical bytes; a linked but unreached module still gets its file; the `__polyglot_std_` prefix is refused for user modules; a routed-apart module imports the std file from the entry's directory; a std module importing another (`cp932` → `encoding`) imports its file (slice 3) |
| T9.4 | CLI smoke (`tests/cli/run-cli-smoke.ps1`) | a pgconfig with two output directories: TS std files beside the entry; Python gets one copy per directory; the outputs record lists every std file; `polyglot build --check` reports clean after a build |
| T9.5 | CLI smoke, same script | the browser-build shape: in one output directory, root 1 takes an `Encoding` parameter and imports no page; root 2 imports only `std.encoding.codepages`. Each page file is written **once**, byte-identical to a build of root 2 alone. A Node host script loads `./__polyglot_std_encoding_cp932` with `import()`, passes its `Encoding` to root 1's exported function, which decodes a sample, and checks `instanceof` against the `Encoding` class root 1 imports |

### D22 — enums, and the S3a / S4 fixes (slice 1)

| ID | File | Pins |
|---|---|---|
| T10.1 | `enum_int_casts.pg` | `(i32)Color.Blue`, `(Color)4 == Color.Blue`, an undeclared `(Color)99` survives a round-trip through `(i32)`; `Color.isDefined(4)` / `isDefined(99)`; `match` on a declared value |
| T10.2 | `enum_bitwise.pg` | a flags enum: `\| & ^ ~` yield the enum; `hasFlag`; a combination used as an attribute argument and read back through `Meta.get` |
| T10.3 | refusal `cast_to_class.pg` | `(Line)x`: the message suggests `as` |
| T10.4 | refusal `type_name_as_value.pg` | `let c = Color` |
| T10.5 | refusal `enum_bitwise_mixed.pg` | `Color.Red \| Size.Big`, and `Color.Red \| 1` |
| T10.6 | unit `tests_p42_enums.cpp` | the TS golden of `a \| b` on an enum (native `\|`, no `.bor`); the C# goldens of both casts; an explicit enum value outside `i32` is refused. Added in the build: width changes through `i32`, the `isDefined`/`hasFlag` desugars, negative values and patterns, the cast-position parse rule (`(f)(x)`, `(x)!`, a next-line operand, a value in cast position), alias/repeated arms, an undeclared case, the enum-method and operator errors |
| T10.7 | `enum_match_undeclared.pg` | `(Color)99` reaching a `match` that covers every declared case without `_`: caught as `Error`, message `non-exhaustive match` printed, on all four targets (Python no longer takes the last arm); the same match with a `_` arm returns the `_` value |
| T10.8 | refusal `extension_member_collision.pg` | `extension fn List<T>.count(f: (T) => bool)` beside the bound `List.count` (S3a, `spikes/slice0/s3/s3a.pg`), and an extension named like a user class's method: both refused at the declaration, naming the member |
| T10.9 | `extern_indexer.pg` | a user `extern class` with `constructor(n)` and `operator fn get/set` bound per target (S4, `spikes/slice0/s4/s4a.pg`): `b[0] = 7`, `b[1] += 2`, a read loop summing `b[i]`; identical output on all four (today TS/Python/PHP emit `b.get`/`b.set`). Added in the build: `b[idx()] += v` and the same through a user class's indexer evaluate `idx()` once |
| T10.10 | `meta_member_record_field.pg` | added in the build: `Meta.member` on a record's positional fields returns their attributes (it lowered to `null`); a body member still resolves |

---

## Decision log (locked 2026-11-29)

Sources: **#83** = the answer on the issue (comment 7259326399); **Qn** = the grilling round; **#84** = the
Mercator review on the PR (comment 7259994541); **Sn** = a slice-0 spike outcome that settles a condition the
decision left open (`spikes/slice0/README.md`).

| ID | Decision | Source |
|---|---|---|
| D1 | **One PR** for all eight requests (rule 8), slices committed in order. R7 may drop out under D15's own exit (drops the feature, not a split); R8 stays. (S7: R7 stays.) | #83 |
| D2 | A dedicated `Bytes` extern type (C# `byte[]`, TS `Uint8Array`, Python `bytearray`, PHP `\ArrayObject`): `Bytes(n)` zero-filled, `length`, `b[i]` as `u8`, native `copyTo(target, targetOffset, sourceOffset, count)`, copying `slice(start, end)`, `fill`; no views; numeric `T[]` never lowers to typed arrays. The TS bounds check takes the shape S7 (b) and S7b measure fastest in a Chrome Worker: **an inline compare** over simple operands (the binding's `simple` form), the helper call where an operand is not simple (one evaluation per operand); `b[i]` reaches the bound templates through slice 1's extern-indexer fix (S4) | #83, #84, S4, S7 |
| D3 | `BinaryReader`/`BinaryWriter` written once in `.pg` over bound `Bytes` primitives, with a settable `position` and a growable, back-patching writer; the DWG bit reader stays library code | #83 |
| D4 | Signed bit casts (`f64` ↔ `i64`, `f32` ↔ `i32`), as the issue proposes; NaN payloads unspecified (a §9 row) | #83 |
| D5 | Hex text: `toHex(minWidth: i32 = 0)` (uppercase, two's complement at the width, zero-padded to `minWidth`, never truncated), `parseHex`/`tryParseHex` with one strict grammar | #83 |
| D6 | Encodings: one `.pg` algorithm over tables generated from .NET 10, embedded through a generated Core `.cpp`; .NET semantics (best-fit by default, strict option, the invalid-pair rule); conformance goldens from native .NET; no native codec on any target. `canEncode(codePoint)` counts exact encodings only (astral false on code pages, lone surrogates false everywhere, UTF-8/UTF-16LE true for every scalar). Table format (S8): per page one base64 literal of delta-coded decode runs + exact-encode exceptions + best-fit extras, emitted as adjacent ≤ 16,000-char raw-literal pieces. ACadSharp's hand 1252 table is `codePage(1252)!.withReplacementFallback()` (S9) | #83, Q6, S8, S9 |
| D7 | Each page is its own module importing only `std.encoding`; the dispatcher is `codePage(cp)` in `std.encoding.codepages`; on-demand loading through D21's per-module files | #83, Q7 |
| D8 | `Meta.members<T, A, V>()` with a **library-declared value union** `V` (option F), desugared in sema. Matching: exact payload first; else the single base-class case with a checked-`as` setter; zero or several is an error; nullability must match; scalars and generics exact only; enums through the `i32` case (unchecked setter); interface members exact-only when a target lacks `interfaces:runtimeIdentity`. `MetaMember`/`MetaGroup` live in `std.meta`. S5 validates | #83, Q4 |
| D9 | `Meta.memberGroups<T, A, V, C>()`: a separate intrinsic, base first, every level kept (empty and marker-less ones), `classAttr: C?` the whole attribute value; the library applies the folding rules; extern bases skipped, generic bases refused | #83, Q5 |
| D10 | `Meta.member` uses the exact-type lookup; an inherited member is refused (fixes the silent `null`) | #83 |
| D11 | `super.m()` / `super.p` / `super.p = v` through a `SuperRef` IR receiver and manifest templates; bare/static/abstract/missing/field `super` refused; Python write gated by `super:propertySet` if S6 fails. **S6 passed: no gate**; Python spells the two-argument `super(C, …)` everywhere | #83, S6 |
| D12 | One constructor per class or record, as an error; default parameters + named `static fn` factories documented; N-constructor lowering rejected | #83 |
| D13 | `std.sequences` in `.pg`, eager, returning `List`; `countWhere` instead of `count(pred)`; `mapNotNull` added (replaces `OfType`/`Cast`); v1 list in PRD §3.6; `flatMap`, `distinct`, `groupBy`, `toMap`, `skip`/`take` deferred. Receivers `List<T>` and `T[]` (S2); `map<U>` needs lambda-return type inference, built in slice 6 (S1) | #83, S1, S2 |
| D14 | `Set<T: IMapKey>` over `Map<T, bool>`, `Queue<T>` over `List<T>` with compaction, in `std.collections`; `Set` if TS can spell it without shadowing the global (S3), else `HashSet`/`OrderedSet`. **S3: `Set` and `Queue`** | #83, S3 |
| D15 | `i64`/`u64` stay exact `bigint` on TS; the two-word `Long` is rejected and its §9 row removed; a new checked `i53` (bitwise refused in v1). S7 measures Mercator's handle pattern in Node and a browser Worker, with dense handle keys (1..N, plus a few above 2³⁰) and ≥ 200 ms per case; R7 drops out if the gain is marginal. **S7: kept** (`bigint` ~2× in Node, ~2.5× in a Chrome Worker; a range-checked `i53` costs nothing measurable) | #83, #84, S7 |
| D16 | Scale: per-root index, bucketed slices, visited-before-read, a per-process content-hashed parse cache shared across tops (keeps P41 D4) and LSP analyses; an Nx target per output, the whole library in one run | #83 |
| D17 | Scale guard: generator + runner + two parallel `ci.yml` legs (`scale / typescript`, `scale / csharp`); the 800-module cold build fails above **60 s** per target, t(800)/t(400) ≤ 2.3; **blocking from this PR on**; acceptance ≤ 30 s per target, a shortfall goes back to the maintainer; S10 is the baseline. A third of the fixture's modules use attributed members with enum-flag arguments, a `memberGroups` call and `std.binary`/`std.encoding` imports | #83, Q8, #84 |
| D18 | MSBuild stays all-or-nothing (P28); LSP incremental analysis is a separate issue | #83 |
| D19 | New std modules bind on all four targets (the anti-silent-drop contract), so PHP is correct but slow; the DWG library targets C# and TS; PHP's u64 caveat stands | #83 |
| D20 | Code pages: **42** — Windows 874, 932, 936, 949, 950, 1250–1258; DOS 437, 720, 737, 775, 850, 852, 855, 857, 860, 861, 863, 864, 865, 866, 869; ISO-8859-1 to -9, -13, -15; Mac Roman 10000 (added in the slice 3 review: the DWG header's index 23); Johab 1361 — plus UTF-8, UTF-16LE, ASCII. ISO-8859-10 (28600) has no .NET table; the library falls back to 1252, as ACadSharp does | #83, Q7 |
| D21 | On `preludePerFile` targets (TS, Python, PHP), each non-core std module with emitted declarations is written once per output directory as `__polyglot_std_<module>` beside the entry and imported like a user module; extern-only modules emit no file; the core prelude stays per file; C# unchanged; P41 D4 dedupe and the outputs record cover it. A std file holds its whole module (no per-root pruning), so any root produces the same bytes; a page reached only by a second root is written once and shares the first root's `Encoding` class; the basename and page accessors are a stable contract (SPEC §11) | Q2, #84 |
| D22 | Enums are `i32` underneath: `(i32)e` and an unchecked `(E)n` are real casts; `E.isDefined(n)`; `\| & ^ ~` on two values of the same enum yield it and fold as constants (valid in attribute arguments); `e.hasFlag(f)`; no `flags` keyword. A cast to a non-scalar, non-enum type and a type name as a value become errors; TS spells enum `\|` natively. A match no arm fits throws `non-exhaustive match` on every target (today three different exceptions, and Python takes the last arm); a `_` arm on a fully covered match stays legal | Q3, #84 |
| D23 | The generator reads .NET 10 (the LTS CI pins); .NET 11.0.0's tables are identical (checked 2026-11-29); `-Verify` catches drift on a future runtime | Q7 follow-up |
