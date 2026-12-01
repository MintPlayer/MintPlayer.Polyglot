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

- **Status:** v1.0, 2026-12-01. D1–D7 and D10 have one semantically correct answer each and are proposed as final.
  **D8 (#104) and D9 (#103) wait for spikes and the maintainer** (§2).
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
| D1 | #108 | **The TS cast sites emit their operand in unary position.** typescript json:972–979 and :1110–1118 change from `{"emit":"node.operand"}` to `{"emitChild":"node.operand","side":"unary"}`, which is the existing precedence mechanism (src/emitter_base.cpp:546). An atom stays bare (`(f << 16 >> 16)`). A non-atom is parenthesized (`((f & 0xFFFF) << 16 >> 16)`, `((a ?? b) \| 0)`). The templates and the Core do not change. The rule is written down in docs/plugin-authoring.md: a `wrap` operand must be emitted in unary position, or be an arithmetic expression that binds tighter than every `wrapInt` template. The audit found no other unsafe site on any target (ANALYSIS A.1). **Rejected:** `(($x) …)` templates, which add redundant parentheses to every arithmetic wrap; and a lexical guard in `specWrapInt`, which would guess what the rendered text means. |
| D2 | #106 | **The C# statement switch:** an unguarded `_` arm prints `default:`, and a guarded one prints `case var _ when g:`. Nested wildcards (`case Circle(_):`) and binding arms (`case var other:`) stay as they are. The stray `;` after the switch's `}` goes. Only the `isStatement` branch of the `Match` rule changes, and `csMatchPat` stays shared with the expression form. |
| D3 | #106 | **The checker refuses an arm after an unguarded catch-all**, a wildcard or a plain binding, in both the statement and the expression form: "the arm can never match: an earlier arm matches every value". Today C# rejects such an arm (CS8510, CS8120) while TS silently skips it. Under D2's `default:`, C# would **run** it. D3 is the precondition for D2. |
| D4 | #107 | **`for` iterates only what every target iterates natively:** a range, `List<T>`, `T[]` and `Iterable<T>`, plus any extern type that spike S2 shows all four targets iterate. Every other type gets a positive refusal, `'<T>' is not iterable`, with the snapshot hint the checker already computes (`.toList()` for `Set` and `Queue`, `.keys()`/`.values()` for `Map`). `refuseNonIterableExtern` becomes `refuseNonIterable`. `string` is refused too (SPEC §8: it iterates differently on each target), and S2 picks its hint. **An iterable `Set` is a feature:** it needs an iterator protocol plus a rule for mutation during iteration, which SPEC §5 refuses for `Map`. It is out of scope. |
| D5 | #101 | **`parenIfContains` sees the qualifier that `finishEmit` will insert.** It also parenthesizes a text that carries a declaration key when the manifest's `moduleLayout.qualifiedPrefix` contains one of the asked characters (`global::` contains `:`). The decision stays manifest data, and the Core names no target. A same-namespace keyed hole gains harmless parentheses. **Rejected:** hole-aware qualification inside `finishEmit`, a positional text pass that would have to parse interpolation holes. |
| D6 | #101 | **A `sourceRoot` pgconfig key**, config-relative like `sharedOutput`. D18 namespaces are relative to it, and it defaults to the pgconfig's directory. A module outside it stays refused, and the message names the source root. Std (root namespace, D12) and `sharedOutput` (D11) do not change. Build, check and the LSP read it through the one `sourceRootOf`. |
| D7 | #102 | **An attribute record that lowering skipped has no runtime binding.** Lowering records each skipped `{originModule, name}`, and `buildImports` classifies it as `unboundByCanon[origin][name] = 'u'`, the mechanism TS/Python union cases and #95's empty-import rule already use. That makes a per-name import leave it out (TS, Python), and an import whose every name drops prints no line. It is target-independent. Whether a record is emitted is already a build-level fact (D16's L3 exception, SPEC §9): the importer now agrees with that fact, so this adds no new exception. **Rejected:** always exporting the record, which breaks "an attached but unqueried attribute emits nothing". |
| D8 | #104 | **Proposed, waits for S3 and the maintainer.** A new manifest trait (working name `narrowsComparedReads`; TS sets it) makes lowering mark every `==`/`!=` whose one side reads a mutable location (a `var` field, a static `var`, an index read) and whose other side has a unit type (a literal, an enum case, a bool). The TS `Binary` rule then widens the read: `(c.code as T) === 100`. A `node.lhsType` type path supplies `T`. This copies the `snapshotLhs`/`operandSnapshot` precedent. It is a sound local rule. **The cost:** an `as T` on every such compare in TS output. **The alternative:** widen only where flow analysis says a later compare can conflict. That is quieter, but it has to model which callee mutates which location, plus truthiness narrowing, so it is fragile. **Recommendation:** the sound local rule, because robust beats pretty. S3 picks the spelling (left side or literal side) and counts the noise on real output. |
| D9 | #103 | **Waits for S4.** Option 2 (ANALYSIS C.3): one checked-unwrap helper per (union, case), synthesized by sema **in the using module** (R1-safe), so each setter becomes `o.x = _pg_asReal(v, "Line.x")`. It goes ahead in PR C if S4 sizes it at M or less and measures at least ~40 % off Mercator's minified `dxfmaps.ts`. Otherwise #103 stays open with S4's numbers posted on the issue. Option 1 (a generic std helper, about −25 %) is not built as a stopgap: option 2 would replace it, and the output would churn twice. |
| D10 | all | **Three PRs** (maintainer, 2026-12-01), in this order. Each merge auto-tags the next patch (`auto-tag.yml`). **PR A**, branch `issue-101-108-batch`: #108, #106, #107, #101, #102 → **v0.10.10**. These are the issues with one right answer each, and #108 does not wait for anything. **PR B:** #104 → v0.10.11. **PR C:** #103 → v0.10.12, or no PR (D9). B and C each start from master after the previous PR merges, so no branch ever merges master in. |

## 3. Design by PR

### 3.1 PR A — correctness (D1–D7)

**#108 (D1).**
- It is a manifest-only change at the two TS cast sites.
- `side:"unary"` keeps names, calls, members and literals bare, so the output does not change wherever the operand is
  already an atom.
- The only new text is the parentheses a looser operand needs.

**#106 (D2, D3).**
- In the C# `Match` rule's statement branch, each item is checked in order:
  1. a `wildcard` pattern without a guard prints `default:`;
  2. a `wildcard` with a guard prints `case var _ when <g>:`;
  3. anything else keeps `case <csMatchPat><csMatchGuard>:`.
- The trailing `;` goes.
- D3 lives in sema's match-arm loop (src/sema.cpp ~6990–7030), next to the existing "can never match" errors. Once an
  unguarded `Wildcard`, or a `Binding` that is not a case, has been seen, every later arm is an error at its pattern.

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
- Aliased imports (`NeverQueried as NQ`) and an import of only unqueried attributes are covered.
- An attribute queried by *another* module of the build is emitted, so it stays imported.

### 3.2 PR B — TS literal narrowing (D8)

- ir.hpp `Binary` gains the fact, and lower.cpp sets it next to `snapshotLhs` (~1363–1371), gated on the BackendSpec
  trait.
- An instance field's mutability comes from its `ClassDecl` member (`isMutable`). Statics already carry it.
- src/emitter_base.cpp exposes `node.widenLhs` and the type path `node.lhsType`.
- The TS `Binary` rule (typescript json:4202) gets the widening arm, and `switch` on a mutable read gets the same
  treatment if S3 shows TS narrows through it (it does: `switch (c.code)`).
- The other three manifests do not set the trait, so their output stays byte-identical.

### 3.3 PR C — `Meta` setter size (D9, only on S4's go)

`metaEntry` (src/sema.cpp:4671) emits a call to a module-private helper keyed by (union, case, payload type). The using
module gets one synthesized function per key. The design questions are S4's:
- the name under D15's module-scoped names;
- the visibility;
- the LSP model;
- where Python and PHP put a module-private function.

The setter's behavior and messages stay the same, and the `meta_members_*` conformance programs pin them.

## 4. Spec and documentation changes

- **SPEC §5:** the `for` rule (D4): what is iterable, and the snapshot hints. **SPEC §8:** strings are iterated through
  an explicit API (S2), not `for`.
- **SPEC, match:** an arm after an unguarded catch-all is an error (D3).
- **SPEC and README, config:** `sourceRoot` (D6), next to `sharedOutput`.
- **docs/plugin-authoring.md:** the `wrap` operand rule (D1), and the `narrowsComparedReads` trait (D8, PR B).
- **docs/prd/PLAN.md:** a `## P44` section, updated by each PR.
- **CLAUDE.md "Status & next step":** P43 merged, and P44's state (each PR).

## 5. Release notes (draft)

**v0.10.10 (PR A)**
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

**v0.10.11 (PR B)**
- **TS:** a compare of a mutable field, static or element with a literal widens the read, so TS's narrowing no longer
  survives a call that changes it. (#104)

**v0.10.12 (PR C, if S4 says go)**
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
- **D8's noise** in TS output: S3 counts it before the maintainer confirms.
- **D9's synthesized declarations** touch D15 module scoping and the LSP model. S4 is the gate.
