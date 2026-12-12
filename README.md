# Splyra Emu

Independent ARM64 emulation plugin for Splyra. This repository is being built in
stages; the current MVP provides a Unicorn-backed ARM64 instance, mapped virtual
heap and stack, register and memory access, bounded execution, and reset cleanup.
ELF loading and import stubs are planned for later stages.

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

`uc:run(start, timeoutMs, maxInsn)` executes mapped ARM64 instructions. It
returns `true` on success or `nil, error` on Unicorn execution errors. Register
indices are zero-based (`x0` = 0 through `x30` = 30); 64-bit address values use
Splyra `Ptr` values. `uc:map(address, size, permissions)` maps guest code/data;
permissions use Unicorn bits 1 (read), 2 (write), and 4 (execute).

## License

Unicorn Engine 2.1.4 is GPL-2.0; see `vendor/unicorn/COPYING`. See `NOTICE` for
attribution.
