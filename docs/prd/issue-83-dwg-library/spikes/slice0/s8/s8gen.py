# S8: generate the literal-limit probes from the packed blobs.
#   cpp_a.cpp  one raw string literal holding the whole cp950 page module (~76 KB)      -> C2026 expected
#   cpp_b.cpp  the same as adjacent raw-literal pieces of <= 16,000 chars (concatenated) -> C1091 expected
#   cpp_c.cpp  separate pieces in an array, joined at startup (no concatenation)        -> should compile
#   cpp_d.cpp  style C for ALL 41 pages in one TU (~370 KB of literals)                  -> should compile
#   cpp_e.cpp  cp950 as a char[] initializer of byte values                              -> should compile
#   s8str.pg   a .pg page-module stand-in holding the cp950 blob as ONE string literal  -> run on 4 targets
# usage: python -I s8gen.py <packeddir> <outdir>
import os, sys
pk, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
blob950 = open(os.path.join(pk, '950.b64')).read()
pages = sorted(f[:-4] for f in os.listdir(pk) if f.endswith('.b64'))

def module(cp, blob):
    return f'// std.encoding.cp{cp} (generated)\nimport {{ Encoding }} from "std.encoding"\nlet TABLE: string = "{blob}"\n'

def pieces(s, n=16000): return [s[i:i + n] for i in range(0, len(s), n)]

src950 = module(950, blob950)
open(os.path.join(out, 'cpp_a.cpp'), 'w').write(f'const char* const kCp950 = R"PG({src950})PG";\n')
open(os.path.join(out, 'cpp_b.cpp'), 'w').write(
    'const char* const kCp950 =\n' + '\n'.join(f'R"PG({p})PG"' for p in pieces(src950)) + ';\n')
def arr(name, s):
    ps = pieces(s)
    return (f'const char* const {name}[] = {{\n' + ',\n'.join(f'R"PG({p})PG"' for p in ps) + f'\n}};\n'
            f'const int {name}_n = {len(ps)};\n')
open(os.path.join(out, 'cpp_c.cpp'), 'w').write(arr('kCp950', src950))
with open(os.path.join(out, 'cpp_d.cpp'), 'w') as f:
    for cp in pages: f.write(arr(f'kCp{cp}', module(cp, open(os.path.join(pk, f'{cp}.b64')).read())))
with open(os.path.join(out, 'cpp_e.cpp'), 'w') as f:
    f.write('const unsigned char kCp950[] = {\n')
    bs = src950.encode()
    for i in range(0, len(bs), 32): f.write(','.join(str(b) for b in bs[i:i + 32]) + ',\n')
    f.write('};\nconst unsigned kCp950_n = sizeof(kCp950);\n')
with open(os.path.join(out, 's8str.pg'), 'w') as f:
    f.write('// S8: a 76 KB string literal through the lexer, every emitter and every target toolchain.\n'
            'import "std.strings"\n'
            f'let TABLE: string = "{blob950}"\n'
            'fn main() {\n'
            '  print(TABLE.length)\n'
            '  print(TABLE.substring(0, 12))\n'
            '  print(TABLE.substring(TABLE.length - 12, TABLE.length))\n'
            '}\n')
print('cp950 module source:', len(src950), 'chars; blob', len(blob950), '; pages', len(pages))
print('first12', blob950[:12], 'last12', blob950[-12:])
for n in ['cpp_a.cpp', 'cpp_b.cpp', 'cpp_c.cpp', 'cpp_d.cpp', 'cpp_e.cpp', 's8str.pg']:
    print(n, os.path.getsize(os.path.join(out, n)), 'bytes')
