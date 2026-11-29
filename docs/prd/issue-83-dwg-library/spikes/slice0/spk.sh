#!/usr/bin/env bash
# Slice-0 spike runner: transpile one .pg with an already-built CLI, then run the output per target.
# usage: spk.sh <dir> <entry.pg> [targets...]   (default: csharp typescript python php)
# env:   POLYGLOT_CLI (default: the in-tree x64/Debug CLI), HEADN (lines of each run log to print, default 30)
# C# runs through csrun/csrun.csproj (net10.0, compiles every .cs in the output dir); TS through Node's type
# stripping after rewriting relative imports to `.ts`; Python with -I; PHP plainly.
HERE="$(cd "$(dirname "$0")" && pwd)"
CLI="${POLYGLOT_CLI:-$HERE/../../../../../x64/Debug/MintPlayer.Polyglot.Cli.exe}"
dir="$1"; pg="$2"; shift 2
targets="${*:-csharp typescript python php}"
cd "$dir" || exit 2
base="${pg%.pg}"
for t in $targets; do
  out="o_${t}_${base}"
  rm -rf "$out"
  "$CLI" build "$pg" --target "$t" --out "$out" --lib io >"build_${t}_${base}.log" 2>&1
  ec=$?
  echo "== $t: build exit $ec"
  if [ $ec -ne 0 ]; then head -12 "build_${t}_${base}.log"; continue; fi
  log="run_${t}_${base}.log"
  case $t in
    typescript)
      for f in "$out"/*.ts; do sed -i -E 's#from "(\./[^"]+)"#from "\1.ts"#' "$f"; done
      node "$out/$base.ts" > "$log" 2>&1 ;;
    python) python -I "$out/$base.py" > "$log" 2>&1 ;;
    php) php "$out/$base.php" > "$log" 2>&1 ;;
    csharp) dotnet run --project "$HERE/csrun" -c Release -p:SrcDir="$(cygpath -w "$PWD/$out")" > "$log" 2>&1 ;;
  esac
  echo "   run exit $?"
  head -${HEADN:-30} "$log"
done
