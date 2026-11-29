#!/bin/bash
# usage: startup.sh   (S11) -- the CLI's fixed cost: `--version`, a one-module build and a ten-module build,
# per target, REPS runs each (default 7). Appends one line per run to startup.txt:
#   case=<version|one|ten> target=<t> rep=<i> rc=<rc> ms=<wall ms> rss_kb=<max RSS>
# EXE as in run.sh.
here="$(cd "$(dirname "$0")" && pwd)"
EXE=${EXE:-/c/Repos/MintPlayer.Polyglot/x64/Debug/MintPlayer.Polyglot.Cli.exe}
REPS=${REPS:-7}
out="$here/startup.txt"

one="$here/s11-one"
rm -rf "$one"; mkdir -p "$one/src"
printf '{ "targets": ["typescript", "csharp"] }\n' > "$one/pgconfig.json"
printf 'fn one(x: i32): i32 {\n  return x + 1\n}\n' > "$one/src/one.pg"
pwsh -NoProfile -File "$here/gen.ps1" -N 10 -Out "$here/s11-ten" -Tops 1 > "$here/g-s11.log" 2>&1

timed() { # case target cmd...
  local c=$1 t=$2; shift 2
  for i in $(seq 1 "$REPS"); do
    local s e rc rss
    s=$(date +%s%N)
    /usr/bin/time -f "%M" -o "$here/rss.tmp" "$@" > "$here/s11-last.log" 2>&1
    rc=$?; e=$(date +%s%N)
    rss=$(tail -1 "$here/rss.tmp" 2>/dev/null)
    echo "case=$c target=$t rep=$i rc=$rc ms=$(( (e - s) / 1000000 )) rss_kb=$rss" >> "$out"
  done
}

timed version - "$EXE" --version
for t in typescript csharp; do
  (cd "$one" && rm -rf out && timed one "$t" "$EXE" build src/one.pg --out out --root . --only "$t")
  (cd "$here/s11-ten" && rm -rf out && timed ten "$t" "$EXE" build src/*.pg --out out --root . --only "$t")
done
