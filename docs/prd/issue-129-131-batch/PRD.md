# P47 — Libraries that use each other: #129, #130, #131 (PRD)

> **GitHub:** #129, #130, #131.
> **Maintainer request (2026-12-30):** a team investigation, then a PRD and plan, with spikes, for one pull request.
>
> Evidence is in [ANALYSIS.md](./ANALYSIS.md); slices, spikes and tests are in [PLAN.md](./PLAN.md).

- **Status:** draft, 2026-12-30. Three questions are open (§6). Nothing is built.
- **Branch:** `issue-129-131-batch`, from `016ae69`. One pull request.

## 1. Problem

All three reproduce on the released 0.12.0.

| Issue | Symptom | Cause |
|---|---|---|
| #129 | A library cannot derive from another library's class. C# refuses the import; TS writes a second copy of the class | The compiler knows one source root and one root namespace per build, and emits every module it loads |
| #130 | Node cannot load the generated TypeScript: `"./part"` has no extension | The specifier has one fixed form |
| #131 | `import { Numbers }` names something its module never exports | The import list is copied from the source. Nothing compares it with what the module emits |

**What the issues do not say:**
- **#131 is wider than extern classes.** A bound `extension fn` and an `expect fn` without an actual for the target leak in the same
  way, and **Python** fails too, with an `ImportError` (S4). PHP and C# do not import by name.
- **#129 needs #130.** A package that Node loads needs both. That is a reason to ship them together.
- **On C#, `Option` cannot cross as it is.** Each library emits its own `Option` in its own namespace, so the consumer's and the
  library's are different types (CS0029, S1).
- **A public library's `let` is always `internal` on C#,** so another assembly cannot read it.

## 2. Decisions

### #131: import only what the module exports

| D | Decision |
|---|---|
| D1 | **One set per module: the names it emits on this target.** Named and bare imports are both checked against it. It replaces the special case that #102 added for attributes. **Rejected:** adding extern classes as another special case, because S4 already found two more kinds. |
| D2 | **An import with no name left is dropped,** as it is today for union cases (#95) and attributes (#102). A bare `import "./x"` stays, also when the module is empty. |

### #130: `typescript.importExtension`

| D | Decision |
|---|---|
| D3 | **A target option with the values `none` (default), `js` and `ts`,** as the issue proposes. It is manifest data only: one helper rule, called from the five places that print a specifier. S3 built it that way without a compiler change, and the default output stayed byte-identical. |
| D4 | **It covers relative imports only:** user modules and `__polyglot_std_*`. Package names (D6) and attribute import lines, which are the user's own text, stay as written. |

### #129: `libraries` in `pgconfig.json`

```json
"libraries": [
  { "root": "../../solver/MintPlayer.Circuits/pg",
    "typescript": "@mintplayer/circuit-solver",
    "csharp": "MintPlayer.Circuits" }
]
```

| D | Decision |
|---|---|
| D5 | **A module under a library's `root` is parsed and checked, never emitted.** `root` is that library's source root. The rule holds for every command: build, watch, `check`, the LSP and its preview. A `.pg` file under a library root is never a build input, even if a glob matches it. |
| D6 | **TS: the value is the package name.** `"@x/solver"` imports from the package root, as in the issue. `"@x/solver/*"` imports each module by its path (`@x/solver/geo/shapes`), as in a Node `exports` pattern. The second form avoids clashes when two modules export the same name. Both work in `tsc` and Node, and give the same class (S5). |
| D7 | **C#: the value is the root namespace.** References are fully qualified (`global::MintPlayer.Circuits.Part`), as between folders today. The user adds the project or package reference. |
| D8 | **A target without a value is an error,** if the build has that target and the closure reaches the library. The message names the library and the missing key. |
| D9 | **How a target refers to a library is manifest data:** the form (specifier or namespace), the pattern for the value, and which std types may cross (D11). The Core compares no target names. |
| D10 | **The library's own `pgconfig.json` is read, if it is there,** for its ambient `lib` modules: without them a correct library fails to check (S6). A different `csharp.namespace`, or an access that is not `public`, is an error at build time instead of a CS0234 or CS0122 later. |
| D11 | **A std type that a target emits as its own type may not cross.** Using a library declaration whose signature names one is refused, at that use. On C# that is `Option`, `Set`, `Queue`, `Fixed`, `Encoding` and the binary reader and writer. On TS it is the classes only; `Option` is a plain tagged object there and is allowed. `List`, `T[]`, `Map`, `HashMap`, `Bytes`, `Iterable` and `Error` are native on both and always cross. The rest of the library stays usable. See question 1. |
| D12 | **A C# module `let` gets the module's access** instead of always `internal`. This changes the output of projects with `access: public`. |
| D13 | **A library that uses a third library needs that one listed too.** A library module that imports a file outside every listed root is an error. An import outside the root from the project's *own* modules keeps working on TS as today. |
| D14 | **Rules about output files skip library modules.** Two files may both be called `util.pg` if one is in a library. |
| D15 | **A `Meta` query over an attribute declared in a library is refused.** Whether such a record is emitted depends on the library's own build, which the consumer cannot see. |
| D16 | **With the package-root form, two library modules that export the same imported name are an error.** The message suggests the `/*` form. |

**Rejected for #129:** reusing P43's "this build already wrote it" flag. The C# error comes earlier, and watch and routing still treat such
a module as an output.

## 3. Specification and documentation changes

- **README:** the `libraries` key; `typescript.importExtension` in the options table; how to publish a library (`access: public`, an index file
  with `export *`, and the library as a `peerDependency`, so that an app holds one copy).
- **SPEC:** library modules and what may cross (D11); modules and what an import brings in (D1).
- **docs/plugin-authoring.md:** the new manifest facts (D9).

## 4. Out of scope

- **Finding `.pg` sources in `node_modules` or the NuGet cache.** Nothing in the repo supports that today; `root` is a path. A package can ship
  its `.pg` files, and `root` can point into `node_modules`.
- **Generating the index file** of a TS package. It is a few `export *` lines, and only the author knows what is public.
- **Python and PHP as library consumers** (question 2).

## 5. Risks

| Risk | Mitigation |
|---|---|
| D1 changes the imports of programs that work today | The goldens pin them. Only names that no module exports may disappear |
| A library compiled alone and the same library seen from a consumer get different names | Rule R1 (P43 D16) says they do not, and the code reads that way. The two-package test checks it with overloads |
| The published package differs from the `.pg` sources at `root` | Not detectable here. The consumer's own compiler reports it. Documented |
| D11 refuses something a real library needs | Question 1. The circuit engine's sources are the first check |
| Symlinked workspaces: `root` and the module path differ in spelling | Both go through the same canonical path; a test covers it |

## 6. Questions for the maintainer

1. **What should happen when `Option` crosses between two C# libraries?**
   - **a. Refuse it, with a clear message (recommended).** The issue allows this, and it is never wrong. A shared package can be added later
     without changing the config.
   - **b. Publish a shared std package** on NuGet and npm, which every generated library references. S1 shows that it works, also with
     several libraries. It is the complete solution, but it adds two packages to every release and a dependency to generated code.
   - **c. Use the library's own `Option`.** This works with one library and fails with two (S1), so I advise against it.
2. **Are TypeScript and C# enough for `libraries`?** Python and PHP would give the D8 error. I recommend yes: the issue asks for these two.
3. **May D12 change existing output?** A `let` in a library with `access: public` becomes `public`. I recommend yes.
