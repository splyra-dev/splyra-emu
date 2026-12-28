-- Interactive Plugin Detail Page for Splyra Emu (Plugin Protocol v1).
-- Executed by Splyra Host Sandbox with ctx = { pluginId, installDir, assetsDir, configPath, config, action }.
local ctx = ...
if type(ctx) ~= "table" then
    ctx = {}
end

local Emu = require("Emu")
local avail, avail_err = Emu.isAvailable()
local cfg = (type(Emu.config) == "function" and Emu.config()) or (ctx.config or {})

local status_items = {
    { type = "kv", label = "Engine", value = "Unicorn 2.1.4 (AArch64)" },
    { type = "kv", label = "Available", value = avail and "true" or ("false (" .. tostring(avail_err) .. ")") },
    { type = "kv", label = "Version", value = type(Emu.version) == "function" and Emu.version() or "0.2.0" },
    { type = "kv", label = "Default Heap", value = tostring(cfg.defaultHeapMb or 4) .. " MiB" },
    { type = "kv", label = "Default Stack", value = tostring(cfg.defaultStackMb or 1) .. " MiB" },
    { type = "kv", label = "Default Timeout", value = tostring(cfg.defaultTimeoutMs or 5000) .. " ms" },
    { type = "kv", label = "Default Max Insn", value = tostring(cfg.defaultMaxInsn or 5000000) },
}

local selftest_items = {}
if ctx.action == "selftest" then
    if not avail then
        selftest_items[#selftest_items + 1] = {
            type = "kv",
            label = "Result",
            value = "FAIL: " .. tostring(avail_err),
        }
    else
        local ok, msg = pcall(function()
            local uc = assert(Emu.new("arm64"))
            local code = 0x70000000
            assert(uc:map(code, 0x1000, 7))
            -- mov w0, #42; ret
            assert(uc:write(code, "\x40\x05\x80\x52\xc0\x03\x5f\xd6"))
            local ret, err = uc:call(code, {}, { timeoutMs = cfg.defaultTimeoutMs or 5000, maxInsn = 64 })
            uc:close()
            assert(ret ~= nil, err or "call failed")
            return tostring(ret)
        end)
        selftest_items[#selftest_items + 1] = {
            type = "kv",
            label = "Result",
            value = ok and ("PASS (x0 = " .. tostring(msg) .. ")") or ("FAIL: " .. tostring(msg)),
        }
    end
end
selftest_items[#selftest_items + 1] = {
    type = "button",
    label = "Run ARM64 Self-Test (mov w0, #42; ret)",
    action = "selftest",
}

return {
    title = "Splyra Emu",
    sections = {
        { title = "Status", items = status_items },
        { title = "Self-Test", items = selftest_items },
    },
}
