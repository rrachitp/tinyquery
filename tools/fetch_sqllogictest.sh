#!/usr/bin/env bash
# Downloads SQLite's full sqllogictest suite (about 1 GB, from the GitHub mirror) into ./sqllogictest
set -euo pipefail
dest="${1:-sqllogictest}"
[ -d "$dest" ] && { echo "$dest already exists"; exit 0; }
git clone --depth 1 https://github.com/gregrahn/sqllogictest.git "$dest"
echo "Done. Run: bash tools/run_sqllogictest.sh build/tinyquery-cli $dest/test"
