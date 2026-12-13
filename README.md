# Splyra Emu

Independent ARM64 emulation plugin for Splyra. Stage 1 provides a Unicorn-backed
ARM64 instance, mapped virtual heap and stack, register and memory access,
bounded execution, and reset cleanup. Stage 2 adds ELF64 AArch64 `ET_DYN`
segment loading and `R_AARCH64_RELATIVE` relocations. Stage 4 adds multiple
named imports, RELA `R_AARCH64_JUMP_SLOT` PLT bindings, Lua callbacks, exported
dynamic symbol lookup, and bounded guest function calls.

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

`uc:stubImport(symbol, handler)` binds any number of imported names. Integer or
`Ptr` handlers retain the `movz`/`movk`/`ret` fixed-return path; function handlers
receive `(emu, args)`, where `args[1..8]` contain guest `x0..x7` as `Ptr` values.
The callback's integer/`Ptr` result is written to `x0`, and execution returns
through `LR`. Rebinding a name replaces its handler without changing its guest
trampoline address when rebound before relocation. Once any ELF has relocated
that import name, rebinding returns a clear error because existing GOT slots
already point at the active trampoline. Invalid callback results and Lua errors
stop emulation and return `nil, error`.

The loader supports `R_AARCH64_RELATIVE`, `R_AARCH64_ABS64`,
`R_AARCH64_GLOB_DAT`, and RELA `R_AARCH64_JUMP_SLOT`, resolved through the same
named binding table. Unbound imports are reported by symbol name. Declared
`DT_NEEDED` library names are available in `uc:info()` but are not recursively
loaded; unresolved imports still fail relocation by symbol name. Non-RELA PLT
relocations are unsupported. Both SysV `DT_HASH` and GNU `DT_GNU_HASH` symbol
tables are supported for exported dynamic symbol enumeration.

`uc:symbol(name)` returns a defined dynamic symbol as a guest `Ptr`.
`uc:call(addressOrSymbol, args, opts)` invokes a guest function with up to eight
integer/`Ptr` arguments in `x0..x7`, a 16-byte-aligned guest stack and an LR
sentinel. `opts.timeoutMs` and `opts.maxInsn` bound execution. The result is
`x0` as a `Ptr`, or `nil, error`. Variadic functions, floating-point arguments
and arguments beyond `x7` are unsupported.

`uc:loadElf(bytes)` loads an in-memory ELF64 little-endian AArch64 `ET_DYN`
image, maps its `PT_LOAD` segments into guest memory, applies supported RELA
entries, records defined dynamic symbols, and returns its guest entry address. On Host
Sandbox, `uc:loadElfFile(path)` reads an app-accessible file and uses the same
loader.

## License

Unicorn Engine 2.1.4 is GPL-2.0; see `vendor/unicorn/COPYING`. See `NOTICE` for
attribution.
