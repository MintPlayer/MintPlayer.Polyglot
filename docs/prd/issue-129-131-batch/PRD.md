# P47 — Polyglot libraries: #129, #130, #131 (PRD)

> **GitHub:** #129, #130, #131.
> **Maintainer request (2026-12-30):** a team investigation, then a PRD and plan, with spikes, for one pull request. The design was then
> settled in a question round the same day.
>
> Evidence is in [ANALYSIS.md](./ANALYSIS.md); slices, spikes and tests are in [PLAN.md](./PLAN.md).

- **Status:** v2.1, 2026-12-30. One question is open (§7), and it does not block the first slices. Nothing is built.
- **Branch:** `issue-129-131-batch`, from `016ae69`. One pull request.
- **Changed since v1:** #129 grew from a `root` path in `pgconfig.json` into real libraries: packed `.pg` sources, an SDK, one shared std package,
  and all four languages. "Refuse `Option` between C# libraries" is gone.

## 1. Problem

All three issues reproduce on the released 0.12.0.

| Issue | Symptom | Cause |
|---|---|---|
| #129 | A library cannot derive from another library's class. C# refuses the import; TS writes a second copy of the class | The compiler has one source root and one root namespace per build, and emits every module it loads |
| #130 | Node cannot load the generated TypeScript: `"./part"` has no extension | The specifier has one fixed form |
| #131 | `import { Numbers }` names something its module never exports | The import list is copied from the source. Nothing compares it with what the module emits |

**What the issues do not say:**
- **#131 is wider than extern classes.** Bound `extension fn`s and `expect fn`s without an actual for the target leak too, and **Python** fails with
  an `ImportError` (S4).
- **On C#, `Option` cannot cross.** Each library emits its own, so the types differ (CS0029, S1).
- **A public library's `let` is always `internal` on C#.** The circuit engine's `GMIN`, `THERMAL` and `NEVER` are used by every device module, so a
  separate device package needs them.
- **A path only works inside one repository.** An installed package needs another way to be found.

## 2. The model

A **Polyglot library** is one set of `.pg` files, published as one package per ecosystem. Each package holds the generated code for its language
**and** the `.pg` files:

| Package | Generated code | Also inside |
|---|---|---|
| NuGet | `Spice.Core.dll` | `polyglot/polyglot-library.json`, `polyglot/part.pg` |
| npm | `part.js`, `part.d.ts` | the same |
| pip | `part.py` | the same |
| Composer | `part.php` | the same |

- **The program runs the generated code.** `Part` exists once per language, in Spice.Core's package.
- **Polyglot reads the `.pg` files** to understand `class Bulb : Part` in another library.
- **Hand-written code in the same project keeps working:** a `.cs` file in Spice.Core uses `Part` directly, as today.

## 3. Decisions

### #131: import only what the module exports

| D | Decision |
|---|---|
| D1 | **One set per module: the names it emits on this target.** Named and bare imports are both checked against it. It replaces the special case that #102 added for attributes. |
| D2 | **An import with no name left is dropped,** as today for union cases (#95) and attributes (#102). A bare `import "./x"` stays, also when the module is empty. |

### #130: `typescript.importExtension`

| D | Decision |
|---|---|
| D3 | **A target option: `none` (default), `js` or `ts`.** Manifest data only (S3). |
| D4 | **It covers relative imports:** user modules and `__polyglot_std_*`. Package names and attribute import lines stay as written. |

### #129: the package

| D | Decision |
|---|---|
| D5 | **A project says that it is a library** with a `library` block in `pgconfig.json`: its name, and its package and namespace per language. |
| D6 | **`polyglot pack` writes the `polyglot/` folder:** the complete `.pg` sources and `polyglot-library.json`, which holds the format version, the library's name and version, the Polyglot version, the names per language, the ambient `lib` modules (S6), the libraries it uses, and a hash of the sources. It refuses a library that would contain another library's code. |
| D7 | **The sources are complete, and keep the name `.pg`.** Rejected: declaration files without bodies (`.d.pg`). A language that the author never published can only be generated from complete sources. |
| D8 | **Errors in a library's function bodies are not reported when its package has the target's code.** So a stricter Polyglot does not break projects that use an older library. Signatures are always checked, and so is a body from which a return type is inferred. |
| D9 | **Sibling packages must match.** If two installed packages of one library have different source hashes, the build stops and names both. |
| D10 | **"Polyglot capable" means: the package contains `polyglot/polyglot-library.json`.** The search tag is `polyglot-library`. There is no registry of our own. |

### #129: using a library

| D | Decision |
|---|---|
| D11 | **The normal package reference is enough.** The CLI looks in the installed packages: `node_modules`, `vendor` and the Python environment. MSBuild passes the folders for project and package references, direct and indirect (S10). `libraries` in `pgconfig.json` can add a path by hand. |
| D12 | **A library's modules are parsed and checked, never emitted.** This holds for build, watch, `check`, the LSP and its preview. |
| D13 | **The generated code refers to the library's package:** a specifier on TS and Python, a qualified name on C# and PHP. The form is manifest data; the Core compares no target names. |
| D14 | **A language the library did not publish:** an application may generate it, once, for everything it uses. A project with a `library` block gets an error that names the missing package. So `Part` never exists twice. On C# a library always needs the real DLL. |
| D15 | **On TS, each module is imported by its path** (`@x/solver/part`), as the package's `exports` allow. Two modules with an equal name then never clash. `polyglot pack` checks that `exports` covers the modules. This differs from the package-root form in the issue; both give the same class (S5). |
| D16 | **A C# module `let` gets the module's access** instead of always `internal`. |
| D17 | **A library emits every attribute record,** queried or not, so another project's `Meta` query finds it. |
| D18 | **Rules about output files skip library modules.** Both sides may have a `util.pg`. |

### #129: naming a library in an import

| D | Decision |
|---|---|
| D25 | **A path that does not start with `./` or `../` names a library; a file import is always relative.** `import { Part } from "circuits/part"` is module `part` of library `circuits`. This is the maintainer's rule, and the one Node uses. `std.*` stays as it is. |
| D26 | **A library name is `circuits` or, with a scope, `@mintplayer/circuits`.** Everything after it is the module. So it is always clear where the name ends. If two installed libraries have the same name, the build stops and names both. |
| D27 | **Breaking:** `"geo.shapes"` and `"geo/shapes"` no longer load a file under the root. If that file exists, the error suggests the relative path. The `root` key and `--root` go too, unless C3 finds another use for them. |

### One shared std package

| D | Decision |
|---|---|
| D19 | **The std types that a target emits as its own type come from one package** on each registry: `Option`, `Set`, `Queue`, `Fixed`, `Encoding`, the binary reader and writer, and the `Meta` types. `List`, `Map`, `Bytes` and other native types need nothing. **Only the types** (2026-12-30): two libraries must agree on a type that passes between them, and can each have their own copy of a function. So a library generates the std functions it calls, as every project does, and the package's helpers are internal |
| D20 | **Only libraries, and projects that use one, reference it.** Any other project gets exactly the output it gets today, without a new dependency. |
| D28 | **The PHP std package is this repository** (maintainer, 2026-12-30). Packagist reads a package only from the root of a git repository and takes the versions from its tags. So the root has a `composer.json`, which loads the generated and committed files in `std-packages/php/src`; CI checks that they match the compiler. Rejected: a second repository, and no libraries on PHP. The price: PHP users download the whole repository, about 3 MB. `export-ignore` would make it smaller, but it also empties GitHub's own source downloads |
| D21 | **The std package breaks only in a major version** (maintainer, 2026-12-30: a public API that can never shrink is dangerous). Libraries built with different Polyglot versions share one copy at run time, so each accepts the versions below the next major one, and npm, pip, Composer and NuGet refuse the rest at install time. A CI check compares the public types with the last release and refuses a removal, unless the pull request has the label `release:major` |

### The SDK

| D | Decision |
|---|---|
| D22 | **`<Project Sdk="MintPlayer.Polyglot.Sdk/x.y.z">` is a layer on `Microsoft.NET.Sdk`.** It transpiles, packs `polyglot/`, finds libraries, and adds the std package. S10 shows the packing and finding. |
| D23 | **`PackageReference` to `MintPlayer.Polyglot.MSBuild` stays,** with the same targets files. |
| D24 | **The logic lives in the CLI.** The SDK only calls it, so npm, pip and Composer projects need no .NET. The CLI also becomes installable through npm (the open item of P22). |

## 4. Specification and documentation changes

- **SPEC:** libraries, importing from one (D25–D27), what an import brings in (D1).
- **README:** relative file imports (two examples change), the `library` block, `polyglot pack`, a publishing recipe per ecosystem, `importExtension`. On npm the library is a `peerDependency`, so
  that an app holds one copy.
- **docs/plugin-authoring.md:** the manifest facts for D13 and D19.

## 5. Out of scope

- Maven: there is no Java target.
- A registry or a package manager of our own. The existing ones restore and lock versions.
- Generating the user's own `package.json`, `pyproject.toml` or `composer.json`.

## 6. Risks

| Risk | Mitigation |
|---|---|
| The package format is hard to change once published | A format version in the manifest, and all four ecosystems tested before the first release |
| A library with an `extern` for C# and TS only cannot become Python | A clear error that names the declaration. The engine's `F64Array` is such a case |
| Two copies of the std package in one npm tree | `peerDependency`; the end-to-end test checks `instanceof` across two libraries |
| Finding Python's environment from a native program | Spike S11 |
| The pull request becomes large, and #130 and #131 wait for it | The maintainer chose this (2026-12-30). A1 and B1 come first, so they can be split off if needed |
| A library alone and as seen by a consumer gets different names | Rule R1 (P43 D16) says it does not. The end-to-end test checks it with overloads |

## 7. Question for the maintainer

1. **Accounts.** Answered 2026-12-30: PyPI from the maintainer's personal account, moved to the MintPlayer organisation once PyPI approves it. Packagist
   reads this repository (D28); `release.yml` submits it at the first release and updates it at every later one, with an API token.

## 8. Settled in the question round (2026-12-30)

| Question | Answer |
|---|---|
| `Option` between C# libraries | One shared std package (D19) |
| What a package contains | The complete `.pg` sources next to the generated code (D7) |
| An SDK | Yes, as a layer; the final say was left to the design (D22–D24) |
| A language nobody published | Left to the design (D14) |
| Scope | All four languages in this pull request |
| Public `let` | The engine's own constants require it (D16) |
| Naming a library in an import | A path that is not relative is a library (D25), as a breaking change |
