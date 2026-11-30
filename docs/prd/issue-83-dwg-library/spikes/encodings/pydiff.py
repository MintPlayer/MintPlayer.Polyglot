import sys, codecs
pages = [874,932,936,949,950,1250,1251,1252,1253,1254,1255,1256,1257,1258]
def cps(s): return ' '.join('%04X' % ord(c) for c in s)
for p in pages:
    codec = 'cp%d' % p
    # decode: python errors=replace vs .NET dump
    sd = pd = tot = 0; ex = []
    for ln in open('dump/dec%d.tsv' % p, encoding='utf8'):
        hexs, net = ln.rstrip('\r\n').split('\t')
        b = bytes.fromhex(hexs)
        py = cps(b.decode(codec, errors='replace'))
        tot += 1
        if py != net:
            if len(b) == 2: pd += 1
            else: sd += 1
            if len(ex) < 4: ex.append('%s .NET=%s py=%s' % (hexs, net, py))
    # encode: python replace ('?') vs .NET ReplacementFallback column; and vs .NET default column
    e_repl = e_def = n = bf = 0; eex = []
    for ln in open('dump/enc%d.tsv' % p, encoding='utf8'):
        k, d, r = ln.rstrip('\r\n').split('\t')
        if k.startswith('S:'): continue
        c = int(k, 16); n += 1
        py = chr(c).encode(codec, errors='replace').hex().upper()
        if py != r: e_repl += 1; len(eex) < 3 and eex.append('U+%s .NET?=%s py=%s' % (k, r, py))
        if py != d: e_def += 1
        if d != r: bf += 1
    print('cp%d decode: single %d diffs, pair %d diffs of %d | encode(BMP): py vs .NET-replacement diffs=%d, py vs .NET-default(bestfit) diffs=%d, bestfit-only chars=%d' % (p, sd, pd, tot, e_repl, e_def, bf))
    for e in ex: print('    dec ' + e)
    for e in eex: print('    enc ' + e)
