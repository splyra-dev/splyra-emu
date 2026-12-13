---@meta

---@class Emu
local Emu = {}

---@return boolean available
---@return string? reason
function Emu.isAvailable() end

---@param arch 'arm64'
---@param opts? {heapSize: integer, stackSize: integer}
---@return EmuInstance
function Emu.new(arch, opts) end

---@class EmuInstance
local EmuInstance = {}

---@return boolean
function EmuInstance:close() end

---@param size integer
---@return Ptr? address
---@return string? error
function EmuInstance:alloc(size) end

---@param symbol string ELF import symbol name.
---@param handler integer|Ptr|fun(emu: EmuInstance, args: Ptr[]): integer|Ptr
---Integer handlers return a fixed x0 value; functions receive x0..x7 as Ptr values.
---Register before loading an ELF image. Rebinding before relocation replaces its handler.
---After an ELF relocates the name, rebinding returns an error.
---@return boolean? success
---@return string? error
function EmuInstance:stubImport(symbol, handler) end

---@param symbol string Exported dynamic function symbol.
---@return Ptr? address
---@return string? error
function EmuInstance:symbol(symbol) end

---@return string ELF load notes, including declared DT_NEEDED libraries.
function EmuInstance:info() end

---@param addressOrSymbol Ptr|string Guest address or exported function name.
---@param args? (Ptr|integer)[] Up to eight integer/Ptr arguments, placed in x0..x7.
---@param opts? {timeoutMs: integer, maxInsn: integer}
---@return Ptr? x0 Return value.
---@return string? error
function EmuInstance:call(addressOrSymbol, args, opts) end

---@param address Ptr
---@param size integer
---@param permissions? integer Unicorn memory permission bits (1=read, 2=write, 4=execute).
---@return boolean? success
---@return string? error
function EmuInstance:map(address, size, permissions) end

---@param address Ptr
---@param bytes string|ByteArray|ByteBuffer
---@return boolean? success
---@return string? error
function EmuInstance:write(address, bytes) end

---@param address Ptr
---@param length integer
---@return string? bytes
---@return string? error
function EmuInstance:read(address, length) end

---@param register integer Zero-based x-register index, 0 through 30.
---@return Ptr? value
---@return string? error
function EmuInstance:reg(register) end

---@param register integer Zero-based x-register index, 0 through 30.
---@param value Ptr|integer
---@return boolean
function EmuInstance:setReg(register, value) end

---@param start Ptr
---@param stop? Ptr Stop address (execution ends after the preceding instruction).
---@param timeoutMs? integer Defaults to 5000.
---@param maxInsn? integer Defaults to 5000000.
---@return boolean? success
---@return string? error
function EmuInstance:run(start, stop, timeoutMs, maxInsn) end

---@param bytes string|ByteArray|ByteBuffer ELF64 little-endian AArch64 ET_DYN image bytes.
---@return Ptr? entry Guest address of the ELF entry point.
---@return string? error
function EmuInstance:loadElf(bytes) end

---@param path string Host-side ELF file path (Host Sandbox only).
---@return Ptr? entry Guest address of the ELF entry point.
---@return string? error
function EmuInstance:loadElfFile(path) end

return Emu
