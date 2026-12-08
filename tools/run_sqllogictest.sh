#!/usr/bin/env bash
# Runs every .test file in each sub-folder of the suite and prints one total per folder.
# usage: bash tools/run_sqllogictest.sh build/tinyquery-cli sqllogictest/test
set -uo pipefail
cli="$1"
root="$2"
cd "$root"
for d in evidence index/between index/in index/orderby index/orderby_nosort index/commute index/delete index/random index/view \
         random/groupby random/select random/aggregates random/expr select1.test select2.test select3.test select4.test select5.test; do
  files=$(find "$d" -name "*.test" | sort)
  echo "$d: $($cli slt $files 2>&1 | grep '^TOTAL')"
done
