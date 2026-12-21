#!/usr/bin/env bash
# Publish this OS's build of the sim to GitHub Releases, where the sim's
# updater (Settings, Updates) finds it. Anyone with write access and UE 5.8
# runs it, and so does the package workflow on a runner: on each release,
# whoever has time builds their OS and adds it.
#
#   tools/publish_build.sh stable   # adds this OS's zip to release v<ProjectVersion>
#   tools/publish_build.sh latest   # this OS's zip on the rolling `latest-dev` pre-release
#
# Linux comes first: the bench PC's runner builds it on every v* tag and
# merge to dev, so every release has it. Windows and macOS are added to that
# release by whoever has the sim on those OSes.
#
# stable: Linux creates the release (and its tag, on this commit); the others
#         check out the tag and add their OS's zip. Bump ProjectVersion in
#         Config/DefaultGame.ini for a new release: it must be newer than
#         every release, so the updater's Stable never goes back.
# latest: dev's commits only, and only forward. A newer commit moves
#         `latest-dev` and makes its release anew (dropping the older builds,
#         with a new publish date for the updater); the same commit adds
#         this OS's zip, IFSSIM-v<version>-<commit>-<os>.zip (the commit tells
#         the updater it's another build).
#
# Zips: IFSSIM-v<version>-Windows-x64.zip, -macOS-arm64.zip, -Linux-x64.zip,
# each with a .sha256 the updater checks.
# Needs: a clean tree (the build says which commit it is), gh logged in with
# write access, UE 5.8 (UE_ROOT, else its default install), the sim's assets
# (git lfs pull) and room to build (PUBLISH_MIN_FREE_GB, default 25). All of it
# is checked before anything is built, and each error says what to do.
# Pass --skip-build to publish the build already made. --first lets Windows or
# macOS create a release before Linux (when the bench PC is down). --check
# runs every check, says what it would publish, and stops there.
#
# Windows: run it from Git Bash, or from PowerShell or cmd as tools\publish_build.cmd
# (same arguments), which finds Git Bash for you (plain `bash` there is WSL's).
set -euo pipefail

CHANNEL="${1:-}"
SKIP_BUILD=0
FIRST=0
CHECK=0
for A in "${@:2}"; do
    case "$A" in
        --skip-build) SKIP_BUILD=1 ;;
        --first)      FIRST=1 ;;
        --check)      CHECK=1 ;;
        *) echo "unknown option $A" >&2; exit 2 ;;
    esac
done
if [ "$CHANNEL" != "stable" ] && [ "$CHANNEL" != "latest" ]; then
    echo "usage: $0 stable|latest [--skip-build] [--first] [--check]" >&2
    exit 2
fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) OS=windows; SUFFIX="Windows-x64" ;;
    Darwin)               OS=mac;     SUFFIX="macOS-arm64" ;;
    Linux)                OS=linux;   SUFFIX="Linux-x64" ;;
    *) echo "ERROR: unknown OS $(uname -s)." >&2; exit 1 ;;
esac

# ---------------------------------------------------------------- pre-flight
# Everything a build needs, checked before the hour it takes. Each error says
# what is missing and how to get it; all of them are listed, not just the first.
PROBLEMS=()
problem() { PROBLEMS+=("$1"); }

if [ -n "$(git status --porcelain --untracked-files=no)" ]; then
    problem "uncommitted changes. Publish from a clean tree, so the build is the commit it says (git stash, or commit them)."
fi

# gh: installed, logged in, and allowed to add assets to this repository.
if ! command -v gh >/dev/null 2>&1; then
    case "$OS" in
        windows) problem "gh isn't installed: winget install GitHub.cli (then open a new shell), or https://cli.github.com" ;;
        mac)     problem "gh isn't installed: brew install gh" ;;
        *)       problem "gh isn't installed: https://github.com/cli/cli/blob/trunk/docs/install_linux.md" ;;
    esac
elif ! gh auth status >/dev/null 2>&1; then
    problem "gh isn't logged in: gh auth login (GitHub.com, HTTPS), as someone with write access to this repository."
else
    REPO="$(gh repo view --json nameWithOwner --jq .nameWithOwner 2>/dev/null || true)"
    if [ -z "$REPO" ]; then
        problem "gh can't see this repository's GitHub project (gh repo view failed): check the origin remote."
    elif [ "$(gh api "repos/$REPO" --jq .permissions.push 2>/dev/null || echo false)" != "true" ]; then
        problem "$(gh api user --jq .login 2>/dev/null || echo 'your gh account') has no write access to $REPO: an org admin adds you, or log gh in as someone who has it."
    fi
fi

if [ "$SKIP_BUILD" = "0" ]; then
    # UE 5.8: UE_ROOT (or UE5_ROOT), else where its installer puts it.
    case "$OS" in
        windows) UE_DEFAULT="C:/Program Files/Epic Games/UE_5.8" ;;
        mac)     UE_DEFAULT="/Users/Shared/Epic Games/UE_5.8" ;;
        *)       UE_DEFAULT="$HOME/UnrealEngine" ;;
    esac
    UE="${UE_ROOT:-${UE5_ROOT:-$UE_DEFAULT}}"
    UE="${UE//\\//}"  # C:\Program Files\... from PowerShell: forward slashes for bash
    UE_VERSION_FILE="$UE/Engine/Build/Build.version"
    if [ ! -f "$UE_VERSION_FILE" ]; then
        case "$OS" in
            windows) problem "UE 5.8 not found at '$UE'. Install it from the Epic Games launcher, or point UE_ROOT at it (Git Bash: export UE_ROOT='D:/Epic/UE_5.8'; PowerShell: \$env:UE_ROOT='D:\\Epic\\UE_5.8')." ;;
            *)       problem "UE 5.8 not found at '$UE'. Point UE_ROOT at your UE_5.8 install (export UE_ROOT=/path/to/UE_5.8)." ;;
        esac
    else
        UE_MINOR="$(tr -d '\r' < "$UE_VERSION_FILE" | grep -oE '"(MajorVersion|MinorVersion)"[^0-9]*[0-9]+' | grep -oE '[0-9]+$' | paste -sd. -)"
        if [ "$UE_MINOR" != "5.8" ]; then
            problem "UE at '$UE' is $UE_MINOR; the sim needs 5.8. Point UE_ROOT at a UE_5.8 install."
        fi
    fi
    # Both names: package_linux.sh and package_mac.sh read UE5_ROOT, package_windows.sh UE_ROOT.
    export UE_ROOT="$UE" UE5_ROOT="$UE"

    # The assets are in Git LFS: without them the build cooks pointer files.
    if ! git lfs version >/dev/null 2>&1; then
        problem "git-lfs isn't installed, and the sim's assets are in Git LFS (Windows: it comes with Git for Windows; Linux: sudo apt install git-lfs; macOS: brew install git-lfs), then git lfs install && git lfs pull."
    else
        POINTERS="$(git lfs ls-files 2>/dev/null | awk '$2 == "-"' | wc -l | tr -d ' ')"
        if [ "${POINTERS:-0}" != "0" ]; then
            problem "$POINTERS of the sim's assets are Git LFS pointers, not the files: git lfs pull."
        fi
    fi

    if [ "$OS" = "linux" ] && ! command -v zip >/dev/null 2>&1; then
        problem "zip isn't installed (sudo apt install zip): the Linux build is zipped here."
    fi
fi

# Room: the build (Intermediate, Saved, the cooked and staged game) and its zip.
NEED_GB="${PUBLISH_MIN_FREE_GB:-25}"
[ "$SKIP_BUILD" = "1" ] && NEED_GB="${PUBLISH_MIN_FREE_GB:-3}"
FREE_GB="$(df -Pk "$ROOT" 2>/dev/null | awk 'NR == 2 { print int($4 / 1048576) }')"
if [ -n "$FREE_GB" ] && [ "$FREE_GB" -lt "$NEED_GB" ]; then
    problem "only $FREE_GB GB free on the disk of $ROOT; $([ "$SKIP_BUILD" = 1 ] && echo 'zipping the build' || echo 'a build') needs about $NEED_GB GB. Free some space (old Saved/, Intermediate/, dist/), or set PUBLISH_MIN_FREE_GB if you know it needs less."
fi

if [ "${#PROBLEMS[@]}" -gt 0 ]; then
    echo "ERROR: can't publish this OS's build yet:" >&2
    for P in "${PROBLEMS[@]}"; do echo "  - $P" >&2; done
    exit 1
fi

VERSION="$(grep -E '^ProjectVersion=' Config/DefaultGame.ini | head -1 | cut -d= -f2 | tr -d '\r\n ')"
HEAD_SHA="$(git rev-parse HEAD)"
COMMIT="$(git rev-parse --short HEAD)"
TAG="v$VERSION"
[ "$CHANNEL" = "latest" ] && TAG="latest-dev"

# The commit a remote tag points at, or nothing.
tag_commit() {
    git ls-remote origin "refs/tags/$1^{}" "refs/tags/$1" | awk '{print $1}' | tail -1
}
# Immutable releases (a repo setting) take no assets once published.
is_immutable() {
    [ "$(gh release view "$1" --json isImmutable --jq .isImmutable 2>/dev/null || echo false)" = "true" ]
}
has_asset() {
    gh release view "$TAG" --json assets --jq '.assets[].name' 2>/dev/null | grep -qx "$1"
}

if [ "$CHANNEL" = "stable" ]; then
    NAME="IFSSIM-v${VERSION}-${SUFFIX}.zip"
    AT="$(tag_commit "$TAG")"
    if [ -n "$AT" ] && [ "$AT" != "$HEAD_SHA" ]; then
        echo "ERROR: $TAG is commit ${AT:0:7}, this is $COMMIT. Build that commit (git checkout $TAG)," >&2
        echo "       or bump ProjectVersion in Config/DefaultGame.ini for a new release." >&2
        exit 1
    fi
    if has_asset "$NAME"; then
        echo "Nothing to do: $TAG already has $NAME (someone published this OS)."
        exit 0
    fi
    if ! gh release view "$TAG" >/dev/null 2>&1; then
        # A new release: Linux first, and never older than the newest one.
        if [ "$OS" != "linux" ] && [ "$FIRST" = "0" ]; then
            echo "ERROR: $TAG has no release yet. Linux comes first: push the tag (git tag $TAG && git push origin $TAG)" >&2
            echo "       and the bench PC creates it, then add this OS. --first creates it from here." >&2
            exit 1
        fi
        NEWEST="$(gh release view --json tagName --jq .tagName 2>/dev/null || true)"
        if [ -n "$NEWEST" ] && [ "$(printf '%s\n%s\n' "${NEWEST#v}" "$VERSION" | sort -V | tail -1)" != "$VERSION" ]; then
            echo "ERROR: $TAG is older than the newest release, $NEWEST: Stable would go back to it." >&2
            echo "       Bump ProjectVersion in Config/DefaultGame.ini above ${NEWEST#v}." >&2
            exit 1
        fi
    fi
    if is_immutable "$TAG"; then
        echo "ERROR: $TAG is an immutable release: it takes no more builds. Keep" >&2
        echo "       Settings, General, 'Immutable releases' off so each OS can be added." >&2
        exit 1
    fi
else
    NAME="IFSSIM-v${VERSION}-${COMMIT}-${SUFFIX}.zip"
    # dev's builds only, and never back: an older commit would drop newer builds.
    git fetch -q origin dev
    if ! git merge-base --is-ancestor HEAD origin/dev; then
        echo "ERROR: $COMMIT isn't on origin/dev. Latest is dev's last build: publish from dev." >&2
        exit 1
    fi
    AT="$(tag_commit latest-dev)"
    if [ -n "$AT" ] && [ "$AT" != "$HEAD_SHA" ]; then
        git cat-file -e "$AT^{commit}" 2>/dev/null || git fetch -q origin "$AT"
        if git merge-base --is-ancestor HEAD "$AT"; then
            echo "Nothing to do: latest-dev is ${AT:0:7}, newer than $COMMIT. Pull dev and publish that."
            exit 0
        fi
    fi
fi

if [ "$CHECK" = "1" ]; then
    echo "Ready: this would $([ "$SKIP_BUILD" = 1 ] && echo 'zip the build already made' || echo "build $COMMIT with UE at $UE_ROOT") and add $NAME to $TAG ($CHANNEL)."
    exit 0
fi

# Build, then bring the zip to its published name.
if [ "$SKIP_BUILD" = "0" ]; then
    bash "$ROOT/package_$OS.sh"
fi
mkdir -p "$ROOT/dist"
ZIP="$ROOT/dist/$NAME"
case "$OS" in
    windows) SRC="$ROOT/dist/IFSSIM-v${VERSION}-Windows-x64.zip" ;;
    mac)     SRC="$ROOT/dist/IFSSIM-v${VERSION}-Mac.zip" ;;
    linux)   # package_linux.sh leaves the staged tree; zip it here, without the
             # debugger's symbols (.debug, over half the zip). The .sym stays:
             # it is small, and what UE looks function names up in after a crash.
             [ -d "$ROOT/Saved/StagedBuilds/Linux" ] || { echo "ERROR: no Saved/StagedBuilds/Linux." >&2; exit 1; }
             rm -f "$ZIP"
             ( cd "$ROOT/Saved/StagedBuilds/Linux" && zip -ryq "$ZIP" . -x '*.debug' ) ;;
esac
if [ "$OS" != "linux" ] && [ "$SRC" != "$ZIP" ]; then
    [ -f "$SRC" ] || { echo "ERROR: $SRC not found." >&2; exit 1; }
    cp "$SRC" "$ZIP"
fi
SIZE=$(( $(wc -c < "$ZIP") / 1048576 ))
[ "$SIZE" -lt 2000 ] || { echo "ERROR: $NAME is $SIZE MB; GitHub takes up to 2 GiB per file." >&2; exit 1; }
if command -v sha256sum >/dev/null; then
    ( cd "$ROOT/dist" && sha256sum "$NAME" > "$NAME.sha256" )
else
    ( cd "$ROOT/dist" && shasum -a 256 "$NAME" > "$NAME.sha256" )
fi
echo "Publishing $NAME ($SIZE MB, $CHANNEL) for $COMMIT"

if [ "$CHANNEL" = "stable" ]; then
    if ! gh release view "$TAG" >/dev/null 2>&1; then
        gh release create "$TAG" --target "$HEAD_SHA" --title "IFSSIM $TAG" --latest \
            --notes "Build of $COMMIT. Members on Stable get it from Settings, Updates. Linux is built by the bench PC; Windows and macOS are added by whoever builds them (tools/publish_build.sh)."
    fi
    gh release upload "$TAG" "$ZIP" "$ZIP.sha256"
else
    if [ "$(tag_commit latest-dev)" != "$HEAD_SHA" ]; then
        # Another commit: a new release, with only this commit's builds. An edited
        # one keeps its first publish date, and the updater takes a build only if
        # that is after its own commit. Release first, then the tag: if this
        # stops halfway, running it again finishes it.
        if gh release view latest-dev >/dev/null 2>&1; then
            gh release delete latest-dev -y
        fi
        git tag -f latest-dev HEAD
        git push -f origin refs/tags/latest-dev
    fi
    NOTES="The last build of dev, $COMMIT. Members on Latest get it from Settings, Updates."
    if gh release view latest-dev >/dev/null 2>&1; then
        gh release edit latest-dev --prerelease --title "Latest dev build ($COMMIT)" --notes "$NOTES"
        gh release upload latest-dev "$ZIP" "$ZIP.sha256" --clobber
    else
        # With the zip in one go: gh publishes it once the files are up.
        gh release create latest-dev "$ZIP" "$ZIP.sha256" --verify-tag --prerelease \
            --title "Latest dev build ($COMMIT)" --notes "$NOTES"
    fi
fi
echo "Done: $(gh release view "$TAG" --json url --jq .url)"
