"""Red/green for the P46 conformance programs, with any CLI folder (the released one, or one with patched plugins).

Usage: python redgreen.py <cli dir> <repo> <work dir>
Runs each program on the four targets and compares with its .expected; prints one row per program and target.
"""
import pathlib, re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

cli, repo, work = (pathlib.Path(a).resolve() for a in sys.argv[1:4])
progs = repo / "tests/conformance/programs"
names = ["math_generic", "match_builds_union"]
CSPROJ = ('<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><OutputType>Exe</OutputType>'
          '<TargetFramework>net10.0</TargetFramework></PropertyGroup></Project>')


def run(cmd, cwd):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return r.returncode, r.stdout.replace("\r\n", "\n").strip(), r.stderr


def one(job):
    name, target = job
    d = work / f"{name}-{target}"
    shutil.rmtree(d, ignore_errors=True)
    out = d / name
    out.mkdir(parents=True)
    rc, so, se = run([str(cli / "polyglot.exe"), "build", str(progs / f"{name}.pg"), "--lib", "io",
                      "--target", target, "--out", str(out)], d)
    if rc:
        return name, target, "does not transpile: " + (so + se).strip().splitlines()[-1]
    if target == "csharp":
        (out / "p.csproj").write_text(CSPROJ)
        rc, so, se = run(["dotnet", "run"], out)
        errors = sorted(set(re.findall(r"error (CS\d+)", so)))
        if errors:
            return name, target, "does not compile: " + ", ".join(errors)
    elif target == "typescript":
        for f in out.glob("*.ts"):
            f.write_text(re.sub(r'from "(\./[^"]+)"', r'from "\1.ts"', f.read_text(encoding="utf-8")), encoding="utf-8")
        rc, so, se = run(["node", "--experimental-strip-types", f"{name}.ts"], out)
    elif target == "python":
        rc, so, se = run([sys.executable, "-X", "utf8", "-m", f"{name}.{name}"], d)
    else:
        rc, so, se = run(["php", f"{name}.php"], out)
    want = (progs / f"{name}.expected").read_text(encoding="utf-8").strip().split("\n")
    got = so.split("\n")
    if got == want:
        return name, target, "green"
    diff = [f"line {i + 1}: {g!r}, want {w!r}" for i, (g, w) in enumerate(zip(got, want)) if g != w]
    crash = next((l for l in reversed((se or "").strip().splitlines()) if "Error" in l), "") if rc else ""
    return name, target, f"RED {len(got)}/{len(want)} lines; {'; '.join(diff[:4])} {crash}"


with ThreadPoolExecutor(4) as ex:
    for name, target, verdict in ex.map(one, [(n, t) for n in names for t in ("csharp", "typescript", "python", "php")]):
        print(f"{name:20} {target:11} {verdict}")
