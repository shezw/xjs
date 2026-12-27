<!--
    CX Language — XJS Engine
    projects/xjs/docs/xjs-spec.md    2026-12-26
     ______     __  __     ______     ______     __     __
    /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
    \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
     \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
      \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com

    @link    : https://shezw.com
    @author  : shezw
    @email   : hello@shezw.com
-->

# XJS 定位与语言标准规格（对齐 Aster · 面向未来）

> **定位**：用纯 CX 实现的新一代跨端 JS 引擎，直接面向 **Aster（8 MiB 嵌入式 VaporKit + 高性能桌面端）**，填补 **QuickJS（嵌入式体积仍有 700 KB+ 核心且单核/桌面显著不足、无真多核）** 与 **V8（性能强但 20–30 MB 极重、难以嵌入）** 之间的空白。

## 1. 对齐 Aster 的 6 条硬工程约束

对照 `/Volumes/disk-ultra/dev/aster/Aster/AGENTS.md` 与 `docs/architecture/0004-document-script.md`：

1. **8 MiB 预算与显式内存可控**：无隐藏全局池；GC 在安全点及时回收短命 VDOM/JSON 对象，避免堆水位失控；预留宿主自定义分配器与 OOM 明确失败通道。
2. **AOT 只读字节码是一等公民（`.xjb`）**：支持主机期将内置脚本（如 `web.js`/`cssom.js`/`canvas.js`）及本地应用编译为只读 `.xjb` 字节码；嵌入式端可部署 **无 Parser 纯运行时 `xjs-rt`**，大幅低于 QuickJS 体积。
3. **纯整数 `i32` 快路径（面向单精度 FPU MCU 如 BK7258）**：NaN-boxing 内置原生 `i32` 通道，整数运算与原生 C 绑定（如 `fillRect`、`emb` 采样索引）避免无谓软件 `double` 模拟。
4. **极低开销 JS ↔ C/CX 跨边界调用**：直接传递未装箱值/原生句柄，适配 Aster 高频 DOM/Canvas/Event/`aster.emb` 调用路径。
5. **跨核只读共享与零拷贝移交**：`SharedModule` 跨核零拷贝无锁共享；结构化数据通过 CX `Bin`（`TransferBin`）O(1) 移交所有权，彻底告别 QuickJS 单线程大锁与 Structured Clone 深拷贝。
6. **Beta 前不背历史包袱（Strict Mode Only · Modern ES Core）**：
   - **支持**：`let`/`const`、块级作用域、词法闭包（Open/Close Upvalue）、箭头函数、`class`/原型链、对象简写、解构/展开、模板字符串、`TypedArray`、`JSON`、`Promise`/`async`/`await`、ES Modules、现代 `Array`/`String`/`Object`/`Math` 核心方法。
   - **明确拒绝**：`with`、非严格模式动态 `eval` 注入局部、`arguments.callee/caller`、Annex B 远古兼容、默认强制内置庞大 `Intl` / `Temporal` 时区数据库（仅桌面端按需可选）。

## 2. Aster 真实靶标基准（来自 `Aster/tests/desktop_jsc_eval.c`）

所有阶段均在 [bench/compare.sh](../bench/compare.sh) 中与 **官方 QuickJS (2026-06-04)**、**Node/V8 Ignition (`--jitless`)** 和 **Node/V8 JIT** 同机跑分并逐字校验输出一致性：

- **基础核心组**：`01_tight_loop`、`02_fib32`、`03_obj_ic_prop`、`04_sieve200k`、`05_physics_f64`
- **Aster 实战组（Phase-1 接入）**：
  - `06_aster_vdom`（4000 行 × 5 轮虚拟 DOM 建树 + 递归 Diff，检验对象分配、嵌套函数、字符串拼接与 Mark-Sweep GC）
  - `07_aster_json`（3000 条复杂嵌套对象 `JSON.stringify` + `JSON.parse` × 5 轮，检验原生 JSON 与 Shape 共享 IC）
  - `08_aster_numeric`（20 万次 2D 仿射变换 + `Math.round`）
  - `09_aster_bridge`（20 万次 JS ↔ 原生函数跨边界调用）
  - `10_closures_hof`（词法闭包、共享可变 Upvalue 与高阶函数回调）

## 3. 分阶段路线

- **Phase 0（已完成）**：64-bit NaN-boxing、32-bit 寄存器字节码、滑动窗口、Shape + Monomorphic IC、`.xjb` AOT 纯运行时、多核 `SharedModule` + `TransferBin`、三方校准台。
- **Phase 1（已完成）**：Open/Close Upvalue 闭包与箭头函数、迭代式安全点 Mark-Sweep GC + Free List 槽复用、原生极速 `JSON.stringify`/`JSON.parse`、`typeof` / 字符串等值比较 / `new Array(n)` / `Array.isArray` / 对象简写 / 多变量声明 / `Math.*`、原生低开销桥接、全面跑通 Aster 实战基准组（`06_aster_vdom` / `07_aster_json` / `08_aster_numeric` / `WORKLOAD_BRIDGE`）。
- **Phase 2（已完成核心语言与内建）**：ES6 `class`/`extends`/`super`/`this`/`new`/`instanceof` + 原型方法 Monomorphic IC、`try/catch/finally/throw` 异常栈展开与 `Error`/`TypeError`/`RangeError` 层次、4 种未装箱 `TypedArray`（`Uint8Array`/`Int32Array`/`Float32Array`/`Float64Array`）、14 个核心 `String`/`Array`/`TypedArray`/`Object` 方法及可重入回调执行（13 项三方校验 + ASan/UBSan 全绿）。
- **Phase 2.5（已完成 · Aster 宿主对接层）**：纯 C11 ABI 嵌入头文件（`include/xjs.h`）+ 静态库 `build/libxjs.a`（`__text = 58.0 KB`，对比 `quickjs.o` 708.3 KB 缩小 12.2x）、显式自定义内存预算分配器 `XjsMem`（256 KiB 严格预算 `XJS_ERR_OOM` 隔离 + 退场 `live_bytes=0, live_blocks=0`）、宿主对象外部 GC Trace 钩子 + Finalizer（DOM Wrapper 自引用闭包环自动回收）、零拷贝 `TypedArray` C 指针访问与双向 JS↔C 异常传播（ASan + UBSan 与静态库链接双通过）。
- **Phase 3A（已完成 · `Promise` + `async/await` + 宿主微任务队列）**：64-bit NaN-box 原生 `Promise` 槽 + 零分配 Tagged `(resolve, reject)`、`JsAsyncFrame` 帧挂起/恢复（含跨 `await` 的 `try/catch` 栈保存与 GC 追踪）、FIFO 微任务队列、`Promise.resolve/reject/all/race/.then/.catch/.finally`/`queueMicrotask`、以及 C11 宿主异步事件循环 API（`xjs_new_promise`/`xjs_promise_resolve`/`xjs_promise_reject`/`xjs_drain_microtasks`）。`14_async_promise` 逐字对齐 QJS 与 V8（`1,2,3,4,5,7,6|5569`），速度达 **5.09x QJS / 12.1x V8 JIT**；`libxjs.o` `__text = 68.0 KB`（对比 `quickjs.o` 708.3 KB 仍小 **10.4x**）。
- **Phase 3B（已完成 · 桌面端纯 CX ARM64 轻量基线 JIT）**：零外部依赖纯 CX ARM64 汇编器与编译器（`src/jit_arm64.cx` + `include/xjs_jit_mem.h`），通过函数指针钩子解耦挂载（嵌入式 `xjs-rt` 与 `libxjs.a` **0 字节侵入**，桌面完整版 `xjs_sz` 仅增 16.3 KB 至 `__text = 80.3 KB`）。支持 OSR 热点循环编译、纯净函数原生自递归 `BL`、编译期 Monomorphic IC 槽位立即数特化、`JsArray` + 4 种 `TypedArray`（`Uint8`/`Int32`/`Float32`/`Float64`）原生内联存取与精确寄存器级 Deopt 回退。14 项三方对标全部逐字一致：**13/14 领先 QuickJS（1.45x–6.23x）**，**7/14 直接超越 Node/V8 TurboFan JIT**（`02_fib32` 15.15ms vs V8 15.81ms、`04_sieve200k` 5.21ms vs V8 8.07ms、`08_aster_numeric` 4.20ms vs V8 4.94ms、`12_typed_array_dsp` 2.04ms vs V8 6.40ms、`14_async_promise` 0.48ms vs V8 4.97ms）。
- **Phase 4A（已完成 · ES Modules 与现代语法拼图）**：静态 ES Modules 模块图加载器与 `.xjb` AOT 打包（[module_loader.cx](../src/module_loader.cx)，支持 `import`/`export`/`export default`/`export ... from`/`import * as`，菱形依赖去重单次执行与模块级词法隔离，支持 `xjs compile app.mjs app.xjb` 编译后由无 Parser 的 39.9 KB `xjs-rt` 零文件系统直接运行）、模板字符串（含嵌套 `${...}`）、`??` / `?.` / `?.[]` / `?.()`、数组/对象解构与默认/剩余参数、`[...a]`/`{...o}` 展开、`for..of` 全迭代器遍历，以及 O(1) 插入保序原生 `Map` / `Set`（完整 GC 追踪 0 泄漏）。15 项三方对标全部逐字一致（`15_modern_es_collections`: `0.72 ms` = **1.43x QJS / 8.85x V8 JIT**）；`xjs-rt` `__text = 39.9 KB`、`libxjs.o` `78.9 KB`、`xjs_sz` `96.6 KB`。
- **Phase 4B（下一步 · Aster 实战对接）**：对接 Aster 仓库 `src/script/`，用 `libxjs.a` + `xjs.h` 跑通 Aster 真实脚本/内置库验证并对比替换 QuickJS 后端。
