# S2: which import extension loads where (#130), and does a class from a package keep its identity (#129)?
# Usage: pwsh boundary_ts.ps1 <work dir>. Needs node >= 22.18 (type stripping) and tsc on the PATH.
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'
$tsc = Join-Path (Split-Path (Get-Command tsc.ps1).Source) 'node_modules/typescript/bin/tsc'

$jobs = foreach ($ext in 'none', 'js', 'ts') {
  Start-ThreadJob -ThrottleLimit 3 -ArgumentList $Work, $ext, $tsc {
    param($Work, $ext, $tsc)
    $root = New-Item -ItemType Directory -Force (Join-Path $Work $ext)
    $suffix = if ($ext -eq 'none') { '' } else { ".$ext" }
    Set-Content "$root/package.json" '{ "name": "s2", "type": "module" }'
    New-Item -ItemType Directory -Force "$root/src" | Out-Null
    Set-Content "$root/src/part.ts" 'export class Part { ohm: number = 1.0; load(): number { return this.ohm; } }'
    Set-Content "$root/src/bulb.ts" "import { Part } from `"./part$suffix`";`nexport class Bulb extends Part { override load(): number { return 2.0; } }`nif (!(new Bulb() instanceof Part)) throw new Error(`"identity`");"
    $rows = @()
    foreach ($mode in 'nodenext', 'bundler') {
      $module = if ($mode -eq 'nodenext') { 'nodenext' } else { 'es2022' }
      $flags = @('--strict', '--target', 'es2022', '--module', $module, '--moduleResolution', $mode, '--outDir', "$root/dist-$mode")
      if ($ext -eq 'ts') { $flags += '--rewriteRelativeImportExtensions' }
      $o = node $tsc @flags "$root/src/bulb.ts" 2>&1 | Out-String
      $code = [regex]::Match($o, 'TS\d+').Value
      $tscOk = $LASTEXITCODE
      node "$root/dist-$mode/bulb.js" *> $null
      $rows += "tsc $mode exit $tscOk $code; node runs its .js: exit $LASTEXITCODE"
    }
    node "$root/src/bulb.ts" *> $null
    $rows += "node runs the .ts directly: exit $LASTEXITCODE"
    "importExtension=$ext`n    " + ($rows -join "`n    ")
  }
}
$jobs | Receive-Job -Wait -AutoRemoveJob
