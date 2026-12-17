#!/bin/bash
# Build the Linux release folder: the three games (EBA, OE1, OE2) and the launcher (eba-recomp),
# with SDL3 beside them in lib/ (the executables look there first: rpath $ORIGIN/lib).
#
# Needs: clang, cmake, ninja, patchelf, and SDL3 3.2+ (a system package, or one built from source:
# SDL3_PREFIX=/path/to/its/install). The recompiled trees (build/recomp, build/oe1/recomp,
# build/oe2/recomp) come from ndskit as on Windows; nothing of a game is in the output.
#
#   SDL3_PREFIX=/opt/sdl3 EBA_VERSION=1.3.3 tools/build_linux.sh
#
# Out: dist/eba-recomp-linux-v$EBA_VERSION/. The glibc floor is the build machine's: build on the
# oldest distro you want to support (Ubuntu 22.04 gives glibc 2.35).
# The release is one tar.gz, dist/eba-recomp-linux-v$EBA_VERSION-x86_64.tar.gz.
set -e
cd "$(dirname "$0")/.."
ver=${EBA_VERSION:-$(sed -n 's/^set(EBA_VERSION "\([^"]*\)".*/\1/p' cmake/eba.cmake)}
prefix=${SDL3_PREFIX:+-DCMAKE_PREFIX_PATH=$SDL3_PREFIX}
common="-G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release $prefix"

# ndskit writes the runtime's absolute path into each generated CMakeLists.txt (F:/... on Windows):
# made relative, which both platforms take
for d in build/recomp build/oe1/recomp build/oe2/recomp; do
    rel=$(realpath --relative-to="$d" ndskit/runtime)
    sed -i "s#^set(NDSKIT_RUNTIME .*#set(NDSKIT_RUNTIME \"\${CMAKE_CURRENT_LIST_DIR}/$rel\")#" "$d/CMakeLists.txt"
done

for d in build/recomp build/oe1/recomp build/oe2/recomp; do
    cmake -S "$d" -B "$d/linux" $common -DNDSKIT_EXTRA="$PWD/cmake/eba.cmake" -DEBA_RELEASE=ON -DEBA_VERSION="$ver" \
        ${EBA_LEADERBOARD_URL:+-DEBA_LEADERBOARD_URL=$EBA_LEADERBOARD_URL} > /dev/null
    ninja -C "$d/linux" ndsrun
done
cmake -S launcher -B build/launcher_linux $common -DEBA_VERSION="$ver" > /dev/null
ninja -C build/launcher_linux

out=dist/eba-recomp-linux-v$ver
rm -rf "$out"
mkdir -p "$out/lib" "$out/licenses"
cp build/recomp/linux/ndsrun "$out/EBA"
cp build/oe1/recomp/linux/ndsrun "$out/OE1"
cp build/oe2/recomp/linux/ndsrun "$out/OE2"
cp build/launcher_linux/eba-recomp "$out/eba-recomp"
sdl=$(ldd "$out/EBA" | awk '/libSDL3\.so/ {print $3}')
cp -L "$sdl" "$out/lib/libSDL3.so.0"
for f in EBA OE1 OE2 eba-recomp; do
    patchelf --set-rpath '$ORIGIN/lib' "$out/$f"
    strip "$out/$f"
done
strip "$out/lib/libSDL3.so.0"
# Unlock All's start saves (eba_unlock.cpp): the progress block only, no scores, no replays
mkdir -p "$out/unlock" && cp unlock/*.dat "$out/unlock/"
cp LICENSE "$out/"
cp docs/LINUX_README.txt "$out/README.txt"
cp third_party/SDL3_LICENSE.txt "$out/licenses/SDL3.txt"
cp third_party/imgui/LICENSE.txt "$out/licenses/imgui.txt"
cp third_party/rcheevos/LICENSE "$out/licenses/rcheevos.txt"
tar -C dist -czf "$out-x86_64.tar.gz" "$(basename "$out")"
echo "built $out-x86_64.tar.gz"
