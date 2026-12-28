# Splyra Emu

ARM64 offline emulation plugin for [Splyra](https://github.com/splyra-dev/Splyra), powered by **Unicorn Engine 2.1.4**.

Load standalone AArch64 `.so` binaries directly inside Splyra's Host Sandbox (no target app launch required), stub external imports with fixed values or Lua callbacks, inspect guest memory/registers, and call exported native functions with bounded execution.

## Features

- Unicorn 2.1.4 AArch64 engine packaged as a **Splyra Plugin Protocol v1** hybrid ZIP (`plugin.json`, `libs/arm64-v8a/libsplyra_emu.so`, `lua/init.lua`, `stubs/Emu.lua`, `ui/page.lua`).
- Zero LuaJIT linking; exports exactly 4 `splyra_plugin_*` symbols (`init`, `meta`, `manifest_json`, `deinit`).
- Built-in `Emu.stubLibc(uc)` helper for common AArch64 libc/log imports (`strlen`, `strcmp`, `strncmp`, `memcpy`, `memmove`, `memset`, `memcmp`, `malloc`, `calloc`, `free`, `puts`, `__android_log_print`), `configSchema` defaults (`Emu.config()`), and an interactive Plugin Detail self-test page (`ui/page.lua`).
- Pre-mapped guest heap, stack, stub trampoline arena, LR return sentinel, and dummy TLS page (`TPIDR_EL0` with stack canary at `+0x28` for `-fstack-protector` binaries).
- ELF64 little-endian AArch64 `ET_DYN` loader supporting `PT_LOAD`, `R_AARCH64_RELATIVE`, `R_AARCH64_ABS64`, `R_AARCH64_GLOB_DAT`, and RELA `R_AARCH64_JUMP_SLOT`.
- Exported dynamic symbol resolution for both SysV `DT_HASH` and GNU `DT_GNU_HASH`.
- Multi-import stubbing: fixed 64-bit integer/`Ptr` returns (`movz`/`movk`/`ret`) or live Lua callbacks with full guest `read`/`write`/`reg` access (including from coroutines).
- Safe reset and GC lifecycle cleanup integrated with `Splyra.reset()`.

## Installation

### Via Splyra CLI (recommended)

```sh
./splyra plugin install emu
./splyra plugin list
```

### Via Splyra App

Download `splyra-emu-<version>-arm64-v8a.zip` (recommended, full Plugin Protocol v1 package with stubs & UI page) or bare `libsplyra_emu.so` from [GitHub Releases](https://github.com/splyra-dev/splyra-emu/releases), then import it from **Splyra → Plugins**.

### Local Build & Pack

```sh
./scripts/build_unicorn.sh pack
# Outputs: dist/splyra-emu-0.2.0-arm64-v8a.zip, dist/libsplyra_emu.so, dist/SHA256SUMS.txt
```

## Quick Start

```lua
local Emu = require("Emu")
local ok, reason = Emu.isAvailable()
assert(ok, reason)

local uc = Emu.new("arm64", { heapSize = 4 * 1024 * 1024, stackSize = 1024 * 1024 })

-- 1. Register import stubs BEFORE loading the ELF
assert(uc:stubImport("check_license", 1))
assert(uc:stubImport("log_value", function(emu, args)
    -- args[1..8] correspond to guest x0..x7 (0 is integer 0, non-zero is Ptr)
    print("guest called log_value with x0 =", args[1])
    return 42
end))

-- 2. Load a self-contained AArch64 .so (use loadElf(bytes) outside Host Sandbox)
local entry, err = uc:loadElfFile("/data/local/tmp/libtarget.so")
assert(entry, err)
print("ELF info:", uc:info()) -- includes declared DT_NEEDED entries

-- 3. Allocate guest memory and call an exported function
local buf = assert(uc:alloc(32))
assert(uc:write(buf, "hello"))

local ret, callErr = uc:call("encrypt_buf", { buf, 5 }, { timeoutMs = 3000, maxInsn = 500000 })
assert(ret ~= nil, callErr)
print("return x0 =", ret, "out =", uc:read(buf, 5))

uc:close()
```

### Running Raw ARM64 Shellcode

```lua
local Emu = require("Emu")
local uc = Emu.new("arm64")
local code = 0x70000000
assert(uc:map(code, 0x1000, 7)) -- RWX
-- mov w0, #42; ret
assert(uc:write(code, "\x40\x05\x80\x52\xc0\x03\x5f\xd6"))
local ret, err = uc:call(code)
assert(ret ~= nil, err)
print("x0 =", ret) -- 0x2a
uc:close()
```

## Return Value Convention

Because Splyra's C ABI helper `push_ptr(L, 0)` pushes `nil`, `splyra-emu` converts zero guest values to **Lua integer `0`** in:

- `uc:call(...)`
- `uc:reg(idx)`
- `stubImport` callback `args[1..8]`

Non-zero 64-bit values are returned as Splyra `Ptr` objects, and runtime errors return `nil, errorMessage`. This keeps `local r, err = assert(uc:call(...))` safe even for functions legitimately returning `0`.

## API Summary

See [`stubs/Emu.lua`](stubs/Emu.lua) (mirrored in `lua-stubs/Emu.lua`) for full LuaLS type definitions:

- `Emu.isAvailable()` → `boolean, string?`
- `Emu.version()` → `string`
- `Emu.config()` → `EmuConfig`
- `Emu.new("arm64", opts?)` → `EmuInstance` (applies `configSchema` defaults when `heapSize`/`stackSize` omitted)
- `Emu.stubLibc(uc, extraOpts?)` → `boolean?, string?`
- `uc:alloc(size)` / `uc:map(addr, size, perms?)` / `uc:read(addr, len)` / `uc:write(addr, bytes)`
- `uc:reg(0..30)` / `uc:setReg(0..30, value)`
- `uc:stubImport(symbol, integer | Ptr | function)`
- `uc:loadElf(bytes)` / `uc:loadElfFile(path)` *(Host Sandbox only)*
- `uc:info()` / `uc:symbol(name)`
- `uc:call(addrOrSymbol, args?, opts?)` / `uc:run(start, stop?, timeoutMs?, maxInsn?)`
- `uc:close()`

## Examples (Emu Labs 01–06)

`examples/` is a ready-to-run **Splyra Host Sandbox project** (`splyra.json` + `src/` + `libs/arm64-v8a/`). Each lab introduces new APIs with concise comments and recovers a real `SPLYRA{...}` Flag via `Bundle.read` + `uc:loadElf` (with automatic `loadElfFile` fallback when run standalone):

```sh
./examples/build_labs.sh
./splyra projects push ./examples
./splyra projects run emu-labs
```

See [`examples/README.md`](examples/README.md) for the full lab table and host `ctest` instructions.

## Building from Source

Initialize the pinned Unicorn Engine 2.1.4 submodule:

```sh
git submodule update --init --recursive
```

### Host Build & Tests

Requires `cmake`, `ninja`, `clang`, `lld`, and `libluajit-5.1-dev`:

```sh
cmake -S . -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/host
ctest --test-dir build/host --output-on-failure --no-tests=error
```

### Android `arm64-v8a` Build

Requires the Android NDK:

```sh
ANDROID_NDK_HOME=/path/to/ndk cmake -S . -B build/android-arm64 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-24 \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build/android-arm64 --target splyra_emu
```

You can also use the helper script `./scripts/build_unicorn.sh` (host `Release`) or `./scripts/build_unicorn.sh android` (auto-detects the Android NDK from `ANDROID_NDK_HOME`, `ANDROID_NDK_ROOT`, `NDK_HOME`, or common SDK roots, and outputs a stripped `Release` `build/android-arm64/libsplyra_emu.so`). Set `CMAKE_BUILD_TYPE=RelWithDebInfo` or `NO_STRIP=1` to keep debug symbols.

## Current Limitations

- `DT_NEEDED` libraries are reported via `uc:info()` but not recursively loaded; imported symbols must be stubbed explicitly.
- Non-RELA PLT relocations are unsupported.
- `uc:call` supports up to 8 integer/`Ptr` arguments (`x0..x7`); floating-point/NEON ABI, variadic calls, and stack arguments beyond `x7` are not yet implemented.
- `.init_array` constructors are not executed automatically.
- `armeabi-v7a` (ARM32) emulation is not yet supported.

See [`TODO.md`](TODO.md) for the planned roadmap (including progressive **Emu Labs 01–06** teaching examples).

## License

This project links **Unicorn Engine 2.1.4** and is distributed under the **GNU General Public License v2.0** (`GPL-2.0-only`). See [`LICENSE`](LICENSE) for the full text and [`NOTICE`](NOTICE) for attribution.

The Splyra Plugin C ABI header in `include/splyra_plugin.h` is separately licensed under the **MIT License**.
