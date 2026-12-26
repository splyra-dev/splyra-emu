--[[
  Emu Lab 06 · 综合实战：DT_NEEDED 依赖诊断 + 栈保护金丝雀 + 混合 Stub
  ====================================================================
  本关目标：
    liblab06_crackme.so 使用 -fstack-protector-strong 编译（真实访问 TPIDR_EL0+0x28
    并导入 __stack_chk_fail），同时声明了外部依赖 liblab06_env.so。
    通过 uc:info() 观察依赖，并用「固定返回值 + Lua 回调」混合 stub 还原最终 Flag：
    SPLYRA{EMU_LAB_06_PASS}

  本关新学 API（首次出现）：
    - uc:info() -> string
        返回 ELF 装载备注，包括声明的 DT_NEEDED 依赖库（本插件不自动递归加载，
        遇到未解析的外部符号需要提前用 uc:stubImport() 接管）。
    - __stack_chk_fail 兜底：
        真实 NDK .so 默认开启栈保护。splyra-emu 已自动初始化虚拟 TLS 页（TPIDR_EL0+0x28），
        因此正常执行不会触发栈保护失败；只需提前 stub 掉 __stack_chk_fail 即可顺利重定位。
]]

local Emu = require("Emu")
local bit = require("bit")
local ok, reason = Emu.isAvailable()
if not ok then
    print("[Lab 06] Emu 插件不可用:", reason)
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
    for i = 0, (maxLen or 128) - 1 do
        local ch = uc:read(ptr + i, 1)
        if not ch or ch == "\0" then break end
        out[#out + 1] = ch
    end
    return table.concat(out)
end

local uc = Emu.new("arm64")

-- 装载前先注册全部导入：栈保护失败处理 + Root 检测绕过 + 字节解码回调
uc:stubImport("__stack_chk_fail", function()
    print("[Lab 06] 警告：触发了栈金丝雀校验失败！")
    return 0
end)
uc:stubImport("env_is_rooted", 0)
uc:stubImport("env_mix_byte", function(_, args)
    local b = to_num(args[1]) % 256
    local idx = to_num(args[2])
    return bit.bxor(b, (0x5a + idx) % 256)
end)

local entry, loadErr = load_lab_elf(
    uc,
    "libs/arm64-v8a/liblab06_crackme.so",
    "/data/local/tmp/emu_labs/liblab06_crackme.so"
)
if not entry then
    print("[Lab 06] 加载 ELF 失败:", loadErr)
    uc:close()
    return nil
end

print("[Lab 06] uc:info():", uc:info())

local outPtr = uc:alloc(64)
local ret, callErr = uc:call("decode_flag", { outPtr, 64 }, { timeoutMs = 2000, maxInsn = 100000 })
if ret ~= 0 then
    print("[Lab 06] decode_flag 失败:", ret, callErr)
    uc:close()
    return nil
end

local flag = read_cstr(uc, outPtr, 64)
print("[Lab 06] 解出最终 Flag:", flag)

uc:close()
return flag
