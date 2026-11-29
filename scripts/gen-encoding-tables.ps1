# P42 slice 3 (D6, D23): regenerate std.encoding's code-page tables and the encoding goldens from .NET 10.
#
#   pwsh scripts/gen-encoding-tables.ps1            # rewrite src/.../std_encoding_tables.cpp + encoding_*.expected
#   pwsh scripts/gen-encoding-tables.ps1 -Verify    # regenerate in memory; exit 1 on any difference (CI)
#
# The generator (scripts/gen-encoding-tables/) dumps System.Text.Encoding's own decode and encode behaviour for
# the 42 pages of D20, packs it, checks a C# model of the .pg algorithm against .NET on every page, and only then
# writes. The tables are .NET 10's (the LTS CI pins); .NET 11 produces identical tables (ANALYSIS.md B11).
[CmdletBinding()]
param([switch]$Verify)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$project = Join-Path $PSScriptRoot 'gen-encoding-tables'
$genArgs = @('run', '--project', $project, '-c', 'Release', '--', $root)
if ($Verify) { $genArgs += '--verify' }
& dotnet @genArgs
exit $LASTEXITCODE
