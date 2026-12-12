# Stage 1 smoke test

This test needs an ARM64 Android device and the Splyra Host Sandbox with the
plugin imported under `files/plugins/arm64-v8a/libsplyra_emu.so`.

```lua
local Emu = require("Emu")
local ok, reason = Emu.isAvailable()
assert(ok, reason)
local uc = Emu.new("arm64", { heapSize = 4096, stackSize = 4096 })
local buf = uc:alloc(8)
assert(buf ~= nil)
assert(uc:write(buf, "EMU12345"))
assert(uc:read(buf, 8) == "EMU12345")
assert(uc:setReg(0, 0x1234))
assert(tostring(uc:reg(0)):find("1234", 1, true))
local code = Native.ptr("0x40000000")
assert(uc:map(code, 0x1000, 7))
assert(uc:write(code, "\x40\x05\x80\xd2\xc0\x03\x5f\xd6")) -- mov x0,#42; ret
assert(uc:run(code, 1000, 16))
assert(uc:reg(0) == Native.ptr("0x2a"))
uc:close()
assert(uc:close())
```

Expected: no Lua error, memory contents and register round-trip match, repeated
close succeeds. Also run `Splyra.reset()` with a live instance and verify a
subsequent operation reports a closed instance without crashing. Stage 1 does
not yet include an ELF loader, so instruction execution should be tested after
mapping test code is added in the next iteration.
