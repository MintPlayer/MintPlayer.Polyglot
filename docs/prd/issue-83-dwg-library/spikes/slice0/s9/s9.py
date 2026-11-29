# S9: diff ACadSharp's hand-written Windows-1252 table (CSUtilities TextEncoding.Windows1252.cs) against
# .NET 10's cp1252 decode dump (dec1252.tsv) and its encode dump (enc1252.tsv), and model ACadSharp's
# encoder (GetBytes): index < 256 -> _bytes[index]; else the reverse map of chars > U+00FF; else '?'.
# usage: python -I s9.py <Windows1252.cs> <dec1252.tsv> <enc1252.tsv>
import re, sys

src = open(sys.argv[1], encoding='utf-8-sig').read().splitlines()
ESC = {'a': 7, 'b': 8, 't': 9, 'n': 10, 'v': 11, 'f': 12, 'r': 13, '0': 0, "'": 39, '"': 34, '\\': 92}

def parse_char(tok):
    tok = tok.strip().rstrip(',')
    if tok == 'char.MinValue': return 0
    if tok == 'char.MaxValue': return 0xFFFF
    m = re.fullmatch(r"'(.*)'", tok)
    if not m: return None
    body = m.group(1)
    if body.startswith('\\'):
        e = body[1:]
        if e[0] in 'xu': return int(e[1:], 16)
        return ESC[e]
    assert len(body) == 1, tok
    return ord(body)

def parse_byte(tok):
    tok = tok.strip().rstrip(',')
    if tok == 'byte.MaxValue': return 255
    if tok == 'byte.MinValue': return 0
    m = re.fullmatch(r'\(byte\)\s*(\d+)', tok)
    return int(m.group(1)) if m else None

chars, byts, mode = [], [], None
for line in src:
    s = line.strip()
    if s.startswith('new char[256]'): mode = 'c'; continue
    if s.startswith('new byte[256]'): mode = 'b'; continue
    if mode == 'c':
        v = parse_char(s)
        if v is not None: chars.append(v)
    elif mode == 'b':
        v = parse_byte(s)
        if v is not None: byts.append(v)
print('parsed chars', len(chars), 'bytes', len(byts))
assert len(chars) == 256 and len(byts) == 256

dec = {}
for line in open(sys.argv[2], encoding='utf-8'):
    a, b = line.rstrip('\n').split('\t')[:2]
    dec[int(a, 16)] = int(b, 16)
# enc1252.tsv columns: scalar, .NET default (best-fit) bytes, replacement-fallback ('?') bytes
COL = int(sys.argv[4]) if len(sys.argv) > 4 else 1
print('comparing the encoder against enc column', COL, '(1 = best-fit default, 2 = ? replacement)')
enc = {}
for line in open(sys.argv[3], encoding='utf-8'):
    parts = line.rstrip('\n').split('\t')
    if parts[0].startswith('S:'): continue  # supplementary-plane rows (surrogate pairs): out of scope here
    enc[int(parts[0], 16)] = parts[COL]

ddiff = [(b, chars[b], dec.get(b)) for b in range(256) if chars[b] != dec.get(b)]
print('decode differences (byte: ACadSharp vs .NET):', len(ddiff))
for b, a, n in ddiff: print('  %02X: U+%04X vs U+%04X' % (b, a, n))

# ACadSharp's encoder, modelled exactly (note: the reverse map loop runs i < 255, so byte 0xFF is never added,
# and only chars > U+00FF enter it).
rel = {}
for i in range(255):
    if chars[i] > 0xFF: rel[chars[i]] = i
def acad_enc(cp):
    if cp < 256: return byts[cp]
    return rel.get(cp, 63)
edu = [cp for cp in range(0x10000) if not (0xD800 <= cp <= 0xDFFF)]
ediff = []
for cp in edu:
    a = acad_enc(cp)
    n = enc.get(cp)
    nb = int(n, 16) if n and len(n) == 2 else None
    if nb is None or a != nb: ediff.append((cp, a, n))
print('encode differences over the BMP (scalar: ACadSharp byte vs .NET bytes):', len(ediff))
c1 = [x for x in ediff if x[0] < 256]
print('  of which scalars < U+0100:', len(c1))
for cp, a, n in c1[:40]: print('   U+%04X: %02X vs %s' % (cp, a, n))
bestfit = [x for x in ediff if x[0] >= 256 and x[1] == 63 and x[2] not in ('3F', None)]
print('  .NET best-fit maps it, ACadSharp writes ?:', len(bestfit), ' e.g.',
      ', '.join('U+%04X->%s' % (cp, n) for cp, a, n in bestfit[:8]))
other = [x for x in ediff if x[0] >= 256 and x not in bestfit]
print('  other differences >= U+0100:', len(other))
for cp, a, n in other[:20]: print('   U+%04X: %02X vs %s' % (cp, a, n))
