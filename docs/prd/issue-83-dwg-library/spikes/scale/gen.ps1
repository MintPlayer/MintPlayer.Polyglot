param([int]$N = 100, [string]$Out = ".\proj", [int]$Tops = 1)
# Synthetic scale project: N modules, class hierarchy 5 deep (i % 5 = level), each module imports its base's
# module + 4 earlier modules, ~120 lines each. Deterministic (seeded System.Random, no Get-Random).
# -Tops 1: one root.pg importing the tail of every 5-chain, so the whole graph is one closure (one top).
# -Tops T: T files top0..top<T-1>.pg; chain c's tail goes to top (c % T), and a top with no chain of its own
# takes chain (k % chains). Every module stays reachable, and the closures overlap through the random
# earlier imports, so T tops cost T compiles over a shared closure (ANALYSIS F3).
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory -Force "$Out\src" | Out-Null
Set-Content -Path "$Out\pgconfig.json" -Value '{ "targets": ["typescript", "csharp"] }' -Encoding utf8
$rng = [System.Random]::new(12345)
function Next([int]$m) { return $rng.Next($m) }
foreach ($i in 0..($N - 1)) {
  $lvl = $i % 5
  $sb = [System.Text.StringBuilder]::new()
  $deps = [System.Collections.Generic.List[int]]::new()
  if ($lvl -gt 0) { $deps.Add($i - 1) }
  if ($i -gt 5) { while ($deps.Count -lt 5) { $d = Next($i); if (-not $deps.Contains($d)) { $deps.Add($d) } } }
  foreach ($d in $deps) {
    $names = "C$d, f${d}_0, f${d}_1"
    [void]$sb.AppendLine("import { $names } from `"./m$d`"")
  }
  [void]$sb.AppendLine("")
  if ($lvl -eq 0) {
    [void]$sb.AppendLine("abstract class C$i {")
    [void]$sb.AppendLine("  var id: i32 = $i")
    [void]$sb.AppendLine("  abstract fn area(): f64")
    [void]$sb.AppendLine("  fn describe(): string => `"m${i}:`" + `"`${this.area()}`"")
    [void]$sb.AppendLine("}")
  } elseif ($lvl -lt 4) {
    [void]$sb.AppendLine("abstract class C$i : C$($i-1) {")
    [void]$sb.AppendLine("  var extra$i`: i32 = $i")
    [void]$sb.AppendLine("  fn bump$i(): i32 => this.id + this.extra$i")
    [void]$sb.AppendLine("}")
  } else {
    [void]$sb.AppendLine("class C$i : C$($i-1) {")
    [void]$sb.AppendLine("  var extra$i`: i32 = $i")
    [void]$sb.AppendLine("  override fn area(): f64 => 1.5 + this.id")
    [void]$sb.AppendLine("  fn bump$i(): i32 => this.id + this.extra$i")
    [void]$sb.AppendLine("}")
  }
  foreach ($k in 0..21) {
    [void]$sb.AppendLine("fn f${i}_$k(x: i32): i32 {")
    $ref = if ($k -ge 2 -and $deps.Count -gt 0) { $dd = $deps[$k % $deps.Count]; "f${dd}_$($k % 2)(x)" } else { "x" }
    [void]$sb.AppendLine("  let t = $ref * $(($k % 7) + 2) + $i")
    [void]$sb.AppendLine("  let u = t + (x % $(($k % 5) + 3))")
    [void]$sb.AppendLine("  return u % 9973")
    [void]$sb.AppendLine("}")
  }
  Set-Content -Path "$Out\src\m$i.pg" -Value $sb.ToString() -Encoding utf8
}
# The modules a top imports: every chain tail (i % 5 == 4) plus the last partial chain's modules.
$tails = [System.Collections.Generic.List[int]]::new()
foreach ($i in 0..($N - 1)) { if ($i % 5 -eq 4 -or $i -ge $N - ($N % 5)) { $tails.Add($i) } }
if ($Tops -le 1) {
  $r = [System.Text.StringBuilder]::new()
  foreach ($i in $tails) { [void]$r.AppendLine("import { f${i}_0 } from `"./m$i`"") }
  [void]$r.AppendLine("fn rootMain(): i32 {")
  [void]$r.AppendLine("  return 0")
  [void]$r.AppendLine("}")
  Set-Content -Path "$Out\src\root.pg" -Value $r.ToString() -Encoding utf8
} else {
  $chains = $tails.Count
  foreach ($k in 0..($Tops - 1)) {
    $mine = [System.Collections.Generic.List[int]]::new()
    for ($c = 0; $c -lt $chains; $c++) { if ($c % $Tops -eq $k) { $mine.Add($tails[$c]) } }
    if ($mine.Count -eq 0) { $mine.Add($tails[$k % $chains]) }
    $r = [System.Text.StringBuilder]::new()
    foreach ($i in $mine) { [void]$r.AppendLine("import { f${i}_0 } from `"./m$i`"") }
    [void]$r.AppendLine("fn topMain$k(): i32 {")
    [void]$r.AppendLine("  return 0")
    [void]$r.AppendLine("}")
    Set-Content -Path "$Out\src\top$k.pg" -Value $r.ToString() -Encoding utf8
  }
}
