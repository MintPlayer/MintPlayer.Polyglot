# The scale guard's growth verdict, as a pure function of the measured rows, so it can be tested without a compiler
# (test-scale-verdict.ps1). run-scale.ps1 dot-sources this file.
#
# A row has N, Tops, Phase, Seconds, Rc and ClosureLines, and Instructions where they were counted. Returns $null when
# there is nothing to compare, else an object with Pass, Ratio and Why.

function Get-GrowthVerdict([object[]]$Rows, [int]$Tops, [int]$Small, [int]$Large, [double]$MaxRatio) {
    $ok = @($Rows | Where-Object { $_.Tops -eq $Tops -and $_.Rc -eq 0 })
    $atSmall = $ok | Where-Object { $_.N -eq $Small -and $_.Phase -eq 'cold' } | Select-Object -First 1
    $atLarge = $ok | Where-Object { $_.N -eq $Large -and $_.Phase -eq 'cold' } | Select-Object -First 1
    if (-not $atSmall -or -not $atLarge -or $Large -le $Small) { return $null }
    # The ratio reads the FASTEST build of each size, over every phase and round: every phase is a full build
    # (the CLI keeps nothing across processes), so the minimum steadies a ratio against runner noise.
    $best = @{}
    foreach ($sz in @($Small, $Large)) {
        $best[$sz] = ($ok | Where-Object { $_.N -eq $sz } | Measure-Object -Property Seconds -Minimum).Minimum
    }
    $raw = $best[$Large] / [math]::Max($best[$Small], 0.001)
    $workRatio = $atLarge.ClosureLines / [math]::Max($atSmall.ClosureLines, 1)
    $ratio = [math]::Round($raw * ($Large / $Small) / $workRatio, 2)
    $why = "best($Large)/best($Small) = $([math]::Round($raw, 2)) over x$([math]::Round($workRatio, 2)) the work" +
           " = $ratio per x$([math]::Round($Large / $Small, 2)) work (limit $MaxRatio)"
    return [pscustomobject]@{ Pass = ($ratio -le $MaxRatio); Ratio = $ratio; Why = $why }
}
