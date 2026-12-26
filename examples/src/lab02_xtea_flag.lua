--[[
  Emu Lab 02 · 离线调用纯算法 .so（XTEA 解密 Flag）
  ====================================================================
  本关目标：
    从 Splyra 项目包（Bundle）里直接读取 liblab02_xtea.so 并加载进模拟器，
    调用导出的 xtea_decrypt() 解密 3 组密文块，拿到 Flag：SPLYRA{LAB02_XTEA_SO!!}

  本关新学 API（首次出现）：
    - Bundle.read(path) -> string?
        读取当前 .sly 项目包内的资源字节（如 "libs/arm64-v8a/libxxx.so"），
        无需手动 adb push；不存在时返回 nil。
    - uc:loadElf(bytes) -> Ptr?, err?
        把内存里的 ELF64 AArch64 .so 字节串直接装载进模拟器并完成重定位，返回入口地址。
    - uc:loadElfFile(path) -> Ptr?, err?
        从磁盘路径加载 .so（仅 Host Sandbox 可用），适合独立脚本回退使用。
    - uc:symbol(name) -> Ptr?, err?
        查询已加载 ELF 的动态导出函数地址（支持 DT_HASH 和 DT_GNU_HASH）。
        uc:call() 既可以传这个 Ptr，也可以直接传函数名字符串。
]]

local Emu = require("Emu")
local ok, reason = Emu.isAvailable()
if not ok then
    print("[Lab 02] Emu 插件不可用:", reason)
    return nil
end

local function load_lab_elf(uc, bundlePath, fallbackPath)
    local hasBundle, Bundle = pcall(require, "Bundle")
    if hasBundle and Bundle and Bundle.read then
        local elfBytes = Bundle.read(bundlePath)
        if elfBytes then
            print("[Lab 02] 来源: Bundle ->", bundlePath)
            return uc:loadElf(elfBytes)
        end
    end
    local path = _G.LAB_SO_PATH or fallbackPath
    print("[Lab 02] 来源: File   ->", path)
    return uc:loadElfFile(path)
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
if not uc then
    print("[Lab 02] 创建实例失败")
    return nil
end

local entry, loadErr = load_lab_elf(
    uc,
    "libs/arm64-v8a/liblab02_xtea.so",
    "/data/local/tmp/emu_labs/liblab02_xtea.so"
)
if not entry then
    print("[Lab 02] 加载 ELF 失败:", loadErr)
    uc:close()
    return nil
end

-- 3 个 XTEA 8 字节密文块（共 24 字节）与 16 字节密钥
local cipher =
    "\x65\x8f\x08\x75\x59\x02\x07\x83" ..
    "\x8c\x89\x2b\xcf\xa6\x88\x63\xcc" ..
    "\x50\xad\xaa\x80\xed\x22\x09\xc5"
local key = "\x01\x23\x45\x67\x89\xab\xcd\xef\xfe\xdc\xba\x98\x76\x54\x32\x10"

local dataPtr = uc:alloc(#cipher)
local keyPtr = uc:alloc(#key)
uc:write(dataPtr, cipher)
uc:write(keyPtr, key)

-- 提前查出函数地址（也可以直接给 uc:call 传 "xtea_decrypt"）
local decryptFn, symErr = uc:symbol("xtea_decrypt")
if not decryptFn then
    print("[Lab 02] 找不到 xtea_decrypt:", symErr)
    uc:close()
    return nil
end

-- 依次原地解密 3 个 8 字节块（xtea_decrypt 成功返回 0）
for offset = 0, #cipher - 8, 8 do
    local ret, err = uc:call(decryptFn, { dataPtr + offset, keyPtr, 32 })
    if ret ~= 0 then
        print("[Lab 02] xtea_decrypt 失败:", ret, err)
        uc:close()
        return nil
    end
end

local flag = read_cstr(uc, dataPtr, #cipher)
local csum = uc:call("checksum32", { dataPtr, #flag })
print("[Lab 02] 解出 Flag:", flag, "(FNV-1a=" .. tostring(csum) .. ")")

uc:close()
return flag
