# Splyra Emu

Independent ARM64 emulation plugin for Splyra. Stage 1 provides a Unicorn-backed
ARM64 instance, mapped virtual heap and stack, register and memory access,
bounded execution, and reset cleanup. Stage 2 adds ELF64 AArch64 `ET_DYN`
segment loading and `R_AARCH64_RELATIVE` relocations. Stage 3 adds explicit
fixed-return import stubs and `R_AARCH64_ABS64` / `R_AARCH64_GLOB_DAT`
relocations. Automatic dependency loading and Lua callbacks from guest imports
remain unsupported.

## Build

Initialize the pinned Unicorn Engine 2.1.4 submodule and build on a host:

```sh
git submodule update --init --recursive
./scripts/build_unicorn.sh
```

For Android ARM64, install the Android NDK and run:

```sh
ANDROID_NDK_HOME=/path/to/ndk ./scripts/build_unicorn.sh android
```

The CI workflow builds both the host smoke test and Android `arm64-v8a` shared
library. Device loading and Splyra Lua ABI behavior still require an Android
Host Sandbox test.

The Android plugin is intended for `arm64-v8a`. The C ABI header is in
`include/splyra_plugin.h`; plugins use the host Lua function table and do not
link LuaJIT. The exported symbol allowlist is in `exports.map`.

## Current Lua API

```lua
local Emu = require("Emu")
local available, reason = Emu.isAvailable()
assert(available, reason)

local uc = Emu.new("arm64", { heapSize = 4 * 1024 * 1024, stackSize = 1024 * 1024 })
local ptr = uc:alloc(8)
uc:write(ptr, "12345678")
assert(uc:read(ptr, 8) == "12345678")
-- Map guest machine code before loading an ELF in a later stage.
uc:map(Native.ptr("0x40000000"), 0x1000, 7)
uc:close()
```

`uc:run(start, stop, timeoutMs, maxInsn)` executes mapped ARM64 instructions
through the instruction immediately before the optional non-zero `stop` address,
or until it times out or reaches the instruction limit. Omit optional arguments
or pass `nil` to use defaults. It returns `true` on success or `nil, error` on
Unicorn execution errors.
Register indices are zero-based (`x0` = 0 through `x30` = 30); 64-bit address values use
Splyra `Ptr` values. `uc:map(address, size, permissions)` maps guest code/data;
permissions use Unicorn bits 1 (read), 2 (write), and 4 (execute).

`uc:stubImport(symbol, returnValue)` registers a fixed return value (placed in
guest `x0`) for an imported symbol. One instance currently supports one import
binding; register it before calling `loadElf`. The loader emits a small AArch64
`movz`/`movk`/`ret` thunk and resolves
the ELF's `ABS64` and `GLOB_DAT` RELA entries to that thunk. `ABS64`/`GLOB_DAT`
function pointers can call the thunk directly. `uc:run` requires an explicit stop
address for deterministic function execution, or a timeout/instruction budget.
The stub area is reserved separately from the ELF image. Ordinary `JUMP_SLOT` PLT imports are explicitly rejected
until a compatible PLT resolver is implemented. Any unbound
import fails the load with its symbol name. `DT_NEEDED` shared-library loading,
callbacks into Lua, and non-RELA PLT relocations are not supported.

`uc:loadElf(bytes)` loads an in-memory ELF64 little-endian AArch64 `ET_DYN`
image, maps its `PT_LOAD` segments into guest memory, applies `R_AARCH64_RELATIVE`
and supported import RELA entries, and returns its guest entry address. On Host
Sandbox, `uc:loadElfFile(path)` reads an app-accessible file and uses the same
loader.

## License

Unicorn Engine 2.1.4 is GPL-2.0; see `vendor/unicorn/COPYING`. See `NOTICE` for
attribution.
