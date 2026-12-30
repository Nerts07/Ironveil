#!/bin/bash
# Builds a 32-bit Mac program as build/mac32/Triangle.app, for tests of 32Silicon.
# Today's Xcode still compiles for i386, but its SDK lists no symbols for it. So this script writes the few that we need.
set -euo pipefail
cd "$(dirname "$0")/.."
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
out=build/mac32
stubs="$out/stubs"
app="$out/Triangle.app"

stub() { # <file> <path on the old Mac> <symbols>...
  local file="$stubs/$1" name="$2" list
  shift 2
  list="$(printf "'%s', " "$@")"
  mkdir -p "$(dirname "$file")"
  cat >"$file" <<TBD
--- !tapi-tbd-v3
archs: [ i386 ]
platform: macosx
install-name: $name
exports:
  - archs: [ i386 ]
    symbols: [ ${list%, } ]
...
TBD
}

frameworks=System/Library/Frameworks
stub usr/lib/libSystem.tbd /usr/lib/libSystem.B.dylib dyld_stub_binder _printf _fflush _exit _atof _gettimeofday _getenv \
  _malloc _free ___stdoutp
stub "$frameworks/OpenGL.framework/OpenGL.tbd" "/$frameworks/OpenGL.framework/Versions/A/OpenGL" _glClear _glClearColor \
  _glColor3ub _glBegin _glEnd _glVertex2f _glReadPixels _glGetString _glViewport _glPixelStorei
stub "$frameworks/GLUT.framework/GLUT.tbd" "/$frameworks/GLUT.framework/Versions/A/GLUT" _glutInit _glutInitDisplayMode \
  _glutInitWindowSize _glutCreateWindow _glutDisplayFunc _glutReshapeFunc _glutIdleFunc _glutPostRedisplay \
  _glutSwapBuffers _glutMainLoop _glutReshapeWindow

rm -rf "$app"
mkdir -p "$app/Contents/MacOS"
cat >"$app/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleExecutable</key><string>triangle</string>
  <key>CFBundleIdentifier</key><string>app.ironveil.test.mac32</string>
  <key>CFBundleName</key><string>Triangle</string>
  <key>CFBundlePackageType</key><string>APPL</string>
</dict></plist>
PLIST
target=(-arch i386 -mmacosx-version-min=10.8 -isysroot "$(xcrun --show-sdk-path)")
xcrun clang "${target[@]}" -O1 -Wall -Wno-deprecated-declarations -c tests/mac32/triangle.c -o "$out/triangle.o"
# Only the old linker knows i386. It warns that both are deprecated, so -w.
xcrun clang "${target[@]}" -nostdlib -Wl,-ld_classic -Wl,-w -L"$stubs/usr/lib" -F"$stubs/$frameworks" "$out/triangle.o" \
  -framework GLUT -framework OpenGL -lSystem -o "$app/Contents/MacOS/triangle"
file -b "$app/Contents/MacOS/triangle"
