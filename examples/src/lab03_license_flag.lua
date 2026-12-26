--[[
  Emu Lab 03 · 固定返回值 Stub 绕过授权（解锁 Flag）
  ====================================================================
  本关目标：
    liblab03_license.so 的 get_vip_flag() 依赖两个外部导入函数：
      - check_license()      返回 0 会直接拒绝（返回 -1）
      - get_server_token()   返回 64 位密钥，用来异或解密 Flag
    用固定值 stub 同时伪造授权通过和 64 位密钥，拿到 Flag：SPLYRA{LAB03_STUB_WIN}

  本关新学 API（首次出现）：
    - uc:stubImport(symbol, fixedValue) -> boolean?, err?
        为 ELF 的外部导入符号绑定固定 x0 返回值（支持 0、普通整数、Ptr 或十六进制字符串）。
        注意：LuaJIT 数字只有 53 位精度，超过 53 位的 64 位常量请传十六进制字符串 "0x..."！
        必须写在 loadElf / loadElfFile 之前！加载完成重定位后不能再修改该符号。
]]

local Emu = require("Emu")
local ok, reason = Emu.isAvailable()
if not ok then
    print("[Lab 03] Emu 插件不可用:", reason)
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

local function read_cstr(uc, ptr, maxLen)
    local out = {}
    for i = 0, (maxLen or 64) - 1 do
        local ch = uc:read(ptr + i, 1)
        if not ch or ch == "\0" then break end
        out[#out + 1] = ch
    end
    return table.concat(out)
end

-- LuaJIT number 只有 53 位精度，64 位密钥传十六进制字符串以保留全部 64 位
local TOKEN = "0x53504c5952413033" -- ASCII: "SPLYRA03" 大端

-- 第一步：模拟未授权状态（check_license 返回 0），观察函数拒绝输出
do
    local uc = Emu.new("arm64")
    uc:stubImport("check_license", 0)
    uc:stubImport("get_server_token", TOKEN)
    local entry, err = load_lab_elf(
        uc,
        "libs/arm64-v8a/liblab03_license.so",
        "/data/local/tmp/emu_labs/liblab03_license.so"
    )
    if entry then
        local out = uc:alloc(64)
        local ret = uc:call("get_vip_flag", { out, 64 })
        print("[Lab 03] 未授权尝试: check_license=0 -> get_vip_flag 返回", ret)
    else
        print("[Lab 03] 加载失败:", err)
    end
    uc:close()
end

-- 第二步：把 check_license 钉死为 1，同时提供 64 位密钥，解锁 Flag
local uc = Emu.new("arm64")
uc:stubImport("check_license", 1)
uc:stubImport("get_server_token", TOKEN)

local entry, loadErr = load_lab_elf(
    uc,
    "libs/arm64-v8a/liblab03_license.so",
    "/data/local/tmp/emu_labs/liblab03_license.so"
)
if not entry then
    print("[Lab 03] 加载 ELF 失败:", loadErr)
    uc:close()
    return nil
end

local outPtr = uc:alloc(64)
local ret, callErr = uc:call("get_vip_flag", { outPtr, 64 })
if ret ~= 0 then
    print("[Lab 03] 调用失败:", ret, callErr)
    uc:close()
    return nil
end

local flag = read_cstr(uc, outPtr, 64)
print("[Lab 03] 已绕过授权 -> Flag:", flag)

uc:close()
return flag
