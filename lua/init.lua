-- Hybrid Lua wrapper for Splyra Emu (Plugin Protocol v1).
-- Invoked by Splyra as: loadfile("lua/init.lua")(nativeTable, ctxTable)
local native, ctx = ...
if type(native) ~= "table" then
    return native
end
if type(ctx) ~= "table" then
    ctx = {}
end

local PLUGIN_VERSION = "0.2.0"
local DEFAULT_CONFIG = {
    defaultHeapMb = 4,
    defaultStackMb = 1,
    defaultTimeoutMs = 5000,
    defaultMaxInsn = 5000000,
}

local function load_effective_config()
    local cfg = {}
    for k, v in pairs(DEFAULT_CONFIG) do
        cfg[k] = v
    end
    local cpath = ctx.configPath
    if type(cpath) ~= "string" or cpath == "" then
        return cfg
    end
    local ok_json, Json = pcall(require, "Json")
    if not ok_json or type(Json) ~= "table" or type(Json.decode) ~= "function" then
        return cfg
    end
    local f = io.open(cpath, "rb")
    if not f then
        return cfg
    end
    local raw = f:read("*a")
    f:close()
    if type(raw) ~= "string" or raw == "" then
        return cfg
    end
    local ok_dec, parsed = pcall(Json.decode, raw)
    if ok_dec and type(parsed) == "table" then
        for k, v in pairs(parsed) do
            if type(v) == "number" or type(v) == "boolean" or type(v) == "string" then
                cfg[k] = v
            end
        end
    end
    return cfg
end

local function to_addr_num(val)
    if val == nil or val == 0 then
        return 0
    end
    local t = type(val)
    if t == "number" then
        return val
    end
    local n = tonumber(tostring(val))
    if n ~= nil then
        return n
    end
    return 0
end

local function read_cstr(emu, ptr, max_len)
    local base = to_addr_num(ptr)
    if base == 0 then
        return nil
    end
    local limit = max_len or 4096
    local parts = {}
    local offset = 0
    while offset < limit do
        local chunk_size = math.min(64, limit - offset)
        local data = emu:read(base + offset, chunk_size)
        if not data then
            if chunk_size > 1 then
                local b = emu:read(base + offset, 1)
                if not b then
                    break
                end
                if b:byte(1) == 0 then
                    break
                end
                parts[#parts + 1] = b
                offset = offset + 1
            else
                break
            end
        else
            local nul = data:find("\0", 1, true)
            if nul then
                if nul > 1 then
                    parts[#parts + 1] = data:sub(1, nul - 1)
                end
                break
            end
            parts[#parts + 1] = data
            offset = offset + #data
        end
    end
    return table.concat(parts)
end

local orig_new = native.new

function native.version()
    return PLUGIN_VERSION
end

function native.config()
    return load_effective_config()
end

if type(orig_new) == "function" then
    function native.new(arch, opts)
        local cfg = load_effective_config()
        local merged = {}
        if type(opts) == "table" then
            for k, v in pairs(opts) do
                merged[k] = v
            end
        end
        if merged.heapSize == nil then
            local heap_mb = tonumber(cfg.defaultHeapMb) or DEFAULT_CONFIG.defaultHeapMb
            if heap_mb < 1 then heap_mb = 1 end
            merged.heapSize = math.floor(heap_mb * 1024 * 1024)
        end
        if merged.stackSize == nil then
            local stack_mb = tonumber(cfg.defaultStackMb) or DEFAULT_CONFIG.defaultStackMb
            if stack_mb < 1 then stack_mb = 1 end
            merged.stackSize = math.floor(stack_mb * 1024 * 1024)
        end
        return orig_new(arch, merged)
    end
end

local function stub_cmp_bytes(a, b, max_n)
    local n = math.min(#a, #b)
    if max_n and max_n < n then n = max_n end
    for i = 1, n do
        local ba = a:byte(i)
        local bb = b:byte(i)
        if ba ~= bb then
            return ba - bb
        end
    end
    if max_n and n == max_n then
        return 0
    end
    return #a - #b
end

---Register common lightweight AArch64 libc / Android log stubs on an EmuInstance.
---Call BEFORE uc:loadElf() / uc:loadElfFile().
---@param uc table EmuInstance
---@param extraOpts? {logFn?: fun(msg: string)}
---@return boolean? ok
---@return string? err
function native.stubLibc(uc, extraOpts)
    if type(uc) ~= "userdata" and type(uc) ~= "table" then
        return nil, "invalid EmuInstance"
    end
    local log_fn = (type(extraOpts) == "table" and type(extraOpts.logFn) == "function")
        and extraOpts.logFn
        or nil

    local stubs = {
        strlen = function(emu, args)
            local s = read_cstr(emu, args[1], 65536)
            return s and #s or 0
        end,
        strcmp = function(emu, args)
            local s1 = read_cstr(emu, args[1], 65536) or ""
            local s2 = read_cstr(emu, args[2], 65536) or ""
            return stub_cmp_bytes(s1, s2, nil)
        end,
        strncmp = function(emu, args)
            local n = to_addr_num(args[3])
            if n <= 0 then return 0 end
            local s1 = read_cstr(emu, args[1], n) or ""
            local s2 = read_cstr(emu, args[2], n) or ""
            return stub_cmp_bytes(s1, s2, n)
        end,
        memcpy = function(emu, args)
            local dst = to_addr_num(args[1])
            local src = to_addr_num(args[2])
            local n = to_addr_num(args[3])
            if dst ~= 0 and src ~= 0 and n > 0 then
                local data = emu:read(src, n)
                if data then emu:write(dst, data) end
            end
            return args[1] or 0
        end,
        memmove = function(emu, args)
            local dst = to_addr_num(args[1])
            local src = to_addr_num(args[2])
            local n = to_addr_num(args[3])
            if dst ~= 0 and src ~= 0 and n > 0 then
                local data = emu:read(src, n)
                if data then emu:write(dst, data) end
            end
            return args[1] or 0
        end,
        memset = function(emu, args)
            local dst = to_addr_num(args[1])
            local byte_val = to_addr_num(args[2]) % 256
            local n = to_addr_num(args[3])
            if dst ~= 0 and n > 0 then
                emu:write(dst, string.rep(string.char(byte_val), n))
            end
            return args[1] or 0
        end,
        memcmp = function(emu, args)
            local p1 = to_addr_num(args[1])
            local p2 = to_addr_num(args[2])
            local n = to_addr_num(args[3])
            if n <= 0 or p1 == p2 then return 0 end
            local b1 = emu:read(p1, n) or ""
            local b2 = emu:read(p2, n) or ""
            return stub_cmp_bytes(b1, b2, n)
        end,
        malloc = function(emu, args)
            local n = to_addr_num(args[1])
            if n <= 0 then n = 1 end
            local ptr = emu:alloc(n)
            return ptr or 0
        end,
        calloc = function(emu, args)
            local nmemb = to_addr_num(args[1])
            local size = to_addr_num(args[2])
            local total = nmemb * size
            if total <= 0 then total = 1 end
            local ptr = emu:alloc(total)
            if not ptr then return 0 end
            emu:write(ptr, string.rep("\0", total))
            return ptr
        end,
        free = function()
            return 0
        end,
        puts = function(emu, args)
            local s = read_cstr(emu, args[1], 4096) or ""
            if log_fn then log_fn(s) end
            return #s + 1
        end,
        __android_log_print = function(emu, args)
            local tag = read_cstr(emu, args[2], 256) or "Emu"
            local fmt = read_cstr(emu, args[3], 4096) or ""
            if log_fn then log_fn("[" .. tag .. "] " .. fmt) end
            return 0
        end,
    }

    for sym, handler in pairs(stubs) do
        local ok, err = uc:stubImport(sym, handler)
        if not ok then
            return nil, "stubLibc failed for '" .. sym .. "': " .. tostring(err)
        end
    end
    return true
end

return native
