"""The expected output of tests/conformance/programs/i128_checked.pg, from Python's unbounded integers.

Usage: python i128_expected.py > ../../../../tests/conformance/programs/i128_checked.expected
"""
import sys

M = 2**127 - 1
OVER = "Arithmetic operation resulted in an overflow."
out = []


def quo(a, b):
    q = abs(a) // abs(b)
    return -q if (a < 0) != (b < 0) else q


def rem(a, b):
    return a - b * quo(a, b)


def low(x, bits, signed=True):
    v = x & (2**bits - 1)
    return v - 2**bits if signed and v >= 2 ** (bits - 1) else v


def attempt(what, v):
    out.append(f"{what} = {v}" if abs(v) <= M else f"{what} threw: {OVER}")


def b(*xs):
    out.append(" ".join(x if isinstance(x, str) else str(x).lower() if isinstance(x, bool) else str(x) for x in xs))


def number(x):
    """ECMAScript's text of a float this large or integral."""
    r = repr(x)
    if "e" in r:
        m, e = r.split("e")
        if int(e) >= 21:
            return f"{m[:-2] if m.endswith('.0') else m}e+{int(e)}"
    return str(int(float(r)))


big, small, high = 2**63 - 1, -(2**63), 2**64 - 1
out += [M, -M, 5, -(2**63), 2**63, 2**64, 2**64 - 1, 2**64]
out += [big * big, small * small, small * big, -12]
out += [big + 1, high + 1, high + big, 7 - high, big * high]
p, d = 10**38, 12345678901234567890
out += [p, quo(p, 7), rem(p, 7), quo(-p, 7), rem(-p, 7), quo(p, d), rem(p, d), quo(-p, -d), 0, 7, quo(M, 9999999), rem(M, 9999999)]
for what, v in [("max - 1 + 1", M), ("max + 1", M + 1), ("min - 1", -M - 1), ("-max", -M), ("min + max", 0), ("max * 2", 2 * M),
                ("max * -1", -M), ("2^64 * 2^63", 2**127), ("2^126 + (2^126 - 1)", M)]:
    attempt(what, v)
b(True, True, False, True, False, True)
b(True, True, True, False)
b(True, True, True)
over, mixed = 2**63, 2**100 + 0x89ABCDEF01234567
out += [low(mixed, 64), low(-mixed, 64), low(mixed, 32), low(mixed, 32, False), low(mixed, 8, False), low(-mixed, 16), low(over, 64)]
b(True)
out += [number(float(M)), number(float(mixed)), -7, 7000, OVER, int(1e30), -2, 2**63]
attempt("from 2^127", 2**127)
out.append(f"from NaN threw: {OVER}")
b(True)
out += [12, 0, 2**63]
b(True)
b(True)
out.append("parse threw: i128.parse: '1e3' is not a valid i128")
out.append(3 * big)
b(True)
b(False)
b(2, "again", "five", "-")
b(-1, True, M, -1)
out.append(f"sum threw: {OVER}")
b(0, over)
sys.stdout.reconfigure(newline="\n")
print("\n".join(str(x) for x in out))
