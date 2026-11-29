# S8: rewrite the probes with `extern` so the literals are emitted (an unused internal-linkage const is
# discarded, which hides C1091). usage: python -I s8ext.py <gendir>
import os, sys
g = sys.argv[1]
for n in ['cpp_a', 'cpp_b', 'cpp_c', 'cpp_d', 'cpp_e']:
    s = open(os.path.join(g, n + '.cpp')).read()
    s = s.replace('const char* const ', 'extern const char* const ').replace('const int ', 'extern const int ')
    s = s.replace('const unsigned char ', 'extern const unsigned char ').replace('const unsigned kCp', 'extern const unsigned kCp')
    open(os.path.join(g, n + 'x.cpp'), 'w').write(s)
print('ok')
