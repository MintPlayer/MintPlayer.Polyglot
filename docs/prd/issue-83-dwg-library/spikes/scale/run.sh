#!/bin/bash
# usage: run.sh N   -- generate, time one cold TS build (Debug CLI), then a no-change rebuild
N=$1; cd "$(dirname "$0")"
pwsh -NoProfile -File gen.ps1 -N $N -Out ./p$N > g$N.log 2>&1
cd p$N
EXE=${EXE:-/c/Repos/MintPlayer.Polyglot/x64/Debug/MintPlayer.Polyglot.Cli.exe}
s=$(date +%s%N); timeout 180 $EXE build src/*.pg --out out --root . --only typescript > ../b$N.log 2>&1; rc=$?; e=$(date +%s%N)
echo "N=$N cold rc=$rc secs=$(( (e - s) / 1000000 ))ms" > ../res$N.txt
cat src/*.pg | wc -l >> ../res$N.txt
s=$(date +%s%N); timeout 180 $EXE build src/*.pg --out out --root . --only typescript > ../b${N}b.log 2>&1; rc=$?; e=$(date +%s%N)
echo "N=$N rebuild rc=$rc secs=$(( (e - s) / 1000000 ))ms" >> ../res$N.txt
