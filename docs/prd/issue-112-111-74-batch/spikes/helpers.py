"""Spikes S4/S5: the candidate per-target helpers for the (f32) cast from i64/u64 and for Math.min / Math.max.

Usage: python helpers.py <work dir>     needs node, php and dotnet on PATH
C# is the oracle: `(float)long`, `(float)ulong`, Math.Min and Math.Max. Each helper prints the same lines.
"""
import os
import random
import struct
import subprocess
import sys

work = os.path.abspath(sys.argv[1])
os.makedirs(os.path.join(work, "cs"), exist_ok=True)
rng = random.Random(112)

ints = [0, 1, -1, 16777217, 2**53 + 1, 9007199791611905, -9007199791611905, 2**63 - 1, -2**63, 2**62 + 2**38 + 1]
for _ in range(4000):
    e = rng.randint(24, 62)
    # A tie of the 24-bit significand, then one unit either side: the values double rounding gets wrong.
    v = (rng.getrandbits(23) | 1 << 23) << (e - 23) | 1 << max(e - 24, 0)
    v = min(v + rng.choice([-1, 0, 1]), 2**63 - 1)
    ints.append(rng.choice([-1, 1]) * v)
uints = [2**64 - 1, 2**63, 9223372586610589697, 2**63 + 2**39 + 1]
for _ in range(2000):
    v = (rng.getrandbits(23) | 1 << 23) << 40 | 1 << 39
    uints.append(min(v + rng.choice([-1, 0, 1]), 2**64 - 1))
specials = ["nan", "inf", "-inf", "0.0", "-0.0", "1.5", "-2.5"]


# ---- Python candidate: round to odd at 2^k so the later double -> float step sees the sticky bits.
def f32(x):
    import ctypes
    return ctypes.c_float(x).value


def int_f32(x):
    n = -x if x < 0 else x
    if n > 9007199254740991:
        n = n | 2048 if n & 2047 else n
        n = n & ~2047
    r = f32(float(n))
    return -r if x < 0 else r


def fmin(a, b):
    if a != a or b != b:
        return a if a != a else b
    if a == 0 and b == 0:
        import math
        return a if math.copysign(1.0, a) < 0 else b
    return a if a < b else b


def fmax(a, b):
    if a != a or b != b:
        return a if a != a else b
    if a == 0 and b == 0:
        import math
        return a if math.copysign(1.0, a) > 0 else b
    return a if a > b else b


def bits(x):
    return "nan" if x != x else struct.pack(">d", x).hex()


py = [bits(int_f32(v)) for v in ints + uints]
py += [bits(f(float(a), float(b))) for f in (fmin, fmax) for a in specials for b in specials]

JS = """
const intF32 = x => { let n = x < 0n ? -x : x;
  if (n > 9007199254740991n) n = (n & 2047n) !== 0n ? (n | 2048n) & ~2047n : n;
  const r = Math.fround(Number(n)); return x < 0n ? -r : r; };
const bits = x => { if (x !== x) return "nan"; const b = Buffer.alloc(8); b.writeDoubleBE(x); return b.toString("hex"); };
const ints = [%s], sp = [%s];
for (const v of ints) console.log(bits(intF32(v)));
for (const f of [Math.min, Math.max]) for (const a of sp) for (const b of sp) console.log(bits(f(a, b)));
"""
# A PHP u64 at or above 2^63 is a negative int holding the bit pattern (SPEC 9), so the unsigned form halves it first.
PHP = """<?php
function f32($x) { return unpack('g', pack('g', $x))[1]; }
function odd($n) { return $n > 9007199254740991 && ($n & 2047) !== 0 ? ($n | 2048) & ~2047 : $n; }
function i64f32($x) { if ($x === PHP_INT_MIN) return -9223372036854775808.0; $r = f32((float)odd($x < 0 ? -$x : $x)); return $x < 0 ? -$r : $r; }
function u64f32($x) { return $x >= 0 ? f32((float)odd($x)) : 2.0 * f32((float)odd((($x >> 1) & PHP_INT_MAX) | ($x & 1))); }
function mn($a, $b) { if (is_nan($a) || is_nan($b)) return NAN; if ($a == 0 && $b == 0) return fdiv(1.0, $a) < 0 ? $a : $b; return $a < $b ? $a : $b; }
function mx($a, $b) { if (is_nan($a) || is_nan($b)) return NAN; if ($a == 0 && $b == 0) return fdiv(1.0, $a) > 0 ? $a : $b; return $a > $b ? $a : $b; }
function bits($x) { return is_nan($x) ? "nan" : bin2hex(pack('E', $x)); }
foreach ([%s] as $v) echo bits(i64f32((int)$v)), "\\n";
foreach ([%s] as $v) echo bits(u64f32((int)$v)), "\\n";
$sp = [%s];
foreach (['mn', 'mx'] as $f) foreach ($sp as $a) foreach ($sp as $b) echo bits($f($a, $b)), "\\n";
"""
CS = """
static string Bits(double x) => double.IsNaN(x) ? "nan" : BitConverter.DoubleToInt64Bits(x).ToString("x16");
foreach (var v in new long[] { %s }) Console.WriteLine(Bits((float)v));
foreach (var v in new ulong[] { %s }) Console.WriteLine(Bits((float)v));
var sp = new double[] { %s };
foreach (var f in new Func<double, double, double>[] { Math.Min, Math.Max })
    foreach (var a in sp) foreach (var b in sp) Console.WriteLine(Bits(f(a, b)));
"""


def spell(names):
    return ", ".join(names.get(s, s) for s in specials)


def put(name, text):
    with open(os.path.join(work, name), "w", newline="\n") as f:
        f.write(text)
    return os.path.join(work, name)


def lines(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True, cwd=work)
    if r.returncode:
        print(r.stdout[-600:], r.stderr[-600:])
    return r.stdout.split()


long_min = lambda v: "long.MinValue" if v == -2**63 else f"{v}L"
signed = lambda v: v - 2**64 if v >= 2**63 else v
php_int = lambda v: "PHP_INT_MIN" if signed(v) == -2**63 else str(signed(v))
put("cs/p.csproj", '<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><OutputType>Exe</OutputType>'
    "<TargetFramework>net10.0</TargetFramework><ImplicitUsings>enable</ImplicitUsings></PropertyGroup></Project>")
put("cs/Program.cs", CS % (", ".join(map(long_min, ints)), ", ".join(f"{v}UL" for v in uints),
                           spell({"nan": "double.NaN", "inf": "double.PositiveInfinity", "-inf": "double.NegativeInfinity"})))
js = put("h.mjs", JS % (", ".join(f"{v}n" for v in ints + uints), spell({"nan": "NaN", "inf": "Infinity", "-inf": "-Infinity"})))
ph = put("h.php", PHP % (", ".join(map(php_int, ints)), ", ".join(map(php_int, uints)), spell({"nan": "NAN", "inf": "INF", "-inf": "-INF"})))
oracle = lines(["dotnet", "run", "--project", os.path.join(work, "cs"), "-v", "q", "--nologo"])
total = len(ints) + len(uints)
print(f"C# oracle: {len(oracle)} lines ({len(ints)} i64, {len(uints)} u64, {len(oracle) - total} min/max)")
naive = [bits(f32(float(v))) for v in ints + uints]
for name, got in (("python", py), ("typescript", lines(["node", js])), ("php", lines(["php", ph])),
                  ("naive double rounding", naive + oracle[total:])):
    bad = [i for i, o in enumerate(oracle) if i >= len(got) or got[i] != o]
    all_values = ints + uints
    where = "" if not bad else f"; first: {all_values[bad[0]] if bad[0] < total else 'min/max #' + str(bad[0] - total)}"
    print(f"{name}: {len(bad)} of {len(oracle)} differ{where}")
