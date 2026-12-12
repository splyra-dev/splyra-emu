#include "splyra_plugin.h"
#include <unicorn/unicorn.h>
#include <unicorn/arm64.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <elf.h>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
constexpr const char *kMetatable = "Splyra.Emu.Instance.v1";
constexpr uint64_t kDefaultHeap = 4 * 1024 * 1024;
constexpr uint64_t kDefaultStack = 1024 * 1024;
constexpr uint64_t kAddressSpaceStride = 0x10000000;
constexpr uint64_t kImageArenaSize = 0x08000000;
constexpr uint64_t kStubArenaSize = 0x00100000;
uint64_t g_next_address_space = 0x10000000;
const SplyraPluginMeta kMeta{1, "splyra-emu", "Emu", "0.1.0", "ARM64 Unicorn execution plugin"};
std::mutex g_mutex;
std::unordered_map<lua_State *, const SplyraHostApi *> g_hosts;

struct Instance {
    uc_engine *engine{};
    uc_hook stop_hook{};
    lua_State *owner{};
    uint64_t heap_size{};
    uint64_t stack_size{};
    uint64_t heap_base{};
    uint64_t stack_base{};
    uint64_t image_base{};
    uint64_t next_image_base{};
    uint64_t image_arena_base{};
    uint64_t image_arena_used{};
    uint64_t image_entry{};
    uint64_t image_size{};
    uint64_t image_stub_used{};
    uint64_t stub_base{};
    uint64_t stub_used{};
    std::unordered_map<std::string, uint64_t> import_returns;
    std::unordered_set<std::string> used_imports;
    uint64_t heap_used{};
    bool closed{};
};
std::vector<Instance *> g_instances;

void close_instance(Instance *instance) {
    if (!instance || instance->closed) return;
    instance->closed = true;
    if (instance->engine) {
        uc_close(instance->engine);
        instance->engine = nullptr;
    }
    auto it = std::find(g_instances.begin(), g_instances.end(), instance);
    if (it != g_instances.end()) g_instances.erase(it);
}

const SplyraHostApi *host_for(lua_State *L) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_hosts.find(L);
    return it == g_hosts.end() ? nullptr : it->second;
}

const SplyraHostApi *host_for_instance(lua_State *L) {
    return host_for(L);
}

int l_is_available(lua_State *L) {
    const auto *host = host_for(L);
    if (!host) return 0;
    host->lua_pushboolean(L, 1);
    return 1;
}

Instance *check_instance(lua_State *L) {
    const auto *host = host_for_instance(L);
    if (!host) return nullptr;
    auto *instance = static_cast<Instance *>(host->luaL_checkudata(L, 1, kMetatable));
    if (!instance || instance->closed) {
        host->luaL_error(L, "Emu instance is closed");
        return nullptr;
    }
    return instance;
}

bool read_address(lua_State *L, int index, uint64_t *address) {
    const auto *host = host_for(L);
    if (!host) return false;
    uintptr_t value = 0;
    if (host->try_read_ptr(L, index, &value)) {
        *address = value;
        return true;
    }
    if (host->lua_type(L, index) == SPLYRA_LUA_TNUMBER) {
        const auto number = host->lua_tonumber(L, index);
        if (number >= 0 && number <= 9007199254740991.0) {
            *address = static_cast<uint64_t>(number);
            return true;
        }
    }
    return false;
}

int l_close(lua_State *L) {
    const auto *host = host_for(L);
    if (!host) return 0;
    auto *instance = static_cast<Instance *>(host->luaL_testudata(L, 1, kMetatable));
    if (instance) close_instance(instance);
    host->lua_pushboolean(L, 1);
    return 1;
}

int l_gc(lua_State *L) {
    const auto *host = host_for(L);
    if (!host) return 0;
    auto *instance = static_cast<Instance *>(host->luaL_testudata(L, 1, kMetatable));
    if (instance) {
        close_instance(instance);
        instance->~Instance();
    }
    return 0;
}

int l_alloc(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    const auto size = host->lua_tointeger(L, 2);
    if (size <= 0 || static_cast<uint64_t>(size) > instance->heap_size - instance->heap_used) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, "virtual heap exhausted or invalid allocation size");
        return 2;
    }
    const uint64_t aligned = (static_cast<uint64_t>(size) + 15) & ~uint64_t(15);
    if (aligned > instance->heap_size - instance->heap_used) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, "virtual heap exhausted");
        return 2;
    }
    const auto address = instance->heap_base + instance->heap_used;
    instance->heap_used += aligned;
    host->push_ptr(L, static_cast<uintptr_t>(address));
    return 1;
}

int l_map(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    uint64_t address = 0;
    const auto size_arg = host->lua_tointeger(L, 3);
    const splyra_lua_Integer permissions = host->lua_gettop(L) >= 4
        ? host->lua_tointeger(L, 4)
        : static_cast<splyra_lua_Integer>(UC_PROT_ALL);
    if (!read_address(L, 2, &address) || size_arg <= 0 || permissions < 1 || permissions > 7) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, "expected address, positive size and permissions 1..7");
        return 2;
    }
    const uint64_t size = (static_cast<uint64_t>(size_arg) + 0xfff) & ~uint64_t(0xfff);
    const auto result = uc_mem_map(instance->engine, address, size, static_cast<uint32_t>(permissions));
    if (result != UC_ERR_OK) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, uc_strerror(result));
        return 2;
    }
    host->lua_pushboolean(L, 1);
    return 1;
}

int l_load_elf(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    const uint8_t *bytes = nullptr;
    size_t length = 0;
    void *handle = nullptr;
    bool image_mapped = false;
    uint64_t mapped_base = 0;
    uint64_t mapped_span = 0;
    if (!host->try_read_bytes(L, 2, &bytes, &length, &handle)) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, "expected ELF file bytes");
        return 2;
    }
    auto fail = [&](const char *message) {
        if (handle) host->free_bytes(handle);
        if (image_mapped) {
            uc_mem_unmap(instance->engine, mapped_base, mapped_span);
            const uint64_t failed_span = (mapped_span + 0xfff) & ~uint64_t(0xfff);
            instance->image_arena_used -= failed_span;
        }
        host->lua_pushnil(L);
        host->lua_pushstring(L, message);
        return 2;
    };
    if (length < sizeof(Elf64_Ehdr)) return fail("ELF header is truncated");
    Elf64_Ehdr header{};
    std::memcpy(&header, bytes, sizeof(header));
    if (std::memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 || header.e_ident[EI_CLASS] != ELFCLASS64 ||
        header.e_ident[EI_DATA] != ELFDATA2LSB || header.e_machine != EM_AARCH64 || header.e_type != ET_DYN ||
        header.e_phentsize != sizeof(Elf64_Phdr) || header.e_phnum == 0) {
        return fail("expected little-endian ELF64 AArch64 ET_DYN");
    }
    if (header.e_phoff > length || header.e_phnum > (length - header.e_phoff) / sizeof(Elf64_Phdr))
        return fail("ELF program header table is out of bounds");
    std::vector<Elf64_Phdr> segments(header.e_phnum);
    std::memcpy(segments.data(), bytes + header.e_phoff, segments.size() * sizeof(Elf64_Phdr));
    uint64_t min_vaddr = UINT64_MAX;
    uint64_t max_vaddr = 0;
    for (const auto &segment : segments) {
        if (segment.p_type != PT_LOAD || segment.p_memsz == 0) continue;
        if (segment.p_filesz > segment.p_memsz || segment.p_offset > length || segment.p_filesz > length - segment.p_offset)
            return fail("ELF load segment exceeds file bounds");
        if (segment.p_vaddr > UINT64_MAX - segment.p_memsz ||
            static_cast<uint64_t>(segment.p_vaddr) + static_cast<uint64_t>(segment.p_memsz) > UINT64_MAX - 0xfff)
            return fail("ELF segment address overflows");
        const uint64_t segment_start = static_cast<uint64_t>(segment.p_vaddr) & ~uint64_t(0xfff);
        const uint64_t segment_end = (static_cast<uint64_t>(segment.p_vaddr) + static_cast<uint64_t>(segment.p_memsz) + 0xfff) & ~uint64_t(0xfff);
        min_vaddr = std::min(min_vaddr, segment_start);
        max_vaddr = std::max(max_vaddr, segment_end);
    }
    if (min_vaddr == UINT64_MAX || max_vaddr <= min_vaddr || max_vaddr - min_vaddr > 256ULL * 1024 * 1024)
        return fail("ELF has no loadable segments or image exceeds 256 MiB");
    const uint64_t span = max_vaddr - min_vaddr;
    if (span > kImageArenaSize - 0x10000)
        return fail("ELF image is too large for the 64 MiB guest image arena");
    const uint64_t required_span = (span + 0xfff) & ~uint64_t(0xfff);
    if (required_span < span || instance->image_arena_used > kImageArenaSize - required_span)
        return fail("guest address space exhausted");
    if (instance->image_arena_base > UINT64_MAX - instance->image_arena_used - required_span)
        return fail("guest image address overflows");
    const uint64_t base = instance->image_arena_base + instance->image_arena_used;
    const auto map_result = uc_mem_map(instance->engine, base, span, UC_PROT_ALL);
    if (map_result != UC_ERR_OK) {
        if (handle) host->free_bytes(handle);
        host->lua_pushnil(L);
        host->lua_pushstring(L, uc_strerror(map_result));
        return 2;
    }
    image_mapped = true;
    mapped_base = base;
    mapped_span = span;
    for (const auto &segment : segments) {
        if (segment.p_type != PT_LOAD || segment.p_memsz == 0) continue;
        const uint64_t destination = base + segment.p_vaddr - min_vaddr;
        if (segment.p_filesz && uc_mem_write(instance->engine, destination, bytes + segment.p_offset, segment.p_filesz) != UC_ERR_OK) {
            uc_mem_unmap(instance->engine, base, span);
            return fail("failed copying ELF load segment");
        }
        if (segment.p_memsz > segment.p_filesz) {
            std::vector<uint8_t> zeros(static_cast<size_t>(segment.p_memsz - segment.p_filesz));
            if (uc_mem_write(instance->engine, destination + segment.p_filesz, zeros.data(), zeros.size()) != UC_ERR_OK) {
                uc_mem_unmap(instance->engine, base, span);
                return fail("failed zero-initializing ELF segment");
            }
        }
    }
    const Elf64_Phdr *dynamic_segment = nullptr;
    for (const auto &segment : segments) {
        if (segment.p_type == PT_DYNAMIC) {
            dynamic_segment = &segment;
            break;
        }
    }
    if (dynamic_segment) {
        instance->stub_base = instance->image_arena_base + kImageArenaSize;
        instance->stub_used = 0;
        if (dynamic_segment->p_offset > length || dynamic_segment->p_filesz > length - dynamic_segment->p_offset ||
            dynamic_segment->p_filesz % sizeof(Elf64_Dyn) != 0) {
            uc_mem_unmap(instance->engine, base, span);
            return fail("ELF dynamic section is malformed");
        }
        uint64_t rela_vaddr = 0, rela_size = 0, rela_entry_size = sizeof(Elf64_Rela);
        uint64_t jump_rela_vaddr = 0, jump_rela_size = 0, jump_rela_kind = DT_RELA;
        uint64_t symtab_vaddr = 0, strtab_vaddr = 0, strtab_size = 0, symbol_entry_size = sizeof(Elf64_Sym);
        const auto *dynamic = reinterpret_cast<const Elf64_Dyn *>(bytes + dynamic_segment->p_offset);
        const size_t dynamic_count = dynamic_segment->p_filesz / sizeof(Elf64_Dyn);
        for (size_t i = 0; i < dynamic_count && dynamic[i].d_tag != DT_NULL; ++i) {
            if (dynamic[i].d_tag == DT_RELA) rela_vaddr = dynamic[i].d_un.d_ptr;
            else if (dynamic[i].d_tag == DT_RELASZ) rela_size = dynamic[i].d_un.d_val;
            else if (dynamic[i].d_tag == DT_RELAENT) rela_entry_size = dynamic[i].d_un.d_val;
            else if (dynamic[i].d_tag == DT_JMPREL) jump_rela_vaddr = dynamic[i].d_un.d_ptr;
            else if (dynamic[i].d_tag == DT_PLTRELSZ) jump_rela_size = dynamic[i].d_un.d_val;
            else if (dynamic[i].d_tag == DT_PLTREL) jump_rela_kind = dynamic[i].d_un.d_val;
            else if (dynamic[i].d_tag == DT_SYMTAB) symtab_vaddr = dynamic[i].d_un.d_ptr;
            else if (dynamic[i].d_tag == DT_STRTAB) strtab_vaddr = dynamic[i].d_un.d_ptr;
            else if (dynamic[i].d_tag == DT_STRSZ) strtab_size = dynamic[i].d_un.d_val;
            else if (dynamic[i].d_tag == DT_SYMENT) symbol_entry_size = dynamic[i].d_un.d_val;
            else if (dynamic[i].d_tag == DT_NEEDED) {
                uc_mem_unmap(instance->engine, base, span);
                return fail("ELF DT_NEEDED dependencies are unsupported; bind imports as stubs");
            }
        }
        if ((rela_size || jump_rela_size) && (symbol_entry_size != sizeof(Elf64_Sym) || !symtab_vaddr || !strtab_vaddr ||
            strtab_vaddr < min_vaddr || strtab_vaddr - min_vaddr > span || strtab_size > span - (strtab_vaddr - min_vaddr) ||
            symtab_vaddr < min_vaddr || symtab_vaddr - min_vaddr > span)) {
            uc_mem_unmap(instance->engine, base, span);
            return fail("ELF dynamic symbol/string tables are missing or out of bounds");
        }
        std::vector<Elf64_Rela> relocations;
        auto read_relocations = [&](uint64_t virtual_address, uint64_t byte_size) {
            if (!byte_size) return true;
            if (byte_size % sizeof(Elf64_Rela) != 0 || virtual_address < min_vaddr || virtual_address - min_vaddr > span ||
                byte_size > span - (virtual_address - min_vaddr)) return false;
            const size_t old_size = relocations.size();
            relocations.resize(old_size + byte_size / sizeof(Elf64_Rela));
            return uc_mem_read(instance->engine, base + virtual_address - min_vaddr,
                               relocations.data() + old_size, byte_size) == UC_ERR_OK;
        };
        if ((rela_size && rela_entry_size != sizeof(Elf64_Rela)) ||
            (jump_rela_size && (jump_rela_kind != DT_RELA || jump_rela_size % sizeof(Elf64_Rela) != 0)) ||
            !read_relocations(rela_vaddr, rela_size) || !read_relocations(jump_rela_vaddr, jump_rela_size)) {
            uc_mem_unmap(instance->engine, base, span);
            return fail("ELF RELA relocation table is malformed or out of bounds");
        }
        bool has_supported_symbol_relocation = false;
        for (const auto &relocation : relocations) {
            const uint32_t relocation_type = ELF64_R_TYPE(relocation.r_info);
            if (relocation_type == R_AARCH64_JUMP_SLOT) {
                uc_mem_unmap(instance->engine, base, span);
                return fail("ELF JUMP_SLOT PLT imports are unsupported; use an ABS64/GLOB_DAT function pointer");
            }
            if (relocation_type != R_AARCH64_RELATIVE && relocation_type != R_AARCH64_GLOB_DAT && relocation_type != R_AARCH64_ABS64) {
                uc_mem_unmap(instance->engine, base, span);
                return fail("unsupported ELF relocation type");
            }
            if (relocation_type == R_AARCH64_GLOB_DAT || relocation_type == R_AARCH64_ABS64)
                has_supported_symbol_relocation = true;
        }
        if (has_supported_symbol_relocation) instance->stub_base = instance->image_arena_base + kImageArenaSize;
        const size_t import_count = static_cast<size_t>(std::count_if(relocations.begin(), relocations.end(), [](const Elf64_Rela &relocation) {
            const uint32_t type = ELF64_R_TYPE(relocation.r_info);
            return type == R_AARCH64_GLOB_DAT || type == R_AARCH64_ABS64;
        }));
        if (has_supported_symbol_relocation && import_count > (kStubArenaSize - instance->image_stub_used) / sizeof(uint32_t) / 6) {
            uc_mem_unmap(instance->engine, base, span);
            return fail("ELF import stub arena exhausted");
        }
        for (const auto &relocation : relocations) {
            const uint32_t type = ELF64_R_TYPE(relocation.r_info);
            uint64_t value = 0;
            if (type == R_AARCH64_RELATIVE && ELF64_R_SYM(relocation.r_info) == 0) {
                if (relocation.r_addend < 0 || static_cast<uint64_t>(relocation.r_addend) < min_vaddr ||
                    static_cast<uint64_t>(relocation.r_addend) >= max_vaddr) {
                    uc_mem_unmap(instance->engine, base, span);
                    return fail("ELF relative relocation addend is outside the image");
                }
                value = base + relocation.r_addend - min_vaddr;
            } else if (type == R_AARCH64_GLOB_DAT || type == R_AARCH64_ABS64) {
                const uint64_t symbol_index = ELF64_R_SYM(relocation.r_info);
                if (symbol_index >= (span - (symtab_vaddr - min_vaddr)) / sizeof(Elf64_Sym)) {
                    uc_mem_unmap(instance->engine, base, span);
                    return fail("ELF import symbol index is out of bounds");
                }
                Elf64_Sym symbol{};
                if (uc_mem_read(instance->engine, base + symtab_vaddr - min_vaddr + symbol_index * sizeof(symbol), &symbol, sizeof(symbol)) != UC_ERR_OK ||
                    symbol.st_name >= strtab_size) {
                    uc_mem_unmap(instance->engine, base, span);
                    return fail("ELF import symbol metadata is invalid");
                }
                std::vector<char> name_buffer(strtab_size - symbol.st_name);
                if (uc_mem_read(instance->engine, base + strtab_vaddr - min_vaddr + symbol.st_name, name_buffer.data(), name_buffer.size()) != UC_ERR_OK ||
                    std::find(name_buffer.begin(), name_buffer.end(), '\0') == name_buffer.end()) {
                    uc_mem_unmap(instance->engine, base, span);
                    return fail("ELF import symbol name is unterminated");
                }
                const std::string symbol_name(name_buffer.data());
                const auto bound = instance->import_returns.find(symbol_name);
                if (bound == instance->import_returns.end()) {
                    uc_mem_unmap(instance->engine, base, span);
                    return fail(("unbound ELF import: " + symbol_name).c_str());
                }
                if (instance->used_imports.count(symbol_name)) {
                    uc_mem_unmap(instance->engine, base, span);
                    return fail(("import already used by a loaded ELF: " + symbol_name).c_str());
                }
                const uint64_t stub_address = instance->stub_base + instance->image_stub_used;
                const uint64_t return_value = bound->second;
                uint32_t code[6];
                code[0] = 0xd2800000u | (static_cast<uint32_t>(return_value & 0xffff) << 5);
                for (unsigned shift = 16, index = 1; shift <= 48; shift += 16, ++index)
                    code[index] = 0xf2800000u | ((shift / 16) << 21) | (static_cast<uint32_t>((return_value >> shift) & 0xffff) << 5);
                code[5] = 0xd65f03c0u;
                if (uc_mem_write(instance->engine, stub_address, code, sizeof(code)) != UC_ERR_OK) {
                    uc_mem_unmap(instance->engine, base, span);
                    return fail("failed writing ELF import stub");
                }
                instance->image_stub_used += sizeof(code);
                value = stub_address;
                instance->used_imports.insert(symbol_name);
                if (type == R_AARCH64_ABS64) {
                    const uint64_t destination = base + relocation.r_offset - min_vaddr;
                    const uint64_t destination_page = destination & ~uint64_t(0xfff);
                    bool destination_executable = false;
                    for (const auto &segment : segments) {
                        if (segment.p_type == PT_LOAD && (segment.p_flags & PF_X) != 0) {
                            const uint64_t segment_start = base + (segment.p_vaddr & ~uint64_t(0xfff)) - min_vaddr;
                            const uint64_t segment_end = base + ((segment.p_vaddr + segment.p_memsz + 0xfff) & ~uint64_t(0xfff)) - min_vaddr;
                            if (destination_page >= segment_start && destination_page < segment_end) destination_executable = true;
                        }
                    }
                    if (destination_executable && uc_mem_protect(instance->engine, destination_page, 0x1000, UC_PROT_ALL) != UC_ERR_OK) {
                        uc_mem_unmap(instance->engine, base, span);
                        return fail("cannot write ABS64 import thunk into executable mapping");
                    }
                }
            } else {
                uc_mem_unmap(instance->engine, base, span);
                return fail("unsupported ELF relocation type");
            }
            if (relocation.r_offset < min_vaddr || relocation.r_offset - min_vaddr > span - sizeof(value) ||
                uc_mem_write(instance->engine, base + relocation.r_offset - min_vaddr, &value, sizeof(value)) != UC_ERR_OK) {
                uc_mem_unmap(instance->engine, base, span);
                return fail("failed applying ELF relocation");
                }
            }
    }
    if (handle) host->free_bytes(handle);
    instance->image_base = base;
    instance->image_size = span;
    instance->image_arena_used += required_span;
    instance->image_entry = base + header.e_entry - min_vaddr;
    host->push_ptr(L, static_cast<uintptr_t>(instance->image_entry));
    return 1;
}

int l_load_elf_file(lua_State *L) {
    const auto *host = host_for(L);
    if (host->runtime_mode != SPLYRA_RUNTIME_SANDBOX)
        return host->luaL_error(L, "loadElfFile is available only in the Host Sandbox");
    size_t path_length = 0;
    const char *path = host->lua_tolstring(L, 2, &path_length);
    if (!path || path_length == 0) return host->luaL_error(L, "expected ELF file path");
    std::ifstream input(std::string(path, path_length), std::ios::binary);
    if (!input) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, "cannot open ELF file");
        return 2;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    host->lua_settop(L, 1);
    host->lua_pushlstring(L, reinterpret_cast<const char *>(bytes.data()), bytes.size());
    return l_load_elf(L);
}

int l_mem_write(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    uint64_t address = 0;
    const uint8_t *bytes = nullptr;
    size_t length = 0;
    void *handle = nullptr;
    if (!read_address(L, 2, &address) || !host->try_read_bytes(L, 3, &bytes, &length, &handle)) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, "expected an address and byte string");
        return 2;
    }
    const auto result = uc_mem_write(instance->engine, address, bytes, length);
    host->lua_pushboolean(L, result == UC_ERR_OK);
    return 1;
}

int l_stub_import(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    size_t name_length = 0;
    const char *name = host->lua_tolstring(L, 2, &name_length);
    uint64_t return_value = 0;
    if (!name || name_length == 0 || name_length > 512 || !read_address(L, 3, &return_value)) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, "expected import symbol name and Ptr/integer return value");
        return 2;
    }
    const auto existing = instance->import_returns.find(std::string(name, name_length));
    const std::string symbol(name, name_length);
    if (instance->image_size || instance->used_imports.count(symbol) ||
        (existing != instance->import_returns.end() && existing->second != return_value)) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, instance->used_imports.count(symbol)
            ? "import stub is already used by a loaded image"
            : "import symbol is already bound to a different return value");
        return 2;
    }
    instance->import_returns[symbol] = return_value;
    host->lua_pushboolean(L, 1);
    return 1;
}

int l_mem_read(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    uint64_t address = 0;
    const auto length_arg = host->lua_tointeger(L, 3);
    if (!read_address(L, 2, &address) || length_arg < 0 || length_arg > 16 * 1024 * 1024) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, "invalid address or read length");
        return 2;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(length_arg));
    const auto result = uc_mem_read(instance->engine, address, bytes.data(), bytes.size());
    if (result != UC_ERR_OK) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, uc_strerror(result));
        return 2;
    }
    host->lua_pushlstring(L, reinterpret_cast<const char *>(bytes.data()), bytes.size());
    return 1;
}

int l_reg_read(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    const auto reg = host->lua_tointeger(L, 2);
    if (reg < 0 || reg > 30) return host->luaL_error(L, "register index must be 0..30");
    const int register_id = reg <= 28
        ? UC_ARM64_REG_X0 + static_cast<int>(reg)
        : (reg == 29 ? UC_ARM64_REG_X29 : UC_ARM64_REG_X30);
    uint64_t value = 0;
    const auto result = uc_reg_read(instance->engine, register_id, &value);
    if (result != UC_ERR_OK) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, uc_strerror(result));
        return 2;
    }
    host->push_ptr(L, static_cast<uintptr_t>(value));
    return 1;
}

int l_reg_write(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    const auto reg = host->lua_tointeger(L, 2);
    uint64_t value = 0;
    if (reg < 0 || reg > 30 || !read_address(L, 3, &value))
        return host->luaL_error(L, "expected register index 0..30 and Ptr/integer value");
    const int register_id = reg <= 28
        ? UC_ARM64_REG_X0 + static_cast<int>(reg)
        : (reg == 29 ? UC_ARM64_REG_X29 : UC_ARM64_REG_X30);
    const auto result = uc_reg_write(instance->engine, register_id, &value);
    host->lua_pushboolean(L, result == UC_ERR_OK);
    return 1;
}

int l_run(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    uint64_t start = 0;
    if (!read_address(L, 2, &start)) return host->luaL_error(L, "expected a Splyra.Ptr start address");
    uint64_t stop = 0;
    const bool compact_arguments = host->lua_gettop(L) >= 3 && host->lua_type(L, 3) == SPLYRA_LUA_TNUMBER;
    if (host->lua_gettop(L) >= 3 && host->lua_type(L, 3) != SPLYRA_LUA_TNUMBER && host->lua_type(L, 3) != SPLYRA_LUA_TNIL && !read_address(L, 3, &stop))
        return host->luaL_error(L, "expected a Splyra.Ptr stop address");
    const bool has_stop = stop != 0;
    const int actual_timeout_index = compact_arguments ? 3 : (has_stop ? 4 : 3);
    const int actual_count_index = compact_arguments ? 4 : (has_stop ? 5 : 4);
    const auto timeout_ms = host->lua_gettop(L) >= actual_timeout_index && host->lua_type(L, actual_timeout_index) == SPLYRA_LUA_TNUMBER
        ? std::max<splyra_lua_Integer>(1, host->lua_tointeger(L, actual_timeout_index)) : 5000;
    const auto max_instructions = host->lua_gettop(L) >= actual_count_index && host->lua_type(L, actual_count_index) == SPLYRA_LUA_TNUMBER
        ? std::max<splyra_lua_Integer>(1, host->lua_tointeger(L, actual_count_index)) : 5000000;
    uc_err result = UC_ERR_OK;
    if (has_stop) {
        result = uc_emu_start(instance->engine, start, stop, static_cast<uint64_t>(timeout_ms) * 1000,
                              static_cast<size_t>(max_instructions));
    } else {
        result = uc_emu_start(instance->engine, start, 0,
                              static_cast<uint64_t>(timeout_ms) * 1000, static_cast<size_t>(max_instructions));
    }
    if (result != UC_ERR_OK) {
        host->lua_pushnil(L);
        char error[96];
        std::snprintf(error, sizeof(error), "%s (start=0x%llx stop=0x%llx)", uc_strerror(result),
                      static_cast<unsigned long long>(start), static_cast<unsigned long long>(has_stop ? stop : 0));
        host->lua_pushstring(L, error);
        return 2;
    }
    host->lua_pushboolean(L, 1);
    return 1;
}

struct Method { const char *name; splyra_lua_CFunction fn; };
const Method kMethods[] = {
    {"close", l_close}, {"alloc", l_alloc}, {"map", l_map}, {"write", l_mem_write}, {"read", l_mem_read},
    {"stubImport", l_stub_import},
    {"reg", l_reg_read}, {"setReg", l_reg_write}, {"run", l_run}, {"loadElf", l_load_elf},
    {"loadElfFile", l_load_elf_file}, {nullptr, nullptr}
};

int l_new(lua_State *L) {
    const auto *host = host_for(L);
    if (!host) return 0;
    size_t arch_len = 0;
    const char *arch = host->lua_tolstring(L, 1, &arch_len);
    if (!arch || std::string(arch, arch_len) != "arm64") return host->luaL_error(L, "only arm64 emulation is supported");
    uint64_t heap_size = kDefaultHeap, stack_size = kDefaultStack;
    if (host->lua_type(L, 2) == SPLYRA_LUA_TTABLE) {
        host->lua_getfield(L, 2, "heapSize");
        if (host->lua_type(L, -1) == SPLYRA_LUA_TNUMBER) heap_size = static_cast<uint64_t>(host->lua_tointeger(L, -1));
        host->lua_settop(L, -2);
        host->lua_getfield(L, 2, "stackSize");
        if (host->lua_type(L, -1) == SPLYRA_LUA_TNUMBER) stack_size = static_cast<uint64_t>(host->lua_tointeger(L, -1));
        host->lua_settop(L, -2);
    }
    if (!heap_size || !stack_size || heap_size > 256ULL * 1024 * 1024 || stack_size > 64ULL * 1024 * 1024)
        return host->luaL_error(L, "heapSize or stackSize is outside supported limits");
    auto *instance = new (host->lua_newuserdata(L, sizeof(Instance))) Instance{};
    instance->owner = L;
    instance->heap_size = (heap_size + 0xfff) & ~uint64_t(0xfff);
    instance->stack_size = (stack_size + 0xfff) & ~uint64_t(0xfff);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        instance->heap_base = g_next_address_space;
        instance->stack_base = g_next_address_space + 0x08000000;
        instance->image_arena_base = g_next_address_space + 0x10000000;
        g_next_address_space += kAddressSpaceStride;
    }
    auto result = uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &instance->engine);
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, instance->heap_base, instance->heap_size, UC_PROT_ALL);
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, instance->stack_base, instance->stack_size, UC_PROT_ALL);
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, instance->image_arena_base + kImageArenaSize, kStubArenaSize, UC_PROT_ALL);
    if (result == UC_ERR_OK) {
        uint64_t stack_pointer = instance->stack_base + instance->stack_size - 16;
        result = uc_reg_write(instance->engine, UC_ARM64_REG_SP, &stack_pointer);
    }
    if (result != UC_ERR_OK) {
        if (instance->engine) uc_close(instance->engine);
        instance->~Instance();
        return host->luaL_error(L, "failed to initialize Unicorn: %s", uc_strerror(result));
    }
    host->luaL_getmetatable(L, kMetatable);
    host->lua_setmetatable(L, -2);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_instances.push_back(instance);
    }
    return 1;
}

void reset_instances_for_all(void *) {
    std::lock_guard<std::mutex> lock(g_mutex);
    while (!g_instances.empty()) close_instance(g_instances.back());
    g_next_address_space = 0x10000000;
}

void reset_instances_for_state(void *user) {
    auto *state = static_cast<lua_State *>(user);
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto it = g_instances.begin(); it != g_instances.end();) {
        Instance *instance = *it;
        if (instance->owner != state) {
            ++it;
            continue;
        }
        instance->closed = true;
        if (instance->engine) {
            uc_close(instance->engine);
            instance->engine = nullptr;
        }
        it = g_instances.erase(it);
    }
    if (g_instances.empty()) g_next_address_space = 0x10000000;
}

void set_function(lua_State *L, int table, const char *name, splyra_lua_CFunction fn) {
    const auto *host = host_for(L);
    host->lua_pushcclosure(L, fn, 0);
    host->lua_setfield(L, table, name);
}
}

extern "C" int splyra_plugin_init(lua_State *L, const SplyraHostApi *host, const char *) {
    if (!L || !host || host->abi_version < SPLYRA_PLUGIN_ABI_VERSION || host->struct_size < sizeof(SplyraHostApi)) return -1;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_hosts[L] = host;
    }
    host->luaL_newmetatable(L, kMetatable);
    const int meta = host->lua_gettop(L);
    for (const auto *method = kMethods; method->name; ++method) set_function(L, meta, method->name, method->fn);
    set_function(L, meta, "__gc", l_gc);
    host->lua_pushvalue(L, meta);
    host->lua_setfield(L, meta, "__index");
    host->lua_createtable(L, 0, 2);
    const int module = host->lua_gettop(L);
    set_function(L, module, "isAvailable", l_is_available);
    set_function(L, module, "new", l_new);
    host->lua_remove(L, meta);
    host->register_reset_cb(reset_instances_for_state, L);
    return 1;
}

extern "C" const SplyraPluginMeta *splyra_plugin_meta(void) { return &kMeta; }
extern "C" void splyra_plugin_deinit(void) { reset_instances_for_all(nullptr); }
