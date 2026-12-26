#!/usr/bin/env bash
# Builds the pinned liblanguage 0.6.0 for the downloadable Linux tarball.
#
#   tools/liblanguage.sh <dir>
#
# Everything is built under `<dir>` and installed into `<dir>/prefix`:
#
#   prefix/lib/liblanguage.so*            runtime library
#   prefix/lib/pkgconfig/liblanguage.pc   for building Bintana against it
#   prefix/share/liblanguage/es.llpack    the Spanish words and grammar
#   prefix/share/licenses/bintana/liblanguage/  liblanguage, PCRE2 and data notices
#
# **PCRE2 is static and PIC and linked into liblanguage**, so the artifact
# carries no libpcre2 shared library; Ubuntu 24.04's own 10.42 is too old for
# liblanguage 0.6.0 anyway. **liblanguage is pack-only** -- no libxml2 and no
# libhunspell -- because the tarball ships a compressed Spanish pack and no
# loose LanguageTool data. Zlib is required to read the compressed pack.
#
# **The Windows zip and setup do not bundle it**: liblanguage 0.6.0's release
# tag has no Windows port (the upstream `windows` branch is based on 0.4.0 and
# has not been merged), so the Windows artifact would fail at `threads.h`.
# The path helpers below are ready for a future tag that carries that port.
#
# The `spell` CI job still builds the full library with loose data and Hunspell
# spelling to test system dictionaries and the editors' grammar. This script is
# for the shipped Linux artifact; the versions and checksums are pinned here.
set -euo pipefail

dir=${1:?usage: tools/liblanguage.sh <dir>}
LL_LIBLANGUAGE_TAG=${LL_LIBLANGUAGE_TAG:-v0.6.0}
LL_DATA_TAG=${LL_DATA_TAG:-data-2026.12.6-lt68}
PCRE2_TAG=${PCRE2_TAG:-pcre2-10.50}
PCRE2_SHA256=${PCRE2_SHA256:-6b82c13aec938cc8187e31d067277160ebd2262524c3ecd2dbf392511d623e4d}
ES_LLPACK_SHA256=${ES_LLPACK_SHA256:-0ba5cd52cced293f8e171134cdcc87fdebf434b9635ee1b61294c9b71b374177}

mkdir -p "$dir"
dir=$(cd "$dir" && pwd)
prefix="$dir/prefix"

# CMake, pkg-config and MinGW accept mixed (`D:/...`) paths on Windows and
# POSIX paths everywhere else. Shell commands keep the POSIX `$dir`/`$prefix`.
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        native() { cygpath -m "$1"; }
        ;;
    *)
        native() { printf '%s\n' "$1"; }
        ;;
esac
ndir=$(native "$dir")
nprefix=$(native "$prefix")

rm -rf "$dir/pcre2-src" "$dir/pcre2-build" \
       "$dir/liblanguage-src" "$dir/liblanguage-build" "$prefix"
mkdir -p "$dir/pcre2-src" "$prefix"

# --- 1. PCRE2, static with PIC so it links into the shared liblanguage ------
version=${PCRE2_TAG#pcre2-}
if [ ! -f "$dir/pcre2.tar.gz" ]; then
    curl -fsSL \
      "https://github.com/PCRE2Project/pcre2/releases/download/$PCRE2_TAG/pcre2-$version.tar.gz" \
      -o "$dir/pcre2.tar.gz"
fi
echo "$PCRE2_SHA256  $dir/pcre2.tar.gz" | sha256sum -c -
tar -xzf "$dir/pcre2.tar.gz" -C "$dir/pcre2-src" --strip-components=1

cmake -S "$ndir/pcre2-src" -B "$ndir/pcre2-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$nprefix" -DCMAKE_INSTALL_LIBDIR=lib \
    -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DPCRE2_BUILD_PCRE2_16=OFF -DPCRE2_BUILD_PCRE2_32=OFF \
    -DPCRE2_BUILD_PCRE2GREP=OFF -DPCRE2_BUILD_TESTS=OFF
cmake --build "$ndir/pcre2-build" -j"$(nproc)"
cmake --install "$ndir/pcre2-build"

# --- 2. liblanguage itself, pack-only and linked to that PCRE2 --------------
git clone --depth 1 --branch "$LL_LIBLANGUAGE_TAG" \
    https://github.com/liblanguage/liblanguage.git "$dir/liblanguage-src"

PKG_CONFIG_PATH="$nprefix/lib/pkgconfig" \
cmake -S "$ndir/liblanguage-src" -B "$ndir/liblanguage-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$nprefix" -DCMAKE_INSTALL_LIBDIR=lib \
    -DLL_BUILD_SHARED=ON -DLL_BUILD_TOOLS=OFF -DLL_BUILD_TESTS=OFF \
    -DLL_USE_XML=OFF -DLL_USE_HUNSPELL=OFF \
    -DLL_DATA_DIR=/usr/share/liblanguage/es \
    -DLL_DATA_ROOT=/usr/share/liblanguage \
    2>&1 | tee "$dir/liblanguage-configure.log"
grep -q "zlib found; bundle compression enabled" "$dir/liblanguage-configure.log" \
    || { echo "liblanguage: zlib was not found, so the compressed .llpack cannot be read" >&2; exit 1; }
cmake --build "$ndir/liblanguage-build" -j"$(nproc)"
cmake --install "$ndir/liblanguage-build"

# --- 3. the Spanish pack and the notices that must travel with it -----------
mkdir -p "$prefix/share/liblanguage" \
         "$prefix/share/licenses/bintana/liblanguage/data/es"
curl -fsSL \
    "https://github.com/liblanguage/liblanguage/releases/download/$LL_LIBLANGUAGE_TAG/es.llpack" \
    -o "$prefix/share/liblanguage/es.llpack"
echo "$ES_LLPACK_SHA256  $prefix/share/liblanguage/es.llpack" | sha256sum -c -

lic="$prefix/share/licenses/bintana/liblanguage"
cp "$dir/liblanguage-src/LICENSE" "$lic/LICENSE"
cp "$dir/liblanguage-src/THIRD_PARTY_NOTICES.md" "$lic/THIRD_PARTY_NOTICES.md"
cp "$dir/pcre2-src/LICENCE.md" "$lic/LICENSE-PCRE2.md"
for file in LICENSE-LanguageTool.txt LICENSE-spanish-pos-dict.txt; do
    curl -fsSL \
      "https://raw.githubusercontent.com/liblanguage/liblanguage-data/$LL_DATA_TAG/data/es/$file" \
      -o "$lic/data/es/$file"
done
test -s "$lic/data/es/LICENSE-LanguageTool.txt"
test -s "$lic/data/es/LICENSE-spanish-pos-dict.txt"

echo "liblanguage: $LL_LIBLANGUAGE_TAG with PCRE2 $version, Spanish pack $ES_LLPACK_SHA256"
