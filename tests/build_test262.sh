# XJS Engine
# tests/build_test262.sh    2026-12-28
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
#
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

# From the XJS checkout. The test binary adds the CLI module loader to the
# C11 host without changing libxjs.a, xjs or the standalone bytecode reader.
set -euo pipefail
out=${1:-build}
cxc=${CXC:-../../cxc/build/cxc2}
cc=${CC:-clang}
if [[ ! -f bench/quickjs/libregexp.h ]]; then
    echo "Missing bench/quickjs/libregexp.h. See README.md for the QuickJS sources." >&2
    exit 1
fi
mkdir -p "$out"
"$cxc" emit-c tests/test262_module.cx --shared --root src -o "$out/test262-lib.c"
"$cc" -std=c11 -O3 -fwrapv -DNDEBUG -D_GNU_SOURCE -D_DARWIN_C_SOURCE \
    -Wno-parentheses-equality -Iinclude -Isrc -I../../cxc0/runtime -Ibench/quickjs \
    "$out/test262-lib.c" tests/test262_host.c src/xjs_stdlib{,_extra}.c \
    bench/quickjs/{libregexp,libunicode,cutils,dtoa}.c -lpthread -lm -o "$out/test262-host"
