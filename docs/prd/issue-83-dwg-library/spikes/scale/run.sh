#!/bin/bash
# usage: run.sh N TARGET TOPS
#   Generates the N-module project with TOPS top modules (gen.ps1), then times one cold
#   `polyglot build --only TARGET` and one no-change rebuild. Appends one line per build to res.txt:
#   N=<n> target=<t> tops=<k> phase=<cold|rebuild> rc=<rc> ms=<wall ms> rss_kb=<max RSS> files=<emitted>
# EXE (the CLI) defaults to the local Debug build; TIMEOUT (seconds) to 1500. A run killed by the
# timeout reports rc=124, and its rebuild is skipped.
N=$1; TARGET=${2:-typescript}; TOPS=${3:-1}
here="$(cd "$(dirname "$0")" && pwd)"
EXE=${EXE:-/c/Repos/MintPlayer.Polyglot/x64/Debug/MintPlayer.Polyglot.Cli.exe}
TIMEOUT=${TIMEOUT:-1500}
proj="$here/p${N}t${TOPS}"
pwsh -NoProfile -File "$here/gen.ps1" -N "$N" -Out "$proj" -Tops "$TOPS" > "$here/g${N}t${TOPS}.log" 2>&1
cd "$proj" || exit 1
lines=$(cat src/*.pg | wc -l)
rm -rf out
for phase in cold rebuild; do
  if [ "$phase" = rebuild ] && [ "${rc:-0}" = 124 ]; then
    echo "N=$N target=$TARGET tops=$TOPS phase=rebuild skipped (the cold build timed out)" >> "$here/res.txt"
    break
  fi
  log="$here/b${N}-${TARGET}-t${TOPS}-${phase}.log"
  s=$(date +%s%N)
  /usr/bin/time -f "%M" -o "$here/rss.tmp" timeout "$TIMEOUT" "$EXE" build src/*.pg --out out --root . --only "$TARGET" > "$log" 2>&1
  rc=$?; e=$(date +%s%N)
  rss=$(tail -1 "$here/rss.tmp" 2>/dev/null)
  files=$(find out -type f 2>/dev/null | wc -l)
  echo "N=$N target=$TARGET tops=$TOPS phase=$phase rc=$rc ms=$(( (e - s) / 1000000 )) rss_kb=$rss files=$files lines=$lines" >> "$here/res.txt"
done
