# P44 — issues #101–#104, #106–#108: investigation evidence

Four read-only agents investigated the seven issues on 2026-12-01, at `5fee917` (v0.10.9). Each reproduced its issues
with the released 0.10.9 CLI (`gh release download v0.10.9`, `polyglot-win-x64.zip`) and traced them through the code.
None built the repo or ran a test. The main session re-read the load-bearing claims (marked ✔) before writing the
[PRD](./PRD.md). Paths are relative to `src/MintPlayer.Polyglot.Core/` when they start with `src/` or `include/`, and
relative to the repo root otherwise. Line numbers are at `5fee917`.

| Leg | Issues | Finding in one line |
|---|---|---|
| A | #108, #106 | Two TS cast sites hand `wrap` an operand without precedence; the C# statement switch reuses the switch-expression wildcard `_`. |
| B | #101, #107 | The C# hole guard runs before `finishEmit` inserts `global::`; `for` accepts every type it cannot iterate, not only `Set`. |
| C | #104, #102, #103 | TS narrows a mutable read across calls; import lists ignore which attributes emitted; the setter is a full match per member. |
| D | — | Test, CI and release mechanics: value checks live in conformance, strict `tsc` runs there, and the merge auto-tags 0.10.10. |

Not in this batch: **#105** (a preprocessor, a feature request), **#74**, **#64**, **#63**.

---

## A. Narrowing casts and the C# statement switch (#108, #106)

### A.1 #108: the TS `wrapInt` operand is split

- ✔ `substX` (include/mintplayer/polyglot/backend_spec.hpp:421) is plain text substitution of `$x`. `specWrapInt`
  (:432) and `specSubst` (:440) call it. The manifest's `wrap` builtin (src/emitter_base.cpp:612) passes text that is
  already rendered, so it cannot know the operand's precedence.
- ✔ The TS templates put `$x` bare (plugins/typescript/polyglot-plugin.json:200–209):
  `"i16": "($x << 16 >> 16)"`, `"u8": "($x & 0xff)"`, `"u32": "($x >>> 0)"`, `"i32": "($x | 0)"`.
- ✔ The two TS cast sites call `wrap` with `{"emit":"node.operand"}`, with no `side` (typescript json:972–979 and
  :1110–1118). So the operand arrives without precedence, and the template splits it at its loosest top-level operator.
- C# (`(short)($x)`, csharp json:55–60), Python (`(($x) & 0xff)`, python json:29–38) and PHP (php json:106–113) already
  parenthesize `$x`.

**Reproduced on 0.10.9:**

| `.pg` | TS output | Value |
|---|---|---|
| `(i16)(f & 0xFFFF)` | `(f & 0xFFFF << 16 >> 16)` | wrong |
| `(i8)(f \| 1)` | `(f \| 1 << 24 >> 24)` | wrong |
| `(u8)(f ^ 0x1FF)` | `(f ^ 0x1FF & 0xff)` | wrong |
| `(u32)(a \| b)` | `(a \| b >>> 0)` | wrong |
| `(u16)(a ?? 0x1FFFF)` | `(a ?? 0x1FFFF & 0xffff)` | wrong |
| `(i32)(a ?? b)`, `a: u32?` | `(a ?? b \| 0)` | **wrong, not in the issue** |
| `(i16)(a & b \| 3)` | `(a & b \| 3 << 16 >> 16)` | **wrong, not in the issue** |
| `(i16)(if c { a } else { b })` | `((c ? a : b) << 16 >> 16)` | right (the conditional is printed as an atom) |
| `(i16)(a + 1)` | `((a + 1 \| 0) << 16 >> 16)` | right (additive binds tighter than shift) |

So `??` splits under **every** row, `i32`'s `| 0` included, and a nested bitwise operand splits too.

**Every other wrap site is safe.** Compound assignment and increments lower to `x = wrap(x op rhs)` (TS json
~4540–4815). Their operand is an arithmetic expression, and arithmetic binds tighter than every wrap template's operator.
`x += (i16)(a | b)` is wrong only through its inner cast. `x <<= a | b` passes the right side through `emitChild` with
`side:"r"`.

**Template audit, all four manifests.** Every `$x` placeholder was listed. Only TS `wrapInt` i8/i16/u8/u16/u32/i32 is
unsafe, and only at the two cast sites. `BigInt.asIntN(64, $x)`, `__pgCk53($x)`, `bigNarrow` and the C#/Python/PHP rows
are in call-argument or parenthesized position. FFI bindings use `$0..$n` and already have the lexical atom check
(`boundTemplateIsAtomic`, src/emitter_base.cpp ~687).

**The precedence mechanism that already exists.** `emitChild(path, side)` (src/emitter_base.cpp:546–597):
- `side:"l"`/`"r"` handle binary operands, by precedence and associativity.
- `side:"unary"` parenthesizes anything that is not a primary: atoms (names, calls, members, literals) stay bare.

That is exactly the policy a `wrapInt` operand needs.

### A.2 #106: `case _:` in a C# switch statement

- ✔ The C# `Match` rule is manifest-only (csharp json:1111–1148). When `node.isStatement` is true (lower.cpp:1732,
  exposed at src/emitter_base.cpp:317) it prints `switch (s) { case <csMatchPat><csMatchGuard>: <body>; break; … };`.
- ✔ `csMatchPat` (csharp json:1254–1400) is shared with the switch-expression form. Its `wildcard` arm prints `_`
  (:1258–1268). In a switch **expression**, `_` is the discard. In a switch **statement**, `case _:` is a constant
  pattern naming `_`, which is CS0103.
- The guarded form `case _ when g:` fails the same way. `case var other:` (a binding arm) and the nested wildcards
  `case Circle(_):` and `case Rect(_, var h):` are valid C#.
- Every statement match also ends with `};`: an empty statement after the block. It is harmless and untidy.
- TS, Python and PHP lower a statement match through the expression form (an IIFE if-chain, a conditional-expression
  lambda, `match (true)`). None of them prints `case _:`, so they are unaffected.

**Arm order (main session, ✔).** The checker never refuses an arm written after an unguarded catch-all. The only
"can never match" diagnostics are for two names with one enum value (src/sema.cpp:7019–7023). Today such an arm:
- fails to compile on C# (CS8510 in a switch expression, CS8120 in a statement);
- is skipped on TS, whose if-chain keeps source order.

`default:` alone would make this worse. C# tries `default` last, so the later arm would **run** on C# while TS skips it:
a silent divergence. The checker must therefore refuse an arm after an unguarded catch-all (a wildcard or a plain
binding) before `default:` is safe.

---

## B. C# interpolation holes, the source root, and `for` (#101, #107)

### B.1 #101: `{global::…}` in a C# hole

- ✔ The C# `Interp` rule already guards string and char holes with `parenIfContains(":", …)` (csharp json:948;
  implementation src/emitter_base.cpp:629–633, a `find_first_of` on the rendered text: P40 A6). Bool, int and float holes
  are calls (`__PgRt.Str(x)`), so they are safe.
- ✔ The guard misses because the text has no `:` yet. A reference to another module's name is emitted as a declaration
  key (`name\x01<fileId>\x02`, declkey.hpp). `finishEmit` (src/compiler.cpp:4859) then inserts `global::Ns.` as a
  positional text pass. The prefix is the manifest's `moduleLayout.qualifiedPrefix` (csharp json:151), applied through
  `LayoutInfo::prefixFor` (src/compiler.cpp:4344).
- Reproduced: `return $"x: {global::Pg.Sub.TypesModule.versionName(v)} {__PgRt.Str(v)}";`. A same-namespace call is not
  qualified, so it is fine.
- **The other targets:** TS `${…}` takes any JS expression. Python and PHP build strings by concatenation
  (`"lit" + _pg_str(e)`, `"lit" . (e)`), not with f-strings or `{$…}`. The lexer refuses a string literal inside a hole,
  so quotes and escapes cannot appear in one. **Only C# is affected.**

### B.2 #101, second point: a `sourceRoot` key

- `sourceRootOf` (src/MintPlayer.Polyglot.Cli/main.cpp:485) returns the pgconfig's folder. It feeds all three callers:
  build (:501), check (:1891) and the LSP preview (:2373).
- Its result becomes `LibConfig.sourceRoot` (polyglot.hpp:228), which `computeLayout` (src/compiler.cpp:4413) reads for
  each module's namespace segments (:4421, 4447–4470).
- Std modules always take the root namespace (D12, :4488–4497). `sharedOutput` (D11) is an **output** directory and is
  independent of the source root.
- A module outside the root is already refused, with a message that names "the pgconfig's directory" (:4464).
- Work: the key list, the validation and the parse in `pgconfig.hpp` (kKeys :514, the known-keys message :518, next to
  `sharedOutput` :523, parse ~:603, a `PgConfig` field ~:249); `sourceRootOf`; the reworded refusal; README and SPEC
  (~SPEC.md:1698). About 20 lines plus tests and docs.

### B.3 #107: `for` over a type that cannot be iterated

- `Set<T: IMapKey>` and `Queue<T>` are `.pg` classes embedded in src/compiler.cpp:114 and :136. `Map` and `List` are
  `extern class` (:68, :92). SPEC §5 (docs/lang/SPEC.md:229) says a `Map` is not directly `for`-iterable.
- The checker (src/sema.cpp:3846, `StmtKind::For`) calls `elementType(iter)` and then `refuseNonIterableExtern`.
  - `elementType` (:4856) knows `List`, `Array`, `Iterable` and a type with `operator fn get`. Anything else gets
    `tUnknown()`, silently.
  - `refuseNonIterableExtern` (:3912) fires only for an extern class. Its message is
    `'<T>' is not iterable; iterate a snapshot instead: '.keys()' or '.values()'`, where the hint lists the zero-arg
    methods that return a `List`.
  - The decision is a hard-coded name list plus the extern flag, not a trait.
- **Wider than the issue (reproduced).** The checker accepts `for` over `Set`, `Queue`, `string`, `i32`, a plain class,
  and a non-extern class with `operator fn get`. It emits `foreach`/`for…of`/`for…in`/`foreach … as` for each, and
  none of them compiles or runs the same everywhere.
  - `for c in "abc"` differs per target by construction: C# iterates UTF-16 units, TS and Python iterate code points,
    and PHP fails. This breaks the string contract (SPEC §8).
- **There is no iterator protocol a user class can implement.** `for` consumes "any `Iterable<T>`" (SPEC ~825–833,
  1250–1262), and only a `yield` function produces one.
- Option (b), an iterable `Set`, would need such a protocol, per-target native members (C# `IEnumerable<T>`, TS
  `[Symbol.iterator]`, Python `__iter__`, PHP `IteratorAggregate`), and a rule for mutation during iteration. Mutation
  during iteration is the reason SPEC §5 refuses `Map`. So (b) is a feature, not a fix.

---

## C. TS narrowing, attribute imports, `Meta` setter size (#104, #102, #103)

### C.1 #104: TS keeps a literal narrowing across a call

**Experiments** (tsc 5.8.3, `--strict`, on hand-written files). TS narrows **any** reference on `===`/`!==` against a
unit type, and does not reset the narrowing when a function is called (microsoft/TypeScript#9998). A later compare
against a different literal then fails with TS2367. Verified failing shapes:
- a number, a bool, a string, a bigint or a union-of-literals field;
- `this.x` inside a method;
- `switch (c.code)` with a later compare;
- `c?.code === 100`;
- the early-return form (`if (c.code !== 100) return; while (c.code !== 0) …`);
- an array element;
- a module-level `let` that a callee mutates.

A local copy (`let k = c.code`) does not fail. A numeric TS enum emitted by Polyglot did not fail; the string and bool
variants did.

**Forms that suppress it (all verified clean):**
- `(c.code as number) === 100` (left side widened);
- `c.code === (100 as number)` (literal side widened);
- `switch (c.code as number)`;
- widening only the *later* compare.

`+c.code` and `Number(c.code)` work too, but only for numbers.

**Where:**
- TS maps `==` to `===` (typescript json:39–41), and the `Binary` rule starts at typescript json:4202.
- Lowering computes per-Binary facts (lower.cpp:1363–1371: `lhsIsRecord`, `lhsHasUserEq`, `snapshotLhs`), which
  src/emitter_base.cpp:96–108 exposes to templates. The struct is in ir.hpp:134–150.

**Precedent:** P40 r4 #9, `snapshotLhs` plus the manifest's `operandSnapshot` (backend_spec.hpp:220). There, a target
trait makes lowering mark a binary operand, and the template does the target-specific spelling. #104 has the same shape.

**Analysis:**
- Deciding which compare needs widening requires knowing which callee mutates which location, which is fragile.
- The sound local rule: widen every `==`/`!=` where one side reads a **mutable location** (a `var` field, a static
  `var`, an index read) and the other side has a **unit type** (a literal, an enum case, a bool).
- A `let` field is immutable, and TS's narrowing of it is correct, so it stays plain.
- The cost is a `as T` on every such compare. Python, PHP and C# do not narrow, so only TS needs it.

### C.2 #102: the import of an attribute that emits nothing

- Lowering skips an `attribute` record unless `materialized_` holds it (lower.cpp:537; the set is `unit.metaMaterialized`,
  lower.cpp:309, filled in sema.cpp:4240 and :4362).
- `buildImports` (src/compiler.cpp:4032–4175) takes its names from the **source** import (`ri.names`, joined at
  4145–4150). Names are dropped only through `unboundByCanon`, the manifest's `typeOnlyImports`/`unboundImports`, which
  are classified from the lowered module at 5296–5306. The drop happens in `splitTypeOnly` (4046–4068) and in #95's
  "no runtime binding, no import line" rule (4165).
- The skipped attribute is in none of those sets, so `import { NeverQueried, Queried } from "./attrs"` survives.
- **TS fails with TS2305. Python fails at run time with `ImportError: cannot import name 'NeverQueried'`, which the
  issue does not mention.** PHP (`require_once` per file) and C# (no per-name import) are fine.
- **D16 (P43's rule set for what a module's emitted text may depend on).** Rule R1 says a module's text depends only on
  the module itself, what it imports, the target and the config. A build-level fact exception already exists: whether
  the attribute's own module emits the record depends on whether some module of the build queries it (SPEC §9, ~748).
  Pruning the import makes the importer agree with that same fact. It adds no new exception.
- "Always export the record" contradicts "an attached-but-unqueried attribute emits zero runtime output" (SPEC §4/§9).

### C.3 #103: the size of a `Meta.members` setter

- The setter is built in **sema**, not by a template: `desugarMetaTable` (sema.cpp:4251–4460) and `metaEntry`
  (:4671–4740). It reads:

  ```
  let _pg_r: P? = match _pg_v { Case(_pg_x) => _pg_x, _ => null }
  if _pg_r == null { throw Error(msg) }
  field = _pg_r!
  ```

  A downcast adds checks, and a nullable payload gets a `_pg_ok` pre-test. Each target spells the setter through its
  ordinary match template.
- The TS size comes from the match IIFE:
  - the `throw "non-exhaustive match"` after a wildcard's `return null` is dead code;
  - the typed annotation on `_pg_r`;
  - a 5-space indent leftover;
  - the annotated lambda parameters.

  One f64 member: the setter is 339 characters and the whole entry is 466.
- C# prints a compact switch expression. Python hoists a named `__pg_lamN` def. PHP prints a `match(true)` chain with
  nested arrow functions, which is also long.

**Options:**

| | Shape | Setter / entry win | Cost |
|---|---|---|---|
| 1 | A generic `metaUnwrap<P>(r: P?, msg): P` in `STD_META` (src/compiler.cpp:1205–1230), emitted once per build (D11/D21). | about −36 % setter, −25 % entry | Small. A nullable payload needs a second helper or stays inline. |
| 2 | One helper per (union, case) synthesized by sema **in the using module** (R1-safe), e.g. `o.thickness = _pg_asReal(v, "Line.thickness")`. | about −75 % setter, −55 % entry | Sema creates declarations. Today `desugarMetaTable` builds only expressions, so this adds naming, D15 visibility, hoisting and LSP work. |
| 3 | Independent cosmetics: drop the dead `throw` after a wildcard-covered match, the lambda parameter annotations, and the stray indent. | about −60 chars per match site | Changes every TS match. |

On Mercator's scale (1461 members), option 2 saves about 370 KB of the 965 KB unminified, and the minified size goes from
about 435 KB to an estimated 220 KB. Option 1 saves about 25 %.

---

## D. Tests, CI and release

**Unit tests** (tests/MintPlayer.Polyglot.Tests/src):
- The harness is flat: `check(bool, name)` (test_support.hpp:71). Each area file defines `run_pNN()`, and
  tests_main.cpp calls it.
- A multi-module case builds `MapModuleResolver res({{"./lib", src}})` and calls
  `compile(src, findTarget(t), &res, LibConfig{…}, "a.pg")`. It asserts on the emitted text with `moduleCode` and `has`.
- **Unit tests never run generated code.**
- A new file needs a `<ClCompile>` in the Tests `.vcxproj` and `.filters`, a declaration in test_support.hpp, and a call
  in tests_main.cpp. CMake globs `src/*.cpp` (CMakeLists.txt:78), and `scripts/check-buildfile-parity.ps1` compares the
  vcxproj with the disk. P43 kept its whole batch in one `tests_p43.cpp`.

**Value checks:**
- They live in `tests/conformance/programs/*.pg` (or `<dir>/entry.pg` for several modules).
- `run-conformance.ps1` builds once, compiles a C# oracle with `csc /shared`, then runs TS (node), Python and PHP.
  Every target's stdout must equal the oracle's.
- An optional `<name>.expected` pins the absolute values. Without one, the targets are only compared with each other,
  which cannot see a bug that every target shares.
- ✔ In the same CI leg, `tests/library/run-library.ps1` type-checks every conformance program's TS output with strict
  `tsc` (scripts/nx-leg.ps1, `"conformance"`).

So one conformance program catches:
- **#108:** wrong values, against the oracle and an `.expected`;
- **#106 and #101:** the csc compile;
- **#104 and #102:** strict `tsc`;
- **#107:** a C# compile error, if the program ever iterates a `Set`.

The refusal itself (#107) is a unit test.

**CI:** about 4 minutes wall for PR #100. The legs are build, unit-watch-registry, smoke-refusals-lsp,
coverage-attribution, nuget, conformance (with the library `tsc`), scale/csharp, scale/typescript, encoding tables
and coverage.

**Release (automatic):**
1. `auto-tag.yml` runs on every push to master. It bumps the patch version (the labels `release:minor` and
   `release:major` change that) and pushes the tag.
2. It then dispatches `release.yml --ref <tag>`.
3. `release.yml` builds the CLI, creates the GitHub Release, publishes the npm plugins and NuGet (trusted publishing),
   and dispatches `publish-vscode.yml`.

- v0.10.9 was tagged by github-actions[bot] on the P43 merge, and its release run took about 10 minutes.
- **Nothing in-tree is bumped.** The P44 merge (`/queue`, the maintainer's call) becomes **v0.10.10** by itself.
- If the release run fails, re-dispatch with `gh workflow run release.yml --ref v0.10.10`. v0.10.5–v0.10.7 were
  cancelled runs.

**Conventions:**
- The next milestone number is **P44** (the last section is P43, at docs/prd/PLAN.md:3725).
- A batch adds `docs/prd/<batch>/{ANALYSIS,PRD,PLAN}.md` plus `spikes/README.md`, a `## P44` section in
  docs/prd/PLAN.md, and the CLAUDE.md status paragraph.
- CLAUDE.md on master still says "P43 merge (maintainer)" as the next step. P44 fixes that.
