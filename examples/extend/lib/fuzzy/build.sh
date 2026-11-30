#!/usr/bin/env sh
# Builds fuzzy.so, the native half of this library, beside this file.
#
#   lib/fuzzy/build.sh
#
# A plugin compiles against one header and links nothing, so the build is one
# compiler line. The header is found the way a plugin outside this tree would
# find it -- `pkg-config bintana` -- with two fallbacks: an installed runtime
# that ships no .pc, and this example sitting in the runtime's own checkout.
#
# Without fuzzy.so the library runs in JavaScript; with it the runtime loads it
# before Fuzzy.js. Remove it to go back. (Windows names it fuzzy.dll, macOS
# fuzzy.dylib; this script is the Linux line.)
set -eu
cd "$(dirname "$0")"

CC=${CC:-cc}
if pkg-config --exists bintana 2>/dev/null; then
    CFLAGS_BTA=$(pkg-config --cflags bintana)
elif [ -f ../../../../runtime/include/bta_plugin.h ]; then
    CFLAGS_BTA="-I../../../../runtime/include"
elif [ -f /usr/include/bintana/bta_plugin.h ]; then
    CFLAGS_BTA="-I/usr/include/bintana"
else
    echo "build.sh: bta_plugin.h not found -- set PKG_CONFIG_PATH to the runtime's" >&2
    echo "          build/pkgconfig, or install the runtime's headers" >&2
    exit 2
fi

$CC -shared -fPIC -O2 -Wall -Wextra $CFLAGS_BTA fuzzy.c -o fuzzy.so
echo "built $(pwd)/fuzzy.so"
