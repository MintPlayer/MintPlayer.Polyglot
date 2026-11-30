# P42 (issue #83) slice 8, T8.1 (D17): the scale fixture. A deterministic (seeded) N-module project shaped like the
# DWG/DXF library the issue ports: class hierarchies five levels deep (module i is level i % 5 of its chain), each
# module importing its base's module plus random earlier modules (five imports in all), 22 small functions per
# module, and a few 5,000-10,000-line modules (one per 200). A third of the modules (i % 3 == 0) use P42's per-build
# features, so the gate measures the library's real shape and not just plain classes:
#   - members with a Tier-2 attribute whose argument combines enum flags: [Code(n, DxfRef.Handle | DxfRef.Count)]
#   - a class marker attribute on the module's level: [SubClass("AcDbM<i>")]
#   - one Meta.memberGroups<C<i>, Code, DxfValue, SubClass>() call over the module's chain
#   - imports from std.binary and std.encoding (so the D21 shared std files are produced)
# -Tops 1: one root.pg importing the tail of every chain, so the whole graph is one closure.
# -Tops T: T roots top0..top<T-1>.pg; chain c's tail goes to top (c % T), and a top with no chain of its own takes
# chain (k % chains). The closures overlap through the random imports, so T tops cost T compiles over a shared
# closure (the case D16's parse cache and the emit-skip are for).
# Writes into -Out (default: a fresh directory under the system temp dir) and prints the directory. Nothing it writes
# is committed. The spike this grew from: docs/prd/issue-83-dwg-library/spikes/scale/gen.ps1 (S10).
param(
    [int]$N = 800,
    [int]$Tops = 1,
    [string]$Out,
    [int]$Seed = 12345
)
$ErrorActionPreference = 'Stop'
if ($N -lt 10) { throw "-N must be at least 10" }
if (-not $Out) { $Out = Join-Path ([System.IO.Path]::GetTempPath()) "polyglot-scale-n$N-t$Tops" }
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
$src = Join-Path $Out "src"
New-Item -ItemType Directory -Force $src | Out-Null
Set-Content -Path (Join-Path $Out "pgconfig.json") -Value '{ "targets": ["typescript", "csharp"] }' -Encoding utf8

$rng = [System.Random]::new($Seed)
function Next([int]$m) { return $rng.Next($m) }
function Write-Module([string]$name, [System.Text.StringBuilder]$sb) {
    # LF line endings on every OS: the fixture's bytes (and so its timings) do not depend on the generating host.
    [System.IO.File]::WriteAllText((Join-Path $src "$name.pg"), $sb.ToString().Replace("`r`n", "`n"))
}

# The attribute types, the flags enum and the value union every featured module shares.
$common = [System.Text.StringBuilder]::new()
[void]$common.AppendLine("enum DxfRef { None = 0, Handle = 1, Count = 2, Name = 4 }")
[void]$common.AppendLine("")
[void]$common.AppendLine("attribute Code(n: i32, r: DxfRef)")
[void]$common.AppendLine("attribute SubClass(name: string)")
[void]$common.AppendLine("")
[void]$common.AppendLine("union DxfValue {")
[void]$common.AppendLine("  Int(n: i32),")
[void]$common.AppendLine("  Real(f: f64),")
[void]$common.AppendLine("  Text(s: string)")
[void]$common.AppendLine("}")
Write-Module "common" $common

foreach ($i in 0..($N - 1)) {
    $lvl = $i % 5
    $featured = ($i % 3) -eq 0
    $big = ($i % 200) -eq 7
    $sb = [System.Text.StringBuilder]::new()
    $deps = [System.Collections.Generic.List[int]]::new()
    if ($lvl -gt 0) { $deps.Add($i - 1) }
    if ($i -gt 5) { while ($deps.Count -lt 5) { $d = Next $i; if (-not $deps.Contains($d)) { $deps.Add($d) } } }
    foreach ($d in $deps) { [void]$sb.AppendLine("import { C$d, f${d}_0, f${d}_1 } from `"./m$d`"") }
    if ($featured) {
        [void]$sb.AppendLine("import { Code, SubClass, DxfRef, DxfValue } from `"./common`"")
        [void]$sb.AppendLine("import { Bytes, BinaryReader } from `"std.binary`"")
        [void]$sb.AppendLine("import { Encoding } from `"std.encoding`"")
    }
    [void]$sb.AppendLine("")

    if ($featured) { [void]$sb.AppendLine("[SubClass(`"AcDbM$i`")]") }
    if ($lvl -eq 0) {
        [void]$sb.AppendLine("abstract class C$i {")
        [void]$sb.AppendLine("  var id: i32 = $i")
        [void]$sb.AppendLine("  abstract fn area(): f64")
        [void]$sb.AppendLine("  fn describe(): string => `"m${i}:`" + `"`${this.area()}`"")
    } elseif ($lvl -lt 4) {
        [void]$sb.AppendLine("abstract class C$i : C$($i - 1) {")
        [void]$sb.AppendLine("  var extra$i`: i32 = $i")
        [void]$sb.AppendLine("  fn bump$i(): i32 => this.id + this.extra$i")
    } else {
        [void]$sb.AppendLine("class C$i : C$($i - 1) {")
        [void]$sb.AppendLine("  var extra$i`: i32 = $i")
        [void]$sb.AppendLine("  override fn area(): f64 => 1.5 + this.id")
        [void]$sb.AppendLine("  fn bump$i(): i32 => this.id + this.extra$i")
    }
    if ($featured) {
        [void]$sb.AppendLine("  [Code($i, DxfRef.Handle | DxfRef.Count)] var handle$i`: i32 = $i")
        [void]$sb.AppendLine("  [Code($($i + 1000), DxfRef.Name)] var label$i`: string = `"m$i`"")
        [void]$sb.AppendLine("  [Code($($i + 2000), DxfRef.None)] var weight$i`: f64 = 0.5")
    }
    [void]$sb.AppendLine("}")
    [void]$sb.AppendLine("")

    if ($featured) {
        [void]$sb.AppendLine("fn levels$i(): i32 => Meta.memberGroups<C$i, Code, DxfValue, SubClass>().count")
        [void]$sb.AppendLine("")
        [void]$sb.AppendLine("fn decode$i(b: Bytes): string {")
        [void]$sb.AppendLine("  let r = BinaryReader(b)")
        [void]$sb.AppendLine("  let n = r.readI32()")
        [void]$sb.AppendLine("  return Encoding.utf8().decode(b) + `"`${n}`"")
        [void]$sb.AppendLine("}")
        [void]$sb.AppendLine("")
    }

    $fns = if ($big) { 1200 } else { 22 } # a big module is ~7,200 lines
    foreach ($k in 0..($fns - 1)) {
        [void]$sb.AppendLine("fn f${i}_$k(x: i32): i32 {")
        $ref = if ($k -ge 2 -and $deps.Count -gt 0) { $dd = $deps[$k % $deps.Count]; "f${dd}_$($k % 2)(x)" } else { "x" }
        [void]$sb.AppendLine("  let t = $ref * $(($k % 7) + 2) + $i")
        [void]$sb.AppendLine("  let u = t + (x % $(($k % 5) + 3))")
        [void]$sb.AppendLine("  return u % 9973")
        [void]$sb.AppendLine("}")
    }
    Write-Module "m$i" $sb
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
    Write-Module "root" $r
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
        Write-Module "top$k" $r
    }
}
Write-Output $Out
