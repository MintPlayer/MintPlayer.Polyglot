# P43 — issues #85–#99: investigation evidence

Six read-only agents investigated the 13 issues on 2026-11-30, at `5e40f0d` (v0.10.8). Each traced its issues through
the code; none built or ran anything. The main session re-read the load-bearing claims (marked ✔) before writing
the [PRD](./PRD.md). Paths are relative to `src/MintPlayer.Polyglot.Core/src/` unless they start with another
top-level folder. Line numbers are at `5e40f0d`.

| Leg | Issues | Finding in one line |
|---|---|---|
| A | #89, #97 | No step makes the arms of `if`/`match`/`??` agree on one type, and C# cannot spell a narrow-int literal. |
| B | #91, #96, #99 | Three emit-time name rules are keyed too narrowly: own-file lets, `for` binders only, every declared name. |
| C | #93, #94 | Inside a generic body, a type parameter's bounds are never consulted. |
| D | #92, #95, #98 | Cast lookahead, union-case export lists and the import scope check each stop one case short. |
| E | #85, #90 | Std files follow each closure's entry, and Python output is not a package. |
| F | #86 | Each root of a build re-checks its whole closure; the LSP re-analyzes every open document on each keystroke. |

---

## A. Literal typing in conditionals (#89, #97)

**One gap, two symptoms.** A literal is typed from its own text. Contextual typing exists only when a value flows
into a typed slot. Nothing unifies the value-producing arms of a conditional with each other.

- `computeType` for `IntLit` (sema.cpp:4552) uses `intLitType` (206) and gets no expected type.
- `checkConvert` (~2860–3030) is the only contextual typing:
  - It handles `if`/`match` flowing into a slot arm by arm (2870–2884).
  - G3 retypes an unsuffixed literal in place to `i64`/`u64` (2954–2970), and R7 does the same for `i53` (2973–2985).
    The fit check is `intLiteralFits` (3053).
  - Otherwise `coerce()` (2514) wraps the node in a `Cast`.
- Binary operators go through `reconcileNumeric` (3104), which coerces the narrow side. That is why `key + 1` prints
  `BigInt(1)` on TS.
- `IfExpr` (4634–4651) returns the *then* branch's type and never unifies the arms.
- `match` joins arm types (`joinArmType` 6428, `checkMatch` 6441) but never coerces them.
- ✔ `??` (5239–5260):
  - With an `Option<T>` left side, it calls `checkConvert(rhs, elem, "'??' fallback")`.
  - With a native nullable left side (`i64?`), it never converts the right side. **That is #97.**
- `ListLit` (4614) takes the first element's type and converts nothing when there is no slot.

**Emission.**
- Lowering strips the suffix and emits `ir::IntLit(e.type, text)` (lower.cpp:1179). `ir::Cond` is built at
  lower.cpp:1348.
- The C# `Int` rule (`plugins/csharp/polyglot-plugin.json:296`) uses `intSuffix` (line 54), which has only `i64 L`,
  `i53 L`, `u64 UL` and `u32 U`. So `1i16` prints `1`.
- The C# `Cond` rule (line 564) is a bare `(c ? a : b)`. The `wrapInt` table (line 58, `(short)($x)`) exists but is not
  used for conditionals.
- The TS `Int` rule (`plugins/typescript/polyglot-plugin.json:248`) prints `0n` for a literal typed `i64`. A literal
  left as `i32` prints `0`.

**Contexts affected today:**
- `??` with a native nullable left side: `i64?`/`u64?` on TS, and `short? ?? 0` on C#.
- A free-standing `if` of narrow literals (#89, shape 1).
- `if c { lit } else { var }` as a call argument (#89, shape 2).
- A mixed-width `if`.
- A slot-less `match`.
- A slot-less list literal.

Slot-typed contexts are fine: a declared `let`, a return, a default parameter, a lambda result.

**Why a C# cast of the whole conditional covers shape 2.** `Cond.type` is already `i16` in the IR, so the C# rule
can cast on `node.type` without knowing the parameter type at the call site. `(c ? (short)1 : (short)0)` would also
work, but it is noisier.

## B. Names in emitted code (#91, #96, #99)

### #91: C# reads an imported module-level `let` bare

- Module lets lower to `ir::Global` with `originModule` (lower.cpp:542–554). The unit is the whole closure.
- Each output file is a slice (`ModuleSlice`, compiler.cpp:3340–3354, globals at 3351). So `module.globals.count`
  (emitter_base.cpp:1563) counts the file's **own** lets only.
- ✔ The C# manifest emits `using static <option.class>;` only when that count is non-zero
  (`plugins/csharp/polyglot-plugin.json:3063–3081`, the line at 3076).
- Every module's lets live in one shared `partial class <option.class>` (json:3200–3217).
- Imported functions are qualified through the `Call` rule (json:402–440, `node.linkCallee`/`isFree`,
  emitter_base.cpp:197).
- `Var` is a bare `ident(node.name)` (json:704–711). `ir::Var` has no "is module global" fact (ir.hpp:93 has only
  `liveModuleRead`), although sema knows it (sema.cpp:4715–4721).
- A free function in a file without lets fails the same way. The bug is not specific to class methods.
- **Other targets:**
  - PHP collects global refs over the whole unit (`scanGlobalRefs`/`moduleGlobals_`, lower.cpp:49–94, 478), so it is
    probably fine.
  - TS and Python import names through `buildImports` (compiler.cpp:3190). Not traced; the conformance program will
    prove it.
- **Pre-existing, out of scope:** the one shared `Lib` class means same-named lets or functions in two modules
  already collide on C# (CS0102).

### #96: C# CS0136 for a nested `let` reused later in the enclosing block

- The #41 fix is `CsScopeLegalizer` (lower.cpp:2152–2257). It runs from `lower()` (2266) when
  `Backend::forbidsShadowedLocals()` is set (csharp json:151, backend_spec_json.cpp:175, docs/plugin-authoring.md:194).
- It collects every `Let` and tuple name in a body, plus the parameters. It then renames only **`For` bindings** that
  collide, to `name__cs<N>` (the counter is per body, P41 D3).
- C# forbids a nested-scope local whose name is declared anywhere in an enclosing scope, even later. So every other
  binder can trigger CS0136:
  - nested `Let`;
  - `Use` names;
  - `catch` names;
  - `Let` tuple names;
  - block lambda parameters and locals;
  - `match` arm binders and block arms;
  - `is` binding patterns, whose C# pattern variables leak into the enclosing scope;
  - `LocalFunc`, which the pass does not enter at all.
- The scope-building statements are `If`, `While`, `For`, `Use`, `Try` (body, catch, finally), `LocalFunc`, block
  `Lambda` and `Match` arms.
- `__` names are reserved (capability.cpp:496–499), so a generated name cannot clash with a user name.
- The pass is one of four hand-written IR visitors. Each new IR node has to be added to all four.

### #99: the runtime-global check refuses an enum member

- `checkReservedNames` (capability.cpp:485–524) does the global check at 509–512.
- `NameCollector` (353–475) puts every declared name into one flat list. That covers function, value and type names,
  and also members, which are always qualified:
  - enum cases (376);
  - union cases and case parameters (381–384);
  - record fields (390);
  - class and interface members;
  - parameters, locals, lambda parameters, `catch` names and pattern binders.
- The list is the manifest's `identifiers.globals` (backend_spec_json.cpp:373):
  - TS json:87 lists `console`, `globalThis`, `Math`, `Number`, `String`, `BigInt`, `Array`, `JSON`, `Promise`,
    `Uint8Array`, `DataView` and `ArrayBuffer`.
  - Python json:225 lists `Exception`.
  - C# and PHP list none.
- **Position bug:**
  - Enum cases are reported at the enum's `e.pos` (376), although `EnumCase.pos` exists (ast.hpp:511).
  - Union cases are reported at `un.pos`, although `UnionCase.pos` exists (ast.hpp:525).
- Whether a union case name is a binding depends on the target:
  - C# declares a top-level `sealed record Circle`.
  - TS and Python build cases inline. Their manifests already say so with `unboundImports: ["unionCase"]` (TS json:212,
    Python json:151).
- **Python nuance:** a class-body attribute named `Exception` shadows the global for later class-body code (defaults,
  annotations), but not inside methods. Whether that matters depends on how the Python manifest lays out fields; it
  is checked in the slice.
- **Existing tests that pin the current behavior:** tests_engine_p37.cpp:573 and tests_p40_strings.cpp:391.

## C. Bounded type parameters (#93, #94)

**Shared root cause.** Sema keeps the type parameters in scope as a bare name set, `genericsInScope_` (sema.cpp:1095),
filled by `pushGenerics`/`popGenerics` (2123–2124). `GenericParam::bounds` (ast.hpp:150) is parsed and resolved
(`resolveBounds`, 2146), but only call sites use it (`satisfiesBound` 5563, `checkGenericBounds` 5662). Inside the
generic body, `T` is an opaque name.

### #93: `Map<string, T>.get` refused for `T: Named`

- ✔ The refusal is in `memberTypeOf` (1805–1819), when `hit.ownerExtern && isResult`. `nullableTypeParamIn`
  (1797–1804) finds `T?` with `T` in scope.
- `Map` is an `extern class` in the embedded prelude (compiler.cpp:55–74, `fn get(key: K): V?`).
- Its bindings all return a native null:
  - C# (json:4186): `TryGetValue(…) ? tmp : (T)null`;
  - TS (json:4872): `get(k) ?? null`;
  - Python (json:4157): `.get`;
  - PHP (json:316): `__pg_mget`.
- **Origin:** P40 slice 7 (`29d1376`). The rationale is in docs/prd/issue-73-library-grade/PLAN.md:788–795 and
  SPEC.md:557–564.
  - A user class's `T?` normalizes to `Option<T>`.
  - An extern class's `T?` does not, because its binding returns a native null.
  - Native `X?` and `Option<X>` are different representations.
- A user-written `T?` is **not** refused: `normalizeOptional` (1488–1495) rewrites it to `Option<T>`. Only an extern
  binding's result reaches the diagnostic.
- **Value types in .pg:**
  - There is no `struct` (SPEC.md:265–272).
  - `record` is a C# `record` (a class), and a union is an abstract record hierarchy.
  - Primitives and enums are value types, but they cannot satisfy a class or interface bound. `satisfiesBound`
    (5563–5569) accepts only a name match or `inheritsFrom` (1835).
- **Per target, with a class bound:**
  - C# emits `where T : Named` (emitter_base.cpp:924–938, csharp json:127). A class-type constraint makes `(T)null`
    legal and `T?` a nullable reference. With an interface bound, `(T)null` is CS0037.
  - TS emits `T extends Named`, where `T | null` is faithful.
  - Python and PHP erase the bound, and None/null are faithful.

  **Every target is already faithful with a class bound. The gap is only the blanket refusal.**
- **Pinned by:** tests/refusals/fixtures/extern_nullable_typeparam.pg, tests/refusals/run-refusals.ps1:137,
  tests_p40_nullability.cpp:237.
- **Edge case:** `satisfiesBound` does not reject a nullable type argument (`Registry<Named?>`).

### #94: `entry.name.toUpper()` with `entry: T` is emitted unlowered

- ✔ `checkMember` (5820–5862) types the member only when `knownType(recv)` (1825, a `types_` lookup). `T` is not in
  `types_`, so the result stays `tUnknown()` and no diagnostic is raised.
- `checkCall` (6001–6056) then sees an Unknown receiver for `.toUpper()`. `findExtension` fails, and `e.lhs->extKey` is
  never set (6013). Lowering reads `extKey` (lower.cpp:1398), so it never rewrites the receiver.
- The Unknown-receiver fall-through is lenient on purpose (6122). The call is emitted as written.
- **Lowering is correct.** Member lookup through a type parameter simply does not exist in sema.
- **Also silently Unknown today**, with every check that depends on the receiver skipped:
  1. Field and property reads through `T`:
     - getters are not recorded by `noteDirectCall` (5853);
     - go-to-definition and hover are missing.
  2. Method calls on `T` (6066–6119):
     - arguments are not checked, and the return type is Unknown;
     - lambda arguments are not instantiated, and defaults are not filled;
     - a typo such as `entry.nme` is never reported.
  3. Std extensions on a member of `T` (this issue).
  4. Operators a bound declares:
     - `checkBinary` gates on `knownType(lt)` (5293, 5363);
     - the comment at 5171 claims a bounded `T` resolves first, but `refuseTypeParamOperator` (5172) refuses by
       `genericsInScope_` alone;
     - to be confirmed by spike S6.
  5. Unary and compound operators, and indexers (5084, 5139).
  6. Assignability of `T` to its bound, which is lenient.
  7. `x.anything` on an **unbounded** `T`, which is accepted silently.

  `Meta<T>` stays a deliberate M6 refusal (3744).

## D. Front end (#92, #95, #98)

### #92: `(Flags)(i32)(u16)x`

- ✔ `isCastAhead` (parser.cpp:1298) looks ahead at fixed offsets: name, `)`, then the following token.
  - After a **primitive** name, `(` and `-` are allowed, because primitives are reserved words (1277).
  - After any **other** name, the following token must be in `beginsCastOperand` (1307), and `(` is excluded **on
    purpose**: `(twice)(4)` calls a function value (P40 review r5, comment at 1290–1297).
  - Sema then turns `(Color)(n)` into a cast, the same way it treats `i32(n)`.
- `(Flags)(i32)(u16)x` therefore parses as a call of `Flags` with the argument `(i32)`, which leads to "undeclared name
  `u16`".
- .pg does have first-class function values (`isLambdaAhead` parser.cpp:1329, `checkFnRef` sema.cpp:4755), so the `(`
  exception has to stay.
- **Reserved words.** `lexer.cpp:16–35` makes these hard keywords: `actual`, `expect`, `open`, `when`, `with`, `use`,
  `in`, `static`, `private`, `async`, `extern`, `operator`, `constructor`.
  - The ~40 sites that call `expect(TokKind::Identifier, "…")` (`Parser::expect`, parser.cpp:128) fail with a bare
    "expected a parameter name".
  - The keyword token kinds form one contiguous range (token.hpp:28–39).
  - `from`, `as` and `is` are already contextual (parser.cpp:51).
  - `KwActual` and `KwExpect` are tested at parser.cpp:24–25, 260, 288, 309, 372, 401, 535 and 719–735.

### #95: union cases outside the declaring module

- Sema registers every case **globally** (`unionCtors_`, `unionCaseOwner_`, `unionAllCases_`, sema.cpp:1595–1613).
  A case name declared twice anywhere in a closure is a hard error (1600).
- **Variant 1 error** ("declared but not imported"): the P40 D16 scope pass records each case as a **value**
  (`ScopeChecker`, compiler.cpp:2197/2210). `scopeVisible` (2169) then requires the importer to list it (2184).
- **Variant 2 error** ("no export 'Circle'"): `validateImportNames` (2122–2137) exports a union's type name but not
  its cases (2136).
- **Variant 3 error** ("'Shape' is a type, not a value"): `checkMember` (5820) handles `Type.member` only for enums
  (5824) and statics (5833). A union falls through to the error at 4736–4742.
- **Patterns have the same gap:** `patternRefs` (2399–2401) judges constructor patterns against `values_`, so
  `match s { Circle(r) => … }` in another module also needs the case imported.
- **No target needs to import a case:**
  - C# declares top-level records (json:3883).
  - TS builds the tagged object inline (json:3952; `unboundImports: ["unionCase"]` at 212).
  - Python builds tagged dicts (json:151).
  - PHP imports no names.
- The emit side already drops `unionCase` names from named imports (`classify`/`splitTypeOnly`, compiler.cpp:3203,
  3677–3688). **Risk to check:** an import that names only a case must not emit an empty `import {} from` on TS or
  `from x import` on Python.
- SPEC.md:1587–1589 documents the emission.

### #98: a second `import { … } from "./a"` is ignored

- `loadImports` (compiler.cpp:2469–2531) records a graph edge (2508) and a scope edge (2512) for **every** statement.
  Only loading is deduplicated, through `visited` (2515).
- ✔ `scopeVisible` (2176–2187) walks the importer's edges and **returns at the first edge** whose file matches. A
  name listed only in a later statement for the same module is never found.
- Secondary bug: `validateImportNames` (2527) runs after the `visited` `continue`. A bad name in a second statement is
  never validated.
- The emitter writes one `ModuleImport` per edge (`buildImports` 3261), so two import lines. That is legal on TS and
  Python. The completion of missing names (3236–3254) already merges names across edges.

## E. Output layout (#85, #90)

**Where a std file goes.**
- The Core emits each std module as a `ModuleFile{stdModule=true}` named `__polyglot_std_<mod>` (compiler.cpp:2081–2084,
  3579–3589, 3795–3800). It does this only when the manifest sets `preludePerFile` (3545, 3616), which means TS, Python
  and PHP.
- C# has no std files. Its std code goes into the entry or into one `__polyglot_prelude` file (3801–3821,
  main.cpp:591–730), which also follows the entry.
- ✔ compiler.cpp:3617–3623 sends every std origin to `moduleOutputDir("")`, the **entry's** directory. The host does
  the same (pgconfig.hpp:851–856, 874, 877–880).
- The entry is the root of one `compile()` call (main.cpp:623–634).
- **Result: one copy per closure root, in a directory that depends on the import graph (#90).**

**Why Python and PHP cannot share one copy today.**
- `moduleOutputDir` is installed only for `crossDirImports` targets that have include rules (main.cpp:492–499).
- Only TS declares `crossDirImports` (`plugins/typescript/polyglot-plugin.json:4`).
- `resolveClosureOutputs` refuses a closure split across directories on every other target (pgconfig.hpp:882–888).
- `relativeSpecifier` (compiler.cpp:3161–3183) is lexical. Non-crossDir targets get the bare basename.

**Python (#85).**
- `module.imports` (python json:1395–1460) emits `from <basename> import …`. A process caches it as top-level
  `sys.modules[basename]`, so two output directories that each have `util.py` share one entry.
- A relative import (`from .util import f`) needs a package:
  - an `__init__.py` in every directory;
  - the entry run as `python -m pkg.main`, because a relative import fails in `__main__`.
- Relative imports do not depend on where the package sits, so no package-name option is needed.
- The conformance runner runs `python -X utf8 <file>` from the script's directory (tests/conformance/run-conformance.ps1:347).
  Its `.py` poison check (~261) must allow `__init__.py`.

**PHP.**
- `require_once __DIR__ . '/x.php'` (php json:3787) is keyed by path, so same-named files in two directories do not
  collide.
- Std functions are guarded with `function_exists`, so a second, **different** copy would be silently ignored. Today
  the copies are byte-identical.
- PHP needs only a template change to compute a relative path, which would earn it `crossDirImports`.

**The content of a std file must not depend on the closure that writes it** once one copy serves the whole build.
Today two things make it closure-dependent: the PHP namespace option and unit-wide overload mangling.

## F. Incremental analysis (#86)

**The CLI build with N roots.**
- ✔ The roots are the inputs that no other input imports (main.cpp:1221–1234).
- The loop (1235–1247) is `for target { for root { emitOne }; writeSharedPrelude }`. Each (target, root) pair is a
  separate serial `compile()`, and sema, which does not depend on the target, reruns for each target.
- `moduleProduced` (615–622) only skips **emitting** a module that an earlier root already wrote.

**Per `compileImpl` (compiler.cpp:3420–3825).**
1. `parseCached` deep-copies the AST and restamps it.
2. `runFrontEnd` (2943–2985) links the closure into **one merged `CompilationUnit`** (`loadImports` 2469–2532,
   `mergeDecls`), then runs `check()` (sema) and `ScopeChecker`.
3. `injectStdOverlays` and `checkCapabilities` change the checked unit for the target (3449, 3452).
4. `checkReservedNames` runs (3518).
5. `lower()` lowers the **whole closure** (3541).
6. The emit is partitioned (3572–3821).

Everything except the emit repeats for each root, so the cost is O(roots × closure). Nothing is timed:
`parseCacheStats()` exists but nothing calls it, and P42 PRD.md:643 says sema is "not profiled yet".

**What sema produces.**
- `Checker` (sema.cpp:486) holds 41 flat tables keyed by bare name over the merged unit. It is a closure-wide context,
  not a per-module one.
- Results are written in place on the AST: `Expr::type`, `linkName`, `uniqueName`, `extKey`, mangled names.

**What blocks reuse across roots.**
1. **A flat namespace per closure.** Two unrelated roots may each declare a `class Foo` today. One check over both
   would reject that.
2. **Closure-dependent names.**
   - `assignLinkNames` (sema.cpp:675–716) decides C# link-name clashes from the whole unit's call sites.
   - `uniqueName` (1669–1683) mangles when a name is declared in more than one module **of this closure**.
   - So P41 D4 ("a shared module's output is a function of its own source") **probably fails** for clashing free
     functions: the first root to emit the shared module fixes its names, and a later root's call sites may use a
     different one.

   This is a probable latent miscompile. It is not reproduced yet (spike S3).
3. Sema mutates the AST, and the overlay and capability passes mutate it again after sema.
4. Body checking keeps side-channel state: `callSites_`, `fnRefSites_`, `valueLambdaKeys_`, `bodyKey_`, `checkFlow`
   and the model recorder.
5. Some inputs differ per root: file ids, the entry origin `""`, per-origin options, and the DFS merge order.

**Options.**

| | Option | Size | Notes |
|---|---|---|---|
| A | One check over the union of the roots that share modules, then lower and emit per root | L | About one single-root build (~3 s). Fixes blocker 2. Needs blocker 1 settled (one namespace per connected component). |
| B | A per-module cache of checked state, keyed by text hash + import interface hashes + options | XL | Serves the LSP too, but sema is not modular. A missing key input is a silent miscompile. |
| C | Run roots in parallel (front end and lower in parallel, emit in root order) | M | ~3–4× on a runner (41 s → ~11–14 s). Needs an audit of mutable statics. Leaves blocker 2. |
| D | Share the target-independent front end across targets | S after A | Halves a two-target build. Needs a unit clone. |

**The LSP.**
- `runLsp` (main.cpp:2392–2480) is a single-threaded, blocking read loop.
- `didChange` (2437–2444) stores the full text (sync kind 1, 2420) and re-analyzes **every** open document.
  `didChangeWatchedFiles` (2445–2448) does the same.
- `analyzeDoc` (2050–2077) reloads pgconfig, analyzes the whole closure (parse is cached, sema is not), runs
  `checkReservedNames` per target, and publishes.
- `BufferResolver::read` (1977–1983) calls `fs::equivalent` against every open buffer for every module it reads.
  That is O(open documents × closure) system calls.
- `didClose` (2449–2453) erases `text_` and `model_`, but not `sources_` (a leak), and never touches the parse cache.
- The parse cache (parse_cache.cpp:198–250) has a mutex (204). It replaces an entry when the text changes, but never
  drops one, so deleted and renamed files stay in a long-lived server.
