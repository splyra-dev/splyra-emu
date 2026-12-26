-- Splyra Emu Labs 01–06 总入口（Host Sandbox 项目）
-- 直接在 Splyra 中导入/打开 examples/ 目录运行，即可一口气通关 6 关并打印全部 Flag。

local labs = {
    { id = "01", mod = "lab01_shellcode",       title = "ARM64 Shellcode 解密" },
    { id = "02", mod = "lab02_xtea_flag",       title = "纯算法 XTEA .so" },
    { id = "03", mod = "lab03_license_flag",    title = "固定值 Stub 绕过授权" },
    { id = "04", mod = "lab04_callback_flag",   title = "Lua 回调实现 libc 导入" },
    { id = "05", mod = "lab05_bruteforce_flag", title = "单实例批量爆破 PIN" },
    { id = "06", mod = "lab06_crackme_flag",    title = "DT_NEEDED + 栈保护综合" },
}

print("========================================")
print("  Splyra Emu Labs 01–06 (Host Sandbox)")
print("========================================")

local flags = {}
for _, lab in ipairs(labs) do
    print(string.format("\n--- Lab %s: %s ---", lab.id, lab.title))
    local flag = require(lab.mod)
    flags[lab.id] = flag
end

print("\n================ 通关汇总 ================")
for _, lab in ipairs(labs) do
    print(string.format("  Lab %s: %s", lab.id, tostring(flags[lab.id] or "(未解锁)")))
end
print("=========================================")

return flags
