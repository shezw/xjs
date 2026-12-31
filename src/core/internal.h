/*
 * XJS Engine
 * src/core/internal.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_INTERNAL_H
#define XJS_INTERNAL_H

#include "xjs.h"
#include "xjs_build.h"
#include "xjs_regex.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef XJS_AMALGAMATION
#define XJS_LOCAL static inline
#elif defined(__GNUC__) || defined(__clang__)
#define XJS_LOCAL __attribute__((visibility("hidden")))
#else
#define XJS_LOCAL
#endif

#if defined(__GNUC__) || defined(__clang__)
#define XJS_LIKELY(x)   __builtin_expect(!!(x), 1)
#define XJS_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define XJS_HOT_INLINE  static inline __attribute__((always_inline))
#define XJS_NOINLINE    __attribute__((noinline))
#else
#define XJS_LIKELY(x)   (x)
#define XJS_UNLIKELY(x) (x)
#define XJS_HOT_INLINE  static inline
#define XJS_NOINLINE
#endif

#if defined(ESP_PLATFORM) && defined(__GNUC__)
#define XJS_IRAM_ATTR __attribute__((section(".iram1.xjs")))
#define XJS_DRAM_ATTR __attribute__((section(".dram1.xjs")))
#else
#define XJS_IRAM_ATTR
#define XJS_DRAM_ATTR
#endif

#if defined(XJS_ARM64) || defined(XJS_ARM32)
#include "xjs_jit_mem.h"
#endif

// Non-owning UTF-8 slice. Literal lengths exclude the trailing NUL.
typedef struct {
    const uint8_t *ptr;
    size_t len;
} StrView;
#define STR(s) ((StrView){(const uint8_t *)(s), sizeof(s) - 1u})

static inline StrView str_view(const char *s) {
    return (StrView){(const uint8_t *)s, strlen(s)};
}

// These checks also protect the fixed-size scratch arrays in release builds.
static inline size_t checked_index(size_t index, size_t length) {
    if (index >= length) {
        fprintf(stderr, "XJS array index %zu exceeds length %zu\n", index, length);
        abort();
    }
    return index;
}

typedef XjsVal JsVal;
typedef struct {
    uint32_t shape;
    uint16_t slot;
} ShapeSlot;
typedef struct {
    uint32_t proto;
    uint16_t captures;
} CompiledFunction;

typedef struct Utf16Cursor Utf16Cursor;
typedef struct AtomEntry AtomEntry;
typedef struct UpvalDesc UpvalDesc;
typedef struct FnProto FnProto;
typedef struct XjbImage XjbImage;
typedef struct SharedModule SharedModule;
typedef struct XjsMem XjsMem;
typedef struct BigDigits BigDigits;
typedef struct HostExoticOps HostExoticOps;
typedef struct HostClassEntry HostClassEntry;
typedef struct HostNativeEntry HostNativeEntry;
typedef struct BuiltinEntry BuiltinEntry;
typedef struct JsPropDesc JsPropDesc;
typedef struct JsObjectAux JsObjectAux;
typedef struct JsSymbolEntry JsSymbolEntry;
typedef struct ExtPinEntry ExtPinEntry;
typedef struct JsObject JsObject;
typedef struct JsArray JsArray;
typedef struct JsTypedArray JsTypedArray;
typedef struct WideText WideText;
typedef struct StringPool StringPool;
typedef struct ShortStrings ShortStrings;
typedef struct LocalStr LocalStr;
typedef struct JsUpval JsUpval;
typedef struct JsClosure JsClosure;
typedef struct JsClass JsClass;
typedef struct PromiseReaction PromiseReaction;
typedef struct JsPromise JsPromise;
typedef struct JsPromiseAllState JsPromiseAllState;
typedef struct AsyncTrySave AsyncTrySave;
typedef struct JsAsyncFrame JsAsyncFrame;
typedef struct Microtask Microtask;
typedef struct MapEntry MapEntry;
typedef struct JsMap JsMap;
typedef struct Shape Shape;
typedef struct OwnKeys OwnKeys;
typedef struct IcEntry IcEntry;
typedef struct TransferRecord TransferRecord;
typedef struct TransferBin TransferBin;
typedef struct FinRegCell FinRegCell;
typedef struct EvalCheckpoint EvalCheckpoint;
typedef struct IsolateHeap IsolateHeap;
typedef struct JsonWriter JsonWriter;
typedef struct JsonParser JsonParser;
typedef struct RegexInput RegexInput;
typedef struct RegexHistory RegexHistory;
typedef struct Token Token;
typedef struct NestedFn NestedFn;
typedef struct ModuleBinding ModuleBinding;
typedef struct ModuleScope ModuleScope;
typedef struct LocalVar LocalVar;
typedef struct SpillVar SpillVar;
typedef struct LoopPatch LoopPatch;
typedef struct LoopCtx LoopCtx;
typedef struct ClassMember ClassMember;
typedef struct FuncScope FuncScope;
typedef struct ParamSpec ParamSpec;
typedef struct HoistedFn HoistedFn;
typedef struct ScopeSlot ScopeSlot;
typedef struct WithScope WithScope;
typedef struct Compiler Compiler;
typedef struct CallFrame CallFrame;
typedef struct TryHandler TryHandler;
typedef struct VmIsolate VmIsolate;
typedef struct StrBuf StrBuf;
typedef struct ModNode ModNode;
typedef struct ModuleLoader ModuleLoader;
typedef struct BufferWaiter BufferWaiter;
typedef struct WorkerTask WorkerTask;
typedef struct MultiCoreReport MultiCoreReport;
typedef struct BinHandoffReport BinHandoffReport;
typedef struct JitEnv JitEnv;
typedef struct A64JumpPatch A64JumpPatch;
typedef struct A64Buf A64Buf;
typedef struct LoopReg LoopReg;
typedef struct LoopField LoopField;
typedef struct A64Loop A64Loop;
typedef struct JitProto JitProto;
typedef struct JitState JitState;
typedef struct JitArm32Env JitArm32Env;
typedef struct A32JumpPatch A32JumpPatch;
typedef struct A32Buf A32Buf;
typedef struct JitArm32Proto JitArm32Proto;
typedef struct JitArm32State JitArm32State;

#include "value.h"
#include "utf16.h"
#include "bytecode.h"
#include "mem.h"
#include "bigint.h"
#include "heap.h"
#include "json.h"
#include "regexp.h"
#if !defined(XJS_RUNTIME_ONLY)
#include "compiler.h"
#endif
#include "vm.h"
#if defined(XJS_EMBED)
#include "xjb.h"
#endif
#if defined(XJS_MODULE_LOADER)
#include "module_loader.h"
#endif
#if defined(XJS_EMBED)
#include "api.h"
#endif
#if defined(XJS_CLI)
#include "worker.h"
#endif
#if defined(XJS_ARM64)
#include "jit_arm64.h"
#endif
#if defined(XJS_ARM32)
#include "jit_arm32.h"
#endif
#if !defined(XJS_RUNTIME_ONLY)
#include "backend.h"
#endif

#endif
