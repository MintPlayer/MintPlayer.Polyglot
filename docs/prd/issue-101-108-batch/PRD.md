# P44 — Mercator batch #101–#104, #106–#108: seven issues, three PRs (PRD)

> **GitHub:** #101, #102, #103, #104, #106, #107, #108. All came from building Mercator's DWG/DXF library
> (MintPlayer.Spark, `libs/mercator/cad`) on Polyglot 0.10.9 (= master `5fee917`).
> **Maintainer request (2026-12-01):**
> - Fix them the way P43 (#100) fixed #85–#99, reproducing each first and fixing it at the root.
> - Add a regression test per issue to `tests/MintPlayer.Polyglot.Tests`. #108's test must compare **values**: the C#
>   and TS outputs must agree.
> - Check the other plugins for the same shape.
> - Close each issue from its PR, or comment why it stays open.
> - Release as the next patch.
> - Don't edit MintPlayer.Spark: Mercator moves to the new version and drops its workarounds itself.
>
> **Later the same day:** "We can split it in 2 or 3 pull-requests" (D10).
>
> **Provenance:** a 4-agent read-only investigation against the released 0.10.9 CLI. The evidence is in
> [ANALYSIS.md](./ANALYSIS.md). Slices, spikes and tests are in [PLAN.md](./PLAN.md).

- **Status:** v1.1, 2026-12-01. **D1–D10 are locked.** The maintainer confirmed D8 (the sound local rule, without
  waiting for S3's count), D9 (S4's gate as proposed), and D3/D4 as hard errors with no deprecation phase. D9's
  outcome is S4's measurement.
- **Not in scope:** #105 (a preprocessor, a feature request), #74, #64, #63.

---

## 1. Problem

Six of the seven issues have P43's shape: **a valid `.pg` program builds with exit code 0, and the output then fails to
compile or computes a different value.** That crosses the PRD §3 line "never a miscompile". #103 is about size.

| # | Symptom | Class | Targets hit |
|---|---|---|---|
| #108 | `(i16)(flags & 0xFFFF)` → TS `(flags & 0xFFFF << 16 >> 16)` | **wrong value, no error** | TS |
| #106 | a statement `match` with a `_` arm → C# `case _:` (CS0103) | invalid C# | C# |
| #107 | `for x in set` passes the checker; neither target iterates it (CS1579, TS2488) | invalid C# and TS | all |
| #101 | a cross-namespace call in an interpolation → C# `{global::…}`, read as a format (CS0103) | invalid C# | C# |
| #102 | a module imports an attribute it attaches but nothing queries; the attribute's module never exports it (TS2305) | invalid TS, **Python ImportError** | TS, Python |
| #104 | a field compared with a literal stays narrowed after a call changes it (TS2367) | invalid TS | TS |
| #103 | each `Meta.members` entry is a ~466-char setter (435 KB minified for Mercator's 84 tables) | size | TS mostly |

**Wider than the issues say** (ANALYSIS):
- **#108:** `??` splits under every width, `i32`'s `| 0` included. A nested `a & b | 3` splits too.
- **#106:** the guarded `case _ when g:` fails as well. The checker never refuses an arm written after a catch-all.
- **#107:** `for` also accepts `Queue`, `string`, scalars, plain classes and non-extern indexer classes, all silently.
  `for c in "abc"` gives a different result on each target.
- **#102:** Python fails at run time, not only TS at type-check time.

## 2. Decisions

| D | Issue | Decision |
|---|---|---|
| D1 | #108 | **The TS cast emits its operand in `"primary"` position.** The cast rule's `else` branch (typescript json:1110–1118) changes from `{"emit":"node.operand"}` to `{"emitChild":"node.operand","side":"primary"}`. `"primary"` is a new `emitChild` side (src/emitter_base.cpp, next to `"operand"`): the operand stays bare only when its printed text is lexically primary (`textIsPrimary`: a name, a call, a member chain, a fully parenthesized group). An atom stays bare (`(f << 16 >> 16)`). A looser operand is parenthesized (`((f & 0xFFFF) << 16 >> 16)`, `((a ?? b) \| 0)`). An operand that already prints parenthesized (`(a + 1 \| 0)`) gains nothing. The templates do not change. *Refined while building:* the investigation proposed `side:"unary"`, but that judges a non-cast child by its node kind and would have doubled the parentheses around every arithmetic operand. The `i64` cast site (json:972) substitutes into `BigInt.asIntN(64, $x)`, a call argument, so it needs nothing. The rule is written down in docs/plugin-authoring.md (`wrapInt`, `emitChild`). The audit found no other unsafe site on any target (ANALYSIS A.1). **Rejected:** `(($x) …)` templates, which add redundant parentheses to every arithmetic wrap; and a lexical guard inside `wrap`, which would also parenthesize the bare arithmetic results the arithmetic rules pass it. |
| D2 | #106 | **The C# statement switch:** an unguarded `_` arm prints `default:`, and a guarded one prints `case var _ when g:`. Nested wildcards (`case Circle(_):`) and binding arms (`case var other:`) stay as they are. Only the `isStatement` branch of the `Match` rule changes, and `csMatchPat` stays shared with the expression form. *Dropped while building:* the stray `;` after the switch's `}` stays. The Core appends the statement terminator to every expression statement (src/emitter_base.cpp:2638), so removing it would need a new Core fact and a manifest flag for a cosmetic change. |
| D3 | #106 | **The checker refuses an arm after an unguarded catch-all**, a wildcard or a plain binding, in both the statement and the expression form: "the arm can never match: an earlier arm matches every value". Today C# rejects such an arm (CS8510, CS8120) while TS silently skips it. Under D2's `default:`, C# would **run** it. D3 is the precondition for D2. **It is a hard error at once, with no warning or deprecation phase** (maintainer: Polyglot is preview, and consumers change with the contract). Mercator should have no such sites, because its C# builds and C# already rejects them. |
| D4 | #107 | **`for` iterates only what every target iterates natively:** a range, `List<T>`, `T[]` and `Iterable<T>`, plus any extern type that spike S2 shows all four targets iterate. Every other type gets a positive refusal, `'<T>' is not iterable`, with the snapshot hint the checker already computes (`.toList()` for `Set` and `Queue`, `.keys()`/`.values()` for `Map`). `refuseNonIterableExtern` becomes `refuseNonIterable`. `string` is refused too (SPEC §8: it iterates differently on each target), and S2 picks its hint. `Bytes` is allowed only if S2 shows all four targets iterate it the same way; otherwise an index loop is the consumer's path. **It is a hard error at once, with no deprecation phase.** The in-repo sites are fixed in PR A. Mercator's sites go into the PR description, and Mercator moves over when it takes 0.10.10. **An iterable `Set` is a feature:** it needs an iterator protocol plus a rule for mutation during iteration, which SPEC §5 refuses for `Map`. It is out of scope. |
| D5 | #101 | **`parenIfContains` sees the qualifier that `finishEmit` will insert.** It also parenthesizes a text that carries a declaration key when the manifest's `moduleLayout.qualifiedPrefix` contains one of the asked characters (`global::` contains `:`). The decision stays manifest data, and the Core names no target. A same-namespace keyed hole gains harmless parentheses. **Rejected:** hole-aware qualification inside `finishEmit`, a positional text pass that would have to parse interpolation holes. |
| D6 | #101 | **A `sourceRoot` pgconfig key**, config-relative like `sharedOutput`. D18 namespaces are relative to it, and it defaults to the pgconfig's directory. A module outside it stays refused, and the message names the source root. Std (root namespace, D12) and `sharedOutput` (D11) do not change. Build, check and the LSP read it through the one `sourceRootOf`. |
| D7 | #102 | **An attribute record that lowering skipped has no runtime binding.** Lowering records each skipped `{originModule, name}`, and `buildImports` classifies it as `unboundByCanon[origin][name] = 'u'`, the mechanism TS/Python union cases and #95's empty-import rule already use. That makes a per-name import leave it out (TS, Python), and an import whose every name drops prints no line. It is target-independent. Whether a record is emitted is already a build-level fact (D16's L3 exception, SPEC §9): the importer now agrees with that fact, so this adds no new exception. **Rejected:** always exporting the record, which breaks "an attached but unqueried attribute emits nothing". |
| D8 | #104 | **Locked 2026-12-01: the sound local rule.** A new manifest trait (working name `narrowsComparedReads`; TS sets it) makes lowering mark every `==`/`!=` whose one side reads a **mutable location** and whose other side has a unit type: a literal, an enum case, a bool, or **`null`**. A mutable location is a `var` field, a static `var` or an index read. The TS `Binary` rule then widens the read: `(c.code as T) === 100`, `(c.next as Node \| null) !== null`. A `node.lhsType` type path supplies `T`. This copies the `snapshotLhs`/`operandSnapshot` precedent. **Why it is right, not only safe (maintainer):** SPEC.md:414–417 already says fields are never narrowed ("the narrowing is the language's, not a target checker's"), so the widening makes the TS agree with the language. No generated code relies on tsc narrowing a field, including after `!= null`. The `as T` is erased by every bundler: 0 bytes of JS, no runtime cost, and the extra text is only in generated, gitignored TS. **Locals and parameters stay plain:** the language narrows those, so they must not be widened. **Rejected:** flow analysis, which would rebuild mutation analysis to keep a narrowing the language does not have. S3 picks the spelling and records the count; the count is not a gate. **Acceptance:** strict `tsc` over Mercator's generated TS stays at zero errors. **Amended by S3, and accepted by the maintainer (2026-12-01):** the spelling is "widen the read". Enum cases stay plain, because TS emits an enum as `number` and it never narrows. A variable that some lambda assigns counts as a mutable location (SPEC: the language never narrows it). **Widened while building (the probe in spikes/s3):** tsc also narrows a computed property, a std-bound read (`List.count` → `.length`), and a `let` field whose receiver can change. So the rule is stated by what is **stable** instead: a read is widened unless it is `this`, a local or parameter no lambda assigns, a module value, a static `let` or enum case, or a record or `let` field of a stable read. An immutable string's `.length` is stable too. **As built:** a manifest spec key, `widenComparedRead` (TS `({0} as {type})`), applied in `IrExprCtx::emitChild` to `node.lhs`/`node.rhs`. It applies only when the printed operand is a reference (`textIsReference`), so no `Binary` rule changed. The IR facts are `Member::fieldImmutable` (from lowering) and `Var::assignedInLambda` (from capture analysis). **Folded into PR A (#109)** on the maintainer's "new changes on this pull-request are still allowed". |
| D9 | #103 | **Locked 2026-12-01 as proposed; the outcome is S4's measurement.** Option 2 (ANALYSIS C.3): one checked-unwrap helper per (union, case), synthesized by sema **in the using module** (R1-safe), so each setter becomes `o.x = _pg_asReal(v, "Line.x")`. It goes ahead in PR C if S4 sizes it at M or less and measures at least ~40 % off Mercator's **minified** `dxfmaps.ts`. S4 reports the gzipped sizes too, but the gate is the minified size: parse and compile time in the browser follow it, and gzip already flattens the repetition. On a no-go, #103 stays open with S4's table. Mercator is not blocked, because the issue is size only. Option 1 (a generic std helper, about −25 %) is not built as a stopgap: option 2 would replace it, and the output would churn twice. **S4 (2026-12-01):** 47.0 % off the minified size, so the size test passes. The cost is M–L, so the cost test does not. The Mercator review recommended no-go; #103 was commented on with the table. **The maintainer then decided to build it anyway** ("we could/should do #103 anyway"), as a separate PR C after #109. That PR introduces the compiler-synthesized module-private declaration (S4(b) lists its parts). |
| D10 | all | **Three PRs** (maintainer, 2026-12-01), in this order. Each merge auto-tags the next patch (`auto-tag.yml`). **PR A**, branch `issue-101-108-batch`: #108, #106, #107, #101, #102 → **v0.10.10**. These are the issues with one right answer each, and #108 does not wait for anything. **PR B:** #104 → v0.10.11. **PR C:** #103 → v0.10.12, or no PR (D9). B and C each start from master after the previous PR merges, so no branch ever merges master in. |

## 3. Design by PR

### 3.1 PR A — correctness (D1–D7)

**#108 (D1).**
- There is one new `emitChild` side in the Core (three lines, no target name), used at the TS cast's `else` branch.
- `side:"primary"` keeps names, calls, members, literals and already-parenthesized text bare, so the output does not
  change wherever the operand was already safe.
- The only new text is the parentheses a looser operand needs.

**#106 (D2, D3).**
- In the C# `Match` rule's statement branch, each item is checked in order:
  1. a `wildcard` pattern without a guard prints `default:`;
  2. a `wildcard` with a guard prints `case var _ when <g>:`;
  3. anything else keeps `case <csMatchPat><csMatchGuard>:`.
- D3 lives in sema's match-arm loop (src/sema.cpp ~6990–7030), next to the existing "can never match" errors. Once an
  unguarded `Wildcard`, or an **untyped** `Binding` that is not a case, has been seen, every later arm is an error at
  its pattern. A typed binding (`d: Disk`) is a type test. The exhaustiveness check keeps counting it as covering
  everything, as before, but D3 has its own flag, so `d: Disk => …, _ => …` stays valid.

**#107 (D4).**
- Sema's `StmtKind::For` (src/sema.cpp:3846) gets a positive rule. The iterable must be a range, `List`, `Array`,
  `Iterable`, or an extern type on S2's allow-list. Any other known type is an error with the snapshot hint.
- An unknown type stays lenient, because it is reported elsewhere.
- `elementType`'s `operator fn get` arm stays only for types S2 confirms. A non-extern indexer class is refused, since
  it miscompiles today.
- SPEC §5 states the rule.

**#101 (D5, D6).**
- `parenIfContains` (src/emitter_base.cpp:629) gets the key-aware branch: if the text contains `declkey::kOpen` and
  `spec_.moduleLayout.qualifiedPrefix` contains any of the characters, it parenthesizes.
- `sourceRoot`: the `pgconfig.hpp` key list, the validation (a non-blank string, config-relative), the parse and a
  `PgConfig` field.
- `sourceRootOf` (main.cpp:485) resolves `pc.dir / sourceRoot`.
- The outside-root refusal is reworded (src/compiler.cpp:4464).
- README and SPEC next to `sharedOutput`.

**#102 (D7).**
- lower.cpp:537 records each skipped attribute (name, origin module) on the lowered module.
- `buildImports`' `unboundByCanon` classification (src/compiler.cpp ~5296) adds them as `'u'`.
- An import of only unqueried attributes is covered: it prints no line. (Aliased imports cannot occur, because the
  language refuses a renaming import, PRD §3.B.)
- *As built:* the classification reads the linked unit (`unit.records` against `unit.metaMaterialized`) beside the
  manifest's `unboundImports`, the same fact lowering uses at lower.cpp:537. No new IR field was needed.
- An attribute queried by *another* module of the build is emitted, so it stays imported.
- **R1 (found by CI round 1).** An importer's import list now follows materialization, which is build-level (P43 D16
  L3, the one R1 exception). This is forced: an import must name exactly what its module exports, and the export is
  build-level. So D7 extends L3 to the import lists of the attribute's importers, and to nothing else.
  - P41's acceptance loop compiles each non-entry module alone and compares it with the whole-program build. The
    first version of `meta_unqueried_attr/` queried `Queried` only from `entry`, so `attrs` and `model` differed.
  - The program now queries `Queried` beside the attribute, in `attrs.probeCount`, and still fails on 0.10.9.
  - The loop's comment now names the exception.

### 3.2 #104 — TS literal narrowing (D8), folded into PR A (#109)

*As built.* The design first planned a `Binary` fact and a new arm in the TS `Binary` rule. The S3 probe found more
narrowed reads than D8 named, so the rule moved to the one place every `Binary` arm prints its operands:
- **The manifest key.** `widenComparedRead` (BackendSpec, validated: it must spell `{0}` and `{type}`). TS sets it
  to `({0} as {type})`, and the other three manifests leave it unset, so their output is byte-identical.
- **Where it applies.** `IrExprCtx::emitChild` (emitter_base.cpp), for `node.lhs`/`node.rhs` of a `==`/`!=` whose
  other operand is a literal or `null` (`isUnitLiteral`, under casts and a numeric sign). It applies when the operand
  is not a `stableRead` and its printed text is a reference (`textIsReference`: no call, no operator, no literal).
- **The stable reads:** `this`; a local or parameter no lambda assigns (`Var::assignedInLambda`, stamped by
  capture analysis on every read); a module value; a static `let` or enum case; a record field or class `let` field
  (`Member::fieldImmutable`, own or inherited, from lowering) of a stable read; an immutable string's argument-less
  bound read. Everything else is widened: a `var` field, a static `var`, a computed property, an element, other
  bound reads, and a lambda-assigned variable.
- **Match needs nothing.** TS snapshots the scrutinee into an annotated `const _m: T`, so it is never narrowed.
  Truthiness (`if (c.flag)`) narrows, but the later compare is widened, which is enough.
- **Tests.** `tests_p44.cpp` `b1WidenComparedReads` covers each widened and each plain shape, the other three
  targets, `textIsReference`, and the key's validation and round trip. Conformance `narrow_after_call.pg` has 12 rows,
  and 0.10.9 gives 10 TS2367 errors under the library leg's strict `tsc`.

### 3.3 PR C — `Meta` setter size (D9; the maintainer chose to build it after S4)

**Designed 2026-12-01, on master after #109 (`642d7d6`).** Each setter calls one checked-unwrap helper per
(union, case, strictness), and the helper lives in the module whose `Meta` call needs it.

- **D11, the helper.** `metaEntry` (sema.cpp) asks for a helper by key (module, V, case, strict or nullable) and
  synthesizes it on first use as an ordinary `.pg` function, built from the same nodes the inline setter used:
  - strict: `fn _pg_as<Case>(_pg_v: V, _pg_at: string): P`, which matches, throws
    `_pg_at + ": the value is not a V.Case"` on a miss, and returns the payload;
  - nullable: `fn _pg_asN<Case>(_pg_v: V, _pg_at: string): P?`, which tests the case first, as before.
  The setter keeps what is per member: `_pg_o.m = _pg_asReal(_pg_v, "Line.x")`, plus the `(E)` cast for an enum
  and the `as M` downcast and its own throw for a base-class case. Every message is unchanged, and the
  `meta_members_*` conformance goldens pin them.
- **D12, names.** The prefix `_pg_` is reserved for the compiler (P40 B3), so no user name can clash. Two keys
  that would print the same name in one module, compared without case (PHP methods ignore case), take `_2`,
  `_3`… in the module's own order. So the name depends only on the module (D16 R1).
- **D13, identity and origin.** Sema keys declarations by position, and every helper of one `Meta` call would
  share its position. So a helper sits at **line 0** (ast.hpp: line 0 = synthesized), with a per-module ordinal
  as its column, and `OriginScope` treats line 0 as having no origin. A shared helper has no single `.pg` line,
  so it is hidden from coverage the way a prelude is, and C# never sees `#line 0` (CS1576). The setter call
  keeps the `Meta` call's line.
- **D14, module-private.** `FunctionDecl::modulePrivate` → `ir::Function::modulePrivate` → the fact
  `decl.isModulePrivate`. Each plugin declares how it spells it, under a new required spec key
  `modulePrivate` (anti-silent-drop; a missing key is a load error):
  - `"fact"`: its rules read the fact, which load-time validation checks. TS drops `export`, and C# prints
    `internal static` (a module's classes are its siblings, so `private` would not reach them).
  - `"underscore"`: the leading `_` the name already has is the target's convention (Python).
  - `"public"`: the target has no visibility that hides a member from the API and still lets the module's
    other classes call it. PHP keeps `public static` under the reserved name.
- **D15, the passes.** `FunctionDecl::synthesized` makes the capability name walker and the D16 scope pass skip
  the helper whole, as they already skip a desugared subtree. The importers' name lists (`allNamesByCanon`) leave
  it out, so a bare import never names it. The LSP model never registers it: it is created after
  `registerUserSymbols`, outside any indexed body. A call to a helper binds the helper of its own module
  (`metaHelperSigs_`, a table of its own beside `fns_`): a bare import makes the other module's same-signature
  helper visible too. **Known limit:** a target with `"namespaceGranularity": "closure"` (none is in-box since
  P43 D18) puts every module's functions in one class. On such a target, two modules' helpers of one name are
  refused by `checkClosureNames`, as any two same-signature functions are. Nothing is miscompiled.
- **Checking order.** A helper's signature enters `fns_` when it is synthesized, so the setter's call resolves
  at once. Its body is checked after every other body, and before `assignLinkNames`, `checkThroughCalls` and
  `checkFlow`. The function list is never grown while it is walked.

## 4. Spec and documentation changes

- **SPEC §5:** the `for` rule (D4): what is iterable, and the snapshot hints. **SPEC §8:** strings are iterated through
  an explicit API (S2), not `for`.
- **SPEC, match:** an arm after an unguarded catch-all is an error (D3).
- **SPEC and README, config:** `sourceRoot` (D6), next to `sharedOutput`.
- **docs/plugin-authoring.md:** the `wrap` operand rule (D1), and the `widenComparedRead` key (D8).
- **docs/prd/PLAN.md:** a `## P44` section, updated by each PR.
- **CLAUDE.md "Status & next step":** P43 merged, and P44's state (each PR).

## 5. Release notes (draft)

**PR A (#109): the next release**
- **TS:** a narrowing integer cast of an operand with a looser operator (`&`, `|`, `^`, `??`) keeps the operand whole.
  `(i16)(flags & 0xFFFF)` now gives -4384 for 61152, as on C#. (#108)
- **C#:** a statement `match` prints `default:` for a `_` arm and `case var _ when …` for a guarded one. (#106)
- **Checker:** an arm after an arm that matches every value is an error on every target. (#106)
- **Checker:** `for` accepts only a range, a `List`, an array or an `Iterable`. `Set`, `Queue`, `Map`, `string`, scalars
  and other classes are refused, with a hint (`s.toList()`). (#107)
- **C#:** a cross-namespace reference inside a string interpolation is parenthesized. (#101)
- **Config:** a `sourceRoot` key sets the folder that namespaces are relative to. (#101)
- **TS, Python:** an attached attribute that nothing queries is no longer imported. Before, this gave TS2305 on TS and
  an `ImportError` on Python. (#102)

**Possible breaks for consumers:**
- a `for` over a non-iterable type, and an arm after a catch-all, were accepted before and are now errors;
- namespaces change only if you add `sourceRoot`.

- **TS:** a read compared with a literal or `null` that a call can change (a `var` field, a static `var`, a property,
  an element, a bound read, a lambda-assigned variable) is written `(c.code as number) === 100`, so tsc's narrowing no
  longer survives a call that changes it. (#104, folded into PR A)

**PR C (#103): the release after**
- `Meta.members`/`memberGroups` setters call one checked-unwrap helper per union case, for about half the size. (#103)

## 6. Out of scope

- An iterator protocol and an iterable `Set`/`Map` (D4). File it as a feature request if wanted.
- A general prune of unused imports. #102 prunes only names with no runtime binding.
- #103's option 3 cosmetics (dead `throw` after a catch-all, lambda annotations) unless S4 folds them into PR C.
- #105 (preprocessor).

## 7. Risks

- **The stricter checker can break code that builds today** (D3, D4). S2 takes a census of the repo's `.pg` and of
  Mercator's sources (read only). In-repo hits are fixed in PR A. Mercator's hits are listed in the PR description so
  Mercator can move over.
- **D5's extra parentheses** change C# goldens wherever a keyed name sits in a string hole. That is cosmetic, and the
  unit tests are updated.
- **D8** widens every compare of a mutable location, `!= null` included. It is correct only if no generated TS relies
  on tsc narrowing a field. The maintainer confirmed it does not, since the language never narrows fields (SPEC
  414–417). Strict `tsc` over Mercator's generated TS is the acceptance check.
- **D9's synthesized declarations** touch D15 module scoping and the LSP model. S4 is the gate.
