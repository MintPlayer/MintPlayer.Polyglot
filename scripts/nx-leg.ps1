#!/usr/bin/env pwsh
# NX gate-leg dispatcher (P35 slice 6). NX runs each target's command through the platform shell
# (bash on Linux, cmd on Windows), so a `$IsWindows` written INTO an nx command string is expanded by
# that shell before pwsh sees it — on Linux bash turned `if ($IsWindows)` into `if ()`. The fix: keep
# every nx command `$`-free (`pwsh -NoProfile -File scripts/nx-leg.ps1 <leg>`) and do ALL OS logic
# here, where only pwsh evaluates it. The underlying runners are untouched and still directly
# invocable without NX (release.yml calls them straight) — this is orchestration glue only.

param([Parameter(Mandatory)][string]$Leg)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
Set-Location $repo

# OS-aware artifact paths: Windows = the MSBuild x64\Debug tree; POSIX = the CMake build/ tree.
$cli = if ($IsWindows) { "x64/Debug/MintPlayer.Polyglot.Cli.exe" } else { "build/polyglot" }
$tests = if ($IsWindows) { "x64/Debug/MintPlayer.Polyglot.Tests.exe" } else { "build/polyglot-tests" }

function Invoke-Leg([scriptblock]$Body) { & $Body; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE } }

switch ($Leg) {
    "build" {
        if ($IsWindows) {
            Invoke-Leg { & pwsh -NoProfile -File scripts/msbuild-solution.ps1 }
        } else {
            # POSIX build goes through native bash (scripts/build-linux.sh): pwsh's arg parser splits a
            # version-shaped cmake `-D` token, so the version define never reached CMake here. Bash passes
            # it cleanly. msbuild vs cmake is a genuine platform split, not duplicated logic.
            Invoke-Leg { & bash scripts/build-linux.sh }
        }
    }
    "unit"      { Invoke-Leg { & $tests } }
    "parity"    { Invoke-Leg { & pwsh -NoProfile -File scripts/check-buildfile-parity.ps1 } }
    "fidelity"  { Invoke-Leg { & pwsh -NoProfile -File tests/fidelity/run-roundtrip.ps1 } }
    "nuget"     { Invoke-Leg { & pwsh -NoProfile -File tests/msbuild/run-nuget.ps1 } }
    "cli-smoke" { Invoke-Leg { & pwsh -NoProfile -File tests/cli/run-cli-smoke.ps1 -Cli $cli } }
    "refusals"  { Invoke-Leg { & pwsh -NoProfile -File tests/refusals/run-refusals.ps1 -Cli $cli } }
    "lsp"       { Invoke-Leg { & pwsh -NoProfile -File tests/lsp/run-lsp.ps1 -Cli $cli } }
    "watch"     { Invoke-Leg { & pwsh -NoProfile -File tests/watch/run-watch.ps1 -Cli $cli } }
    "registry"  { Invoke-Leg { & pwsh -NoProfile -File tests/registry/run-registry.ps1 -Cli $cli } }
    "samples"   { Invoke-Leg { & pwsh -NoProfile -File tests/samples/run-emit.ps1 -Cli $cli } }
    "nullable"  { Invoke-Leg { & pwsh -NoProfile -File tests/nullable/run-nullable.ps1 -Cli $cli } }
    "floor"     { Invoke-Leg { & pwsh -NoProfile -File tests/floor/run-floor.ps1 -Cli $cli } }
    "numfmt"    { Invoke-Leg { & pwsh -NoProfile -File tests/numfmt/run-numfmt.ps1 } }
    "culture" {
        # P40 A3 fast-tier synthetic culture (the full tier's four real cultures run inside "conformance").
        $progs = (Get-Content tests/conformance/culture/fast-programs.txt -Raw).Trim()
        Invoke-Leg { & pwsh -NoProfile -File tests/conformance/run-conformance.ps1 -Cli $cli -Targets csharp -Cultures pg-hostile -Only $progs }
    }
    "coverage"  {Invoke-Leg { & pwsh -NoProfile -File tests/coverage/run-coverage.ps1 -Cli $cli } }
    # P42 slice 8 (D17): the scale guard, one target per leg, the whole fixture (both sizes, 1 and 50 tops) in one run.
    "scale-ts"  { Invoke-Leg { & pwsh -NoProfile -File tests/scale/run-scale.ps1 -Cli $cli -Target typescript } }
    "scale-cs"  { Invoke-Leg { & pwsh -NoProfile -File tests/scale/run-scale.ps1 -Cli $cli -Target csharp } }
    "conformance" {
        # One merged run: the C# oracle vs TS/Python/PHP, staging the pristine TS for the library check.
        Invoke-Leg { & pwsh -NoProfile -File tests/conformance/run-conformance.ps1 -Cli $cli -StagingOut .nx-libstage }
        Invoke-Leg { & pwsh -NoProfile -File tests/library/run-library.ps1 -Cli $cli -Staged .nx-libstage }
        Remove-Item -Recurse -Force .nx-libstage -ErrorAction SilentlyContinue
    }
    default { Write-Host "nx-leg: unknown leg '$Leg'"; exit 2 }
}
