# XJS Engine
# bench/esp32s3/CMakeLists.txt    2026-12-30
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED BENCH_MODE)
    set(BENCH_MODE "xjs")
endif()

set(VALID_BENCH_MODES "xjs" "xjs_core" "qjs")
if(NOT BENCH_MODE IN_LIST VALID_BENCH_MODES)
    message(FATAL_ERROR "Invalid BENCH_MODE='${BENCH_MODE}'. Expected one of standalone modes: ${VALID_BENCH_MODES}")
endif()

message(STATUS "XJS ESP32-S3 Standalone Benchmark Mode: ${BENCH_MODE}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(xjs_esp32s3_${BENCH_MODE})
