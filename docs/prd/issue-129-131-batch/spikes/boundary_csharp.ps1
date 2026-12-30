# S1: what happens to Option<T> when two generated libraries sit in two assemblies?
# Each variant is an independent set of projects, built in parallel. Usage: pwsh boundary_csharp.ps1 <work dir>
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'

$opt = 'public abstract record Option<T>; public sealed record Some<T>(T value) : Option<T>; public sealed record None<T>() : Option<T>;'
$libBody = 'public class Part { public double ohm = 1.0; public virtual double load() => this.ohm; }
public static partial class PartModule { public static Option<Part> find(Part p) => new Some<Part>(p); }'
$user = 'public class Bulb : Part { public override double load() => 2.0; }
public static partial class BulbModule { public static double use(Part p) { Option<Part> o = PartModule.find(p); return o switch { Some<Part> s => s.value.load(), _ => -1 }; } }'
$libA = "namespace Lib.A;`n$opt`n$libBody"
$libC = "namespace Lib.C;`n$opt`npublic static class CModule { public static Option<int> one() => new Some<int>(1); }"

# name -> projects (name, code, refs)
$variants = [ordered]@{
  # The consumer emits its own Option next to its code, as 0.12.0 does.
  'own-copy'     = @(@('A', $libA, @()), @('B', "using Lib.A;`nnamespace Lib.B;`n$opt`n$user", @('A')))
  # The consumer emits none and uses the library's.
  'use-library'  = @(@('A', $libA, @()), @('B', "using Lib.A;`nnamespace Lib.B;`n$user", @('A')))
  # Two libraries, each with its own Option, and the consumer emits none.
  'two-libs'     = @(@('A', $libA, @()), @('C', $libC, @()), @('B', "using Lib.A;`nusing Lib.C;`nnamespace Lib.B;`n$user", @('A', 'C')))
  # One shared std assembly that every library references.
  'shared-std'   = @(@('Std', "namespace Polyglot.Std;`n$opt", @()),
                     @('A', "using Polyglot.Std;`nnamespace Lib.A;`n$libBody", @('Std')),
                     @('C', "using Polyglot.Std;`nnamespace Lib.C;`npublic static class CModule { public static Option<int> one() => new Some<int>(1); }", @('Std')),
                     @('B', "using Polyglot.Std;`nusing Lib.A;`nusing Lib.C;`nnamespace Lib.B;`n$user", @('Std', 'A', 'C')))
  # Only the class crosses, no std type: the exact case of issue #129.
  'class-only'   = @(@('A', $libA, @()), @('B', "using Lib.A;`nnamespace Lib.B;`n$opt`npublic class Bulb : Part { public override double load() => 2.0; }`npublic static class M { public static Option<int> x() => new Some<int>(1); }", @('A')))
}

$jobs = foreach ($v in $variants.Keys) {
  Start-ThreadJob -ThrottleLimit 3 -ArgumentList $Work, $v, $variants[$v] {
    param($Work, $v, $projects)
    foreach ($p in $projects) {
      $dir = New-Item -ItemType Directory -Force (Join-Path $Work "$v/$($p[0])")
      Set-Content (Join-Path $dir 'code.cs') ("#nullable enable`n" + $p[1])
      $refs = ($p[2] | ForEach-Object { "<ProjectReference Include=`"../$_/$_.csproj`" />" }) -join ''
      Set-Content (Join-Path $dir "$($p[0]).csproj") "<Project Sdk=`"Microsoft.NET.Sdk`"><PropertyGroup><TargetFramework>net10.0</TargetFramework></PropertyGroup><ItemGroup>$refs</ItemGroup></Project>"
    }
    $out = dotnet build (Join-Path $Work "$v/B/B.csproj") --nologo -v q -m:1 2>&1 | Out-String
    $codes = [regex]::Matches($out, 'error (\w+): ([^\[\r\n]+)') | ForEach-Object { $_.Groups[1].Value + ' ' + $_.Groups[2].Value.Trim() } | Sort-Object -Unique
    [pscustomobject]@{ Variant = $v; Exit = $LASTEXITCODE; Errors = ($codes -join "`n    ") }
  }
}
$jobs | Receive-Job -Wait -AutoRemoveJob | ForEach-Object { "$($_.Variant): exit $($_.Exit)`n    $($_.Errors)" }
