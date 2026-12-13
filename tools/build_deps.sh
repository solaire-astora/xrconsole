#!/bin/sh
# Rebuilds third_party/prebuilt/<abi>: libchiaki and the libraries it links (OpenSSL, curl, json-c,
# miniupnpc, nanopb, jerasure, gf-complete) as static libraries, from the pinned chiaki-ng
# checkout, with the NDK and CMake the Vibe Lab build service uses. Commit the result.
#
# Run tools/setup.sh first (chiaki-ng + tools/venv). Needs network access (OpenSSL / json-c /
# miniupnpc tarballs), Perl and make (OpenSSL); none of that is needed by the normal app build.
#
#   tools/build_deps.sh            # arm64-v8a
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ABI=arm64-v8a
API=30                      # = minSdk
NDK_VERSION=27.2.12479018   # = ndkVersion in app/build.gradle (what the build service has)
CMAKE_VERSION=3.22.1

SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
if [ -z "$SDK" ] && [ -f "$ROOT/local.properties" ]; then
    SDK="$(sed -n 's/^sdk\.dir=//p' "$ROOT/local.properties")"
fi
NDK="$SDK/ndk/$NDK_VERSION"
CMAKE="$SDK/cmake/$CMAKE_VERSION/bin/cmake"
NINJA="$SDK/cmake/$CMAKE_VERSION/bin/ninja"
for f in "$NDK/build/cmake/android.toolchain.cmake" "$CMAKE" "$NINJA"; do
    [ -e "$f" ] || { echo "missing $f (install NDK $NDK_VERSION and CMake $CMAKE_VERSION with sdkmanager)" >&2; exit 1; }
done
[ -x "$ROOT/tools/venv/bin/python3" ] || { echo "run tools/setup.sh first" >&2; exit 1; }
STRIP="$(ls "$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip | head -1)"

BUILD="$ROOT/build/deps-$ABI"
OUT="$ROOT/third_party/prebuilt/$ABI"
CHIAKI="$ROOT/third_party/chiaki-ng"

"$CMAKE" -S "$ROOT/app/src/main/cpp" -B "$BUILD" -G Ninja \
    -DCMAKE_MAKE_PROGRAM="$NINJA" \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=$ABI -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_shared \
    -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON \
    -DCMAKE_BUILD_TYPE=Release \
    -DXRCONSOLE_DEPS_FROM_SOURCE=ON \
    -DPROTOC="$ROOT/tools/protoc" \
    -DPYTHON_EXECUTABLE="$ROOT/tools/venv/bin/python3"
"$CMAKE" --build "$BUILD" --target chiaki-lib libcurl_static

rm -rf "$OUT"
mkdir -p "$OUT/lib" "$OUT/include"
for lib in \
    chiaki-lib/libchiaki.a \
    chiaki-third-party/curl/lib/libcurl.a \
    _deps/json-c-build/libjson-c.a \
    _deps/miniupnpc-build/libminiupnpc.a \
    chiaki-third-party/nanopb/libprotobuf-nanopb.a \
    chiaki-third-party/libjerasure.a \
    chiaki-third-party/libgf_complete.a \
    openssl-install-prefix/lib/libssl.a \
    openssl-install-prefix/lib/libcrypto.a; do
    cp "$BUILD/$lib" "$OUT/lib/"
    "$STRIP" --strip-debug "$OUT/lib/$(basename "$lib")"
done
cp -R "$CHIAKI/lib/include/chiaki" "$OUT/include/"
cp "$BUILD/chiaki-lib/include/chiaki/config.h" "$OUT/include/chiaki/"
cp -R "$CHIAKI/third-party/curl/include/curl" "$OUT/include/"
find "$OUT/include/curl" -type f ! -name '*.h' -delete

{
    echo "Built by tools/build_deps.sh; rebuild instead of editing. Release, android-$API, NDK $NDK_VERSION, debug info stripped."
    echo "curl CA bundle: /data/data/dev.xrconsole/files/cacert.pem (see app/src/main/cpp/CMakeLists.txt)"
    echo
    echo "chiaki-ng   https://github.com/streetpea/chiaki-ng @ $(git -C "$CHIAKI" rev-parse HEAD) (AGPL-3.0)"
    git -C "$CHIAKI" submodule status third-party/curl third-party/nanopb third-party/jerasure third-party/gf-complete \
        | awk '{ printf "  %-22s %s\n", $2, $1 }'
    for m in OpenSSL Jsonc Miniupnpc; do
        sed -n 's/^[[:space:]]*URL \(http[^ ]*\).*/\1/p' "$CHIAKI/cmake/${m}ExternalProject.cmake" | head -1 | sed "s/^/$m  /"
    done
} > "$OUT/SOURCES.txt"
du -sh "$OUT/lib"/*.a
echo "prebuilt libraries in ${OUT#$ROOT/}"
