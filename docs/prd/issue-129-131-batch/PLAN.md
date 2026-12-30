# P47 — #129, #130, #131: implementation plan

This plan goes with [PRD.md](./PRD.md). Evidence is in [ANALYSIS.md](./ANALYSIS.md), at `016ae69` (0.12.0). One branch,
`issue-129-131-batch`, and one pull request.

**Discipline (CLAUDE.md):**
- Nothing is built or tested locally. Implement every slice, push, open the pull request, and let GitHub Actions verify.
- Local spikes use the **released** CLI, `node`, `tsc`, `python` and `dotnet`.
- The Core never compares a target name. Every difference is manifest data.

## Spikes

| S | Question | State → what it decides |
|---|---|---|
| S1 | What happens to `Option` between C# assemblies? | ✅ A class alone crosses. A second `Option` fails (CS0029). The library's own works with one library and is ambiguous with two (CS0104). A shared assembly works → D11, question 1 |
| S2 | Which extension loads where? | ✅ `js`: `tsc` nodenext and bundler, and Node runs the result. `ts`: the same, and Node also runs the `.ts` files directly. `none`: TS2835, and Node fails → D3 |
| S3 | Can `importExtension` be manifest data only? | ✅ Yes. Five places, one helper rule, std files included. The default is byte-identical and a wrong value is refused → D3 |
| S4 | What leaks besides extern classes? | ✅ Bound extensions and uncalled `expect` functions, on TS **and** Python → D1 |
| S5 | Does a class from a separate npm package keep its identity? | ✅ `extends`, `instanceof` and a `match` on the library's `Option` work, from the package root and from a subpath. A `Set` works, but is a different class → D6, D11 |
| S6 | Does a library check without its own `pgconfig.json`? | ✅ No: its ambient `lib` modules are missing → D10 |
| S7 | Does D1 change any existing golden? | ⏳ The first CI run. **If one changes for another reason than a removed leak,** stop and look at that kind first |
| S8 | Do the circuit engine's public signatures use a type that D11 refuses? | ⏳ Needs the engine's `.pg` sources → question 1 |
| S9 | Does an extern class with ordinary methods, used without its name imported, still get its helper functions imported? | ⏳ A conformance program, written before slice A1 → D1 |

**Reproduce** (`spikes/`):
```
pwsh spikes/boundary_csharp.ps1 <work dir>                                        # S1
pwsh spikes/boundary_ts.ps1 <work dir>                                            # S2
python spikes/manifest_spikes.py <released cli dir> <work dir> <tsc's js file>    # S3-S6, in parallel, about 10 s
```

## Red / green

Write these first. The state on 0.12.0 comes from the spikes.

| Test | Issue | On 0.12.0 |
|---|---|---|
| Unit: the import list for each kind in S4, on TS and Python, beside the #102 test in `tests_p44.cpp` | #131 | red (S4), except a bare import on Python |
| Conformance: a program that names an extern class, a bound extension and an uncalled `expect fn` from another module | #131 | red on TS and Python |
| Library leg: a `nodenext` pass over the barrel library with `importExtension: js` | #130 | red (S2) |
| CLI smoke: a multi-module program with `importExtension: ts`, run by Node without the test's own rewrite | #130 | red: the option is unknown |
| **Two packages, end to end:** library `a` and consumer `b` are built separately. TS: packed, installed, `tsc` nodenext, run in Node. C#: two projects, `dotnet build`, run | #129 | red |
| Refusals: a missing target key, a std type that crosses, an import outside every library, a `Meta` query over a library attribute, two equal names from the package root, a wrong namespace or access | #129 | red |
| Unit: consumer and library both have a `util.pg`; `root` through a symlink; watch, `check` and the LSP see the library | #129 | red |

The two-package fixture covers: deriving, calling an overloaded function, a union of the library's own, a `let`, a default argument that
reads a `let`, and `List` in a signature.

## Slices (dependency order)

| # | Slice | Closes | Main code | Size |
|---|---|---|---|---|
| A1 | **The emitted-names set (D1, D2).** Turn `byOrigin` into the one predicate, skip functions of another target, add union cases, and remove the #102 block | #131 | compiler.cpp `buildImports`, about :5745–5808 | M |
| B1 | **`importExtension` (D3, D4)** as in `manifest_spikes.py` | #130 | typescript manifest :3229–3298 | S |
| C1 | **The config (D5, D10).** Key, shape check, canonical roots, the library's own `pgconfig.json`. One helper that build, watch, `check` and the preview all use | #129 | pgconfig.hpp :233, :518, :612; main.cpp :1884, :2366 | M |
| C2 | **External modules in the Core (D5, D13, D14).** A `LibConfig` callback from module path to library. The emit loops skip them and `result.modules` omits them, so routing, watch and the stale-file record follow. The basename rule and the prelude reach ignore them | #129 | compiler.cpp :5713, :5815, :5955, :6009 | L |
| C3 | **References (D6, D7, D8, D9, D16).** A namespace root per library in `computeLayout`; a package specifier in `buildImports`; the manifest facts | #129 | compiler.cpp :4485, :4520, :4798, :4925; both manifests; backend.cpp | L |
| C4 | **The boundary checks (D11, D15)** | #129 | sema or capability.cpp | M |
| C5 | **C# `let` access (D12)** | #129 | csharp manifest :3410 | S |
| C6 | **MSBuild.** The library's `pgconfig.json` joins the depfile; its `.pg` files already do | #129 | main.cpp :605 | S |
| E1 | **Documents and close-out:** PRD §3, the roadmap, the status in CLAUDE.md | — | docs | S |

A1, B1 and C5 are independent. C1 → C2 → C3 → C4. C3 also needs A1, because both change `buildImports`.

## Acceptance

| Issue | Its request | Shown by |
|---|---|---|
| #129 | `Bulb : Part` across two libraries, on both targets | the two-package test |
| #129 | one `Part`, so `instanceof` holds | the same test, in Node |
| #129 | std types compatible, or refused with a clear message | the refusal tests |
| #130 | the three values, and std files too | the CLI smoke and the `nodenext` pass |
| #131 | the name is left out; an empty import is dropped | the unit and conformance tests |

## Release

As in P46: push, read CI, and the maintainer queues. `libraries` and `importExtension` are new; D12 changes C# output under `access: public`.

## Status

| Item | State |
|---|---|
| Investigation (3 agents), PRD, PLAN, ANALYSIS | ✅ 2026-12-30 |
| S1–S6 | ✅ 2026-12-30 |
| PRD §6, three questions | ⏳ |
| Slices A1–E1 | ⏳ not started |
