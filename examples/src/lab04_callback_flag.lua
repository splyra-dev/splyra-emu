--[[
  Emu Lab 04 · Lua 回调实现 libc 与自定义导入（解密 Flag）
  ====================================================================
  本关目标：
    liblab04_callback.so 的 decrypt_flag(tag, out, cap) 依赖 3 个导入：
      - my_strlen(s)           计算 C 字符串长度
      - my_memcpy(dst, src, n) 复制内存块
      - fetch_secret_key(tag)  按 tag 返回解密密钥字节
    用 Lua 函数实时接管这些调用，在回调中直接读写模拟器内存，解出 Flag：
    SPLYRA{LAB04_LUA_CB!!}

  本关新学 API（首次出现）：
    - uc:stubImport(symbol, function(emu, args) ... end) -> boolean?, err?
        用 Lua 函数接管导入调用：
        * emu 是当前正在运行的 EmuInstance，可直接调用 emu:read / emu:write / emu:reg。
        * args[1..8] 对应 ARM64 参数寄存器 x0..x7（0 传整数 0，非 0 传 Ptr）。
        * 回调函数返回值会被放回 x0 作为该导入函数的返回值。
]]

local Emu = require("Emu")
local ok, reason = Emu.isAvailable()
if not ok then
    print("[Lab 04] Emu 插件不可用:", reason)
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

local function read_cstr(emu, ptr, maxLen)
    local out = {}
    for i = 0, (maxLen or 128) - 1 do
        local ch = emu:read(ptr + i, 1)
        if not ch or ch == "\0" then break end
        out[#out + 1] = ch
    end
    return table.concat(out)
end

local uc = Emu.new("arm64")
local trace = {}

uc:stubImport("my_strlen", function(emu, args)
    local s = read_cstr(emu, args[1])
    trace[#trace + 1] = "my_strlen(" .. s .. ")=" .. #s
    return #s
end)

uc:stubImport("my_memcpy", function(emu, args)
    local dst, src, n = args[1], args[2], to_num(args[3])
    if n > 0 then
        local data = emu:read(src, n)
        if data then emu:write(dst, data) end
    end
    trace[#trace + 1] = "my_memcpy(" .. n .. "B)"
    return dst
end)

uc:stubImport("fetch_secret_key", function(emu, args)
    local tag = read_cstr(emu, args[1])
    local key = (tag == "splyra") and 0x33 or 0x00
    trace[#trace + 1] = "fetch_secret_key(" .. tag .. ")=" .. string.format("0x%02x", key)
    return key
end)

local entry, loadErr = load_lab_elf(
    uc,
    "libs/arm64-v8a/liblab04_callback.so",
    "/data/local/tmp/emu_labs/liblab04_callback.so"
)
if not entry then
    print("[Lab 04] 加载 ELF 失败:", loadErr)
    uc:close()
    return nil
end

local tag = "splyra"
local tagPtr = uc:alloc(#tag + 1)
local outPtr = uc:alloc(64)
uc:write(tagPtr, tag .. "\0")

local ret, callErr = uc:call("decrypt_flag", { tagPtr, outPtr, 64 })
if ret ~= 0 then
    print("[Lab 04] 调用失败:", ret, callErr)
    uc:close()
    return nil
end

local flag = read_cstr(uc, outPtr, 64)
print("[Lab 04] 回调轨迹:", table.concat(trace, " -> "))
print("[Lab 04] 解出 Flag:", flag)

uc:close()
return flag
