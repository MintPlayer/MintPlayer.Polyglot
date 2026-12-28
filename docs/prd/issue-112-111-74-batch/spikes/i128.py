"""Spike S9: a checked i128 on PHP without GMP or bcmath, against Python's unbounded int.

Usage: python i128.py <work dir>     needs php on PATH
Candidate: a value that fits a PHP int stays an int; a larger one is a canonical decimal string. `===` is then value
equality, the text is the value itself, and both forms work as an array key. Arithmetic on the small form costs one
is_int test. The large form goes through base 10^7 limbs, whose products and carries stay far inside 2^63.
"""
import os
import random
import subprocess
import sys

work = os.path.abspath(sys.argv[1])
os.makedirs(work, exist_ok=True)
MAX = 2**127 - 1
I64 = 2**63

HELPERS = r"""<?php
// i128 (issue #111): an int while it fits one, else a canonical decimal string; checked at +-(2^127 - 1)
function __pg_x128_limbs($s) {
    $r = [];
    for ($i = strlen($s); $i > 0; $i -= 7) { $r[] = (int)substr($s, max(0, $i - 7), min(7, $i)); }
    return $r;
}
function __pg_x128_text($l) {
    $s = '';
    for ($i = count($l) - 1; $i >= 0; $i--) { $s .= str_pad((string)$l[$i], 7, '0', STR_PAD_LEFT); }
    $s = ltrim($s, '0');
    return $s === '' ? '0' : $s;
}
function __pg_x128_cmpm($a, $b) { return strlen($a) <=> strlen($b) ?: strcmp($a, $b) <=> 0; }
function __pg_x128_split($x) { $s = (string)$x; return $s[0] === '-' ? [true, substr($s, 1)] : [false, $s]; }
function __pg_x128_make($neg, $m) { // canonical, and checked
    if (__pg_x128_cmpm($m, '170141183460469231731687303715884105727') > 0) {
        throw new \Exception("Arithmetic operation resulted in an overflow.");
    }
    if ($m === '0') { return 0; }
    if (__pg_x128_cmpm($m, '9223372036854775807') <= 0) { return $neg ? -(int)$m : (int)$m; }
    if ($neg && $m === '9223372036854775808') { return PHP_INT_MIN; }
    return $neg ? '-' . $m : $m;
}
function __pg_x128_addm($a, $b) {
    $x = __pg_x128_limbs($a); $y = __pg_x128_limbs($b); $r = []; $c = 0;
    for ($i = 0, $n = max(count($x), count($y)); $i < $n || $c > 0; $i++) {
        $t = ($x[$i] ?? 0) + ($y[$i] ?? 0) + $c; $r[] = $t % 10000000; $c = intdiv($t, 10000000);
    }
    return __pg_x128_text($r);
}
function __pg_x128_subm($a, $b) { // a >= b
    $x = __pg_x128_limbs($a); $y = __pg_x128_limbs($b); $r = []; $c = 0;
    foreach ($x as $i => $v) {
        $t = $v - ($y[$i] ?? 0) - $c; $c = $t < 0 ? 1 : 0; $r[] = $t + $c * 10000000;
    }
    return __pg_x128_text($r);
}
function __pg_x128_neg($a) {
    if (is_int($a) && $a !== PHP_INT_MIN) { return -$a; }
    [$n, $m] = __pg_x128_split($a);
    return __pg_x128_make(!$n, $m);
}
function __pg_x128_add($a, $b) {
    if (is_int($a) && is_int($b) && is_int($r = $a + $b)) { return $r; }
    [$na, $ma] = __pg_x128_split($a); [$nb, $mb] = __pg_x128_split($b);
    if ($na === $nb) { return __pg_x128_make($na, __pg_x128_addm($ma, $mb)); }
    $c = __pg_x128_cmpm($ma, $mb);
    return $c >= 0 ? __pg_x128_make($na, __pg_x128_subm($ma, $mb)) : __pg_x128_make($nb, __pg_x128_subm($mb, $ma));
}
function __pg_x128_sub($a, $b) {
    if (is_int($a) && is_int($b) && is_int($r = $a - $b)) { return $r; }
    [$nb, $mb] = __pg_x128_split($b);
    return __pg_x128_add($a, $mb === '0' ? 0 : ($nb ? $mb : '-' . $mb));
}
function __pg_x128_mul($a, $b) {
    if (is_int($a) && is_int($b) && is_int($r = $a * $b)) { return $r; }
    [$na, $ma] = __pg_x128_split($a); [$nb, $mb] = __pg_x128_split($b);
    $x = __pg_x128_limbs($ma); $y = __pg_x128_limbs($mb); $r = array_fill(0, count($x) + count($y), 0);
    foreach ($x as $i => $v) {
        $c = 0;
        foreach ($y as $j => $w) { $t = $r[$i + $j] + $v * $w + $c; $r[$i + $j] = $t % 10000000; $c = intdiv($t, 10000000); }
        $r[$i + count($y)] += $c;
    }
    return __pg_x128_make($na !== $nb, __pg_x128_text($r));
}
function __pg_x128_divm($a, $b) { // magnitudes: [quotient, remainder], one decimal digit at a time
    $q = ''; $r = '0';
    for ($i = 0, $n = strlen($a); $i < $n; $i++) {
        $r = $r === '0' ? $a[$i] : $r . $a[$i]; $d = 0;
        while (__pg_x128_cmpm($r, $b) >= 0) { $r = __pg_x128_subm($r, $b); $d++; }
        $q .= $d;
    }
    $q = ltrim($q, '0');
    return [$q === '' ? '0' : $q, $r];
}
function __pg_x128_div($a, $b) {
    if ($b === 0) { throw new \DivisionByZeroError("Division by zero"); }
    if (is_int($a) && is_int($b) && !($b === -1 && $a === PHP_INT_MIN)) { return intdiv($a, $b); }
    [$na, $ma] = __pg_x128_split($a); [$nb, $mb] = __pg_x128_split($b);
    return __pg_x128_make($na !== $nb, __pg_x128_divm($ma, $mb)[0]);
}
function __pg_x128_rem($a, $b) {
    if ($b === 0) { throw new \DivisionByZeroError("Modulo by zero"); }
    if (is_int($a) && is_int($b)) { return $b === -1 ? 0 : $a % $b; }
    [$na, $ma] = __pg_x128_split($a); [, $mb] = __pg_x128_split($b);
    return __pg_x128_make($na, __pg_x128_divm($ma, $mb)[1]);
}
function __pg_x128_cmp($a, $b) {
    if (is_int($a) && is_int($b)) { return $a <=> $b; }
    [$na, $ma] = __pg_x128_split($a); [$nb, $mb] = __pg_x128_split($b);
    if ($na !== $nb) { return $na ? -1 : 1; }
    return $na ? __pg_x128_cmpm($mb, $ma) : __pg_x128_cmpm($ma, $mb);
}
"""


def value(rng):
    k = rng.randrange(6)
    if k == 0:
        return rng.randint(-20, 20)
    if k == 1:
        return rng.choice([-1, 1]) * (I64 + rng.randint(-2, 2))
    if k == 2:
        return rng.choice([-1, 1]) * (MAX - rng.randrange(3))
    return rng.choice([-1, 1]) * rng.getrandbits(rng.randint(1, 127))


def checked(v):
    return str(v) if abs(v) <= MAX else "overflow"


def quotient(a, b):
    q = abs(a) // abs(b)
    return -q if (a < 0) != (b < 0) else q


rng = random.Random(128)
pairs = [(value(rng), value(rng)) for _ in range(4000)]
want = []
for a, b in pairs:
    row = [checked(a + b), checked(a - b), checked(a * b)]
    row += ["zero", "zero"] if b == 0 else [checked(quotient(a, b)), checked(a - b * quotient(a, b))]
    want.append(" ".join(row + [str((a > b) - (a < b)), checked(-a)]))


def lit(v):
    return str(v) if -I64 < v < I64 else ("PHP_INT_MIN" if v == -I64 else f"'{v}'")


rows = ",\n".join(f"[{lit(a)}, {lit(b)}]" for a, b in pairs)
script = HELPERS + "function one($f, $a, $b) { try { $r = $f($a, $b); if (is_string($r) && is_int($r + 0)) { return 'not canonical'; } return (string)$r; }\n" \
    "  catch (\\DivisionByZeroError $e) { return 'zero'; } catch (\\Exception $e) { return 'overflow'; } }\n" \
    f"foreach ([{rows}] as [$a, $b]) {{\n  $o = [];\n" \
    "  foreach (['add', 'sub', 'mul', 'div', 'rem', 'cmp'] as $f) { $o[] = one('__pg_x128_' . $f, $a, $b); }\n" \
    "  $o[] = one(fn($x, $y) => __pg_x128_neg($x), $a, $b);\n  echo implode(' ', $o), \"\\n\";\n}\n" \
    "$t = hrtime(true); $s = 0; for ($i = 0; $i < 1000000; $i++) { $s = __pg_x128_add($s, $i); } fprintf(STDERR, \"small add %.0f ns\\n\", (hrtime(true) - $t) / 1e6);\n" \
    "$t = hrtime(true); for ($i = 0; $i < 20000; $i++) { $s = __pg_x128_mul('12345678901234567890', $i + 9000000000000000); } fprintf(STDERR, \"large mul %.0f ns\\n\", (hrtime(true) - $t) / 2e4);\n" \
    "$t = hrtime(true); for ($i = 0; $i < 3000; $i++) { $s = __pg_x128_div('170141183460469231731687303715884105727', $i + 9000000000000000); } fprintf(STDERR, \"large div %.0f ns\\n\", (hrtime(true) - $t) / 3e3);\n"
path = os.path.join(work, "i128.php")
with open(path, "w", newline="\n") as f:
    f.write(script)
r = subprocess.run(["php", path], capture_output=True, text=True)
got = r.stdout.split("\n")[:-1]
bad = [i for i, w in enumerate(want) if i >= len(got) or got[i] != w]
print(f"php: {len(want)} pairs x 7 operations, {len(bad)} rows wrong, exit {r.returncode}")
for i in bad[:3]:
    print("  ", pairs[i], "want", want[i], "got", got[i] if i < len(got) else None)
print(r.stderr.strip()[:400])
