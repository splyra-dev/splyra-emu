# Emu Labs 01–06（Splyra Host Sandbox 教学靶场）

`examples/` 本身就是一个标准的 **Splyra Host Sandbox 项目**（含 [`splyra.json`](splyra.json)、`src/` 与 `libs/arm64-v8a/`）。通过 `Bundle.read("libs/arm64-v8a/...")` 直接加载项目自带的 `.so`，**不需要手动 `adb push`**。

每一关都会解出一个真实的 `SPLYRA{...}` Flag，并在脚本开头说明**本关首次出现的 API 用法**。

| 关卡 | 脚本 | 目标 `.so` | 新学 API / 概念 | Flag |
| --- | --- | --- | --- | --- |
| **01** | [`src/lab01_shellcode.lua`](src/lab01_shellcode.lua) | *(裸 ARM64 指令)* | `Emu.isAvailable`, `Emu.new`, `map`, `alloc`, `write`, `read`, `setReg`, `reg`, `run`, `call`, `close` | `SPLYRA{LAB01_SHELLCODE}` |
| **02** | [`src/lab02_xtea_flag.lua`](src/lab02_xtea_flag.lua) | `liblab02_xtea.so` | `Bundle.read`, `loadElf`, `loadElfFile`, `symbol`, XTEA 解密 | `SPLYRA{LAB02_XTEA_SO!!}` |
| **03** | [`src/lab03_license_flag.lua`](src/lab03_license_flag.lua) | `liblab03_license.so` | `stubImport(symbol, fixedValue)`（0 / 整数 / 64 位返回值） | `SPLYRA{LAB03_STUB_WIN}` |
| **04** | [`src/lab04_callback_flag.lua`](src/lab04_callback_flag.lua) | `liblab04_callback.so` | `stubImport(symbol, fn)`（Lua 回调、`args[1..8]`、回调内 `read`/`write`） | `SPLYRA{LAB04_LUA_CB!!}` |
| **05** | [`src/lab05_bruteforce_flag.lua`](src/lab05_bruteforce_flag.lua) | `liblab05_bruteforce.so` | 复用单实例 + 缓存 `symbol` + `{ timeoutMs, maxInsn }` 爆破 PIN `739` | `SPLYRA{LAB05_PIN_739!}` |
| **06** | [`src/lab06_crackme_flag.lua`](src/lab06_crackme_flag.lua) | `liblab06_crackme.so` | `uc:info()`（`DT_NEEDED: liblab06_env.so`）、`-fstack-protector-strong`（`TPIDR_EL0+0x28` + `__stack_chk_fail`） | `SPLYRA{EMU_LAB_06_PASS}` |

## 1. 编译靶场 `.so`

脚本会自动探测 Android NDK（找不到时回退系统 `clang`/`ld.lld`），产物直接输出到 `examples/libs/arm64-v8a/`（已 gitignore）：

```sh
./examples/build_labs.sh
```

## 2. 在 Splyra 中直接运行（推荐：`Bundle` 自动打包 `.so`）

推送并运行整个项目（`src/main.lua` 会按顺序通关 01–06 并打印全部 Flag 汇总）：

```sh
./splyra projects push ./examples
./splyra projects run emu-labs
```

或者在 **Splyra App** 中打开 `emu-labs` 项目，切换到任意 `src/lab0X_*.lua` 或 `src/main.lua`，点击「本地沙箱运行」即可。

> **说明**：所有涉及 `.so` 的脚本会优先调用 `Bundle.read("libs/arm64-v8a/liblab0X_....so")` + `uc:loadElf(bytes)`；如果在项目外单独执行，会自动回退到 `uc:loadElfFile(_G.LAB_SO_PATH or "/data/local/tmp/emu_labs/liblab0X_....so")`。

## 3. 在宿主机上自动回归（`ctest`）

CMake 测试会用 mock `Bundle.read` 直接跑完 6 个关卡并校验全部 6 个 Flag 与 `src/main.lua`：

```sh
cmake -S . -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/host
ctest --test-dir build/host -R emu_labs_e2e --output-on-failure -V
```
