# XJS Engine
# Makefile    2026-12-30
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

# The core needs only a C11 compiler. Each entry builds a single translation
# unit so the VM, value helpers and property caches can inline across modules.
BUILD_DIR ?= build
QJS_DIR ?= bench/quickjs
PYTHON ?= python3
CFLAGS ?= -O3
XJS_NO_JIT ?= 1
WITH_REGEXP ?= 0

# Optional external-project and chip-specific benchmark gates (disabled by default;
# when set to 1, require explicit environment/make variables).
ENABLE_ASTER_BENCH ?= 0
ENABLE_EXT_APPS_BENCH ?= 0
ENABLE_ESP32S3_BENCH ?= 0
ENABLE_RK3506_BENCH ?= 0

B := $(BUILD_DIR)
CORE := $(wildcard src/core/*.c src/core/*.h src/core/*.inc include/*.h)
STDLIB := src/xjs_stdlib.c src/xjs_stdlib_extra.c
STD_DEPS := $(STDLIB) $(wildcard src/*.inc src/*.h)
REGEXP := $(addprefix $(QJS_DIR)/,libregexp.c libunicode.c cutils.c dtoa.c)
RE_DEPS := $(REGEXP) $(wildcard $(QJS_DIR)/*.h)
COMMON := -std=c11 -fwrapv -D_GNU_SOURCE -D_DARWIN_C_SOURCE -Iinclude -Isrc

ifeq ($(XJS_NO_JIT),1)
COMMON += -DXJS_NO_JIT=1
else ifeq ($(XJS_NO_JIT),0)
COMMON += -DXJS_ENABLE_JIT=1
else
$(error XJS_NO_JIT must be 0 or 1)
endif
ifeq ($(WITH_REGEXP),1)
CLI_FLAGS := -DXJS_WITH_REGEXP=1 -I$(QJS_DIR)
CLI_SRC := $(REGEXP)
CLI_DEPS := $(RE_DEPS)
else ifneq ($(WITH_REGEXP),0)
$(error WITH_REGEXP must be 0 or 1)
endif

ifneq ($(findstring darwin,$(shell $(CC) -dumpmachine)),)
SIZE_FLAGS ?= -Oz -Wl,-dead_strip -Wl,-x
else
SIZE_FLAGS ?= -Os -ffunction-sections -fdata-sections -Wl,--gc-sections -s
endif

CC_CMD = $(CC) $(CPPFLAGS) $(CFLAGS) $(COMMON)
RELEASE = $(CC_CMD) -DNDEBUG
TEST_CC = $(CC_CMD) -I$(QJS_DIR) -UNDEBUG
LIBS = -lpthread -lm $(LDLIBS)

.PHONY: all small test check test262-host test262 bench hot-paths bindings \
        bench-optional bench-aster bench-ext-apps bench-esp32s3 bench-rk3506 FORCE
all: $(B)/xjs $(B)/xjs-rt $(B)/libxjs.a
small: $(B)/xjs_sz $(B)/xjs-rt

$(B):
	mkdir -p "$@"

# Changing build mode or compiler flags must invalidate previous binaries.
$(B)/.xjs-config: FORCE | $(B)
	@printf '%s\n' '$(RELEASE)' '$(AR)' '$(SIZE_FLAGS)' '$(CLI_FLAGS)' '$(TEST_CC)' '$(LDFLAGS)' '$(LIBS)' > "$@.tmp"
	@if cmp -s "$@.tmp" "$@"; then rm -f "$@.tmp"; else mv "$@.tmp" "$@"; fi

$(B)/libxjs.o: src/xjs.c $(CORE) Makefile $(B)/.xjs-config
	$(RELEASE) -c $< -o $@

$(B)/libxjs.a: $(B)/libxjs.o
	$(AR) rcs $@.tmp $<
	mv $@.tmp $@

$(B)/xjs: src/main.c $(CORE) $(CLI_DEPS) Makefile $(B)/.xjs-config
	$(RELEASE) $(CLI_FLAGS) $< $(CLI_SRC) $(LDFLAGS) $(LIBS) -o $@

$(B)/xjs_sz: src/main.c $(CORE) $(CLI_DEPS) Makefile $(B)/.xjs-config
	$(RELEASE) $(SIZE_FLAGS) $(CLI_FLAGS) $< $(CLI_SRC) $(LDFLAGS) $(LIBS) -o $@

$(B)/xjs-rt: src/runtime_main.c $(CORE) $(CLI_DEPS) Makefile $(B)/.xjs-config
	$(RELEASE) $(SIZE_FLAGS) $(CLI_FLAGS) $< $(CLI_SRC) $(LDFLAGS) -lm $(LDLIBS) -o $@

$(B)/c_host_test: tests/c_host_test.c $(STD_DEPS) $(RE_DEPS) $(B)/libxjs.a
	$(TEST_CC) -DXJS_WITH_REGEXP=1 $< $(STDLIB) $(B)/libxjs.a $(REGEXP) $(LDFLAGS) $(LIBS) -o $@

$(B)/stdlib_test: tests/stdlib_test.c $(STD_DEPS) $(RE_DEPS) $(B)/libxjs.a
	$(TEST_CC) -DXJS_WITH_REGEXP=1 $< $(STDLIB) $(B)/libxjs.a $(REGEXP) $(LDFLAGS) $(LIBS) -o $@

$(B)/test262-host: tests/test262_module.c tests/test262_host.c $(CORE) $(STD_DEPS) $(RE_DEPS) Makefile $(B)/.xjs-config
	$(TEST_CC) -DXJS_WITH_REGEXP=1 $< tests/test262_host.c $(STDLIB) $(REGEXP) $(LDFLAGS) $(LIBS) -o $@

test: all
	$(B)/xjs --build-info
	$(B)/xjs --no-jit selftest
	$(B)/xjs --no-jit run tests/hot_paths.js
	$(B)/xjs compile tests/esm/app.mjs $(B)/app.xjb
	$(B)/xjs --no-jit run-bc $(B)/app.xjb
	$(B)/xjs-rt $(B)/app.xjb
	$(B)/xjs compile tests/hot_paths.js $(B)/hot.xjb
	$(B)/xjs-rt $(B)/hot.xjb

check: test $(B)/c_host_test $(B)/stdlib_test
	$(B)/c_host_test
	$(B)/c_host_test --stress
	$(B)/stdlib_test
	$(PYTHON) -B tests/semantics.py --build $(B) $(SUITE_FLAGS)
	$(PYTHON) -B tests/modules.py --build $(B) $(SUITE_FLAGS)
ifeq ($(WITH_REGEXP),1)
	$(PYTHON) -B tests/regexp.py --build $(B) $(SUITE_FLAGS)
endif

test262-host: $(B)/test262-host

test262: test262-host
	XJS_BUILD_DIR=$(B) $(PYTHON) -B tests/test262_runner_test.py
	$(PYTHON) -B tests/run_test262.py --build $(B) --no-jit $(TEST262_FLAGS)

# Compile QuickJS with the same toolchain and optimizer as the XJS archive.
# QuickJS uses GNU asm for its ARM yield instruction.
$(B)/bench-quickjs.o: $(QJS_DIR)/quickjs.c $(QJS_DIR)/VERSION $(RE_DEPS) Makefile $(B)/.xjs-config
	$(RELEASE) -std=gnu11 -DCONFIG_VERSION=\"$(shell cat $(QJS_DIR)/VERSION)\" -c $< -o $@

$(B)/hot_paths: bench/hot_paths.c $(B)/libxjs.a $(B)/bench-quickjs.o $(RE_DEPS)
	$(RELEASE) -I$(QJS_DIR) $< $(B)/libxjs.a $(B)/bench-quickjs.o $(REGEXP) $(LDFLAGS) $(LIBS) -o $@

hot-paths: $(B)/hot_paths
	$(B)/hot_paths

$(B)/bindings-xjs-native: bench/host_bindings_xjs.c $(STD_DEPS) $(B)/libxjs.a
	$(RELEASE) $< $(STDLIB) $(B)/libxjs.a $(LDFLAGS) $(LIBS) -o $@

$(B)/bindings-qjs: bench/host_bindings.c $(B)/bench-quickjs.o $(RE_DEPS)
	$(RELEASE) -I$(QJS_DIR) $< $(B)/bench-quickjs.o $(REGEXP) $(LDFLAGS) $(LIBS) -o $@

bindings: $(B)/bindings-xjs-native $(B)/bindings-qjs
	sh bench/bindings.sh $^

bench: all small
	QJS=$(QJS_DIR)/qjs XJS_BUILD_DIR=$(B) bash bench/compare.sh

# ─── Opt-in External Project & Chip-Specific Benchmarks (off by default) ─────
bench-aster:
	@if [ "$(ENABLE_ASTER_BENCH)" != "1" ]; then \
		echo "SKIP: bench-aster is disabled by default (pass ENABLE_ASTER_BENCH=1 with ASTER_SRC, ASTER_LIB_DIR, ASTER_FONT_PATH)." >&2; exit 2; \
	fi
	bash bench/aster_real_bench/build_and_run.sh

bench-ext-apps: $(B)/libxjs.a $(B)/bench-quickjs.o
	@if [ "$(ENABLE_EXT_APPS_BENCH)" != "1" ]; then \
		echo "SKIP: bench-ext-apps is disabled by default (pass ENABLE_EXT_APPS_BENCH=1 XJS_EXT_APPS_DIR=<dir>)." >&2; exit 2; \
	fi
	@if [ -z "$(XJS_EXT_APPS_DIR)" ]; then \
		echo "ERROR: ENABLE_EXT_APPS_BENCH=1 requires XJS_EXT_APPS_DIR=<dir containing manifest.json or */app.js>." >&2; exit 2; \
	fi
	$(PYTHON) bench/gen_real_app_bundles.py --apps-dir "$(XJS_EXT_APPS_DIR)" --out "$(B)/ext_app_bundles_gen.h"
	$(RELEASE) -DXJS_WITH_EXT_APPS=1 -DXJS_EXT_APP_BUNDLES_HEADER=\"$(abspath $(B)/ext_app_bundles_gen.h)\" -DBENCH_ENGINE_XJS=1 -DBENCH_ENGINE_QJS=0 -Ibench bench/real_project_bench.c $(STDLIB) $(B)/libxjs.a $(LDFLAGS) $(LIBS) -o $(B)/ext-apps-xjs
	$(RELEASE) -std=gnu11 -DXJS_WITH_EXT_APPS=1 -DXJS_EXT_APP_BUNDLES_HEADER=\"$(abspath $(B)/ext_app_bundles_gen.h)\" -DBENCH_ENGINE_XJS=0 -DBENCH_ENGINE_QJS=1 -I$(QJS_DIR) -Ibench bench/real_project_bench.c $(B)/bench-quickjs.o $(REGEXP) $(LDFLAGS) $(LIBS) -o $(B)/ext-apps-qjs
	$(B)/ext-apps-xjs
	$(B)/ext-apps-qjs

bench-esp32s3:
	@if [ "$(ENABLE_ESP32S3_BENCH)" != "1" ]; then \
		echo "SKIP: bench-esp32s3 is disabled by default (pass ENABLE_ESP32S3_BENCH=1 IDF_PATH=<esp-idf>)." >&2; exit 2; \
	fi
	./bench/esp32s3/run_esp32s3.sh build-all

bench-rk3506:
	@if [ "$(ENABLE_RK3506_BENCH)" != "1" ]; then \
		echo "SKIP: bench-rk3506 is disabled by default (pass ENABLE_RK3506_BENCH=1 RK3506_FIXTURE_DIR=<dir> RK3506_BIN_DIR=<dir>)." >&2; exit 2; \
	fi
	@if [ -z "$(RK3506_FIXTURE_DIR)" ] || [ -z "$(RK3506_BIN_DIR)" ]; then \
		echo "ERROR: ENABLE_RK3506_BENCH=1 requires RK3506_FIXTURE_DIR=<dir> and RK3506_BIN_DIR=<dir>." >&2; exit 2; \
	fi
	sh bench/rk3506-aster.sh "$(RK3506_FIXTURE_DIR)" "$(RK3506_BIN_DIR)" "$(RK3506_OLD_BIN)"

bench-optional:
	@if [ "$(ENABLE_ASTER_BENCH)" = "1" ]; then $(MAKE) bench-aster; fi
	@if [ "$(ENABLE_EXT_APPS_BENCH)" = "1" ]; then $(MAKE) bench-ext-apps; fi
	@if [ "$(ENABLE_ESP32S3_BENCH)" = "1" ]; then $(MAKE) bench-esp32s3; fi
	@if [ "$(ENABLE_RK3506_BENCH)" = "1" ]; then $(MAKE) bench-rk3506; fi
