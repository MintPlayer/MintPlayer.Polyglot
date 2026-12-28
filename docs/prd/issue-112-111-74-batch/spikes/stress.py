"""Spikes S1/S2: mulDivRound, allocate and compareProducts on random i64 values against an exact reference.

Usage: python stress.py gen  <dir>          write <dir>/stress.pg (needs ./polyfill's modules beside it)
       python stress.py check <file>...     compare each target's stdout with the reference
The reference is Python's unbounded int, so it shares no code with the .pg algorithm. The seed is fixed.
"""
import random
import sys

MAX = 2**63 - 1
MODES = ["HalfEven", "HalfAwayFromZero", "TowardZero", "AwayFromZero"]
COUNT = 2500


def value(rng):
    kind = rng.randrange(5)
    if kind == 0:
        return rng.randint(-20, 20)
    if kind == 1:
        return rng.choice([-1, 1]) * (MAX - rng.randrange(4))
    return rng.choice([-1, 1]) * rng.getrandbits(rng.randint(1, 63))


def cases():
    rng = random.Random(112111)
    div = [(value(rng), value(rng), value(rng)) for _ in range(COUNT)]
    # Exact ties: a * n / d = k + 1/2 with a product that may pass 2^63.
    for _ in range(300):
        d = 2 * rng.randint(1, 2**61)
        div.append((d // 2, 2 * rng.randint(0, 2**31) + 1, d))
    cmp4 = [(value(rng), value(rng), value(rng), value(rng)) for _ in range(COUNT)]
    for _ in range(500):  # near-equal products
        a, b = rng.getrandbits(62) + 1, rng.getrandbits(62) + 1
        cmp4.append((a, b, a + rng.randint(-1, 1), b + rng.randint(-1, 1)))
    alloc = []
    for _ in range(400):
        weights = [abs(value(rng)) >> 6 for _ in range(rng.randint(1, 12))]
        alloc.append((value(rng), weights))
    return div, cmp4, alloc


def rounded(p, d, mode):
    neg = (p < 0) != (d < 0)
    q, r = divmod(abs(p), abs(d))
    d = abs(d)
    up = {"TowardZero": False, "AwayFromZero": r > 0, "HalfAwayFromZero": 2 * r >= d,
          "HalfEven": 2 * r > d or (2 * r == d and q % 2 == 1)}[mode]
    m = q + (1 if up else 0)
    return "error" if m > MAX else str(-m if neg else m)


def reference():
    div, cmp4, alloc = cases()
    out = []
    for a, n, d in div:
        out.append(" ".join("error" if d == 0 else rounded(a * n, d, m) for m in MODES))
    for a, b, c, d in cmp4:
        x = a * b - c * d
        out.append(str((x > 0) - (x < 0)))
    for total, weights in alloc:
        s = sum(weights)
        if s == 0 or s > MAX:
            out.append("error")
            continue
        t = abs(total)
        parts = [t * w // s for w in weights]
        order = sorted(range(len(weights)), key=lambda i: (-(t * weights[i] % s), i))
        for i in order[:t - sum(parts)]:
            parts[i] += 1
        assert sum(parts) == t
        out.append(" ".join(str(-p if total < 0 else p) for p in parts))
    return out


def generate(folder):
    div, cmp4, alloc = cases()

    def flat(rows):
        return "[" + ", ".join(f"{v}i64" for row in rows for v in row) + "]"

    calls = " ".join(f"${{one(() => mulDivRound(a, n, d, Rounding.{m}))}}" for m in MODES)
    src = f'''import {{ List }} from "std.collections"
import {{ Rounding, mulDivRound, allocate }} from "./money"
import {{ compareProducts }} from "./mathx"

fn one(f: () => i64): string {{
  try {{
    return "${{f()}}"
  }} catch (e: Error) {{
    return "error"
  }}
}}

fn many(f: () => List<i64>): string {{
  try {{
    var s = ""
    for p in f() {{
      s = if s == "" {{ "${{p}}" }} else {{ "${{s}} ${{p}}" }}
    }}
    return s
  }} catch (e: Error) {{
    return "error"
  }}
}}

fn main() {{
  let div: List<i64> = {flat(div)}
  for i in 0..{len(div)} {{
    let a = div[i * 3]
    let n = div[i * 3 + 1]
    let d = div[i * 3 + 2]
    print("{calls}")
  }}
  let cmp: List<i64> = {flat(cmp4)}
  for i in 0..{len(cmp4)} {{
    print(compareProducts(cmp[i * 4], cmp[i * 4 + 1], cmp[i * 4 + 2], cmp[i * 4 + 3]))
  }}
'''
    for total, weights in alloc:
        src += f"  print(many(() => allocate({total}i64, [{', '.join(f'{w}i64' for w in weights)}])))\n"
    with open(f"{folder}/stress.pg", "w", newline="\n") as f:
        f.write(src + "}\n")


if sys.argv[1] == "gen":
    generate(sys.argv[2])
else:
    want = reference()
    for path in sys.argv[2:]:
        got = open(path, encoding="utf-8").read().split("\n")
        got = [g.rstrip("\r") for g in got][:len(want)] if len(got) >= len(want) else got
        bad = [i for i, w in enumerate(want) if i >= len(got) or got[i] != w]
        first = "" if not bad else f"; line {bad[0] + 1}: want {want[bad[0]]}, got {got[bad[0]] if bad[0] < len(got) else None}"
        print(f"{path}: {len(want)} lines, {len(bad)} wrong{first}")
