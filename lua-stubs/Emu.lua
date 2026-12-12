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
---@param timeoutMs? integer Defaults to 5000.
---@param maxInsn? integer Defaults to 5000000.
---@return boolean? success
---@return string? error
function EmuInstance:run(start, timeoutMs, maxInsn) end

return Emu
