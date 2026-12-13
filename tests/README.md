# Stage 1 smoke test

This test needs an ARM64 Android device running a Splyra build that includes
the Emu Host Sandbox template smoke test, or with the plugin imported under
`files/plugins/arm64-v8a/libsplyra_emu.so`.

```lua
local Emu = require("Emu")
local ok, reason = Emu.isAvailable()
assert(ok, reason)
local uc = Emu.new("arm64", { heapSize = 4096, stackSize = 4096 })
local buf = uc:alloc(8)
assert(buf ~= nil)
assert(uc:write(buf, "EMU12345"))
assert(uc:read(buf, 8) == "EMU12345")
assert(uc:setReg(0, "0x1234"))
assert(tostring(uc:reg(0)):find("1234", 1, true))
local code = "0x40000000"
assert(uc:map(code, 0x1000, 7))
assert(uc:write(code, string.char(0x40, 0x05, 0x80, 0xd2, 0xc0, 0x03, 0x5f, 0xd6))) -- mov x0,#42; ret
local stop = "0x40000008"
assert(uc:setReg(30, stop))
assert(uc:run(code, stop, 1000, 16))
assert(tostring(uc:reg(0)) == "0x2a")
uc:close()
assert(uc:close())
```

Expected: no Lua error, memory contents and register round-trip match, repeated
close succeeds, and execution leaves `x0` equal to 42. Also run `Splyra.reset()`
with a live instance and verify a subsequent operation reports a closed
instance without crashing. Stage 1 maps its ARM64 instruction sequence
directly. Stage 2 supports ELF64 AArch64 `ET_DYN` `PT_LOAD` segments and
`R_AARCH64_RELATIVE` relocations. Stage 4 integration coverage is in
`emu_plugin_test.cpp`: it loads an ELF with two `JUMP_SLOT` imports, tests a
Lua callback and fixed-return rebinding, resolves/calls an exported symbol, and
runs reset cleanup twice. Dependencies declared through `DT_NEEDED` are not
recursively loaded; variadic and floating-point ABI arguments are not supported.
