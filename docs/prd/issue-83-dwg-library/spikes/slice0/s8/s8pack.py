# S8: packed size per code page for the std.encoding tables (PRD §3.2, D6).
# What a page module needs at run time:
#   decode: 256 single-byte units, plus for a DBCS page the lead x trail units (0x81..0xFE x 0x00..0xFF);
#   encode: the inverse of decode (built at load time) + EXCEPTIONS where .NET's exact ('?'-replacement)
#           encode differs from that inverse, + the BEST-FIT extras (default encode != replacement encode).
# Formats compared, each then base64'd into a .pg string literal:
#   raw   : every decode unit as u16 (2 bytes)
#   delta : the decode units as runs (zigzag varint delta to the previous unit, varint run length of +1 steps)
#   extras: best-fit and exception lists as (varint scalar delta, byte count, bytes)
# usage: python -I s8pack.py <dumpdir> <pages...>   -> table on stdout; writes <dumpdir>/../packed/<cp>.b64
import base64, os, sys, zlib

def varint(n, out):
    while True:
        b = n & 0x7F; n >>= 7
        if n: out.append(b | 0x80)
        else: out.append(b); return

def zz(n): return (n << 1) if n >= 0 else ((-n << 1) - 1)

def load(dumpdir, cp):
    dec = []
    for line in open(os.path.join(dumpdir, f'dec{cp}.tsv'), encoding='utf-8'):
        k, v = line.rstrip('\n').split('\t')
        units = [int(x, 16) for x in v.split()] if v else []
        dec.append((k, units))
    enc = []
    for line in open(os.path.join(dumpdir, f'enc{cp}.tsv'), encoding='utf-8'):
        s, a, r = line.rstrip('\n').split('\t')
        enc.append((int(s, 16), a, r))
    return dec, enc

def pack(dec, enc):
    # Keep only real lead rows: a row in which every "pair" decodes as two single bytes is not a lead
    # (932's A0-DF half-width katakana and FD-FE, Johab's 81-83).
    single = {int(k, 16): u for k, u in dec[:256]}
    rows = {}
    for k, u in dec[256:]:
        rows.setdefault(k[:2], []).append((k, u))
    keep = dec[:256]; leads = 0
    for lead, row in rows.items():
        if all(u == single[int(lead, 16)] + single[int(k[2:], 16)] for k, u in row): continue
        keep += row; leads += 1
    dec = keep
    multi = sum(1 for _, u in dec if len(u) != 1)
    units = [u[0] if len(u) == 1 else 0xFFFF for _, u in dec]
    raw = bytearray()
    for u in units: raw += bytes((u & 0xFF, u >> 8))
    delta = bytearray(); prev = -1; i = 0
    while i < len(units):
        j = i
        while j + 1 < len(units) and units[j + 1] == units[j] + 1: j += 1
        varint(zz(units[i] - prev - 1), delta); varint(j - i, delta)
        prev = units[j]; i = j + 1
    # inverse of decode, first occurrence wins (single bytes first, then pairs in order)
    inv = {}
    for k, u in dec:
        if len(u) == 1 and u[0] not in inv: inv[u[0]] = k
    exc, bf = bytearray(), bytearray(); nexc = nbf = 0; pe = pb = 0
    for s, a, r in enc:
        exact = r if r != '3F' or s == 0x3F else None
        if exact is not None and inv.get(s) != exact:
            varint(s - pe, exc); pe = s; bb = bytes.fromhex(exact); exc.append(len(bb)); exc += bb; nexc += 1
        if a != r:
            varint(s - pb, bf); pb = s; bb = bytes.fromhex(a); bf.append(len(bb)); bf += bb; nbf += 1
    return dict(entries=len(units), multi=multi, raw=len(raw), delta=len(delta), exc=nexc, excB=len(exc),
                bf=nbf, bfB=len(bf), blob=bytes(delta) + bytes(exc) + bytes(bf),
                rawz=len(zlib.compress(bytes(raw), 9)))

b64 = lambda n: (n + 2) // 3 * 4
dumpdir = sys.argv[1]
outdir = os.path.join(dumpdir, '..', 'packed'); os.makedirs(outdir, exist_ok=True)
hdr = ['cp', 'entries', 'multiUnit', 'raw.b64', 'delta.b64', 'exceptions', 'bestfit', 'extras.b64', 'TOTAL.b64', '(raw zlib)']
print('\t'.join(hdr))
tot = 0; mx = (0, None)
for cp in sys.argv[2:]:
    dec, enc = load(dumpdir, cp)
    p = pack(dec, enc)
    total = b64(len(p['blob']))
    tot += total
    if total > mx[0]: mx = (total, cp)
    open(os.path.join(outdir, f'{cp}.b64'), 'w').write(base64.b64encode(p['blob']).decode())
    print('\t'.join(str(x) for x in [cp, p['entries'], p['multi'], b64(p['raw']), b64(p['delta']), p['exc'], p['bf'],
                                      b64(p['excB'] + p['bfB']), total, p['rawz']]))
print(f'ALL\t\t\t\t\t\t\t\t{tot}\t(largest: cp{mx[1]} = {mx[0]} chars)')
