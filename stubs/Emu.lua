---@meta

---@class EmuConfig
---@field defaultHeapMb integer
---@field defaultStackMb integer
---@field defaultTimeoutMs integer
---@field defaultMaxInsn integer

---@class Emu
local Emu = {}

---@return boolean available
---@return string? reason
function Emu.isAvailable() end

---@return string
function Emu.version() end

---@return EmuConfig
function Emu.config() end

---@param arch 'arm64'
---@param opts? {heapSize?: integer, stackSize?: integer}
---@return EmuInstance
function Emu.new(arch, opts) end

---Register common lightweight AArch64 libc / Android log import stubs before loadElf().
---@param uc EmuInstance
---@param extraOpts? {logFn?: fun(msg: string)}
---@return boolean? success
---@return string? error
function Emu.stubLibc(uc, extraOpts) end

---@class EmuInstance
local EmuInstance = {}

---@return boolean
function EmuInstance:close() end

---@param size integer
---@return Ptr? address
---@return string? error
function EmuInstance:alloc(size) end

---@param symbol string ELF import symbol name.
---@param handler integer|Ptr|fun(emu: EmuInstance, args: (Ptr|integer)[]): integer|Ptr
---Integer/Ptr handlers return a fixed x0 value; function handlers receive x0..x7
---(0 is passed as integer 0, non-zero values as Ptr).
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
---@param opts? {timeoutMs?: integer, maxInsn?: integer}
---@return Ptr|integer? x0 Return value: integer 0 if x0 == 0, Ptr if non-zero, or nil + error on failure.
---@return string? error
function EmuInstance:call(addressOrSymbol, args, opts) end

---@param address Ptr|integer|string
---@param size integer
---@param permissions? integer Unicorn memory permission bits (1=read, 2=write, 4=execute).
---@return boolean? success
---@return string? error
function EmuInstance:map(address, size, permissions) end

---@param address Ptr|integer|string
---@param bytes string|ByteArray|ByteBuffer
---@return boolean? success
---@return string? error
function EmuInstance:write(address, bytes) end

---@param address Ptr|integer|string
---@param length integer
---@return string? bytes
---@return string? error
function EmuInstance:read(address, length) end

---@param register integer Zero-based x-register index, 0 through 30.
---@return Ptr|integer? value Integer 0 if register == 0, Ptr if non-zero, or nil + error on failure.
---@return string? error
function EmuInstance:reg(register) end

---@param register integer Zero-based x-register index, 0 through 30.
---@param value Ptr|integer
---@return boolean
function EmuInstance:setReg(register, value) end

---@param start Ptr|integer|string
---@param stop? Ptr|integer|string Stop address (pass nil or 0 for no stop address; execution ends before the instruction at stop).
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
