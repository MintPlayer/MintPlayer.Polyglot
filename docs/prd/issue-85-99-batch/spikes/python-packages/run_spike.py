"""P43 spike S4 (D13, issue #85): does a relative-import package layout keep two Polyglot outputs apart in one
Python process, and how must an entry run?

Builds two throwaway output packages under ./work (out_a, out_b), shaped like D13's emitted output, then runs each
experiment in a fresh interpreter and prints one line per question. Usage: python run_spike.py
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.join(HERE, "work")


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def make_package(name, tag):
    root = os.path.join(WORK, name)
    write(os.path.join(root, "__init__.py"), "")
    write(os.path.join(root, "util.py"), f"def f():\n    return 'util-{tag}'\n")
    # A std file: same basename in both packages, different content (the latent #85 hazard).
    write(os.path.join(root, "__polyglot_std_strings.py"), f"VALUE = 'std-{tag}'\n")
    write(os.path.join(root, "io", "__init__.py"), "")
    write(os.path.join(root, "io", "reader.py"),
          "from ..util import f\nfrom ..__polyglot_std_strings import VALUE\n"
          "def read():\n    return 'reader(' + f() + ',' + VALUE + ')'\n"
          "if __name__ == '__main__':\n    print(read())\n")
    write(os.path.join(root, "io", "climb.py"), "from ...util import f\n")
    write(os.path.join(root, "main.py"),
          "from .util import f\nfrom .__polyglot_std_strings import VALUE\nfrom .io.reader import read\n"
          "def main():\n    return f() + ' ' + VALUE + ' ' + read()\n"
          "if __name__ == '__main__':\n    print(main())\n")


def run(args, cwd):
    p = subprocess.run([sys.executable] + args, cwd=cwd, capture_output=True, text=True)
    out = (p.stdout.strip() or p.stderr.strip().splitlines()[-1] if (p.stdout or p.stderr) else "")
    return p.returncode, out


def main():
    if os.path.isdir(WORK):
        shutil.rmtree(WORK)
    make_package("out_a", "a")
    make_package("out_b", "b")

    rc, out = run(["-c", "import out_a.main as a, out_b.main as b; print(a.main(), '||', b.main())"], WORK)
    print(f"Q1 both packages in one process: rc={rc}: {out}")

    rc, out = run(["-m", "out_a.main"], WORK)
    print(f"Q2 python -m out_a.main: rc={rc}: {out}")

    rc, out = run([os.path.join("out_a", "main.py")], WORK)
    print(f"Q3 python out_a/main.py (run as a file): rc={rc}: {out}")

    rc, out = run(["-m", "out_a.io.reader"], WORK)
    print(f"Q4 python -m out_a.io.reader (an entry deep in the tree, '..' imports): rc={rc}: {out}")

    rc, out = run(["-c", "import out_a.io.climb"], WORK)
    print(f"Q5 '...util' from out_a/io climbs above the top package: rc={rc}: {out}")

    # Q6: the consumer mounts the package under another name (vendoring): relative imports do not care.
    shutil.copytree(os.path.join(WORK, "out_a"), os.path.join(WORK, "vendor", "renamed"))
    write(os.path.join(WORK, "vendor", "__init__.py"), "")
    rc, out = run(["-c", "import vendor.renamed.main as m; print(m.main())"], WORK)
    print(f"Q6 the package vendored as vendor.renamed: rc={rc}: {out}")

    # Q7: two packages with the SAME top name on sys.path: Python binds the first; the second is unreachable.
    os.makedirs(os.path.join(WORK, "p1"), exist_ok=True)
    os.makedirs(os.path.join(WORK, "p2"), exist_ok=True)
    shutil.copytree(os.path.join(WORK, "out_a"), os.path.join(WORK, "p1", "out"))
    shutil.copytree(os.path.join(WORK, "out_b"), os.path.join(WORK, "p2", "out"))
    code = ("import sys; sys.path[:0] = ['p1', 'p2']; import out.main as m; print(m.main())")
    rc, out = run(["-c", code], WORK)
    print(f"Q7 two packages both named 'out' (p1 first on sys.path): rc={rc}: {out}")

    # Q8: a hyphenated directory cannot be a package name for -m.
    shutil.copytree(os.path.join(WORK, "out_a"), os.path.join(WORK, "out-py"))
    rc, out = run(["-m", "out-py.main"], WORK)
    print(f"Q8 python -m out-py.main (non-identifier directory): rc={rc}: {out}")


if __name__ == "__main__":
    main()
