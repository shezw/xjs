# XJS Engine
# bench/esp32s3/main/CMakeLists.txt    2026-12-30
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

get_filename_component(XJS_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(QJS_DIR "${XJS_ROOT}/bench/quickjs")
set(GEN_HEADER "${CMAKE_CURRENT_BINARY_DIR}/desktop_cases_gen.h")

if(NOT DEFINED BENCH_MODE)
    set(BENCH_MODE "xjs")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/../gen_desktop_cases.py"
            "${XJS_ROOT}/bench/cases" "${GEN_HEADER}"
    RESULT_VARIABLE GEN_RC
)
if(NOT GEN_RC EQUAL 0)
    message(FATAL_ERROR "Failed to generate desktop_cases_gen.h (rc=${GEN_RC})")
endif()

set(COMP_SRCS "esp32s3_bench.c")
set(COMP_INCS "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
set(COMP_DEFS "BENCH_MODE_NAME=\"${BENCH_MODE}\"" "XJS_NO_JIT=1" "NDEBUG")

if(DEFINED XJS_WITH_EXT_APPS AND XJS_WITH_EXT_APPS)
    if(NOT DEFINED XJS_EXT_APPS_DIR OR XJS_EXT_APPS_DIR STREQUAL "")
        message(FATAL_ERROR "XJS_WITH_EXT_APPS=1 requires -DXJS_EXT_APPS_DIR=<external apps dir>")
    endif()
    set(EXT_APPS_HEADER "${CMAKE_CURRENT_BINARY_DIR}/ext_app_bundles_gen.h")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${XJS_ROOT}/bench/gen_real_app_bundles.py"
                --apps-dir "${XJS_EXT_APPS_DIR}" --out "${EXT_APPS_HEADER}"
        RESULT_VARIABLE EXT_RC
    )
    if(NOT EXT_RC EQUAL 0)
        message(FATAL_ERROR "Failed to generate ext_app_bundles_gen.h (rc=${EXT_RC})")
    endif()
    list(APPEND COMP_DEFS "XJS_WITH_EXT_APPS=1" "XJS_EXT_APP_BUNDLES_HEADER=\"${EXT_APPS_HEADER}\"")
endif()

if(BENCH_MODE STREQUAL "xjs")
    # 100% standalone native XJS: zero files/headers from bench/quickjs.
    list(APPEND COMP_SRCS
        "${XJS_ROOT}/src/xjs.c"
        "${XJS_ROOT}/src/xjs_stdlib.c"
        "${XJS_ROOT}/src/xjs_stdlib_extra.c"
    )
    list(APPEND COMP_INCS "${XJS_ROOT}/include" "${XJS_ROOT}/src")
    list(APPEND COMP_DEFS "BENCH_ENGINE_XJS=1" "BENCH_HAS_XJS_STDLIB=1" "BENCH_ENGINE_QJS=0")
elseif(BENCH_MODE STREQUAL "xjs_core")
    # 100% standalone core XJS (compiler + VM + GC + .xjb, without optional ES2022 stdlib).
    list(APPEND COMP_SRCS "${XJS_ROOT}/src/xjs.c")
    list(APPEND COMP_INCS "${XJS_ROOT}/include" "${XJS_ROOT}/src")
    list(APPEND COMP_DEFS "BENCH_ENGINE_XJS=1" "BENCH_HAS_XJS_STDLIB=0" "BENCH_ENGINE_QJS=0")
elseif(BENCH_MODE STREQUAL "qjs")
    # 100% standalone upstream QuickJS 2026-06-04: zero files/headers from XJS.
    set(QJS_SRCS
        "${QJS_DIR}/quickjs.c"
        "${QJS_DIR}/libregexp.c"
        "${QJS_DIR}/libunicode.c"
        "${QJS_DIR}/cutils.c"
        "${QJS_DIR}/dtoa.c"
    )
    list(APPEND COMP_SRCS ${QJS_SRCS})
    list(APPEND COMP_INCS "${QJS_DIR}")
    list(APPEND COMP_DEFS "BENCH_ENGINE_XJS=0" "BENCH_HAS_XJS_STDLIB=0" "BENCH_ENGINE_QJS=1")
endif()

idf_component_register(
    SRCS ${COMP_SRCS}
    INCLUDE_DIRS ${COMP_INCS}
    REQUIRES esp_timer esp_hw_support heap spi_flash pthread esp_driver_uart
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE ${COMP_DEFS})
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -fwrapv -fjump-tables -ftree-switch-conversion)

if(BENCH_MODE STREQUAL "xjs" OR BENCH_MODE STREQUAL "xjs_core")
    # Keep hot interpreter/heap/API at -O3 while engine.inc compiles cold compiler/JSON/RegExp/BigInt
    # at -Os and stdlib units compile at -Os so hot loops fit ESP32-S3's 32 KiB I-Cache.
    set_source_files_properties("${XJS_ROOT}/src/xjs.c" PROPERTIES
        COMPILE_OPTIONS "-O3;-std=c11;-fwrapv;-Wno-error=maybe-uninitialized"
    )
    foreach(xsrc IN ITEMS "${XJS_ROOT}/src/xjs_stdlib.c" "${XJS_ROOT}/src/xjs_stdlib_extra.c")
        if(xsrc IN_LIST COMP_SRCS)
            set_source_files_properties("${xsrc}" PROPERTIES
                COMPILE_OPTIONS "-Os;-std=c11;-fwrapv;-Wno-error=maybe-uninitialized"
            )
        endif()
    endforeach()
elseif(BENCH_MODE STREQUAL "qjs")
    foreach(qsrc IN LISTS QJS_SRCS)
        set_source_files_properties("${qsrc}" PROPERTIES
            COMPILE_OPTIONS "-O3;-std=gnu11;-fwrapv;-fno-strict-aliasing;-funsigned-char;-DCONFIG_VERSION=\"2026-06-04\";-include;${CMAKE_CURRENT_LIST_DIR}/qjs_esp_compat.h;-Wno-error;-Wno-maybe-uninitialized;-Wno-format;-Wno-incompatible-pointer-types;-Wno-implicit-fallthrough;-Wno-sign-compare;-Wno-unused-parameter;-Wno-missing-field-initializers;-Wno-array-bounds;-Wno-format-truncation"
        )
    endforeach()
endif()
