#!/bin/sh
# Builds the browser version of the game into build/web (oniria.js and
# oniria.wasm) with Emscripten. The website loads it from its "Play it in the
# browser" section. Fetches raylib's WebAssembly release on first run.
#
# Needs: em++ on the PATH (from the Emscripten SDK), curl and unzip.
#
# Songs of your own are chosen through the page, which copies them into the
# program's in-memory file system: they are never uploaded. There are no song
# folders in a web page, and nothing is saved between visits.
set -e
ROOT="$(cd "$(dirname "$0")" && pwd)"
VERSION=6.2
NAME="raylib-${VERSION}_webassembly"
RAYLIB="$ROOT/third_party/raylib-web"

if [ ! -f "$RAYLIB/include/raylib.h" ]; then
    mkdir -p "$ROOT/third_party"
    echo "Downloading raylib $VERSION for WebAssembly"
    curl -fsSL -o "$ROOT/third_party/$NAME.zip" "https://github.com/raysan5/raylib/releases/download/$VERSION/$NAME.zip"
    unzip -q -o "$ROOT/third_party/$NAME.zip" -d "$ROOT/third_party"
    rm -rf "$RAYLIB"
    mv "$ROOT/third_party/$NAME" "$RAYLIB"
    rm "$ROOT/third_party/$NAME.zip"
fi

# FLAC decoding: dr_flac.h from the same raylib release's sources, as in build.sh.
FLAC="$ROOT/third_party/dr_libs/dr_flac.h"
if [ ! -f "$FLAC" ]; then
    mkdir -p "$ROOT/third_party/dr_libs"
    echo "Downloading dr_flac.h"
    curl -fsSL -o "$FLAC" "https://raw.githubusercontent.com/raysan5/raylib/$VERSION/src/external/dr_flac.h"
    if ! echo "4c4ecf25e31e0766871db99e31c1867524bf5aa5cd1b5e442177ffbeb6c0c183  $FLAC" | sha256sum -c - >/dev/null 2>&1; then
        rm -f "$FLAC"
        echo "SHA-256 mismatch for dr_flac.h" >&2
        exit 1
    fi
fi

mkdir -p "$ROOT/build/web"
em++ -std=c++17 -O2 -ffast-math -fno-finite-math-only -DNDEBUG -DPLATFORM_WEB -Wall -Wno-missing-field-initializers \
    -I"$RAYLIB/include" -I"$ROOT/third_party/dr_libs" \
    "$ROOT/src/main.cpp" "$ROOT/src/analysis.cpp" "$ROOT/src/melody.cpp" "$ROOT/src/sfx.cpp" "$ROOT/src/platform_win.cpp" "$ROOT/src/flac.cpp" \
    "$RAYLIB/lib/libraylib.web.a" \
    -sUSE_GLFW=3 -sGL_ENABLE_GET_PROC_ADDRESS -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=4MB -sENVIRONMENT=web \
    -sEXPORTED_FUNCTIONS=_main,_WebLane,_WebSetActive,_WebAddSongs -sEXPORTED_RUNTIME_METHODS=FS,ccall \
    -o "$ROOT/build/web/oniria.js"
echo "Built $ROOT/build/web/oniria.js"
