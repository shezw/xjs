#!/usr/bin/env bash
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
exec make BUILD_DIR="$out" test262-host
