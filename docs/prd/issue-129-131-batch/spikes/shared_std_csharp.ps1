# S15: can generated C# take its std types from one shared assembly with a `using` inside the namespace?
#   pwsh shared_std_csharp.ps1 <folder of a polyglot CLI> <work dir>
# Two libraries and an app are generated as today; only the namespace of the prelude and one `using` line change.
param([Parameter(Mandatory)][string]$CliDir, [Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'
$cli = Get-ChildItem $CliDir -File | Where-Object { $_.Name -in 'polyglot.exe', 'polyglot' } | Select-Object -First 1
if (Test-Path $Work) { throw "'$Work' exists; name a new folder" }
$std = 'MintPlayer.Polyglot.Std'
$csproj = '<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><TargetFramework>net10.0</TargetFramework><Nullable>enable</Nullable>' +
          '<ImplicitUsings>disable</ImplicitUsings>{0}</PropertyGroup><ItemGroup>{1}</ItemGroup></Project>'

function New-Project([string]$Name, [hashtable]$Sources, [string[]]$Refs, [switch]$Exe) {
    $dir = Join-Path $Work $Name
    New-Item -ItemType Directory -Force "$dir/src/geo" | Out-Null
    $cfg = '{"targets":["csharp"],"lib":["io"],"targetOptions":{"csharp":{"namespace":"X.' + $Name + '","access":"public"}},' +
           '"include":[{"pattern":"src/**/*.pg","output":"gen/%(RecursiveDir)%(Filename)"}]}'
    Set-Content "$dir/pgconfig.json" $cfg
    foreach ($f in $Sources.Keys) { Set-Content "$dir/src/$f" $Sources[$f] }
    Push-Location $dir
    try { & $cli.FullName build *> build.log; if ($LASTEXITCODE -ne 0) { throw (Get-Content build.log -Raw) } } finally { Pop-Location }
    $items = ($Refs | ForEach-Object { "<ProjectReference Include=`"../$_/$_.csproj`" />" }) -join ''
    Set-Content "$dir/$Name.csproj" ($csproj -f $(if ($Exe) { '<OutputType>Exe</OutputType>' } else { '' }), $items)
}

$user = 'fn names(): Set<string> {', '  let s = Set<string>()', '  s.add("r1")', '  return s', '}'
$half = 'fn half(x: f64): Option<f64> => Some(x / 2.0)'
New-Project 'Lib1' @{ 'geo/part.pg' = @('import "std.collections"', $half) + $user } @('Std')
New-Project 'Lib2' @{ 'geo/coil.pg' = @('import "std.collections"', $half) + $user } @('Std')
# The app has its own `Set` in its root namespace, and uses the std one in another module.
New-Project 'App' @{
    'geo/use.pg' = @('import "std.collections"') + $user
    'own.pg'     = 'class Set {', '  fn size(): i32 => 7', '}', 'fn own(): i32 => Set().size()'
} @('Std', 'Lib1', 'Lib2') -Exe

# The std assembly: Lib1's prelude, in the shared namespace. The projects lose theirs and get the `using`.
New-Item -ItemType Directory -Force "$Work/Std" | Out-Null
Set-Content "$Work/Std/Std.csproj" ($csproj -f '', '')
(Get-Content "$Work/Lib1/gen/__polyglot_prelude.cs" -Raw) -replace '(?m)^namespace [\w.]+;', "namespace $std;" | Set-Content "$Work/Std/Std.cs"
foreach ($p in 'Lib1', 'Lib2', 'App') {
    Remove-Item "$Work/$p/gen/__polyglot_prelude.cs"
    foreach ($f in Get-ChildItem "$Work/$p/gen" -Recurse -Filter *.cs) {
        (Get-Content $f.FullName -Raw) -replace '(?m)^(namespace [\w.]+;)', "`$1`nusing global::$std;" | Set-Content $f.FullName
    }
}
# Values of both libraries meet in the app: one `Option`, one `Set`.
Set-Content "$Work/App/Program.cs" @(
    'using MintPlayer.Polyglot.Std;',
    'Option<double> a = X.Lib1.Src.Geo.PartModule.half(3.0);',
    'a = X.Lib2.Src.Geo.CoilModule.half(5.0);',
    'Set<string> s = X.Lib1.Src.Geo.PartModule.names();',
    's = X.Lib2.Src.Geo.CoilModule.names();',
    's = X.App.Src.Geo.UseModule.names();',
    'System.Console.WriteLine(a is Some<double>(var v) && v == 2.5 && s.has("r1") && X.App.Src.OwnModule.own() == 7 ? "S15-OK" : "S15-WRONG");')
dotnet run --project "$Work/App" --nologo *> "$Work/run.log"
"dotnet exit: $LASTEXITCODE"
Get-Content "$Work/run.log" | Where-Object { $_ -match 'error|S15' } | Sort-Object -Unique | Select-Object -First 12
"--- prelude types"
Select-String -Path "$Work/Std/Std.cs" -Pattern '^(public|internal|file) .*' | ForEach-Object { $_.Matches[0].Value } | Select-Object -First 30
