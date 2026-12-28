#!/bin/bash
# Spike: count the instructions of one cold scale build with cachegrind (no cache simulation).
# Usage: count.sh <scratch dir> <target> <run tag> <n-t> [<n-t> ...]     (runs the cases three at a time)
S=$1; T=$2; TAG=$3; shift 3
W=$HOME/pg-instr
mkdir -p "$W"
if [ ! -x "$W/vg/usr/bin/valgrind" ]; then dpkg -x "$HOME"/valgrind_*.deb "$W/vg"; fi
if [ ! -x "$W/cli/polyglot" ]; then mkdir -p "$W/cli"; tar xzf "$S/cli/linux/polyglot-linux-x64.tar.gz" -C "$W/cli"; fi
CLI=$(find "$W/cli" -name polyglot -type f | head -1)
export VALGRIND_LIB=$W/vg/usr/libexec/valgrind
one() {
  c=$1; p=$W/$c-$T-$TAG; rm -rf "$p"; cp -r "$S/instr/$c" "$p"; cd "$p"
  a=$(date +%s.%N); "$CLI" build src/*.pg --out out --root . --only "$T" > plain.log 2>&1; r1=$?; b=$(date +%s.%N)
  rm -rf out
  "$W/vg/usr/bin/valgrind" --tool=cachegrind --cache-sim=no --cachegrind-out-file=/dev/null \
    "$CLI" build src/*.pg --out out --root . --only "$T" > vg.log 2>&1; r2=$?; d=$(date +%s.%N)
  i=$(grep -E 'I +refs' vg.log | grep -oE '[0-9,]+$' | tr -d ,)
  echo "$T $c $TAG plain=$(echo "$b - $a" | bc)s rc=$r1 vg=$(echo "$d - $b" | bc)s rc=$r2 instr=$i"
}
export -f one; export S T TAG W CLI
printf '%s\n' "$@" | xargs -P 3 -I{} bash -c 'one {}'
