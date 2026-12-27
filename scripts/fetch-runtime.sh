#!/bin/bash
# Downloads the pinned Wine and Mullion builds, checks their SHA-256 and installs them for Ironveil only.
# Usage: scripts/fetch-runtime.sh [--download-only]
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
manifest="$here/runtime/manifest.json"
root="${IRONVEIL_HOME:-$HOME/Library/Application Support/Ironveil}"
value() { plutil -extract "$1" raw -o - "$manifest"; }

id=$(value id)
downloads="$root/downloads"
target="$root/runtimes/$id"
mkdir -p "$downloads" "$root/runtimes"

fetch() { # <manifest key>
  local file url want got
  file="$downloads/$(value "$1.file")"
  url=$(value "$1.url")
  want=$(value "$1.sha256")
  if [ ! -f "$file" ]; then
    curl --fail --silent --show-error --location --proto '=https' --proto-redir '=https' \
      --retry 3 --output "$file.part" "$url"
    mv "$file.part" "$file"
  fi
  got=$(shasum -a 256 "$file" | cut -d' ' -f1)
  if [ "$got" != "$want" ]; then
    echo "SHA-256 mismatch for $file" >&2
    echo "  expected $want" >&2
    echo "  got      $got" >&2
    return 1
  fi
  echo "verified $(basename "$file")"
}

fetch wine & wine_job=$!
fetch graphics & graphics_job=$!
failed=0
wait "$wine_job" || failed=1
wait "$graphics_job" || failed=1
[ "$failed" = 0 ] || exit 1
[ "${1:-}" != --download-only ] || exit 0

if [ -f "$target/manifest.json" ]; then
  echo "runtime $id is already installed"
  exit 0
fi

# Unpacked in a folder of this run's own and moved into place whole, so a failure leaves no half-installed runtime.
staging=$(mktemp -d "$root/runtimes/.staging.XXXXXX")
trap 'rm -rf "$staging"' EXIT
mkdir "$staging/wine-archive" "$staging/graphics-archive" "$staging/runtime"
tar -xf "$downloads/$(value wine.file)" -C "$staging/wine-archive" & wine_job=$!
tar -xf "$downloads/$(value graphics.file)" -C "$staging/graphics-archive" & graphics_job=$!
wait "$wine_job"
wait "$graphics_job"

wine_bin=$(find "$staging/wine-archive" -type f -path '*/bin/wine' | head -1)
installer=$(find "$staging/graphics-archive" -type f -name install.sh | head -1)
[ -n "$wine_bin" ] || { echo "no bin/wine in the Wine archive" >&2; exit 1; }
[ -n "$installer" ] || { echo "no install.sh in the graphics archive" >&2; exit 1; }

mv "$(dirname "$(dirname "$wine_bin")")" "$staging/runtime/wine"
mv "$(dirname "$installer")" "$staging/runtime/graphics"
"$staging/runtime/graphics/install.sh" "$staging/runtime/wine"
cp "$manifest" "$staging/runtime/manifest.json"
mv "$staging/runtime" "$target"
echo "installed $target"
