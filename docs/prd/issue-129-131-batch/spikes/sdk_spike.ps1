# S10: does an MSBuild SDK layered on Microsoft.NET.Sdk carry a library's .pg folder to its consumers?
# Core (.pg + a hand-written .cs) <- Spice <- an app, through project references and through packages. No transpiler:
# each .pg has a hand-written "generated" .cs next to it. Usage: pwsh sdk_spike.ps1 <new work dir>
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'
$env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
function Put($path, $text) { $f = Join-Path $Work $path; New-Item -ItemType Directory -Force (Split-Path $f) | Out-Null; Set-Content $f $text }
function Run($label, [scriptblock]$cmd) {
  $o = & $cmd 2>&1 | Out-String
  if ($LASTEXITCODE) { "FAILED $label"; ($o -split "`n" | Select-String 'error' | Select-Object -First 5 -Unique) -join "`n"; exit 1 }
  $o
}

Put 'nuget.config' @"
<configuration>
  <config><add key="globalPackagesFolder" value="cache" /></config>
  <packageSources><clear /><add key="local" value="feed" /><add key="nuget.org" value="https://api.nuget.org/v3/index.json" /></packageSources>
</configuration>
"@
New-Item -ItemType Directory -Force (Join-Path $Work 'feed') | Out-Null

# --- the SDK package
Put 'sdk/Spike.Sdk.csproj' @'
<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><TargetFramework>net11.0</TargetFramework><PackageId>Spike.Sdk</PackageId><Version>1.0.0</Version>
<PackageType>MSBuildSdk</PackageType><IncludeBuildOutput>false</IncludeBuildOutput><NoWarn>NU5128</NoWarn></PropertyGroup>
<ItemGroup><None Include="Sdk/*" Pack="true" PackagePath="Sdk/" /></ItemGroup></Project>
'@
Put 'sdk/Sdk/Sdk.props' '<Project><Import Project="Sdk.props" Sdk="Microsoft.NET.Sdk" /></Project>'
Put 'sdk/Sdk/Sdk.targets' @'
<Project>
  <Import Project="Sdk.targets" Sdk="Microsoft.NET.Sdk" />
  <PropertyGroup>
    <TargetsForTfmSpecificContentInPackage>$(TargetsForTfmSpecificContentInPackage);SpikePackPg</TargetsForTfmSpecificContentInPackage>
  </PropertyGroup>
  <!-- package: the .pg files, and a props file that announces them to every direct and indirect consumer -->
  <Target Name="SpikePackPg">
    <WriteLinesToFile File="$(IntermediateOutputPath)$(PackageId).props" Overwrite="true"
      Lines="&lt;Project&gt;&lt;ItemGroup&gt;&lt;PolyglotLibrary Include=&quot;%24(MSBuildThisFileDirectory)..\polyglot&quot; Name=&quot;$(PackageId)&quot; /&gt;&lt;/ItemGroup&gt;&lt;/Project&gt;" />
    <ItemGroup>
      <TfmSpecificPackageFile Include="pg/**/*.pg" PackagePath="polyglot/%(RecursiveDir)" />
      <TfmSpecificPackageFile Include="$(IntermediateOutputPath)$(PackageId).props" PackagePath="buildTransitive" />
    </ItemGroup>
  </Target>
  <!-- project reference: ask each referenced project for its folder and those it references itself -->
  <Target Name="SpikeCollect" Returns="@(PolyglotLibrary)">
    <MSBuild Projects="@(ProjectReference)" Targets="SpikeExport" SkipNonexistentTargets="true" BuildInParallel="true">
      <Output TaskParameter="TargetOutputs" ItemName="PolyglotLibrary" />
    </MSBuild>
  </Target>
  <Target Name="SpikeExport" DependsOnTargets="SpikeCollect" Returns="@(_SpikeOut)">
    <ItemGroup><_SpikeOut Include="@(PolyglotLibrary)" /><_SpikeOut Include="$(MSBuildProjectDirectory)\pg" Name="$(PackageId)" /></ItemGroup>
  </Target>
  <Target Name="SpikeShow" DependsOnTargets="SpikeCollect" AfterTargets="Build">
    <RemoveDuplicates Inputs="@(PolyglotLibrary)"><Output TaskParameter="Filtered" ItemName="_SpikeLib" /></RemoveDuplicates>
    <Message Importance="high" Text="LIB[$(MSBuildProjectName)] %(_SpikeLib.Name) exists=$([System.IO.Directory]::Exists('%(_SpikeLib.FullPath)'))" Condition="'@(_SpikeLib)' != ''" />
  </Target>
</Project>
'@

$head = '<Project Sdk="Spike.Sdk/1.0.0"><PropertyGroup><TargetFramework>net11.0</TargetFramework><Version>1.0.0</Version>'
Put 'Core/Core.csproj' "$head<PackageId>Spike.Core</PackageId></PropertyGroup></Project>"
Put 'Core/pg/part.pg' 'class Part { open fn load(): f64 => 1.0 }'
Put 'Core/part.cs' 'namespace Core; public class Part { public virtual double load() => 1.0; }'
Put 'Core/Helpers.cs' 'namespace Core; public static class Helpers { public static double Twice(Part p) => 2 * p.load(); }'
Put 'Spice/Spice.csproj' "$head<PackageId>Spike.Spice</PackageId></PropertyGroup><ItemGroup><ProjectReference Include=`"../Core/Core.csproj`" /></ItemGroup></Project>"
Put 'Spice/pg/bulb.pg' 'class Bulb : Part { override fn load(): f64 => 2.0 }'
Put 'Spice/bulb.cs' 'namespace Spice; public class Bulb : global::Core.Part { public override double load() => 2.0; }'
$main = 'System.Console.WriteLine("RUN " + Core.Helpers.Twice(new Spice.Bulb()));'
Put 'AppProj/AppProj.csproj' "$head<OutputType>Exe</OutputType></PropertyGroup><ItemGroup><ProjectReference Include=`"../Spice/Spice.csproj`" /></ItemGroup></Project>"
Put 'AppProj/main.cs' $main
Put 'AppPkg/AppPkg.csproj' "$head<OutputType>Exe</OutputType></PropertyGroup><ItemGroup><PackageReference Include=`"Spike.Spice`" Version=`"1.0.0`" /></ItemGroup></Project>"
Put 'AppPkg/main.cs' $main

Set-Location $Work
$null = Run 'pack sdk' { dotnet pack sdk/Spike.Sdk.csproj -o feed --nologo -v q }
$null = Run 'pack Core' { dotnet pack Core/Core.csproj -o feed --nologo -v q }
$null = Run 'pack Spice' { dotnet pack Spice/Spice.csproj -o feed --nologo -v q }
# The two apps share no project output with each other (AppPkg uses packages only), so they build side by side.
$jobs = foreach ($a in 'AppProj', 'AppPkg') {
  Start-ThreadJob -ArgumentList $Work, $a {
    param($w, $a)
    Set-Location $w
    $o = dotnet build "$a/$a.csproj" --nologo -v m 2>&1 | Out-String; $code = $LASTEXITCODE
    $r = if ($code) { ($o -split "`n" | Select-String 'error' | Select-Object -First 4 -Unique) -join "`n" } else { dotnet run --project "$a/$a.csproj" --no-build }
    "$a build $code`n    " + ((($o -split "`n" | Select-String "LIB\[$a\]" | ForEach-Object { $_.Line.Trim() }) + $r) -join "`n    ")
  }
}
$jobs | Receive-Job -Wait -AutoRemoveJob
