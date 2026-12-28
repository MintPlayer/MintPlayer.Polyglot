#!/usr/bin/env pwsh
# Red/green for the scale guard itself (issue #124): the same compiler must always get the same verdict, and one whose
# work grows faster than the source must always fail. Feeds recorded and constructed rows to scale-verdict.ps1; needs
# no compiler and takes about a second.
#
# The seconds are CI's own, from the `scale / csharp` job of be9e40c: it failed on attempt 1 and passed on attempt 2.
# The instruction counts are cachegrind's for v0.11.0 at 200 and 400 modules (docs/prd/issue-122-124-batch/spikes),
# extended to 800 at the growth measured there. They repeat to within 0.01 %.
#
# Usage: pwsh tests/scale/test-scale-verdict.ps1
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot "scale-verdict.ps1")

$closure = @{ '400/1' = 62417; '800/1' = 124832; '400/50' = 1979472; '800/50' = 4274914 }
$linear = @{ '400/1' = 7.555e9; '800/1' = 16.12e9; '400/50' = 11.686e9; '800/50' = 25.10e9 }
$attempt1 = @{ '400/1' = @(1.06, 1.04, 1.12); '800/1' = @(2.28, 2.42, 2.34); '400/50' = @(1.84, 1.62); '800/50' = @(4.30, 4.07) }
$attempt2 = @{ '400/1' = @(1.17, 1.12, 1.14); '800/1' = @(2.48, 2.53, 2.45); '400/50' = @(1.42, 1.42); '800/50' = @(3.36, 3.43) }

function New-Rows([hashtable]$Seconds, [hashtable]$Instructions) {
    foreach ($key in $Seconds.Keys) {
        $n, $tops = $key -split '/' | ForEach-Object { [int]$_ }
        foreach ($s in $Seconds[$key]) {
            [pscustomobject]@{ N = $n; Tops = $tops; Phase = 'cold'; Seconds = $s; Rc = 0
                               ClosureLines = $closure[$key]; Instructions = $Instructions[$key] }
        }
    }
}
# The linear counts, with the largest size of one shape scaled up.
function Add-Growth([string[]]$Keys, [double]$Factor) {
    $c = $linear.Clone()
    foreach ($k in $Keys) { $c[$k] = $linear[$k] * $Factor }
    return $c
}

$script:failures = 0
function Assert-Verdict([string]$Name, [object[]]$Rows, [int]$Tops, [bool]$WantPass) {
    $v = Get-GrowthVerdict -Rows $Rows -Tops $Tops -Small 400 -Large 800 -MaxRatio 2.3
    $ok = $null -ne $v -and $v.Pass -eq $WantPass
    if (-not $ok) { $script:failures++ }
    Write-Host "[$(if ($ok) { 'PASS' } else { 'FAIL' })] $Name (want $(if ($WantPass) { 'pass' } else { 'fail' })): $($v.Why)"
}

# One compiler, two runs: the verdict may not depend on which runner it met.
foreach ($tops in 1, 50) {
    Assert-Verdict "be9e40c attempt 1, tops=$tops" (New-Rows $attempt1 $linear) $tops $true
    Assert-Verdict "be9e40c attempt 2, tops=$tops" (New-Rows $attempt2 $linear) $tops $true
}
# One build of four is very quick, or very slow.
$quick = $attempt2.Clone(); $quick['400/50'] = @(1.42, 0.90)
Assert-Verdict "one quick small build, tops=50" (New-Rows $quick $linear) 50 $true

# A compiler that grows faster than the work fails, also when the clock happens to flatter it.
Assert-Verdict "n^1.3, tops=1" (New-Rows $attempt2 (Add-Growth '800/1', '800/50' ([math]::Pow(2, 0.3)))) 1 $false
Assert-Verdict "a tenth of the work is quadratic, tops=1" (New-Rows $attempt2 (Add-Growth '800/1', '800/50' 1.1)) 1 $false
# Only what 50 tops add grows too fast. One top costs the same as before, so the 50-top shape has to say it.
Assert-Verdict "the cost per top is n^1.5, tops=50" (New-Rows $attempt2 (Add-Growth '800/50' 1.15)) 50 $false
Assert-Verdict "the cost per top is n^1.5, tops=1" (New-Rows $attempt2 (Add-Growth '800/50' 1.15)) 1 $true

if ($script:failures) { Write-Host "$script:failures scale-verdict check(s) failed."; exit 1 }
Write-Host "Scale verdict green."
exit 0
