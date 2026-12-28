#!/usr/bin/env pwsh
# Sample EMIT-correctness gate (P14a): every docs/lang/samples/*.pg must not just transpile but produce C#
# that COMPILES (dotnet) and TS that RUNS (node) without error. The transpile-only gate (run-compile.ps1)
# was green over a cluster of output-only miscompiles — this gate is the regression net for §3 "never
# miscompile" at the emitted-code level.
#
# It does NOT compare stdout across targets: most samples emit floats, which §3.D says are not bit-exact
# cross-target. (The differential gate, run-diff.ps1, owns stdout-equality for the integer/string programs.)
# Here the assertion is simply: each target's emitted program builds/runs with exit 0.
#
# Samples blocked on a documented missing capability are listed as expected-failures (xfail) with the gap.
# Green only when every non-xfail sample compiles+runs AND every xfail sample fails — so an "unexpected pass"
# flags a retired gap and an "unexpected fail" flags a regression. As P14b bugs are fixed, entries leave xfail.
#
# Usage:  pwsh tests/samples/run-emit.ps1   (build the solution first; see CLAUDE.md). Needs dotnet + node.

param(
    [string]$Cli = "$PSScriptRoot\..\..\x64\Debug\MintPlayer.Polyglot.Cli.exe"
)

$ErrorActionPreference = "Stop"
if (-not (Test-Path $Cli)) { Write-Host "polyglot CLI not found at $Cli — build the solution first."; exit 2 }

$sampleDir = Join-Path $PSScriptRoot "..\..\docs\lang\samples"
$work = Join-Path ([System.IO.Path]::GetTempPath()) "polyglot-emit"
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $work | Out-Null

# P35 slice 2: the C# leg compiles through the shared csc oracle (~0.2 s warm vs ~2 s dotnet build).
. (Join-Path $PSScriptRoot "..\..\scripts\lib\OracleCompile.ps1")

# Sample -> the P14b gap that keeps its emitted code from compiling/running. Remove an entry when fixed.
$xfail = @{
}

$bad = 0
$count = 0
foreach ($f in Get-ChildItem $sampleDir -Filter *.pg | Sort-Object Name) {
    $count++
    $stem = $f.BaseName
    $dir = Join-Path $work $stem
    New-Item -ItemType Directory -Force $dir | Out-Null

    $ok = $true
    $why = @() # what failed, for the log
    & $Cli build $f.FullName --out $dir *> $null
    if ($LASTEXITCODE -ne 0) {
        $ok = $false
    } elseif (@(Get-ChildItem $dir -File | Select-String -SimpleMatch '__polyglot_unlowered_expr__' -List).Count -gt 0) {
        # P40 A2 grep gate: the lowering poison must never reach emitted code (xfail does not excuse it).
        Write-Host "[FAIL] $($f.Name) — emitted output contains __polyglot_unlowered_expr__"
        $bad++
        continue
    } else {
        $r = Invoke-OracleCompile -Sources (Join-Path $dir "$stem.cs") -OutDll (Join-Path $dir "$stem.dll")
        if (-not $r.Ok) { $ok = $false; $why += "the emitted C# does not compile: $($r | Out-String)" }
        # The std modules are files of their own since P43, imported without an extension, which Node does not resolve for
        # a .ts it runs directly. The conformance runner rewrites the relative specifiers the same way.
        foreach ($ts in Get-ChildItem $dir -Filter *.ts) {
            $code = [System.IO.File]::ReadAllText($ts.FullName)
            [System.IO.File]::WriteAllText($ts.FullName, [regex]::Replace($code, 'from "(\./[^"]+)"', 'from "$1.ts"'))
        }
        $nodeOut = & node (Join-Path $dir "$stem.ts") 2>&1
        if ($LASTEXITCODE -ne 0) { $ok = $false; $why += @($nodeOut | Select-Object -First 8) }
    }

    $expectFail = $xfail.ContainsKey($f.Name)
    if ($expectFail -and -not $ok) {
        Write-Host "[XFAIL] $($f.Name)  ($($xfail[$f.Name]))"
    } elseif ($expectFail -and $ok) {
        Write-Host "[UNEXPECTED PASS] $($f.Name) — the gap is fixed; remove it from the xfail list."
        $bad++
    } elseif (-not $expectFail -and $ok) {
        Write-Host "[PASS] $($f.Name)  (C# compiles, TS runs)"
    } else {
        Write-Host "[FAIL] $($f.Name) — emitted C# didn't compile or TS didn't run (regression)."
        $why | ForEach-Object { Write-Host "    $_" }
        $bad++
    }
}

Stop-OracleBuildServer

Write-Host ""
if ($bad -eq 0) {
    Write-Host "All $count sample(s) accounted for ($($xfail.Count) expected-fail, $($count - $xfail.Count) compile+run)."
    exit 0
}
Write-Host "$bad sample(s) in an unexpected state."
exit 1
