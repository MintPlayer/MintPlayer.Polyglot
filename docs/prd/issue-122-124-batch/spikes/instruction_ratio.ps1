# The work (closure lines) of each fixture, with run-scale.ps1's own function, and the instruction ratios scaled to it.
param([string]$RunScale, [string]$Dir)
$ast = [System.Management.Automation.Language.Parser]::ParseFile($RunScale, [ref]$null, [ref]$null)
$fn = $ast.Find({ param($a) $a -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $a.Name -eq 'Get-ProjectWork' }, $true)
. ([scriptblock]::Create($fn.Extent.Text))
$i = @{ 'n100-t1' = 2035330790; 'n200-t1' = 3540565985; 'n400-t1' = 7554643909; 'n200-t50' = 5212657356; 'n400-t50' = 11686275877 }
$w = @{}
foreach ($k in $i.Keys | Sort-Object) { $w[$k] = (Get-ProjectWork (Join-Path $Dir $k))[1]; "$k closure=$($w[$k]) instr/line=$([math]::Round($i[$k] / $w[$k]))" }
foreach ($t in 't1', 't50') {
    $raw = $i["n400-$t"] / $i["n200-$t"]; $work = $w["n400-$t"] / $w["n200-$t"]
    "$t 200->400: raw $([math]::Round($raw, 4)), work $([math]::Round($work, 4)), scaled $([math]::Round($raw * 2 / $work, 4))"
}
