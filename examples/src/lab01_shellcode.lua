--[[
  Emu Lab 01 · 裸 ARM64 Shellcode 解密 Flag
  ====================================================================
  本关目标：
    映射一段可执行内存，写入 8 条 ARM64 指令（XOR 解密循环），
    分别用 uc:run() 和 uc:call() 两种方式执行它，解出 Flag：SPLYRA{LAB01_SHELLCODE}

  本关新学 API（首次出现）：
    - Emu.isAvailable() -> boolean, string?
        检查宿主是否已加载 libsplyra_emu.so 插件。
    - Emu.new("arm64", opts?) -> EmuInstance
        创建一个独立的 ARM64 模拟器实例（已预映射堆/栈/stub 区/TLS 页）。
    - uc:map(addr, size, perms?) -> boolean?, err?
        手动映射一段虚拟内存。perms 为位掩码：1=读, 2=写, 4=执行（7=RWX）。
    - uc:alloc(size) -> Ptr?, err?
        在预映射的堆区顺序分配一块内存，用来放字符串/缓冲区/结构体。
    - uc:write(addr, bytes) -> boolean?, err?
        向模拟器内存写入字节串。
    - uc:read(addr, len) -> string?, err?
        从模拟器内存读取指定长度的字节串。
    - uc:setReg(idx, val) -> boolean
        写入通用寄存器 x0..x30（idx=30 即 LR 返回地址）。
    - uc:reg(idx) -> Ptr|integer?, err?
        读取通用寄存器 x0..x30。注意：值为 0 时返回整数 0（而非 nil）。
    - uc:run(start, stop?, timeoutMs?, maxInsn?) -> boolean?, err?
        从 start 执行到 stop（不含 stop 处指令）；传 nil 或 0 表示不设停止地址。
    - uc:call(addrOrSymbol, args?, opts?) -> Ptr|integer?, err?
        像调函数一样执行：自动把 args[1..8] 填进 x0..x7、设好 SP 和 LR 哨兵，
        执行到 ret 返回后把 x0 带回来（0 返回整数 0，非 0 返回 Ptr，出错返回 nil, err）。
    - uc:close() -> boolean
        释放模拟器实例及其占用的内存。
]]

local Emu = require("Emu")
local ok, reason = Emu.isAvailable()
if not ok then
    print("[Lab 01] Emu 插件不可用:", reason)
    return nil
end

local uc, newErr = Emu.new("arm64")
if not uc then
    print("[Lab 01] 创建实例失败:", newErr)
    return nil
end

-- 选一个远离默认堆/栈/镜像/TLS 区域的高地址存放 shellcode
local code = 0x70000000
local mapped, mapErr = uc:map(code, 0x1000, 7) -- 7 = RWX
if not mapped then
    print("[Lab 01] map 失败:", mapErr)
    uc:close()
    return nil
end

-- 8 条 ARM64 指令：void xor_decode(uint8_t *buf, size_t len, uint64_t key)
--   0x00: cbz  x1, 0x18       (len == 0 直接返回)
--   0x04: ldrb w3, [x0]
--   0x08: eor  w3, w3, w2
--   0x0c: strb w3, [x0], #1
--   0x10: subs x1, x1, #1
--   0x14: b.ne 0x04
--   0x18: mov  x0, #0
--   0x1c: ret
local shellcode =
    "\xc1\x00\x00\xb4\x03\x00\x40\x39\x63\x00\x02\x4a\x03\x14\x00\x38" ..
    "\x21\x04\x00\xf1\x81\xff\xff\x54\x00\x00\x80\xd2\xc0\x03\x5f\xd6"
uc:write(code, shellcode)

local cipher =
    "\x09\x0a\x16\x03\x08\x1b\x21\x16\x1b\x18\x6a\x6b\x05\x09\x12\x1f" ..
    "\x16\x16\x19\x15\x1e\x1f\x27"
local key = 0x5a

-- 方式 1：手动填寄存器 + uc:run(start, stop, timeoutMs, maxInsn)
-- 特意把 LR(x30) 设成非 0 的 0xdeadbeef，证明执行确实停在 stop = code + 0x1c（ret 之前）。
local buf1 = uc:alloc(#cipher)
uc:write(buf1, cipher)
uc:setReg(0, buf1)
uc:setReg(1, #cipher)
uc:setReg(2, key)
uc:setReg(30, 0xdeadbeef)

local ran, runErr = uc:run(code, code + 0x1c, 1000, 1000)
if not ran then
    print("[Lab 01] uc:run 失败:", runErr)
    uc:close()
    return nil
end
local flag1 = uc:read(buf1, #cipher)
print("[Lab 01] uc:run  解出:", flag1, "(x0=" .. tostring(uc:reg(0)) .. ")")

-- 方式 2：一行 uc:call() —— 自动设好 x0..x2、SP 和 LR 哨兵，执行完 ret 自动回来
-- 注意：地址请传数字或 Ptr（不要传十六进制字符串，因为字符串参数会被当成导出符号名）。
local buf2 = uc:alloc(#cipher)
uc:write(buf2, cipher)
local ret, callErr = uc:call(code, { buf2, #cipher, key }, { timeoutMs = 1000, maxInsn = 1000 })
if ret == nil then
    print("[Lab 01] uc:call 失败:", callErr)
    uc:close()
    return nil
end
local flag2 = uc:read(buf2, #cipher)
print("[Lab 01] uc:call 解出:", flag2, "(ret=" .. tostring(ret) .. ", type=" .. type(ret) .. ")")

uc:close()
return flag2
