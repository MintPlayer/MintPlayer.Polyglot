# P42 (issue #83) slice 8, T8.2 (D17): the scale guard. Generates the T8.1 fixture (gen-scale-project.ps1) at each
# size and top count, builds it with the CLI for ONE target, and times each phase:
#   cold      no output directory: everything is transpiled and written
#   nochange  the same build again over the existing output
#   touch     one module (the middle one) gains a line, then the build runs again
# It prints one table row per build and FAILS (exit 1) when a gate is crossed, for every top count measured:
#   - a cold build at the largest size takes more than -LimitSeconds (60 s, D17; every cold build must pass) — with
#     more than one top, -ManyTopsLimitSeconds (30 s, P43 slice 14: the tops compile together, compileMany), or
#   - the instructions of a build grow faster than the work: more than -MaxRatio (2.3, D17) when the work doubles. Only
#     with -CountInstructions, which needs valgrind and so Linux; CI passes it. scale-verdict.ps1 has the rule, and why
#     it counts instructions instead of dividing seconds (P46 D8, issue #124).
# Acceptance for issue #83 is <= 30 s per target (PLAN slice 8): the table shows it, the gate stays at 60 s.
#
# The work is the source lines the roots compile: for every root (a file no other file imports, the CLI's own rule),
# the lines of every user module in its import closure, summed (the ClosureLines column). With one root that is the
# whole project, and it doubles with N. With many roots it grows faster than N, because each top's closure covers a
# larger share of a larger project (400 -> 800 at 50 tops: x2.16), so a raw ratio measures the fixture as much as the
# compiler.
#
# The instructions are cachegrind's, over -CountSizes (200 and 400 modules: a counted build is about 25 times slower),
# all builds side by side after the timed ones. The ratio of the seconds is printed too, but it decides nothing.
#
# `-Phases` picks the phases per top count: `-Phases cold,nochange,touch -ManyTopsPhases cold` is CI's shape.
#
# `-NuGet <feed dir>` (csharp only) times the same phases through the MSBuild package instead of the bare CLI: the
# fixture becomes a class library referencing MintPlayer.Polyglot.MSBuild <-NuGetVersion> from that local feed (pack
# one with tests/msbuild/run-nuget.ps1 or take a release's .nupkg), and each phase is a `dotnet build`. It is a local
# measurement aid; the CI legs time the CLI on the build artifact.
#
# Usage: pwsh tests/scale/run-scale.ps1 -Cli build/polyglot -Target typescript [-Sizes 400,800] [-Tops 1,50] [-CountInstructions]
param(
    [Parameter(Mandatory)] [string]$Cli,
    [Parameter(Mandatory)] [ValidateSet('typescript', 'csharp')] [string]$Target,
    [string[]]$Sizes = @('400', '800'),
    [string[]]$Tops = @('1', '50'),
    [string[]]$Phases = @('cold', 'nochange', 'touch'),
    [string[]]$ManyTopsPhases = @('cold'),
    [switch]$CountInstructions,
    [string[]]$CountSizes = @('200', '400'),
    [double]$LimitSeconds = 60,
    [double]$ManyTopsLimitSeconds = 30,
    [double]$MaxRatio = 2.3,
    [string]$Work,
    [string]$NuGet,
    [string]$NuGetVersion
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
# A comma-joined argument (`-Phases cold,touch` through `pwsh -File`) arrives as one string: split it.
$Phases = @($Phases | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$ManyTopsPhases = @($ManyTopsPhases | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
foreach ($p in $Phases + $ManyTopsPhases) {
    if ($p -notin @('cold', 'nochange', 'touch')) { throw "unknown phase '$p' (cold, nochange, touch)" }
}
$Sizes = @($Sizes | ForEach-Object { $_ -split ',' } | Where-Object { $_ } | ForEach-Object { [int]$_ } | Sort-Object -Unique)
$CountSizes = @($CountSizes | ForEach-Object { $_ -split ',' } | Where-Object { $_ } | ForEach-Object { [int]$_ } | Sort-Object -Unique)
if ($CountInstructions) {
    if ($NuGet) { throw "-CountInstructions counts the CLI, not the MSBuild package: drop -NuGet" }
    if ($CountSizes.Count -ne 2) { throw "-CountSizes takes two sizes" }
    if (-not (Get-Command valgrind -ErrorAction SilentlyContinue)) { throw "-CountInstructions needs valgrind on PATH" }
}
$Tops = @($Tops | ForEach-Object { $_ -split ',' } | Where-Object { $_ } | ForEach-Object { [int]$_ } | Sort-Object -Unique)
if ($NuGet) {
    if ($Target -ne 'csharp') { throw "-NuGet times the MSBuild package, which builds C#: use -Target csharp" }
    if (-not $NuGetVersion) { throw "-NuGet needs -NuGetVersion (the package version in that feed)" }
    if (-not (Get-Command dotnet -ErrorAction SilentlyContinue)) { throw "-NuGet needs the dotnet SDK on PATH" }
    $NuGet = (Resolve-Path $NuGet).Path
} else {
    $Cli = (Resolve-Path $Cli).Path
}
if (-not $Work) { $Work = Join-Path ([System.IO.Path]::GetTempPath()) "polyglot-scale-$Target" }
New-Item -ItemType Directory -Force $Work | Out-Null
$gen = Join-Path $PSScriptRoot "gen-scale-project.ps1"
. (Join-Path $PSScriptRoot "scale-verdict.ps1")

$rows = [System.Collections.Generic.List[object]]::new()
$failed = $false

function Invoke-Timed([string]$proj, [string]$log) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    Push-Location $proj
    try {
        if ($NuGet) {
            & dotnet build --nologo -v q *> $log
        } else {
            $inputs = @(Get-ChildItem -Path src -Filter *.pg | Sort-Object Name | ForEach-Object { "src/$($_.Name)" })
            # P43 S1: --timings appends the per-phase totals to the log; the cold builds print them below.
            & $Cli build @inputs --out out --root . --only $Target --timings *> $log
        }
        $rc = $LASTEXITCODE
    } finally {
        Pop-Location
    }
    $sw.Stop()
    return [pscustomobject]@{ Rc = $rc; Seconds = $sw.Elapsed.TotalSeconds }
}

function Get-ProjectWork([string]$proj) {
    # Returns @(total source lines, closure lines over the roots). A local import is `from "./name"`; std imports
    # (`from "std.x"`) are the same for every root and size, so they are left out.
    $lineCount = @{}
    $imports = @{}
    foreach ($f in Get-ChildItem -Path (Join-Path $proj "src") -Filter *.pg) {
        $name = [System.IO.Path]::GetFileNameWithoutExtension($f.Name)
        $text = [System.IO.File]::ReadAllLines($f.FullName)
        $lineCount[$name] = $text.Length
        $deps = [System.Collections.Generic.List[string]]::new()
        foreach ($line in $text) { if ($line -match '^import .* from "\./([^"]+)"') { $deps.Add($Matches[1]) } }
        $imports[$name] = $deps
    }
    $imported = [System.Collections.Generic.HashSet[string]]::new()
    foreach ($deps in $imports.Values) { foreach ($d in $deps) { [void]$imported.Add($d) } }
    $total = 0
    foreach ($v in $lineCount.Values) { $total += $v }
    $closureLines = 0
    foreach ($root in @($imports.Keys | Where-Object { -not $imported.Contains($_) })) {
        $seen = [System.Collections.Generic.HashSet[string]]::new()
        $stack = [System.Collections.Generic.Stack[string]]::new()
        $stack.Push($root)
        while ($stack.Count -gt 0) {
            $m = $stack.Pop()
            if (-not $seen.Add($m)) { continue }
            $closureLines += $lineCount[$m]
            foreach ($d in $imports[$m]) { $stack.Push($d) }
        }
    }
    return @($total, $closureLines)
}

function New-NuGetProject([string]$proj) {
    # The generated .pg files and pgconfig.json stay where they are; a class library joins them. C# only.
    Set-Content -Path (Join-Path $proj "pgconfig.json") -Value '{ "targets": ["csharp"] }' -Encoding utf8
    $cfg = "<?xml version=`"1.0`" encoding=`"utf-8`"?>`n<configuration>`n  <packageSources>`n" +
           "    <clear />`n    <add key=`"local`" value=`"$NuGet`" />`n" +
           "    <add key=`"nuget.org`" value=`"https://api.nuget.org/v3/index.json`" />`n  </packageSources>`n</configuration>`n"
    Set-Content -Path (Join-Path $proj "nuget.config") -Value $cfg -Encoding utf8
    $csproj = "<Project Sdk=`"Microsoft.NET.Sdk`">`n  <PropertyGroup>`n    <TargetFramework>net8.0</TargetFramework>`n" +
              "    <Nullable>disable</Nullable>`n  </PropertyGroup>`n  <ItemGroup>`n" +
              "    <PackageReference Include=`"MintPlayer.Polyglot.MSBuild`" Version=`"$NuGetVersion`" PrivateAssets=`"all`" />`n" +
              "  </ItemGroup>`n</Project>`n"
    Set-Content -Path (Join-Path $proj "Scale.csproj") -Value $csproj -Encoding utf8
    Push-Location $proj
    try { & dotnet restore --nologo -v q *> (Join-Path $proj "restore.log") } finally { Pop-Location }
    if ($LASTEXITCODE -ne 0) { throw "dotnet restore failed for $proj (see restore.log)" }
}

foreach ($t in $Tops) {
    $phasesHere = if ($t -gt 1) { $ManyTopsPhases } else { $Phases }
    $sizeWork = @{} # not $work: PowerShell names ignore case, and -Work is the work directory
    foreach ($round in 1) {
        foreach ($n in $Sizes) {
            $proj = Join-Path $Work "n$n-t$t"
            if (-not $sizeWork.ContainsKey($n)) {
                $genSw = [System.Diagnostics.Stopwatch]::StartNew()
                & $gen -N $n -Tops $t -Out $proj | Out-Null
                $genSw.Stop()
                if ($NuGet) { New-NuGetProject $proj }
                $lines, $closureLines = Get-ProjectWork $proj
                $sizeWork[$n] = @{ Lines = $lines; ClosureLines = $closureLines; Gen = $genSw.Elapsed.TotalSeconds }
            }
            foreach ($phase in @('cold', 'nochange', 'touch')) {
                if ($phase -notin $phasesHere) { continue }
                if ($phase -eq 'cold') {
                    foreach ($d in @('out', 'obj', 'bin')) { $p = Join-Path $proj $d; if (Test-Path $p) { Remove-Item -Recurse -Force $p } }
                }
                if ($phase -eq 'touch') {
                    $mid = Join-Path $proj "src/m$([int]($n / 2)).pg"
                    [System.IO.File]::AppendAllText($mid, "fn touched$round(): i32 => $n`n")
                }
                $log = Join-Path $proj "build-$phase-$round.log"
                $r = Invoke-Timed $proj $log
                $files = 0
                $outDir = Join-Path $proj "out"
                if (Test-Path $outDir) { $files = @(Get-ChildItem -Path $outDir -Recurse -File).Count }
                $rows.Add([pscustomobject]@{
                    Target = $Target; N = $n; Tops = $t; Round = $round; Phase = $phase
                    Seconds = [math]::Round($r.Seconds, 2); Rc = $r.Rc; Files = $files; Lines = $sizeWork[$n].Lines
                    ClosureLines = $sizeWork[$n].ClosureLines; GenSeconds = [math]::Round($sizeWork[$n].Gen, 1)
                    Instructions = [long]0
                })
                if ($phase -eq 'cold' -and -not $NuGet) {
                    # P43 S1: where a cold build's time goes, phase by phase.
                    Write-Host "$Target N=$n tops=$t round $round cold:"
                    Select-String -Path $log -Pattern 'polyglot: timings:' | ForEach-Object { Write-Host "    $($_.Line)" }
                }
                if ($r.Rc -ne 0) {
                    $failed = $true
                    Write-Host "[FAIL] $Target N=$n tops=$t round $round $phase exited $($r.Rc); the log's tail:"
                    Get-Content $log -Tail 30 | ForEach-Object { Write-Host "    $_" }
                }
            }
        }
    }
}

if ($CountInstructions) {
    # Beside each other: a count does not depend on what else the machine does.
    $jobs = foreach ($t in @(@(1) + $Tops | Sort-Object -Unique)) { # the many-tops verdict subtracts the one-top build
        foreach ($n in $CountSizes) {
            $proj = Join-Path $Work "count-n$n-t$t"
            & $gen -N $n -Tops $t -Out $proj | Out-Null
            $lines, $closureLines = Get-ProjectWork $proj
            [pscustomobject]@{ N = $n; Tops = $t; Proj = $proj; Lines = $lines; ClosureLines = $closureLines }
        }
    }
    $counts = $jobs | ForEach-Object -ThrottleLimit 4 -Parallel {
        $PSNativeCommandUseErrorActionPreference = $false
        $j = $_
        $log = Join-Path $j.Proj "count.log"
        Set-Location $j.Proj
        $inputs = @(Get-ChildItem -Path src -Filter *.pg | Sort-Object Name | ForEach-Object { "src/$($_.Name)" })
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        & valgrind --tool=cachegrind --cache-sim=no --cachegrind-out-file=/dev/null `
            $using:Cli build @inputs --out out --root . --only $using:Target *> $log
        $rc = $LASTEXITCODE
        $m = Select-String -Path $log -Pattern 'I\s+refs:\s+([\d,]+)' | Select-Object -Last 1
        $count = if ($m) { [long]($m.Matches[0].Groups[1].Value -replace ',', '') } else { [long]0 }
        [pscustomobject]@{
            Target = $using:Target; N = $j.N; Tops = $j.Tops; Round = 1; Phase = 'count'
            Seconds = [math]::Round($sw.Elapsed.TotalSeconds, 2); Rc = $rc; Files = 0; Lines = $j.Lines
            ClosureLines = $j.ClosureLines; GenSeconds = 0; Instructions = $count; Log = $log
        }
    }
    foreach ($c in $counts | Sort-Object Tops, N) {
        $rows.Add($c)
        if ($c.Rc -ne 0 -or $c.Instructions -le 0) {
            $failed = $true
            Write-Host "[FAIL] $Target N=$($c.N) tops=$($c.Tops): no instruction count (exit $($c.Rc)); the log's tail:"
            Get-Content $c.Log -Tail 30 | ForEach-Object { Write-Host "    $_" }
        }
    }
}

$rows | Format-Table Target, N, Tops, Round, Phase, Seconds, Rc, Files, Lines, ClosureLines, GenSeconds, Instructions -AutoSize |
    Out-String -Width 200 | Write-Host

# The gates, per top count.
$small = $Sizes[0]
$large = $Sizes[-1]
foreach ($t in $Tops) {
    $cold = @($rows | Where-Object { $_.Tops -eq $t -and $_.Phase -eq 'cold' -and $_.Rc -eq 0 })
    # The 60 s gate reads EVERY cold build at the largest size: the slowest one must pass.
    $atLarge = $cold | Where-Object { $_.N -eq $large } | Sort-Object Seconds -Descending | Select-Object -First 1
    if (-not $atLarge) { continue } # its failure is reported above
    $nCold = @($cold | Where-Object { $_.N -eq $large }).Count
    $slowest = if ($nCold -gt 1) { " (the slowest of $nCold)" } else { "" }
    # P43 slice 14 (D14(c)): many tops compile together (compileMany), so their row has its own, tighter bound.
    $limit = if ($t -gt 1) { $ManyTopsLimitSeconds } else { $LimitSeconds }
    if ($atLarge.Seconds -gt $limit) {
        $failed = $true
        Write-Host "[FAIL] $Target tops=$t`: the $large-module cold build took $($atLarge.Seconds) s$slowest (limit $limit s)"
    } else {
        Write-Host "[PASS] $Target tops=$t`: the $large-module cold build took $($atLarge.Seconds) s$slowest (limit $limit s)"
    }
    $best = { param($n) ($rows | Where-Object { $_.Tops -eq $t -and $_.N -eq $n -and $_.Rc -eq 0 -and $_.Phase -ne 'count' } |
            Measure-Object -Property Seconds -Minimum).Minimum }
    if ($large -gt $small -and (& $best $small)) {
        Write-Host "[INFO] $Target tops=$t`: best($large)/best($small) = $([math]::Round((& $best $large) / (& $best $small), 2)) in seconds"
    }
    if ($CountInstructions) {
        # A pure function of the rows (test-scale-verdict.ps1 tests it without a compiler).
        $verdict = Get-GrowthVerdict -Rows $rows -Tops $t -Small $CountSizes[0] -Large $CountSizes[1] -MaxRatio $MaxRatio
        if (-not $verdict) {
            $failed = $true
            Write-Host "[FAIL] $Target tops=$t`: no growth verdict, because an instruction count is missing"
            continue
        }
        if (-not $verdict.Pass) { $failed = $true }
        Write-Host "[$(if ($verdict.Pass) { 'PASS' } else { 'FAIL' })] $Target tops=$t`: $($verdict.Why)"
    }
}
if ($failed) { exit 1 }
exit 0
