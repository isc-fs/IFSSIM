#!/usr/bin/env bash
# Copy the vendored files from a checkout of isc-fs/IFS-DV-BENCHWEB and record its commit.
set -euo pipefail
src="${1:?usage: sync.sh <path to an IFS-DV-BENCHWEB checkout>}"
here="$(cd "$(dirname "$0")" && pwd)"
for f in __init__ client snapshot foxglove naming; do cp "$src/cli/ifsbench/$f.py" "$here/$f.py"; done
cp "$src/agent/ifs_runner/bundle.py" "$here/bundle.py"
cp "$src/cli/tests/name_cases.json" "$here/name_cases.json"
sha="$(git -C "$src" rev-parse HEAD)"
sed -i -E "s/commit \`[0-9a-f]{40}\`/commit \`$sha\`/" "$here/VENDORED.md"
echo "ifsbench vendored from $sha"
