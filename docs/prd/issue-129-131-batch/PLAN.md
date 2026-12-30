# P47 — Polyglot libraries (#129, #130, #131): implementation plan

This plan goes with [PRD.md](./PRD.md). Evidence is in [ANALYSIS.md](./ANALYSIS.md), at `016ae69` (0.12.0). One branch,
`issue-129-131-batch`, and one pull request.

**Discipline (CLAUDE.md):**
- Nothing is built or tested locally. Implement every slice, push, open the pull request, and let GitHub Actions verify.
- Local spikes use the **released** CLI, `node`, `tsc`, `python` and `dotnet`.
- The Core never compares a target name. Every difference is manifest data.

## Spikes

| S | Question | State → what it decides |
|---|---|---|
| S1 | What happens to `Option` between C# assemblies? | ✅ A second `Option` fails (CS0029). One shared assembly works, with several libraries → D19 |
| S2 | Which extension loads where? | ✅ `js`: `tsc` nodenext and bundler, and Node runs the result. `ts`: the same, and Node also runs the `.ts` files. `none`: TS2835, and Node fails → D3 |
| S3 | Can `importExtension` be manifest data only? | ✅ Yes; the default output is byte-identical → D3 |
| S4 | What leaks besides extern classes? | ✅ Bound extensions and uncalled `expect` functions, on TS and Python → D1 |
| S5 | Does a class from a separate npm package keep its identity? | ✅ `extends`, `instanceof` and `match` work, from the package root and from a subpath. A second copy of `Set` is a different class → D15, D19 |
| S6 | Does a library check without its own config? | ✅ No: its ambient `lib` modules are missing → D6 |
| S7 | Does D1 change an existing golden? | ✅ No: every existing golden passed unchanged in the first CI run → D1 |
| S8 | What does the circuit engine use across its modules? | ✅ `List`, `Map`, its own extern arrays, classes and three constants. No emitted std type → D16 |
| S9 | Does an extern class with ordinary methods still work when its name is left out of the import? | ✅ Yes: the helper of a method with a body is imported on its own (`_pg_Numbers__twice`) → D1 |
| S10 | Can an SDK on `Microsoft.NET.Sdk` carry the `.pg` folder to consumers? | ✅ Through project and package references, also indirect ones, with a hand-written `.cs` in the library → D11, D22 |
| S11 | How does the native CLI find Python packages? | ✅ Without starting Python: `.venv` or `venv` of the project, else `VIRTUAL_ENV` or `CONDA_PREFIX`; then `Lib/site-packages` or `lib/python3.x/site-packages`. Not found: an editable install, and a system-wide Python. Those need `libraries` → D11 |
| S12 | Can PyPI and Packagist publish from this repository? | ✅ PyPI: trusted publishing, also for a project that does not exist yet. The maintainer publishes from a personal account first and moves the project to the MintPlayer organisation once PyPI approves it. Packagist takes a package from the root of a git repository, so this repository is the PHP package → D28 |
| S13 | Do pip and Composer packages keep a `polyglot/` folder? | ✅ Both: pip with `package-data`, Composer as it is → D6 |
| S14 | Can the checker skip errors in bodies and still infer return types? | ⏳ Read sema. **If not,** `polyglot pack` writes the inferred types into the packed sources → D8 |
| S15 | Can generated C# take its std types from one assembly? | ✅ Yes, with `using global::MintPlayer.Polyglot.Std;` after the file's `namespace` line. Two libraries and an app share one `Option` and `Set`, and the app's own class `Set` in another module does not interfere (`spikes/shared_std_csharp.ps1`) → D19 |

**Reproduce** (`spikes/`):
```
pwsh spikes/boundary_csharp.ps1 <work dir>                                        # S1
pwsh spikes/boundary_ts.ps1 <work dir>                                            # S2
python spikes/manifest_spikes.py <released cli dir> <work dir> <tsc's js file>    # S3-S6, in parallel, about 10 s
pwsh spikes/sdk_spike.ps1 <new work dir>                                          # S10, about 35 s
```

## Red / green

Write these first.

| Test | Issue | On 0.12.0 |
|---|---|---|
| Unit: the import list for each kind in S4, on TS and Python, beside the #102 test in `tests_p44.cpp` | #131 | red (S4), except a bare import on Python |
| Conformance: a program that names an extern class, a bound extension and an uncalled `expect fn` from another module | #131 | red on TS and Python |
| Library leg: a `nodenext` pass over the barrel library with `importExtension: js` | #130 | red (S2) |
| CLI smoke: a multi-module program with `importExtension: ts`, run by Node without the test's own rewrite | #130 | red: unknown option |
| **Three packages, end to end** (below), one CI job per language | #129 | red |
| Refusals: the old import form, with the relative path as a hint (D27); two libraries with one name (D26); a missing package for a library (D14), different source hashes (D9), a library that would contain another one's code (D6), an extern without an actual | #129 | red |
| A library whose body no longer checks still builds for its users (D8) | #129 | red |
| A project without libraries: output byte-identical (D20) | — | green, must stay green |

**The end-to-end fixture:** `core`, `spice` (uses core) and `models` (uses both), and an app that uses all three. Each library is packed and installed as a
real package from a local feed. It covers deriving, an overloaded function, a union, `Option` and `Set` across libraries, a `let`, a default argument that
reads a `let`, a `Meta` query, two modules named `util.pg`, and hand-written code in `core`. The output must be equal in all four languages. The C# job
runs it through project references as well.

## Slices (dependency order)

| # | Slice | Closes | Main code | Size |
|---|---|---|---|---|
| A1 | **The emitted-names set (D1, D2)** | #131 | compiler.cpp `buildImports`, about :5745–5808 | M |
| B1 | **`importExtension` (D3, D4)** as in `manifest_spikes.py` | #130 | typescript manifest :3229–3298 | S |
| C1 | **The library format (D5, D6, D9, D10).** The `library` block, `polyglot-library.json`, reading and checking it | #129 | pgconfig.hpp :233, :518, :612; a new header beside registry.hpp | M |
| C2 | **External modules in the Core (D8, D12, D18).** The emit loops skip them and `result.modules` omits them, so routing, watch and the stale-file record follow | #129 | compiler.cpp :5713, :5815, :5955, :6009; sema.cpp | L |
| C3 | **Imports: relative is a file, anything else a library (D25–D27).** Move `modular/entry.pg`, `modular/scale.pg` and the unit tests to relative paths | #129 | main.cpp :295 `FileModuleResolver`; the LSP; the MSBuild `--root` | M |
| C4 | **References (D13, D15).** One namespace root per library; package specifiers; manifest facts; all four targets | #129 | compiler.cpp :4485, :4520, :4798, :4925; four manifests; backend.cpp | L |
| C5 | **Finding libraries (D11)** in `node_modules`, `vendor` and the Python environment, with a `--library` flag for MSBuild | #129 | main.cpp; the header of C1 | M |
| C6 | **Public `let` (D16) and every attribute record (D17)** | #129 | csharp manifest :3410; lower.cpp | S |
| D1 | **The std package (D19, D20).** Emit it from the std sources; refer to it from libraries and their users | #129 | std emission in compiler.cpp; four manifests | L |
| D2 | **Its compatibility check (D21)** | #129 | ci.yml, a new script | M |
| C7 | **`polyglot pack` (D6) and the missing-language rule (D14)** | #129 | main.cpp | M |
| E1 | **The SDK (D22, D23)** from `sdk_spike.ps1`, sharing the targets files | #129 | src/MintPlayer.Polyglot.MSBuild; a new project | M |
| E2 | **The CLI through npm (D24)** | — | release.yml; a new package folder | M |
| E3 | **Release:** the std package on four registries, the SDK on NuGet, all in lockstep | #129 | release.yml, auto-tag.yml | M |
| F1 | **Documents and close-out:** PRD §4, the roadmap, the status in CLAUDE.md | — | docs | M |

A1, B1 and C6 are independent. C1 → C2 → C3 → C4 → C5 → C7. D1 needs C4, E1 needs C5 and C7, E3 needs D1 and E1. C4 also needs A1, because both change
`buildImports`.

## Acceptance

| Issue | Its request | Shown by |
|---|---|---|
| #129 | `Bulb : Part` across libraries, on both targets | the end-to-end test, on four |
| #129 | one `Part`, so `instanceof` holds | the same test |
| #129 | std types compatible at the boundary | `Option` and `Set` in the same test |
| #130 | the three values, and std files too | the CLI smoke and the `nodenext` pass |
| #131 | the name is left out; an empty import is dropped | the unit and conformance tests |

## Release

Push, read CI, and the maintainer queues. The first release of the std package fixes its public surface (D21), so its API needs a review before the merge.

## Status

| Item | State |
|---|---|
| Investigation (3 agents), PRD v1 | ✅ 2026-12-30 |
| Question round, PRD v2 | ✅ 2026-12-30 |
| S1–S10 | ✅ 2026-12-30 |
| The import form (D25–D27) | ✅ 2026-12-30 |
| PRD §7, the accounts | ⏳ |
| Slices A1 and B1 | ✅ built 2026-12-30; their tests pass in CI |
| Slice C1, the format | ✅ built 2026-12-30: `library.hpp` and the `library` block; its tests pass in CI |
| Slices C2, C4 and the `let` of C6, in the compiler | built 2026-12-30: `LibConfig::externalModule`. The CLI does not set it yet (C3, C5). Open: errors in a library's bodies (D8), and `forbiddenIdentifiers` must skip library modules |
| Slice C3, the import rule | built 2026-12-30: `moduleresolver.hpp`; `root`, `--root` and `PolyglotRoot` are gone. The unit tests that use an in-memory resolver keep names like `"lib"`: the rule is the CLI's, and in the Core a specifier is whatever the host's resolver accepts |
| Slice C5, finding libraries | built 2026-12-30: `librarysearch.hpp`, `libraries` in `pgconfig.json`, `--library`. A library's own `lib` modules are visible in its modules only (S6), and `forbiddenIdentifiers` skips library modules. MSBuild does not pass `--library` yet (E1) |
| Slice C7, `polyglot pack` | built 2026-12-30: `writeLibrary` and `runPack`. The CLI tests pack a library, install it as a pip package and run a project with it on Python. Open: an application that generates a language the library did not publish (D14), the check of npm's `exports` (D15), and a C# library whose `access` is not `public`, which nobody can use (E1) |
| Slice D1, the std package | built 2026-12-30: `stdPackage` in the four manifests, `LibConfig::stdPackage`, and `polyglot std-package`, which writes the package. The CLI tests run a project with it on Python. Open: a C# project without a `namespace` option gets its `using` at the top level, where .NET's implicit `System.Collections.Generic.Queue` clashes with the std `Queue` |
| Slice D2, its compatibility check | built 2026-12-30: `scripts/std-surface.mjs` lists the public types and their members per language in `std-packages/surface/`. CI checks that the lists match the compiler and hold every line of the last release's, unless the pull request has the label `release:major`. It sees names and signatures, not behaviour |
| Slice E1, the SDK | built 2026-12-30: `MintPlayer.Polyglot.Sdk` is `Microsoft.NET.Sdk` plus references to `MintPlayer.Polyglot.MSBuild` and, for a library, `MintPlayer.Polyglot.Std` (.NET 9 or newer, because `Set` holds an `OrderedDictionary`). The packing and finding are in the MSBuild package. A library needs no `buildTransitive` file (as S10 had): the CLI reads `project.assets.json`, so the editor finds NuGet libraries too. Test: two libraries and an app, through project references and through packages. `release.yml` packs all three; nothing is published before the first release |
| Slice E2, the CLI through npm | built 2026-12-30, as P22 slice 6 designed it: `@mintplayer/polyglot` (a launcher) and `@mintplayer/polyglot-cli-<platform>-<arch>`, plus `@mintplayer/polyglot-std`. `scripts/pack-npm.mjs` lays them out, `release.yml` publishes them. Test: `tests/npm/run-npm.mjs`, two libraries and an app with npm, node and tsc only. Before the first release the maintainer publishes each of the seven new packages once by hand, because npm cannot add a trusted publisher to a package that does not exist |
| Slice E3, the release | built 2026-12-30: `scripts/pack-std.mjs` and `std-packages/python`, and the jobs `npm` and `pypi`; the NuGet job packs the SDK and the std package. PHP is `std-packages/php/src`, committed, with `composer.json` in the root (D28). Test: `tests/pip-composer`, the two libraries and the app of the npm test through pip and Composer. Before the first release the maintainer publishes the seven new npm packages once and sets `PACKAGIST_USERNAME` and `PACKAGIST_TOKEN`; the job `packagist` does the rest |
| D19 narrowed: only the types are shared | built 2026-12-30, after the maintainer's objection to a public API that can never shrink. The std types get an origin of their own (`std.collections#types`), which maps to the package; the functions stay in the project. The PHP package went from 52 files to 7 |
| The rules for a library: D8, D14, D15, D17 | built 2026-12-30. S14's answer: a function always declares its return type, so errors in bodies can be ignored without inferring anything; such a file's bodies are removed before lowering. D14 puts the modules in `libraries/<library>/`, with a namespace of their own |
| Slice F1, the documents | written 2026-12-30: `docs/libraries.md`, SPEC §11, README, plugin-authoring |
| Before the release | the maintainer runs `node scripts/first-npm-publish.mjs --publish` |

## Design of D1, the std package

What each target generates today decides how much there is to do:

| Target | Today | With the std package |
|---|---|---|
| TS, Python | Every std module has its own file, `__polyglot_std_<module>`. `Option` is plain data | The import names the package instead of the file, as for a library's module (C4). The file is not generated |
| PHP | The same, in the project's root namespace, with `use` lines | The `use` lines and the calls name the package's namespace. Composer loads the file |
| C# | The std types are in the project's root namespace, found without a `using` | One `using` after the `namespace` line (S15). No prelude file |

1. **The name of the package is manifest data,** one key per target. The Core compares no target names.
2. **When a project uses it (D20):** it has a `library` block, or one of its files imports a library. This is decided for the whole project,
   not per compile: otherwise two files of one project would get different `Option` types (rule R1).
3. **The package is generated from the std sources** by the CLI, with every std module complete, not only what one program reaches.
4. **Helpers stay in each file.** Text such as `__PgRt` on C# is private to the file that uses it, so it never crosses a package border.
