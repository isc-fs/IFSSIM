#!/usr/bin/env bash
# post-build: package Windows build with tracks + settings.
#
# Mirrors package_mac.sh — same structure, same env knobs, same end
# layout — but adapted for Win64:
#
#   - RunUAT.bat (not RunUAT.sh) under the standard Windows install
#     of UE_5.8 ("C:\Program Files\Epic Games\UE_5.8\…").
#   - Platform=Win64.
#   - Skips macOS-only codesign step (Windows has no entitlements
#     equivalent for binding to TCP/41451 — Windows Firewall prompts
#     once on first launch).
#   - settings.json lands in %LOCALAPPDATA%\IFSSIM\settings.json
#     AND alongside the .exe (FSDSSettings::AutoLoad search order
#     hits LaunchDir first on Windows, so the colocated copy is the
#     reliable one; the AppData copy is a fallback that matches the
#     Mac semantics).
#   - UECommandLine.txt force-overwrite same defensive reason as Mac:
#     UE's relative -project path breaks if the engine and project
#     live on different drives.
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

# Git Bash on Windows mangles unix-style absolute paths inside argv
# to native executables — RunUAT.bat and its child processes need
# the host conventions intact (drive letters, backslashes) for the
# -project= and -archivedirectory= flags. Pin conversion off so what
# we type is what they see.
export MSYS_NO_PATHCONV=1
export MSYS2_ARG_CONV_EXCL="*"

UE_ROOT="${UE_ROOT:-${UE5_ROOT:-/c/Program Files/Epic Games/UE_5.8}}"
RUN_UAT="$UE_ROOT/Engine/Build/BatchFiles/RunUAT.bat"

# Convert a unix-style path to a native Windows path (C:/…) for the
# cmd.exe-launched RunUAT.bat and PowerShell. We deliberately DON'T use
# `cygpath -w` here: anaconda's bundled MSYS2 ships a cygpath with a
# non-standard mount table (root `/` = the conda Library dir, with no
# `/c` drive mount), so `cygpath -w /c/Users/foo` silently yields the
# bogus `…\anaconda3\Library\c\Users\foo` instead of `C:\Users\foo`.
# It returns success with garbage, so a `|| fallback` never fires.
# `pwd -W` consults the real Windows drive mapping and is reliable on
# both Git Bash and anaconda's MSYS2. It needs an existing directory,
# so for a file we convert its parent and re-append the basename.
to_win() {
    local p="$1" dir base
    if [ -d "$p" ]; then
        ( cd "$p" && pwd -W )
    else
        dir="$(dirname "$p")"
        base="$(basename "$p")"
        echo "$( cd "$dir" && pwd -W )/$base"
    fi
}

# Project version — read from Config/DefaultGame.ini's ProjectVersion
# field so the build artifact name tracks the in-binary version that
# UE5 stamps into the cooked .exe's VERSIONINFO resource. Bump the
# version in DefaultGame.ini; this script picks it up automatically.
# `tr -d '\r'` strips Windows CRLF if anyone re-saves the ini with
# autocrlf and we're reading from Git Bash.
PROJECT_VERSION="$(grep -E '^ProjectVersion=' "$SCRIPT_DIR/Config/DefaultGame.ini" \
    | head -1 | cut -d= -f2 | tr -d '\r\n ')"
if [ -z "$PROJECT_VERSION" ]; then
    echo "ERROR: ProjectVersion not found in Config/DefaultGame.ini" >&2
    echo "Add `ProjectVersion=X.Y.Z` under [/Script/EngineSettings.GeneralProjectSettings]." >&2
    exit 1
fi

if [ ! -f "$RUN_UAT" ]; then
    echo "ERROR: RunUAT.bat not found at $RUN_UAT" >&2
    echo "Set UE_ROOT=/path/to/UE_5.8 (drive letter via /c/, /d/, etc.) if installed elsewhere." >&2
    exit 1
fi

# UE5 writes Win64 staged builds under Saved/StagedBuilds/Windows/
# (the directory name comes from the platform's UBT name "Windows",
# not the target name "Win64").
STAGED_DIR="$SCRIPT_DIR/Saved/StagedBuilds/Windows"
TRACKS_SRC="$SCRIPT_DIR/Content/tracks"
TRACKS_DST="$STAGED_DIR/tracks"

# UE produces IFSSIM.exe as the user-facing launcher (proxy) at the
# stage root; the real binary is under IFSSIM/Binaries/Win64/. Mac's
# Sandbox.Server.entitlements doesn't have a Windows analogue.

echo "=== IFSSIM Windows post-build ==="
echo "    UE_ROOT: $UE_ROOT"

# 1. BuildCookRun -------------------------------------------------------
echo "[1/3] Building (Win64 Shipping)…"
# CMD-equivalent path for -project=, since RunUAT.bat is invoked by
# cmd.exe and won't accept /c/-style paths. pwd -W gives us C:/… form.
PROJECT_WIN="$(to_win "$SCRIPT_DIR/IFSSIM.uproject")"

# RunUAT.bat runs under cmd.exe, and its exit code doesn't reach bash: a
# compile error used to print BUILD FAILED and carry on, staging and zipping
# the previous build's binary as if it were this one. So read UAT's own
# verdict from its output instead.
UAT_LOG="$(mktemp)"
trap 'rm -f "$UAT_LOG"' EXIT
"$RUN_UAT" \
    BuildCookRun \
    -project="$PROJECT_WIN" \
    -platform=Win64 \
    -configuration=Shipping \
    -build -cook -stage -pak \
    -iostore -compressed \
    -clientconfig=Shipping \
    -noeditor 2>&1 | tee "$UAT_LOG"
if ! grep -q "AutomationTool exiting with ExitCode=0" "$UAT_LOG"; then
    echo "" >&2
    echo "ERROR: BuildCookRun failed ($(grep -o 'AutomationTool exiting with ExitCode=[0-9]*' "$UAT_LOG" | tail -1 || true))." >&2
    echo "       Nothing was staged or zipped; the errors are above." >&2
    exit 1
fi

# 2. (No codesign step — Windows has no equivalent for the macOS
#    sandbox/entitlements gate. The first launch will trigger
#    Windows Firewall once for port 41451; allow and move on.)

# 3. Copy track CSVs next to the executable
echo "[2/3] Staging track CSVs…"
mkdir -p "$TRACKS_DST"
cp "$TRACKS_SRC/"*.csv "$TRACKS_DST/"
# Environment sidecars travel with their tracks (docs/environment_sidecar.md).
for f in "$TRACKS_SRC/"*.env.json; do
    if [ -e "$f" ]; then cp "$f" "$TRACKS_DST/"; fi
done
# ...and the worlds their sidecars name (docs/worlds.md).
if [ -d "$TRACKS_SRC/worlds" ]; then cp -R "$TRACKS_SRC/worlds" "$TRACKS_DST/"; fi

# Venues: the menu lists them and draws them around their tracks (docs/venues.md).
if ls "$TRACKS_SRC/venues/"*.venue.json >/dev/null 2>&1; then
    mkdir -p "$TRACKS_DST/venues"
    cp "$TRACKS_SRC/venues/"*.venue.json "$TRACKS_DST/venues/"
fi
N_TRACKS=$(ls "$TRACKS_DST"/*.csv 2>/dev/null | wc -l | tr -d ' ')
echo "    Tracks staged: $N_TRACKS files"

# 3b. settings.json — see FSDSSettings::AutoLoad() in FSDSSettings.cpp
#     for the search order:
#       1) LaunchDir (next to .exe)
#       2) ProjectDir (resolves correctly on Windows shipping builds)
#       3) FPlatformProcess::UserSettingsDir() + "IFSSIM"
#
#     On Windows, UserSettingsDir() returns %LOCALAPPDATA%\, so #3
#     resolves to %LOCALAPPDATA%\IFSSIM\settings.json. We stage both
#     LaunchDir AND UserSettingsDir copies so the build runs even if
#     a future UE refactor changes which path resolves first.
echo "[3/3] Staging settings.json (LaunchDir + UserSettingsDir)…"
cp "$SCRIPT_DIR/settings.json" "$STAGED_DIR/settings.json"
echo "    LaunchDir copy:       $STAGED_DIR/settings.json"

USER_SETTINGS_DIR="$LOCALAPPDATA/IFSSIM"
# $LOCALAPPDATA on Git Bash is usually C:\Users\<user>\AppData\Local
# in native form; mkdir -p handles either / or \.
if [ -n "$LOCALAPPDATA" ]; then
    mkdir -p "$USER_SETTINGS_DIR"
    cp "$SCRIPT_DIR/settings.json" "$USER_SETTINGS_DIR/settings.json"
    echo "    UserSettingsDir copy: $USER_SETTINGS_DIR/settings.json"

    # Pre-seed the engine's persistent GameUserSettings.ini so the first
    # launch lands in windowed mode rather than the WindowedFullscreen
    # default. Config/DefaultGameUserSettings.ini holds the source of
    # truth; UE5 normally creates the runtime copy on first launch from
    # the project defaults, but we stage it explicitly here so a wiped
    # AppData doesn't temporarily lose the override.
    # Only when there is none yet: the file also holds what the user chose in
    # the sim (the window, the menu's frame rate, Settings > Graphics), and
    # replacing it on every package threw those choices away.
    USER_CFG_DIR="$USER_SETTINGS_DIR/Saved/Config/Windows"
    if [ -f "$SCRIPT_DIR/Config/DefaultGameUserSettings.ini" ] && [ ! -f "$USER_CFG_DIR/GameUserSettings.ini" ]; then
        mkdir -p "$USER_CFG_DIR"
        cp "$SCRIPT_DIR/Config/DefaultGameUserSettings.ini" \
           "$USER_CFG_DIR/GameUserSettings.ini"
        echo "    GameUserSettings.ini: $USER_CFG_DIR/GameUserSettings.ini (seeded)"
    fi
else
    echo "    WARNING: \$LOCALAPPDATA not set — skipping UserSettingsDir copy"
fi

# 3c. build.json: what this build is, for the sim's updater (Settings,
#     Updates): a newer published build is one published after this commit.
#     commit_time in UTC; dirty when the tree had uncommitted changes.
# git runs inside the repo: with path conversion off (above), -C "/c/..."
# would reach the native git.exe as a path it can't read.
BUILD_COMMIT="$(cd "$SCRIPT_DIR" && git rev-parse --short HEAD 2>/dev/null || echo unknown)"
BUILD_COMMIT_TIME="$(cd "$SCRIPT_DIR" && TZ=UTC git log -1 --date=format-local:%Y-%m-%dT%H:%M:%SZ --format=%cd 2>/dev/null || echo "")"
BUILD_DIRTY=false
if [ -n "$(cd "$SCRIPT_DIR" && git status --porcelain --untracked-files=no 2>/dev/null)" ]; then BUILD_DIRTY=true; fi
cat > "$STAGED_DIR/build.json" <<EOF
{
  "version": "$PROJECT_VERSION",
  "commit": "$BUILD_COMMIT",
  "commit_time": "$BUILD_COMMIT_TIME",
  "built": "$(date -u +%Y-%m-%dT%H:%M:%SZ)",
  "dirty": $BUILD_DIRTY
}
EOF
echo "    build.json: $PROJECT_VERSION $BUILD_COMMIT ($BUILD_COMMIT_TIME, dirty=$BUILD_DIRTY)"

# 4. Force absolute -project path + windowed + FPS cap in UECommandLine.txt.
#    Same root cause as the macOS comment: UE's BuildCookRun composes a
#    relative path that breaks the first time the engine and project
#    live on different drives. We overwrite it with an absolute path
#    computed from $SCRIPT_DIR.
#
#    FPS cap mirrored from macOS: default 0 (uncapped). See the long
#    comment in package_mac.sh for why 30 was the wrong default —
#    UE5 yokes physics tick to render frame rate, so capping render
#    halves dynamics resolution. Override IFSSIM_MAX_FPS for demos.
#
#    Windowed mode on Win64 shipping: -windowed alone is not enough.
#    UE5 still picks the desktop resolution and the resulting window
#    is fullscreen-shaped. -ResX/-ResY forces a concrete size and
#    -ForceRes makes the engine ignore any saved GameUserSettings
#    that might otherwise restore a previous fullscreen value.
#    Override the window size via IFSSIM_WIN_W / IFSSIM_WIN_H.
IFSSIM_MAX_FPS="${IFSSIM_MAX_FPS:-0}"
IFSSIM_WIN_W="${IFSSIM_WIN_W:-1280}"
IFSSIM_WIN_H="${IFSSIM_WIN_H:-720}"
CMDLINE="$STAGED_DIR/UECommandLine.txt"
# Relative to the exe: this file ships in the zip, and an absolute path would
# carry the build PC's folders, user name included.
PROJECT_REL="../../../IFSSIM/IFSSIM.uproject"
# Conditional t.MaxFPS — see the long comment in package_mac.sh for
# why we don't always emit it (it would override the .ini's 60).
if [ "$IFSSIM_MAX_FPS" = "0" ]; then
    echo "-project=\"$PROJECT_REL\" -windowed -ResX=$IFSSIM_WIN_W -ResY=$IFSSIM_WIN_H -ForceRes -log" > "$CMDLINE"
else
    echo "-project=\"$PROJECT_REL\" -windowed -ResX=$IFSSIM_WIN_W -ResY=$IFSSIM_WIN_H -ForceRes -ExecCmds=\"t.MaxFPS $IFSSIM_MAX_FPS\" -log" > "$CMDLINE"
fi
echo "    UECommandLine.txt: $(cat "$CMDLINE")"

echo ""
echo "=== Done — distribution in $STAGED_DIR ==="
echo "    Exe:    IFSSIM.exe (root of staged dir)"
echo "    Tracks: tracks/ ($N_TRACKS CSV files)"
echo "    Run:    \"$STAGED_DIR/IFSSIM.exe\""

# 5. Archive the staged directory into a release zip. PowerShell's
#    Compress-Archive is the only cross-Windows zip tool we can rely
#    on (no `zip`/`7z` in the default Git Bash PATH). The .ZipFile
#    .NET API would also work but Compress-Archive is the most
#    readable. Skipped automatically when SKIP_ARCHIVE=1 is set —
#    handy during iterative cooking where the 1.5 GB compress step
#    is wasted effort.
DIST_DIR="$SCRIPT_DIR/dist"
ARCHIVE_NAME="IFSSIM-v${PROJECT_VERSION}-Windows-x64.zip"
ARCHIVE_PATH="$DIST_DIR/$ARCHIVE_NAME"

if [ "${SKIP_ARCHIVE:-0}" = "1" ]; then
    echo ""
    echo "[skip] SKIP_ARCHIVE=1 — distribution archive not created."
    echo "       To build it manually: bash package_windows.sh (without SKIP_ARCHIVE)."
else
    echo ""
    echo "[4/4] Archiving → $ARCHIVE_NAME"
    mkdir -p "$DIST_DIR"
    rm -f "$ARCHIVE_PATH"
    # Compress-Archive's -Path takes a single source dir's contents.
    # Native Windows path required.
    STAGED_WIN="$(to_win "$STAGED_DIR")"
    ARCHIVE_WIN="$(to_win "$ARCHIVE_PATH")"
    powershell -NoProfile -Command \
        "Compress-Archive -Path '$STAGED_WIN\\*' -DestinationPath '$ARCHIVE_WIN' -CompressionLevel Optimal -Force"
    if [ -f "$ARCHIVE_PATH" ]; then
        SIZE=$(stat -c %s "$ARCHIVE_PATH" 2>/dev/null || stat -f %z "$ARCHIVE_PATH" 2>/dev/null || echo "?")
        SIZE_MB=$((SIZE / 1024 / 1024))
        echo "       OK — ${SIZE_MB} MB at $ARCHIVE_PATH"
    else
        echo "       FAILED — archive not produced" >&2
        exit 1
    fi
fi
