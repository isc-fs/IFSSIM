#!/usr/bin/env bash
# Prints build.json for a sim built from this checkout: the source commit and
# whether it had uncommitted changes. The sim's updater and its getBuildInfo
# RPC (a benchmark's manifest.json) read it from the folder with Engine/.
#
# Run it before BuildCookRun, so it names what the build started from, and
# write the output into the staged folder afterwards:
#   info="$(tools/build_info.sh)"; RunUAT.sh BuildCookRun ...
#   printf '%s\n' "$info" > <stagingdirectory>/Linux/build.json
# Without git it prints nothing and fails: no file is better than a guess.
set -euo pipefail
cd "$(dirname "$0")/.."
commit="$(git rev-parse --short=12 HEAD)"
commit_time="$(TZ=UTC git log -1 --date=format-local:%Y-%m-%dT%H:%M:%SZ --format=%cd)"
changes="$(git status --porcelain --untracked-files=no)"
new_files="$(git ls-files --others --exclude-standard -- Source Plugins Config Content)"
dirty=false
if [ -n "$changes$new_files" ]; then dirty=true; fi
version="$(sed -n 's/^ProjectVersion=//p' Config/DefaultGame.ini 2>/dev/null | head -1 | tr -d '\r ')" || version=""
printf '{\n  "version": "%s",\n  "commit": "%s",\n  "commit_time": "%s",\n  "built": "%s",\n  "dirty": %s\n}\n' \
  "$version" "$commit" "$commit_time" "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$dirty"
