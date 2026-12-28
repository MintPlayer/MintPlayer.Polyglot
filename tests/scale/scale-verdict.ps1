# The scale guard's growth verdict (P46 D8, issue #124), as a pure function of the measured rows, so it can be tested
# without a compiler (test-scale-verdict.ps1). run-scale.ps1 dot-sources this file.
#
# It reads instruction counts, never seconds. A wall-clock ratio depends on the runner: the same commit read 2.33 and
# 2.19 (limit 2.3), and more rounds do not help, because runners differ from each other. A count repeats to within
# 0.01 %, so one compiler always gets one verdict.
#
#   one top    the count at the large size over the count at the small one, scaled to the work;
#   many tops  the same, for what the tops ADD to the one-top build. Most of a many-tops build is shared with the
#              one-top build, so the plain ratio would hide a slow linker.
#
# "Scaled to the work": the raw ratio times (large / small) / (work ratio), where the work is the ClosureLines column.
# A linear compiler reads 2 when the sizes double.
#
# A row has N, Tops, Rc, ClosureLines and Instructions (0 where only the time was measured). Returns $null when the
# counts are missing, else an object with Pass, Ratio and Why.

function Get-GrowthVerdict([object[]]$Rows, [int]$Tops, [int]$Small, [int]$Large, [double]$MaxRatio) {
    $counted = @($Rows | Where-Object { $_.Rc -eq 0 -and $_.Instructions -gt 0 })
    $at = { param($n, $t) $counted | Where-Object { $_.N -eq $n -and $_.Tops -eq $t } | Select-Object -First 1 }
    $s = & $at $Small $Tops
    $l = & $at $Large $Tops
    if (-not $s -or -not $l -or $Large -le $Small) { return $null }
    $small_ = [double]$s.Instructions
    $large_ = [double]$l.Instructions
    $what = "instructions($Large)/instructions($Small)"
    if ($Tops -gt 1) {
        $s1 = & $at $Small 1
        $l1 = & $at $Large 1
        if (-not $s1 -or -not $l1) { return $null }
        $small_ -= $s1.Instructions
        $large_ -= $l1.Instructions
        $what = "what $Tops tops add, $what"
    }
    $raw = $large_ / [math]::Max($small_, 1)
    $workRatio = $l.ClosureLines / [math]::Max($s.ClosureLines, 1)
    $ratio = [math]::Round($raw * ($Large / $Small) / $workRatio, 3)
    $why = "$what = $([math]::Round($raw, 3)) over x$([math]::Round($workRatio, 3)) the work" +
           " = $ratio per x$([math]::Round($Large / $Small, 2)) work (limit $MaxRatio)"
    return [pscustomobject]@{ Pass = ($ratio -le $MaxRatio); Ratio = $ratio; Why = $why }
}
