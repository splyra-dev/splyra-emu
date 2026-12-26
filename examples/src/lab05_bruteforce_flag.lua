--[[
  Emu Lab 05 · 复用单实例批量爆破 PIN（解锁 Flag）
  ====================================================================
  本关目标：
    liblab05_bruteforce.so 提供 verify_pin(pin, salt) 和 derive_flag(pin, salt, out, cap)。
    只在启动时装载一次 .so、缓存一次函数地址，循环复用同一个模拟器实例
    爆破出 0..999 中唯一正确的 PIN（739），再用它解出 Flag：SPLYRA{LAB05_PIN_739!}

  本关新学技巧（首次出现）：
    - 在循环外先调 uc:symbol() 缓存地址，避免每轮重复做符号表查找。
    - 传 { timeoutMs = ..., maxInsn = ... } 给 uc:call()，防止异常死循环卡死宿主。
    - 复用同一个 EmuInstance，不重复 loadElf，跑 1000 次调用只需几毫秒。
]]

local Emu = require("Emu")
local ok, reason = Emu.isAvailable()
if not ok then
    print("[Lab 05] Emu 插件不可用:", reason)
    return nil
end

local function load_lab_elf(uc, bundlePath, fallbackPath)
    local hasBundle, Bundle = pcall(require, "Bundle")
    if hasBundle and Bundle and Bundle.read then
        local elfBytes = Bundle.read(bundlePath)
        if elfBytes then
            return uc:loadElf(elfBytes)
        end
    end
    return uc:loadElfFile(_G.LAB_SO_PATH or fallbackPath)
end

local function to_num(v)
    if type(v) == "number" then return v end
    return tonumber(tostring(v)) or 0
end

local function read_cstr(uc, ptr, maxLen)
    local out = {}
    for i = 0, (maxLen or 64) - 1 do
        local ch = uc:read(ptr + i, 1)
        if not ch or ch == "\0" then break end
        out[#out + 1] = ch
    end
    return table.concat(out)
end

local uc = Emu.new("arm64")
local entry, loadErr = load_lab_elf(
    uc,
    "libs/arm64-v8a/liblab05_bruteforce.so",
    "/data/local/tmp/emu_labs/liblab05_bruteforce.so"
)
if not entry then
    print("[Lab 05] 加载 ELF 失败:", loadErr)
    uc:close()
    return nil
end

local SALT = 0x2026
local verifyPin = uc:symbol("verify_pin")
local opts = { timeoutMs = 500, maxInsn = 50000 }
local found = nil

for pin = 0, 999 do
    local ret, err = uc:call(verifyPin, { pin, SALT }, opts)
    if ret == nil then
        print("[Lab 05] 执行异常 pin=" .. pin .. ":", err)
        break
    end
    if to_num(ret) == 1 then
        found = pin
        break
    end
end

if not found then
    print("[Lab 05] 未找到匹配的 PIN")
    uc:close()
    return nil
end

local outPtr = uc:alloc(64)
local ret, callErr = uc:call("derive_flag", { found, SALT, outPtr, 64 })
if ret ~= 0 then
    print("[Lab 05] derive_flag 失败:", ret, callErr)
    uc:close()
    return nil
end

local flag = read_cstr(uc, outPtr, 64)
print("[Lab 05] 爆破命中 PIN =", found, "-> Flag:", flag)

uc:close()
return flag
