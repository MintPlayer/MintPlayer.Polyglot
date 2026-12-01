# P43 spikes (slice 0)

The questions, how each spike runs and its exit criterion are in `../PLAN.md` (Spikes). The results are recorded
here as they come in. Per CLAUDE.md, nothing that needs the compiler runs locally: S1, S2, S3, S6 and S7 run on CI
and print into its logs. Only S4 needs nothing but Python, and it ran locally.

## S1 — where the 50-top build's time goes (D14 stop point)

`build --timings` (permanent; `main.cpp` `runBuild`, `compiler.cpp` `PhaseTimer`) prints the totals per compile
phase. The phases are link, sema, scope check, target checks, lower, emit, and other (CLI, config, file writes). The
CI `scale /` legs print the table for every cold build.

Result (CI run 46450347338, 2026-11-30, ubuntu): the cold builds' share per phase.

| Shape | Target | Total | link | sema | scope check | target checks | lower | emit | other |
|---|---|---|---|---|---|---|---|---|---|
| N=800, 1 top | TS | 2.7 s | 17 % (2×) | 16 % | 4 % | 4 % | 9 % | 23 % | 26 % |
| N=800, 1 top | C# | 3.0 s | 20 % (4×) | 18 % | 4 % | 4 % | 10 % | 16 % | 28 % |
| N=800, 50 tops | TS | 41.9 s | 15 % (100×) | **30 %** (50×) | 8 % | 9 % | 16 % | 10 % | 12 % |
| N=800, 50 tops | C# | 46.7 s | 16 % (102×) | **33 %** (51×) | 8 % | 8 % | 17 % | 5 % | 13 % |

The parse cache works: 26 239 hits against 856 misses for 50 tops, so parsing is not the cost.

**The D14 stop point, read against these numbers.** The criterion was "link + sema + lower ≥ ~70 %". Taken
literally, those three are 61 % (TS) and 66 % (C#). The criterion named them as *the work every root repeats over
its closure*, and the table shows two more phases of exactly that kind: scope check and target checks, both run 50×
over the closure. With them the repeated front end is 77 % (TS) and 82 % (C#). Emit and "other" (CLI, config, file
writes) are the only phases that do not repeat per closure, and together they are 22 % and 18 %.

- No phase is slow per module. Sema at 1 top costs 0.44 s for 807 modules. At 50 tops it costs 0.25 s per root, and
  each root's closure is about half the tree. The cost is the **repetition**: 50 roots re-check the same modules.
- So "fix the dominant phase first" has no target outside D14(c) itself. The dominant phase is sema, and the only fix
  for sema run 50× over shared modules is to run it once per component.
- **Decision: D14(c) proceeds** (slice 14), with S2 as its own gate. The shared front end has to cover link, sema,
  scope check and target checks, not just link and sema. Lower stays per root in the first cut. Lowering is 16–17 %,
  and a per-module lower is the follow-up if S2 lands above the target.

## S3 — link names across roots (D16)

`tests_p43.cpp` `spikeS3LinkNamesAcrossRoots` prints `SPIKE S3 <target>: lib via A ==/!= lib via B` in the unit
leg.

Result (CI run 46450347338):

```
SPIKE S3 csharp: lib via A != lib via B; first difference:     public static int show(string x) |     public static int show__string(string x)
SPIKE S3 php: lib via A != lib via B; first difference: function show($x) { | function show__string($x) {
SPIKE S3 typescript: lib via A == lib via B
SPIKE S3 python: lib via A == lib via B
```

**Confirmed: the bug is real today, on the two targets that mangle overloads.** Root B's own generic `show<T>` turns
lib's `show` into an overload set in B's compile, so lib's text depends on which root compiled it. The CLI writes a
shared module once, so the other root links against a name that is not there. TS and Python do not mangle, so their
text agrees. D16 (link names decided per module, from what that module itself declares and sees) is required. The
spike stays as a pin: slice 8 turns its print into a `check` that `lib via A == lib via B` on all four targets.

## S4 — the Python package layout (D13) — done 2026-11-30, locally

`python-packages/run_spike.py` builds two throwaway output packages, `out_a` and `out_b`. Each has `util.py`, a
same-named std file with different content, an `io/` subpackage, and an `__init__.py` in every directory. The output
is in `python-packages/results.txt` (Python 3.13.3).

| Q | Result |
|---|---|
| Two packages in one process | Each sees its own `util` and its own std file. This is #85's acceptance shape. |
| `python -m out_a.main` | Works. |
| `python out_a/main.py` | `ImportError: attempted relative import with no known parent package`. The entry **must** run with `-m`. |
| An entry deep in the tree (`-m out_a.io.reader`, `..` imports) | Works. |
| `...util` from `out_a/io`, climbing above the top package | `ImportError: … beyond top-level package`. The shared directory must therefore be the top package and an ancestor of every output, which D11 guarantees. |
| The package vendored under another name (`vendor.renamed`) | Works: relative imports do not care where the package sits. |
| Two packages both named `out` on `sys.path` | The first one wins **silently**. Top-level names must be unique; this goes in the docs as the consumer's responsibility. |
| `python -m out-py.main` (hyphenated top directory) | **Works.** `-m` does not validate identifiers. |

**What it decides:**
- D13 stands.
- The identifier rule narrows: only the names that appear **inside** an emitted import must be Python identifiers,
  namely the subdirectories below the shared directory and the module stems. `from ..my-dir.x import f` is a syntax
  error.
- The top package (the shared directory itself) never appears in an emitted import, so its name is free. It only has
  to be an identifier if a consumer wants to `import` it with a statement, and the docs say so.
- The runner convention is `python -X utf8 -m <shared-dir-name>.<entry path in dots>`, run from the shared directory's
  parent.

## S5 — the shared directory from the config (D11)

Resolved by reading the code when slice 11 starts. *Pending.*

## S6 — bounded generics at the edges (D9, D10) — done 2026-11-30, by reading the code

The three cases the PLAN named, read in sema.cpp, the four manifests and the prelude:

| Case | What the code does today | What slices 6–7 must do |
|---|---|---|
| The `Option<X>` / native `X?` boundary with `X` a type parameter | `normalizeOptional` rewrites **every** `T?` of a type parameter in scope to `Option<T>`, before the tables are built (sema `normalizeOptionalGenerics`, and lazily for `let` types, casts and type arguments). Lifting only the extern refusal (as D9 was written) would leave #93's own repro, `fn get(name): T? => this.byName.get(name)`, returning an `Option<T>`: the binding's native null would be converted at the boundary into `None`, and the C# API would read `Option<Layer>` instead of `Layer?`. | **Slice 6 (D9 extended):** the predicate that lifts the refusal also decides the normalization — a *reference* type parameter's `T?` stays native (`optionGenerics()` excludes it). `unifyGeneric` binds `T` to the argument's non-null form for a native `T?` parameter (it could not meet one before). |
| C# `T?` under `where T : class, IFoo` and `where T : Named` | The C# file starts with `#nullable enable`; `Map.get` binds to `(… ? $tmp : ($T)null)`, so `$T` is the call's type, `T?`. Under either constraint, `T?` is a nullable reference and `(T?)null` is legal. Under an interface-only constraint, `(T?)null` is CS0037 territory (a struct could implement it). `where T : class, Named` is CS0450 and `class` with `notnull` (our `IMapKey`) CS0449. Python writes no annotations; PHP writes no parameter type hints (`identType` is only used for `new`, statics and declarations), so a native `T?` needs nothing there. | Slice 6: the C# where-clause emits the marker first (`generics.classMarker`); sema refuses the redundant/contradictory combinations instead of emitting them. |
| An operator a bound declares (the comment above `refuseTypeParamOperator` vs. the code) | The comment says a bounded `T` whose bound declares the operator "resolves before this check"; it does not. `checkBinary` looks for an operator method only when `knownType(lt)`, which is false for a type parameter, so `refuseTypeParamOperator` refuses `a + b` on `T: Vec` like on an unbounded `T`. Member reads and method calls on `T` are typed `Unknown` and emitted as written (#94). | **Slice 7:** `resolveMemberReceiver(T)` maps a bounded `T` to its bound before the operator/member/indexer lookups, then `refuseTypeParamOperator` only sees the unbounded case. |

Also found: `popGenerics` erased a name from `genericsInScope_` even when an enclosing declaration's parameter of
the same name was still in scope (a method `<T>` inside a class `<T>`). Slice 6's `genericBounds_` stack fixes it.
The **value types** a `class` marker must refuse are the numeric scalars, `bool`, `char`, enums and tuples (C#
`ValueTuple`); every other extern class in the prelude (`List`, `Map`, `Bytes`, `Error`, `Array`, `string`) is a
reference type on all four targets, and the scalar "member carrier" extern classes (`extern class i32`) are caught
by the scalar test.

## S7 — the size of the module-scoping change (D15)

**Done by reading** (2026-11-30); the throwaway prototype was not needed once the inventory showed where the cost is.
**Estimate: XL** for keyed tables, **L+** for the clash-renaming design below — so, per PLAN, slice 8's plan goes back
to the maintainer before it starts.

**How a closure is checked today.** `runFrontEnd` links every module of a closure into one `CompilationUnit`; sema
checks it with flat tables; `ScopeChecker` (compiler.cpp:2220) runs *after* sema and refuses a reference whose
declaration the module cannot see (`scopeVisible`, the D16 rule: own file, std.core, ambient lib modules, direct
imports). Functions are already half module-scoped: `fns_` is an overload set whose resolution consults
`ModuleVisibility` (P40 A8), and C#/PHP link names mangle clashes closure-wide (`assignLinkNames`, S3's bug). Types,
values, enums and union cases share one flat namespace: `declareType` reports "the modules of one closure share one
namespace" (sema.cpp:1452).

**The name tables.** 86 string-keyed tables hold declaration names: sema 35, lower 28, reachability 14, capability 7,
the emitter 2; and `TypeRef`, `New::typeName`, `MethodCall/Member::staticType`, `Name::text`, extension keys and
union-case names all carry a bare name. Sema's 35, classified:

| Class | Tables | Under D15 |
|---|---|---|
| Declarations | `types_`, `typeNames_`, `externClassNames_`, `interfaceNames_`, `interfaceDecls_`, `enumNames_`, `recordNames_`, `refTypeNames_`, `userClassNames_`, `abstractClassNames_`, `values_`, `unionCtors_`, `unionCaseOwner_`, `unionAllCases_`, `enumAllCases_`, `enumValues_`, `externAttrs_`, `attributeNames_` | need the declaration's identity |
| Positions / LSP | `valueDeclPos_`, `typeDeclPos_`, `staticDeclPos_`, `fnDefId_`, `typeDefId_`, `valueDefId_`, `memberDefId_` | follow the identity |
| Overload sets | `fns_`, `extensions_` | `fns_` is already visibility-filtered; `extensions_` (keyed `Type.method`) needs the same filter |
| Flow facts | `bodyReads_`, `bodyCalls_`, `valueNeeds_`, `valueLambdaKeys_`, `closureAssigned_` | keyed by declaration names: follow the identity |
| Scope-local | `genericsInScope_`, `genericBounds_`, `declaredTypeParams_` | unchanged |

**Two ways to build it.**

- **A. Identity-carrying references.** Every table keyed by (module, name); `TypeRef` and every name-bearing IR
  field gain the declaring module; every lookup resolves through the module's visible set. Touches all 86 tables and
  every name comparison in sema, lower, reachability, capability and the four emit paths. **XL+**, and the risk is a
  missed comparison silently picking the wrong declaration.
- **B. Rename the clashes, resolve once, print source names** (recommended). A name declared by only one module of
  the closure keeps its name, so a program without a cross-module clash is **byte-identical** and the 86 tables work
  unchanged. For a name declared by two or more modules, each declaration gets a closure-unique internal key, and a
  pre-sema resolver (ScopeChecker's walk, made lexically scoped so a local that shadows a module value is never
  renamed) rewrites each reference to the key of the one declaration its module sees. "One module sees both" is the
  D15 error, reported there. Sema then needs only an `extensions_` visibility filter (the receiver type is known only
  in sema). After lowering, a de-key pass maps every key in the IR back to its source name, so each target prints
  `Shape` in both modules. Diagnostics print the source name (qualified by module only when one message names two
  same-named declarations), and the LSP model maps keys to the declarations. Pieces: clash detection at link time,
  the scoped resolver (~500 lines), `sourceName` on 7 declaration kinds, the extension filter, the IR de-key pass
  (every name-bearing field of the 45 node kinds), diagnostics and LSP mapping, and tests. **L+**.

**What B leaves to other slices.** C# and PHP print all modules' types into one namespace and all functions into
`PolyglotProgram`, so two same-named types (or same-signature functions) still collide there until slice 10's
directory = namespace / file = class layout (D18); until then a manifest fact (`namespaceGranularity: "closure"`,
flipped to `"directory"` by slice 10) refuses them on C# and PHP. TS and Python are per-file, so a clash works there
at once; the one gap is a module whose output must *print* a type it cannot name by its source name (an inferred
`List<a.Shape>` in a module that declares its own `Shape`), which B refuses with a diagnostic rather than aliasing an
import (an alias is a later extension). D16 (module-local link names) also lands with slice 10, once a module's
functions live in its own class.

**Overload sets across modules.** Two functions of one name from different modules form one overload set only for
a module that sees both; a module that sees two with the same signature is the D15 error. That is `fns_` plus
`ModuleVisibility` as today, with the same-signature check moved from closure-wide to per seeing module.
