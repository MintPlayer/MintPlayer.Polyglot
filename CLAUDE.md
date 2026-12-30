# MintPlayer.Polyglot — agent guide

A **cross-SDK transpiler**: one small source language → idiomatic, readable **C#/.NET** and
**TypeScript/JS**. A long-haul personal craft project, not on any delivery deadline.

**Read first:** `docs/prd/POLYGLOT_PRD.md` (vision, scope contract, architecture) and
`docs/prd/PLAN.md` (the full P0–P23 roadmap + slice logs). This file is just the always-on rules + a
thin current-status pointer — it deliberately does **not** carry the milestone history (that's PLAN.md's job).

## Prime directive — hold the scope line
The PRD §3 **support / refuse contract** is the law. Every multi-target transpiler that died (JSIL,
SharpKit, Bridge.NET) died of scope creep. Before adding any feature, check it against §3:
- **Supported (§3.A):** operators, properties/indexers, extension methods, exceptions, `using`,
  iterators, pattern matching/ADTs, enums, closures, overloading, strings (both targets are UTF-16).
- **Refused (§3.B), with a clear diagnostic — never a miscompile:** threads/locks, runtime reflection,
  finalizers/GC hooks, `decimal`, `unsafe`/pointers, `dynamic`/runtime code-gen, bit-exact cross-target
  floats.
- **Faithful-by-default with a *published* relaxation list (§3.C):** int overflow masking, int64→BigInt,
  opt-in `Math.fround` strict floats, structural equality. Never relax silently — document it.
- **Determinism honesty (§3.D):** only `+ − × ÷ √` are reproducible across .NET and JS; transcendentals
  are not. Don't promise bit-exact float parity; offer a fixed-point std type instead.

## Principled fix over workaround
This is a long-haul craft project — prefer the **root-cause fix** over an expedient patch, even when the
patch is smaller. When a problem traces to a missing language/compiler capability, build (or plan) that
capability rather than papering over the symptom. Example (2026-06-29): a generic call's return type wasn't
substituted, so `Math.max(i64,i64)` would print `20n` vs `20`; the workaround was to wrap every `print` arg
in `String()`, but the principled fix was **real TypeArg inference** (bind type params from args, substitute
the return) — which fixes the whole class of generic-call bugs, not just `print`. Take that path. If a
workaround is genuinely warranted (time-boxed, the real fix is out of scope), say so explicitly and leave a
note pointing at the principled follow-up — never let a silent shortcut masquerade as the design.

## Key decisions (don't relitigate without reason)
- **C++20**, single self-contained native CLI, zero runtime deps. Consequence: **no Roslyn / no ts-morph**
  — the C# and TS backends **hand-write** their pretty-printers over the IR (the Haxe path). The C#/Roslyn
  alternative is recorded in PRD §4.3 as the fork to revisit only if hand-emitters become painful.
- **One high-level, typed, tree-shaped IR. NOT SSA, NOT a common denominator.** Specialize per target.
- Targets: **C# and TS first.** More targets are post-P8 stretch.

## Build / run (Windows)
Open `MintPlayer.Polyglot.sln` in a C++-capable VS (*Desktop development with C++* workload), or build
from MSBuild:
```
msbuild MintPlayer.Polyglot.sln /p:Configuration=Debug /p:Platform=x64
x64\Debug\MintPlayer.Polyglot.Cli.exe --version      # -> 0.0.0-dev in-tree; the real number is stamped at release
x64\Debug\MintPlayer.Polyglot.Tests.exe              # -> all tests pass
```
**One-shot gate** (build → unit tests → all gate legs → differential C#/TS/Python/PHP conformance):
`pwsh scripts/build-and-test.ps1` — or invoke the **`/build-and-test`** skill
(`.claude/skills/build-and-test/`). Needs `dotnet` + `node` (+ `python`/`php` for those legs).
**Tiered (P35):** `-Tier fast` = parity/build/unit/cli-smoke/refusals/lsp (~20 s, the mid-slice sanity
ceiling); `-Tier full` (default) is the only pre-merge bar (~3–4 min — the conformance leg is ONE
merged parallel runner over a shared `csc /shared` oracle, not three legs). The registry leg fails the
gate unless `POLYGLOT_ALLOW_REGISTRY_SKIP=1` (the documented local loopback opt-out; CI never sets it).

**NX-cached path (P35 slice 6):** `npx nx run polyglot:<leg>` or `npx nx run-many -t <legs>` runs the
same runners with per-leg caching (local + the remote at nx-cache.mintplayer.com — credentials are
machine env vars). Keys are `compilerSources` (src/plugins/sln) + the runner's own files + toolchain
`--version`s, NOT the built exe (stable across non-reproducible relinks; `dependsOn build` refreshes
the exe before any cache-miss runs). The runners stay directly invocable without NX — that is the
contract; release.yml never touches NX. CI adoption of the org RO/RW token convention is an opt-in
follow-up (the source-keying unblocked it; wiring it changes the CI contract, so it needs sign-off).

**Code coverage** — **three** instruments answering three different questions. None substitutes for
another: a 100% C++ number with dead template arms is a lie, and both can be green while the targets
diverge at runtime.

| Question | Instrument |
|---|---|
| Which **C++ Core/CLI** lines ran? | `ci.yml` `coverage` job (g++ `--coverage` + gcovr) · locally `pwsh scripts/coverage.ps1` (OpenCppCoverage, `choco install opencppcoverage`, HTML at `x64/coverage/`) |
| Which **plugin template arms** ran? | the arm tracer — `polyglot --emit-arm-trace <file>` + `scripts/arm-trace-to-lcov.ps1`, one lcov per `plugins/<t>/polyglot-plugin.json` |
| Do the four targets **agree at runtime**? | the differential conformance suite (`tests/conformance/`) |
| Does the emitted **TypeScript type-check**? | `tests/library` (P46): `tsc --strict` over every conformance program, sample and std module, also as a browser project. The conformance suite strips the types, so it cannot see this |
| Which **`.pg` lines ran in a CONSUMER's** coverage run? | `--origin-info` (P38, issue #69) — C# `#line` → PDB sequence points; TS/Python/PHP → a v3 sidecar (P39). Opt-in; off = byte-identical output |
| How do those reports become **one `.pg` number** across targets? | `polyglot coverage remap` (P39, issue #71) — reads cobertura/lcov/istanbul/clover, projects generated lines onto `.pg` lines, writes the same formats. Branch data is emitted **count-only**; see `docs/coverage.md` |

The arm tracer exists because the backends **are** the JSON manifests (zero compiled in), so gcov is
structurally blind to them, and the load-time anti-silent-drop contract proves a rule *exists*, never
that it *ran*. Its denominator comes from the compiler's own parse, so a never-fired arm reports as
uncovered rather than missing. It is a debug flag, off by default — one pointer test per evaluation.

Both surfaces publish to **coverage.mintplayer.com** from the `coverage` job via the org's shared
action (OIDC, no token — the repo is public). Report-only: no floor yet, and turning one on is a
committed `coverage.yml` plus branch protection, not a code change. `scripts/verify-coverage-paths.ps1`
is the tripwire for the server's one silent failure mode — a report path that doesn't suffix-match
`git ls-files` is dropped without an error. Design: `docs/prd/code-coverage-upload/`.
**Known bias:** coverage is measured on Linux only, so `#ifdef _WIN32` branches read as permanently
uncovered. Don't "fix" the number by deleting a POSIX branch.

## ⛔ Do NOT run builds or tests locally: let GitHub Actions verify
**This is the maintainer's standing rule, repeated many times. It overrides everything below in this
section, and the global "never push just to get a CI run" rule.** Don't run any of these locally:
- the full gate (`build-and-test.ps1`, any tier);
- the unit-test exe;
- the POSIX/WSL leg;
- the real-MSBuild runs;
- the conformance runners;
- build-and-run "sweeps".

On this machine they take 20–45+ minutes and starve its memory. GitHub Actions runs the same checks
in **under 5 minutes**.

**Workflow:**
1. Implement.
2. Commit and push.
3. Read CI with `gh pr checks` or `gh run view`. When CI is red, read `--log-failed` first, then fix
   only that.

**Subagent briefs** must not tell agents to build, test or sweep. They implement, commit and stop.
The most a change may get locally is a single compile, and only when it truly can't be avoided.
The paragraphs below describe what the gate *contains*. They are not an instruction to run it here.

**Do NOT run intermediary builds/tests between phases/slices.** The full gate takes ~3–4 min (P35;
was ~15); running it per slice still multiplies into a lot of waiting. Implement EVERYTHING first, then
build + run the full gate **once** at the end. (If a slice really needs a mid-flight sanity check,
`-Tier fast` or the cheap unit-test exe run is the ceiling — never the full gate, and never speculative
extra legs like WSL/CMake builds.)
**Exception:** when a change touches platform-forked code (`#ifdef _WIN32`/POSIX branches, dlopen/popen,
chrono/filesystem edges), one POSIX compile+unit run (WSL `cmake`, or the PR's Linux check) is part of
the required end gate, not an extra leg — MSVC accepting the code proves nothing about g++/clang (the
P30 release run broke on every POSIX leg post-merge; PRs now run `ci.yml` = one ubuntu build as the
pre-merge floor).
TOOLCHAIN: the projects target PlatformToolset **v145** / VCProjectVersion **18.0**, so they **require
VS 2026 (the "18" generation)** — by design; this is a VS-2026-only project. The build is **VS 18
"Insiders"** (v145 → MSVC 14.51):
- IDE:     `C:\Program Files\Microsoft Visual Studio\18\Insiders\Common7\IDE\devenv.exe`
- MSBuild: `C:\Program Files\Microsoft Visual Studio\18\Insiders\MSBuild\Current\Bin\MSBuild.exe`

VS 2019 BuildTools (v142) and VS 2022 (v143) are both **insufficient** for v145 — don't build with them.

**POSIX build (Linux + macOS)** — P22 slice 2, the `.vcxproj` stays the Windows source of truth: a root
`CMakeLists.txt` mirrors the three projects (verified on WSL Ubuntu with g++/cmake; the macOS legs build via
clang on `macos-15` in `release.yml`, where the x64 slice cross-compiles on the Apple-Silicon runner). `cmake -S . -B build
-DCMAKE_BUILD_TYPE=Release && cmake --build build` → `build/polyglot` (the CLI; static-linked libstdc++ on
Linux, ad-hoc-signed on macOS) + `build/polyglot-tests`. `scripts/check-buildfile-parity.ps1` guards
`.vcxproj`↔CMake source-list drift (first stage of `build-and-test.ps1`).

## Layout
```
src/MintPlayer.Polyglot.Core/   # compiler library (lexer→parser→typed IR→backends); public headers in include/
src/MintPlayer.Polyglot.Cli/    # the `polyglot` CLI
tests/MintPlayer.Polyglot.Tests/# unit + (later) differential-conformance tests
docs/prd/                       # PRD + plan
docs/lang/                      # SPEC.md + grammar.ebnf + samples/*.pg  (P1 design)
```

## Status & next step
The full pipeline is built and shipping — this is a maturing project, not a skeleton.

**Versions ship in LOCKSTEP** — the CLI, the NuGet package, the four target plugins
(**csharp / typescript / python / php**) and the VS Code and Visual Studio extensions all carry the same number, enforced in
`main.cpp` / `pluginresolve.hpp`. Nothing in-tree states it: every manifest says `0.0.0-dev` and the real
number is stamped at release by `release.yml` / `publish-plugins.yml` / `publish-vscode.yml`. So the source
of truth is the tags — `git tag --sort=-v:refname | head -1`. (This paragraph used to name a number; it
duplicated a fact it does not own and drifted six minor versions out of date, which is why it no longer does.)

What exists end-to-end today (per-milestone history + slice logs live in `docs/prd/PLAN.md`; roadmap
summary in PRD §6 — this file does **not** track milestones):
- **Language → four targets.** `.pg` → idiomatic **C#, TypeScript, Python, PHP** through the one typed IR.
  Backends are **100% JSON plugins** (P18–P19): zero backends compiled in — a language is a
  `plugins/<target>/polyglot-plugin.json` the Core loads + validates (anti-silent-drop coverage contract).
  The §3.A surface is complete, with §3.B refusals, §3.C faithfulness, and single-threaded async/await (P15).
  Collections come in two spellings — growable `List<T>` and fixed-size `T[]` arrays (both erase to a JS
  array on TS; C# keeps `T[]` vs `List<T>`); an un-inferable initializer (`[]`/`null`) must be annotated,
  and a union element parenthesizes inside a postfix array — `(Node | null)[]` (P29, issue #27).
  Interfaces are checker-enforced (implements-conformance, C#-convention `override`, nominal
  assignability) and emit on all four targets incl. Python ABC; `std.strings.codePointAt` is the
  char→ordinal path (hex literals lex correctly); PHP lists/arrays are reference-semantic
  `\ArrayObject` and module globals reach methods/getters (P31, issues #29 + #33–#36).
- **Editor tooling.** A zero-dep `polyglot lsp` (diagnostics / go-to-def / hover / symbols / semantic tokens /
  rename / completion), live generated-output preview, and watch mode (P16 / P17 / P21). The VS Code
  extension is on the marketplace (ID `mintplayer.polyglot-lang`, frozen).
- **Distribution.** Build-time **plugin auto-download** (P30, issue #30): `pgconfig.json` `dependencies`
  resolve inside the exe — in-box → lockfile-pinned verified cache (offline, zero network) → the npm
  registry HTTP API (SRI-verified, data-only, no npm/tar processes) — pinned in a committed
  `pgconfig.lock.json`; `polyglot install` is an optional cache pre-warmer. Output routing is
  config-sourced too: pgconfig **`include` rules** (`{ pattern, target, output-template }`,
  `%(Filename)`/`%(Directory)`/`%(RecursiveDir)`/`%(TargetLanguage)`, extension auto-appended from the
  plugin manifest) route each emitted file — TS twins into an Angular app while C# stays in obj — and a
  bare `polyglot build` discovers inputs from the same patterns; a closure split across dirs emits
  real relative specifiers on a `crossDirImports` target (TS declares it) and refuses loudly on the
  rest (Python/PHP/C#). Plus the npm target plugins, the `.pg`-aware **NuGet**
  (auto-transpiles before `dotnet build`, per-RID, **no language flag — the consumer's pgconfig decides;
  minimum `"targets": ["csharp"]`**), a provenance-attested prebuilt-CLI release channel, and a
  cross-platform CLI (Windows + Linux x64/arm64 + macOS x64/arm64). A no-config, no-`--target` build
  refuses (the plugin set is fully config-sourced).

In flight / gated: **P23** (bundle the CLI in the VS Code extension for zero-setup install — built, pending
an interactive vsix install + the first marketplace publish; PR #16), **P22** tail (PHP runtime differential +
the esbuild-pattern npm CLI sibling), **P16d** (Visual Studio LSP client — built, interactive verify pending),
**P20** (alternative input "skins" — designed, demand-gated). **P40** (issue #73 library-grade output) is
merged (PR #75, approved by the Spark session after 10 review rounds; `docs/prd/issue-73-library-grade/`).

**P41** (issues #76 + #68 + the 5-minute CI wall) is merged (`50ab7a3`).

**P42** (issue #83, library-scale port support for a DWG/DXF library: bytes, encodings, `Meta.members`, `super`,
constructors, sequences, `i53`, 800-module builds; `docs/prd/issue-83-dwg-library/`) is merged (`f88e529`, PR #84).
The `scale / typescript` and `scale / csharp` legs now block every PR.

**P43** (issues #85, #86, #89–#99 in one PR: literal typing, C# names, bounded generics, union cases across modules,
merged imports, a shared std directory, Python packages, cross-root reuse and the LSP loop, plus module-scoped
names and a directory = namespace / file = class layout on C# and PHP; `docs/prd/issue-85-99-batch/`) is merged
(`5fee917`, PR #100, v0.10.9). Slice 14 compiles a build's roots together (`compileMany`: one link, check and
lowering, every module emitted once), which rests on **D16's rule R1** — a module's emitted text depends only on the
module, what it imports, the target and the config, never on who imports it. Keep it when touching lowering or
emission. Python output is now a package (run with `python -m`).

**P44** (issues #101–#104 and #106–#108, which came from Mercator's DWG/DXF library on 0.10.9;
`docs/prd/issue-101-108-batch/`) ships as two PRs:
- **A = PR #109**: #108, #106, #107, #101, #102 and #104 (PR B was folded in). Merged as `642d7d6` → v0.10.10.
- **C** (branch `issue-103-meta-setters`): #103. Each `Meta` setter calls one checked-unwrap helper per union case,
  which sema synthesizes in the calling module. This needed the compiler-synthesized, module-private function:
  `FunctionDecl::{synthesized, modulePrivate}`, `decl.isModulePrivate`, the required manifest key `modulePrivate`,
  and a line-0 identity that has no origin.

#104 adds a manifest key, `widenComparedRead`. TS writes a compared read that a call can change as
`(c.code as number)`, because the language never narrows such a read and tsc did.

**P45** (issues #111–#117, #119, #120 and #74 F1; `docs/prd/issue-112-111-74-batch/`): the same result on every target. A checked
`i128`, `HashMap`, `std.money` with `Fixed`, explicit `(f32)` casts that round, and list and array indexes that throw. A target
plugin must now declare `indexCheck` and a `checkInt` entry for `i128`.

**P46** (issues #122–#127; `docs/prd/issue-122-124-batch/`): the generated TypeScript type-checks, `std.math` works on a type
parameter, and the scale guard judges instruction counts instead of seconds. Every leg of the full tier now runs in CI:
**a leg that is only local is a leg nobody runs.** `polyglot --list-std` names the std modules; a new hand-written one needs a
member program in `tests/library/std/`.

**P47** (issues #129–#131; `docs/prd/issue-129-131-batch/`, guide in `docs/libraries.md`): Polyglot libraries as packages on NuGet, npm,
PyPI and Packagist, `polyglot pack`, `MintPlayer.Polyglot.Sdk`, and the CLI on npm. An import that does not start with `./` or `../`
names a library. **The shared std package holds only the std types** (`stdPackage` in the manifests): its public surface is listed in
`std-packages/surface/`, and only a pull request with the label `release:major` may remove something from it. After a change to the
std or to an emitter, regenerate `std-packages/` with `scripts/php-std.mjs` and `scripts/std-surface.mjs`; this repository's root
`composer.json` is the PHP package.

**Next step:** issue #74 F2–F5, P23 verification, or the P22 tail.

To verify a build: `pwsh scripts/build-and-test.ps1` (build → unit tests → differential C#/TS/Python
conformance), or the **`/build-and-test`** skill.

## Sibling repo
The P8 dogfood target (FruitCake physics twins) lives in `C:\Repos\MintPlayer.AI` — see PRD §8 for paths.
That repo is a .NET + Angular app; this one is unrelated C++ tooling. Don't run its build/tests from here.
