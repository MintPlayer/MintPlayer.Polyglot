# Polyglot libraries

A Polyglot library is a set of `.pg` modules that other projects can import. You publish it as an ordinary package for each
language: on NuGet, npm, PyPI and Packagist. Each package holds the generated code, which runs, and the `.pg` sources in a folder
`polyglot/`, which the compiler reads when another `.pg` project imports the library.

```pg
import { Part } from "@acme/circuits/part"

class Bulb : Part {
  override fn load(): f64 => 2.5
}
```

The project that has this code generates only `Bulb`. `Part` comes from the installed package, so a `Part` from C# or
TypeScript code and a `Part` from `.pg` code are the same class.

## Make a library

Add a `library` block to `pgconfig.json`, with the library's name and its package name for each language:

```json
{
  "targets": ["csharp", "typescript", "python", "php"],
  "include": [{ "pattern": "**/*.pg", "output": "gen/%(TargetLanguage)/%(RecursiveDir)%(Filename)" }],
  "library": {
    "name": "@acme/circuits",
    "packages": {
      "csharp": "Acme.Circuits",
      "typescript": "@acme/circuits",
      "python": "acme_circuits",
      "php": "acme/circuits"
    }
  },
  "targetOptions": {
    "csharp": { "namespace": "Acme.Circuits" },
    "php": { "namespace": "Acme\\Circuits" },
    "typescript": { "importExtension": "js" }
  }
}
```

- **The name** is what other projects import: `circuits` or, with a scope, `@acme/circuits`. What follows it is the module, so
  `geo/part.pg` is `"@acme/circuits/geo/part"`.
- **Give C# and PHP a namespace.** Without one, the generated classes are in the global namespace. In C# the shared type `Queue`
  is then ambiguous with .NET's own, when the project has `ImplicitUsings`.
- Everything at the top level of a module is public.

## Publish it

Every recipe does the same: generate the code, run `polyglot pack` for the `polyglot/` folder, and publish both in one package.
`polyglot pack` compiles the library for every language in `packages` and refuses one that nobody could use. Give it the version
of the package. Nothing else is needed for a new version.

### NuGet

Use the SDK. It generates, packs and references what is needed:

```xml
<Project Sdk="MintPlayer.Polyglot.Sdk/x.y.z">
  <PropertyGroup>
    <TargetFramework>net9.0</TargetFramework>
    <PackageId>Acme.Circuits</PackageId>
    <Version>1.0.0</Version>
  </PropertyGroup>
</Project>
```

`dotnet pack` is all. A library needs .NET 9 or newer. A project that uses it can have the SDK too, or a `PackageReference` to
`MintPlayer.Polyglot.MSBuild`.

### npm

```json
{
  "name": "@acme/circuits",
  "version": "1.0.0",
  "type": "module",
  "files": ["dist", "polyglot"],
  "exports": { "./*": { "types": "./dist/*.d.ts", "default": "./dist/*.js" } },
  "scripts": { "prepack": "polyglot build --only typescript && tsc && polyglot pack --version $npm_package_version" },
  "devDependencies": { "@mintplayer/polyglot": "x.y.z", "typescript": "^5.0.0" },
  "peerDependencies": { "@mintplayer/polyglot-std": ">=x.y.z <1" }
}
```

- **`exports` must cover every module,** because each one is imported by its path. `polyglot pack` checks it.
- **Another Polyglot library is a `peerDependency` as well.** An app must hold one copy of it: a second copy of `Part` is a
  different class.
- On Windows, npm runs scripts in `cmd`, which writes the version as `%npm_package_version%`.

### PyPI

Generate into a folder with the package's name, for example with `"output": "acme_circuits/%(RecursiveDir)%(Filename)"`:

```toml
[build-system]
requires = ["setuptools>=77"]
build-backend = "setuptools.build_meta"

[project]
name = "acme_circuits"
version = "1.0.0"
dependencies = ["mintplayer-polyglot-std>=x.y.z,<1"]

[tool.setuptools.packages.find]
include = ["acme_circuits*"]
exclude = ["acme_circuits.polyglot*"]

[tool.setuptools.package-data]
acme_circuits = ["polyglot/**/*"]
```

Then `polyglot pack --version 1.0.0 --out acme_circuits/polyglot`, and build the package.

### Packagist

```json
{
  "name": "acme/circuits",
  "require": { "php": ">=8.2", "mintplayer/polyglot-std": ">=x.y.z <1" },
  "autoload": { "classmap": ["src/"] }
}
```

Packagist publishes what is in the git repository, so commit the generated `src/` and `polyglot/`.

## The shared std package

A type that passes from one library to another must be the same type in both. Such types of the standard library come from one
package per language: `Option` (C#), `Set`, `Queue`, `Fixed`, `Rounding`, `Encoding`, `BinaryReader`, `BinaryWriter`, `MetaMember` and
`MetaGroup`. A library, and a project that uses one, takes them from there. Every other project generates them, as before, and has
no extra dependency.

| Language | Package | Who adds it |
|---|---|---|
| C# | `MintPlayer.Polyglot.Std` | the SDK |
| TypeScript | `@mintplayer/polyglot-std` | you, as a `peerDependency` |
| Python | `mintplayer-polyglot-std` | you |
| PHP | `mintplayer/polyglot-std` | you |

The functions of the standard library are not in it: each project generates the ones it calls.

**The version range.** Only a major version removes or changes something in this package. So accept everything from the version you
built with up to the next major: `>=x.y.z <1` before version 1, and `^1.2.0` after it. Don't write `^0.13.0`: npm and Composer
read that as 0.13 only, and two libraries built with 0.13 and 0.14 could then not be installed together. The SDK writes this range
for you.

## Use a library

Install its package, and import it by name. The compiler finds an installed library by itself: in `node_modules`, in a Python
virtual environment, in Composer's `vendor`, and through NuGet and project references. For a library elsewhere, name the folder
with `--library <dir>`, or in `pgconfig.json` with `"libraries": ["../circuits"]`.

- **Your project builds more languages than the library has.** For TypeScript, Python and PHP, an application then generates the
  library's code itself, in `libraries/<library>/` of its output folder. A project that is a library itself gets an error instead,
  because its users could get the same class twice. So does C#, which always needs the library's DLL.
- **An older library keeps working** with a newer, stricter compiler. An error inside one of its functions is not reported in your
  project. What your project uses of it, such as the parameters and return types, is always checked.
- **Two installed libraries with the same name** stop the build, and the message names both.
