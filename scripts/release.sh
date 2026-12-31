#!/bin/bash
# Publishes a new version on GitHub. Every Ironveil finds it there by itself and offers the update, see docs/DECISIONS.md, 77.
# A normal "git push" changes nothing for the players. Only this does, and it cannot be taken back from those who updated.
# The newest Ironveil Mouse goes along as a second file, for those who look for it here. It has a repository of its own, and Ironveil's
# "Get" takes it from there. So publish a new Ironveil Mouse first.
# Usage: scripts/release.sh <version> <what is new>
#        scripts/release.sh 0.2 "R.E.P.O. starts again, and the library has a new look."
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
fail() { echo "$1" >&2; exit 1; }
version="${1:-}" notes="${2:-}" zip=build/Ironveil.zip info=app/Info.plist mouse=build/Ironveil-Mouse.zip

[[ "$version" =~ ^[0-9]+(\.[0-9]+)+$ && -n "$notes" ]] || fail 'Usage: scripts/release.sh 0.2 "What is new"'
[ "$(git branch --show-current)" = main ] || fail "Releases are made from the branch main."
[ -z "$(git status --porcelain)" ] || fail "Commit your changes first. A release is made of what is committed."
git fetch --quiet --tags origin
git merge-base --is-ancestor origin/main HEAD || fail "GitHub has changes that are missing here. Get them first with git pull."
last="$(git tag --list 'v*' | sed 's/^v//' | sort -V | tail -1)"
if [ -n "$last" ]; then
  [ "$version" != "$last" ] && [ "$(printf '%s\n' "$last" "$version" | sort -V | tail -1)" = "$version" ] ||
    fail "The last version is $last, so the new one needs a higher number."
fi

mkdir -p build
rm -f "$mouse"
gh release download --repo Nerts07/Ironveil-Mouse --pattern Ironveil-Mouse.zip --dir build
[ "$(gh api repos/Nerts07/Ironveil-Mouse/releases/latest --jq '.assets[] | select(.name == "Ironveil-Mouse.zip") | .digest')" = "sha256:$(shasum -a 256 "$mouse" | cut -d' ' -f1)" ] ||
  fail "Ironveil Mouse was damaged on its way from GitHub."

swift test --package-path app >build/release-tests.log 2>&1 || fail "The unit tests failed, see build/release-tests.log"
trap 'git restore "$info"' EXIT  # until the new number is committed
VERSION="$version" perl -0pi -e 's|(<key>CFBundleShortVersionString</key>\s*<string>)[^<]*|$1$ENV{VERSION}|' "$info"
[ "$(plutil -extract CFBundleShortVersionString raw "$info")" = "$version" ] || fail "The version could not be written into $info"
scripts/build-app.sh next
codesign --verify --deep --strict build/next/Ironveil.app
rm -f "$zip"
ditto -c -k --keepParent build/next/Ironveil.app "$zip"

git diff --quiet "$info" || git commit --quiet -m "Release $version" "$info"
trap - EXIT
git push --quiet origin main
# Players see it only when the file is complete: gh makes a draft, uploads, and publishes then.
gh release create "v$version" "$zip" "$mouse" --target "$(git rev-parse HEAD)" --latest --title "Ironveil $version" --notes "$notes"
# The app installs only a file with this checksum.
[ "$(gh api 'repos/{owner}/{repo}/releases/latest' --jq '.assets[] | select(.name == "Ironveil.zip") | .digest')" = "sha256:$(shasum -a 256 "$zip" | cut -d' ' -f1)" ] ||
  fail "Published, but GitHub shows no matching checksum, so nobody can update. Look at the release on GitHub."
echo "Ironveil $version is out. Everybody sees it at the next start."
