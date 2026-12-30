# P47 — #129, #130, #131: investigation evidence

Three agents plus spikes, 2026-12-30, at `016ae69`. "Run" means executed with the released 0.12.0 CLI (win-x64), .NET 11 SDK building
`net10.0`, Node 24.15; "read" means from the source only; "inferred" means neither. The scripts are in `spikes/`.

`compiler.cpp`, `lower.cpp`: `src/MintPlayer.Polyglot.Core/src/`. `main.cpp`, `pgconfig.hpp`: `src/MintPlayer.Polyglot.Cli/src/`.

## A. The issues reproduce (run)

- **#129:** C# exits 1 with "lies outside the source root". TS writes `bulb.ts` and a second `part.ts`.
- **#130:** the import has no extension.
- **#131:** `use.ts` imports `Numbers`, and `numbers.ts` is `export {};`. The issue's C# output is fine.

## B. #131: what leaks

**Run (S4):** each kind in its own two-module program, loaded by Node and by Python.

| Kind, imported by name | TypeScript | Python |
|---|---|---|
| extern class | SyntaxError | ImportError |
| generic extern class | SyntaxError | ImportError |
| extern class next to a real function | SyntaxError | ImportError |
| bound `extension fn` | SyntaxError | ImportError |
| `expect fn` without an actual for the target, not called | SyntaxError | ImportError |
| the same, through a bare `import "./lib"` | SyntaxError | works (`import *`) |

**Read:**
- `buildImports` (compiler.cpp:4521) joins the names of the source import. Its only filter is `unboundByCanon` (:5745), which covers union
  cases, type-only names and, since #102, unqueried attributes.
- Lowering skips extern classes (lower.cpp:589) and bound extensions (lower.cpp:648), so their modules export nothing.
- `byOrigin` (:5764) already lists nearly what each module emits. It ignores `actualTarget`, which explains the bare import.
- PHP loads by path, and C# has no imports.
- A dropped import also skips that module's initialisers. #95 and #102 accepted this already.

## C. #130: the extension

**Run (S2), hand-written files in the generated form:**

| | `tsc` nodenext | `tsc` bundler | Node runs the `.js` | Node runs the `.ts` |
|---|---|---|---|---|
| `none` | TS2835 | passes | fails | fails |
| `js` | passes | passes | works | fails |
| `ts` (with `rewriteRelativeImportExtensions`) | passes | passes | works | works |

**Run (S3):** the option was added to a copy of the released manifest. A program with user modules, `std.collections` and `std.io` prints `2` in Node
with `ts`. The default output is byte-identical to the released CLI. `mjs` is refused with the pattern in the message.

**Read:** `relativeSpecifier` (compiler.cpp:4485) is the only place found that computes a path. The library leg always uses `bundler`, so it could not
have caught this.

## D. #129: loading and routing (read)

- An unknown pgconfig key is an error (pgconfig.hpp:518), so `libraries` cannot clash with an existing config.
- Module identity is the canonical file path (main.cpp:295).
- The C# error comes from `computeLayout` (compiler.cpp:4950), which has one source root and one root namespace.
- Routing takes every entry of `result.modules` (pgconfig.hpp:969). The stale-file record follows what was written.
- Watch does not check P43's `produced` flag (main.cpp:1048), so that flag cannot stand in for "external".
- `check` and the LSP preview set the source root on their own (main.cpp:1884, :2366).
- Library `.pg` files already reach the MSBuild depfile (main.cpp:605); the library's `pgconfig.json` does not.
- Two modules with one basename are refused across the closure (compiler.cpp:5713).
- No code finds `.pg` files in `node_modules` or the NuGet cache.

**Run (S6):** a library with `"lib": ["math"]` builds alone. Imported from a project without it: `undeclared name 'Math'`.

## E. #129: identity

**Run (S1), two or more C# projects in the generated form:**

| Variant | Result |
|---|---|
| Only a class crosses; both have their own `Option` | builds |
| The library returns `Option<Part>`; the consumer has its own `Option` | CS0029 |
| The consumer uses the library's `Option` | builds |
| The same with two libraries | CS0104 |
| One shared std assembly | builds, with two libraries |

The generated code writes full names, so CS0104 itself would not appear there. The two `Option` types would still be different.

**Run (S5):** both sides were built by the CLI with S3's option. The library was packed as `@x/solver`; in the consumer's output only the specifier was
rewritten. `tsc` nodenext passes on both, and Node reports:

| Check | Result |
|---|---|
| `new Bulb() instanceof Part` | true |
| Package root and subpath give the same class | true |
| `match` on the library's `Option` | works |
| Methods on a `Set` from the library | work |
| That `Set` is the consumer's `Set` class | **false** |

**Std types per target (read):**

| Type | C# | TypeScript |
|---|---|---|
| `List`, `T[]`, `Map`, `HashMap`, `Bytes`, `Iterable`, `Error` | native | native |
| `Option` | emitted records | tagged object |
| `Set`, `Queue`, `Fixed`, `BinaryReader`, `BinaryWriter`, `Encoding`, `MetaMember`, `MetaGroup` | emitted class | emitted class |
| `Rounding` | emitted enum | not checked |

**Other reach across assemblies (read):**
- A C# module `let` is `internal static readonly`, whatever the access (csharp manifest:3410). A default argument that names one is filled in at the
  call, so it breaks too (inferred).
- `virtual` follows the source's `open`, so deriving works across assemblies.
- Runtime helpers are per assembly, and the case-unwrap helpers of #103 belong to the calling module. Neither clashes.
- An attribute record is emitted only if some root of the build queries it. That is an exception to rule R1, hence D17.
- Overload names depend only on the declaring module and what it sees, so they match the published ones.
- No target writes an index file. The library leg writes one by hand (run-library.ps1:284). Two `export *` of one name give TS2308.

## F. Libraries as packages

**Run (S10):** a small SDK package on `Microsoft.NET.Sdk`, without the transpiler. `Core` has a `.pg` file, its hand-written `part.cs` and a separate `Helpers.cs`; `Spice` references `Core`; one app uses `Spice` by project reference, another by package. Both apps find the `.pg` folders of `Spice` **and** `Core`, and both run.

- Packages announce their folder through a `buildTransitive` props file. Project references are asked by a target.
- Not covered: the real transpiler, Visual Studio, and a project with several target frameworks.

**Read (S8):** the circuit engine (`MintPlayer.Spark`, branch `feat/circuit-engine`, 1,348 lines of `.pg`) uses `List`, `Map` and two extern arrays, and no std type that a target emits itself. Its three device modules import `GMIN`, `THERMAL` or `NEVER` from `engine.pg`.

**Run: which import forms are free on 0.12.0.** `geo.shapes` and `geo/shapes` both load a local file. `@x/geo/shapes` and `x:geo` are unknown modules.

**Run: who uses the root-relative form (D27).** Two conformance programs (`modular/entry.pg`, `modular/scale.pg`), about a dozen unit tests and two README
examples. No `.pg` file in `MintPlayer.Spark` (`feat/circuit-engine`) or `MintPlayer.AI` does.

**Read:** the Polyglot MSBuild package transpiles a project's own files. Nothing was found that packs `.pg` files or passes them to another project.
The release workflow publishes to NuGet and npm; no workflow mentions PyPI or Packagist.

## G. Not checked

- `outputsink.hpp` internals, and how the LSP shows an error inside a library module.
- `extern attribute` in an import list: it seems to be refused, but this was not traced.
