#include "splyra_plugin.h"
#include <unicorn/unicorn.h>
#include <unicorn/arm64.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <initializer_list>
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
constexpr uint64_t kStubSize = 32;
constexpr uint64_t kPageSize = 0x1000;
constexpr uint64_t kTlsCanaryOffset = 0x28;
constexpr uint64_t kTlsStackCanary = 0x53504c5952414300ULL;
uint64_t g_next_address_space = 0x10000000;
const SplyraPluginMeta kMeta{1, "dev.splyra.emu", "Emu", SPLYRA_EMU_VERSION, "ARM64 Unicorn execution plugin"};
std::mutex g_mutex;
struct HostState {
    const SplyraHostApi *api;
    bool reset_registered{};
};
std::unordered_map<lua_State *, HostState> g_hosts;

struct Instance;
struct ImportStub {
    Instance *instance{};
    uint64_t address{};
    int ref{SPLYRA_LUA_NOREF};
    uc_hook hook{};
    bool used{};
};

struct Instance {
    uc_engine *engine{};
    lua_State *owner{};
    const SplyraHostApi *host{};
    uint64_t heap_size{};
    uint64_t stack_size{};
    uint64_t heap_base{};
    uint64_t stack_base{};
    uint64_t image_arena_base{};
    uint64_t image_arena_used{};
    uint64_t stub_base{};
    uint64_t stub_used{};
    uint64_t tls_base{};
    uint64_t sentinel{};
    std::unordered_map<std::string, ImportStub> imports;
    std::unordered_map<std::string, uint64_t> fixed_returns;
    std::unordered_map<std::string, uint64_t> symbols;
    std::string last_elf_info;
    std::atomic<int> active_self_ref{SPLYRA_LUA_NOREF};
    uint64_t heap_used{};
    std::string callback_error;
    bool running{};
    bool close_requested{};
    bool closed{};
};
thread_local Instance *g_callback_instance = nullptr;
std::vector<Instance *> g_instances;
using InstanceSlot = Instance *;
void reset_instances_for_state(void *user);
void ensure_reset_callback(lua_State *L, const SplyraHostApi *host);

// Requires g_mutex and the owning Lua VM lock.
void close_instance_locked(Instance *instance) {
    if (!instance || instance->closed) return;
    if (instance->running) {
        instance->close_requested = true;
        uc_emu_stop(instance->engine);
        return;
    }
    instance->closed = true;
    if (instance->engine) {
        for (const auto &binding : instance->imports)
            if (binding.second.hook) uc_hook_del(instance->engine, binding.second.hook);
        uc_close(instance->engine);
        instance->engine = nullptr;
    }
    for (const auto &binding : instance->imports) {
        const int ref = binding.second.ref;
        if (ref != SPLYRA_LUA_NOREF)
            instance->host->luaL_unref(instance->owner, SPLYRA_LUA_REGISTRYINDEX, ref);
    }
    const int active_self_ref = instance->active_self_ref.exchange(SPLYRA_LUA_NOREF, std::memory_order_acq_rel);
    if (active_self_ref != SPLYRA_LUA_NOREF) {
        instance->host->luaL_unref(instance->owner, SPLYRA_LUA_REGISTRYINDEX, active_self_ref);
    }
    instance->imports.clear();
    instance->fixed_returns.clear();
    instance->symbols.clear();
    auto it = std::find(g_instances.begin(), g_instances.end(), instance);
    if (it != g_instances.end()) g_instances.erase(it);
}

int retain_active_self(lua_State *L, Instance *instance) {
    const auto *host = instance->host;
    host->lua_pushvalue(L, 1);
    const int reference = host->luaL_ref(L, SPLYRA_LUA_REGISTRYINDEX);
    instance->active_self_ref.store(reference, std::memory_order_release);
    return reference;
}

void release_active_self(Instance *instance, int reference) {
    int expected = reference;
    if (!instance->active_self_ref.compare_exchange_strong(expected, SPLYRA_LUA_NOREF, std::memory_order_acq_rel)) return;
    instance->host->luaL_unref(instance->owner, SPLYRA_LUA_REGISTRYINDEX, reference);
}

const SplyraHostApi *host_for(lua_State *L) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_hosts.find(L);
    if (it != g_hosts.end()) return it->second.api;
    if (g_callback_instance) return g_callback_instance->host;
    if (g_hosts.size() == 1) return g_hosts.begin()->second.api;
    return nullptr;
}

// ABI's push_ptr(L, 0) pushes nil; return integer 0 for zero guest values so
// `local r, err = assert(uc:call(...))` and `uc:reg(0)` do not treat 0 as nil.
void push_u64_value(lua_State *L, const SplyraHostApi *host, uint64_t value) {
    if (value == 0) {
        host->lua_pushinteger(L, 0);
    } else {
        host->push_ptr(L, static_cast<uintptr_t>(value));
    }
}

int fail(lua_State *L, const SplyraHostApi *host, const char *message) {
    host->lua_pushnil(L);
    host->lua_pushstring(L, message);
    return 2;
}

int l_is_available(lua_State *L) {
    const auto *host = host_for(L);
    if (!host) return 0;
    host->lua_pushboolean(L, 1);
    return 1;
}

Instance *check_instance(lua_State *L) {
    const auto *host = host_for(L);
    if (!host) return nullptr;
    auto *slot = static_cast<InstanceSlot *>(host->luaL_checkudata(L, 1, kMetatable));
    auto *instance = slot ? *slot : nullptr;
    const bool same_host = instance && (instance->owner == L || g_callback_instance == instance || host == instance->host);
    if (!instance || !same_host || instance->closed ||
        (instance->close_requested && g_callback_instance != instance)) {
        host->luaL_error(L, "Emu instance is closed");
        return nullptr;
    }
    return instance;
}

bool read_value(lua_State *L, int index, uint64_t *address, bool signed_number = false) {
    const auto *host = host_for(L);
    if (!host) return false;
    if (host->lua_type(L, index) == SPLYRA_LUA_TNUMBER) {
        const auto number = host->lua_tonumber(L, index);
        constexpr double limit = 9007199254740991.0;
        if (!(number >= (signed_number ? -limit : 0) && number <= limit) || std::trunc(number) != number)
            return false;
        *address = static_cast<uint64_t>(static_cast<int64_t>(number));
        return true;
    }
    uintptr_t value = 0;
    if (!host->try_read_ptr(L, index, &value)) return false;
    *address = value;
    return true;
}

bool read_address(lua_State *L, int index, uint64_t *address) {
    return read_value(L, index, address);
}

bool guest_read(const Instance &instance, uint64_t address, void *output, size_t length,
                uint64_t image_base, uint64_t image_span) {
    if (address < image_base || address - image_base > image_span || length > image_span - (address - image_base))
        return false;
    return uc_mem_read(instance.engine, address, output, length) == UC_ERR_OK;
}

bool read_guest_string(const Instance &instance, uint64_t address, uint64_t image_base, uint64_t image_span,
                       std::string *result) {
    result->clear();
    for (size_t i = 0; i < 4096 && address + i >= address; ++i) {
        char c = 0;
        if (!guest_read(instance, address + i, &c, 1, image_base, image_span)) return false;
        if (!c) return true;
        result->push_back(c);
    }
    return false;
}

bool execute_import(Instance *instance, uint64_t address) {
    auto binding = std::find_if(instance->imports.begin(), instance->imports.end(),
                                [address](const auto &item) { return item.second.address == address; });
    if (binding == instance->imports.end()) return false;
    auto &stub = binding->second;
    const auto *host = instance->host;
    const int stack_top = host->lua_gettop(instance->owner);
    if (stub.ref == SPLYRA_LUA_NOREF) {
        const auto value = instance->fixed_returns.find(binding->first);
        if (value == instance->fixed_returns.end()) return false;
        const uint64_t result = value->second;
        if (uc_reg_write(instance->engine, UC_ARM64_REG_X0, &result) != UC_ERR_OK) return false;
        uint64_t lr = 0;
        return uc_reg_read(instance->engine, UC_ARM64_REG_X30, &lr) == UC_ERR_OK &&
               uc_reg_write(instance->engine, UC_ARM64_REG_PC, &lr) == UC_ERR_OK;
    }
    std::array<uint64_t, 8> args{};
    static const int registers[] = {UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
                                    UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_X6, UC_ARM64_REG_X7};
    for (size_t i = 0; i < args.size(); ++i) {
        if (uc_reg_read(instance->engine, registers[i], &args[i]) != UC_ERR_OK) {
            instance->callback_error = "cannot read guest import arguments";
            return false;
        }
    }
    host->lua_rawgeti(instance->owner, SPLYRA_LUA_REGISTRYINDEX, stub.ref);
    host->lua_rawgeti(instance->owner, SPLYRA_LUA_REGISTRYINDEX,
                      instance->active_self_ref.load(std::memory_order_acquire));
    host->lua_createtable(instance->owner, static_cast<int>(args.size()), 0);
    for (size_t i = 0; i < args.size(); ++i) {
        push_u64_value(instance->owner, host, args[i]);
        host->lua_rawseti(instance->owner, -2, static_cast<int>(i + 1));
    }
    if (host->lua_pcall(instance->owner, 2, 1, 0) != SPLYRA_LUA_OK) {
        size_t length = 0;
        const char *message = host->lua_tolstring(instance->owner, -1, &length);
        instance->callback_error.assign(message ? message : "Lua import callback failed", message ? length : 28);
        host->lua_settop(instance->owner, stack_top);
        return false;
    }
    uint64_t result = 0;
    if (host->lua_type(instance->owner, -1) != SPLYRA_LUA_TNUMBER &&
        !host->try_read_ptr(instance->owner, -1, reinterpret_cast<uintptr_t *>(&result))) {
        instance->callback_error = "Lua import callback must return an integer or Ptr";
        host->lua_settop(instance->owner, stack_top);
        return false;
    }
    if (host->lua_type(instance->owner, -1) == SPLYRA_LUA_TNUMBER) {
        const double number = host->lua_tonumber(instance->owner, -1);
        if (!std::isfinite(number) || std::trunc(number) != number || std::abs(number) > 9007199254740991.0) {
            instance->callback_error = "Lua import callback returned an invalid integer";
            host->lua_settop(instance->owner, stack_top);
            return false;
        }
        result = static_cast<uint64_t>(static_cast<int64_t>(number));
    }
    host->lua_settop(instance->owner, stack_top);
    if (uc_reg_write(instance->engine, UC_ARM64_REG_X0, &result) != UC_ERR_OK) {
        instance->callback_error = "cannot write guest import result";
        return false;
    }
    uint64_t lr = 0;
    if (uc_reg_read(instance->engine, UC_ARM64_REG_X30, &lr) != UC_ERR_OK ||
        uc_reg_write(instance->engine, UC_ARM64_REG_PC, &lr) != UC_ERR_OK) {
        instance->callback_error = "cannot return from guest import callback";
        return false;
    }
    return true;
}

void on_import_code(uc_engine *engine, uint64_t address, uint32_t, void *user) {
    auto *stub = static_cast<ImportStub *>(user);
    auto *instance = stub->instance;
    g_callback_instance = instance;
    instance->host->lock_lua();
    const bool ok = execute_import(instance, address);
    instance->host->unlock_lua();
    g_callback_instance = nullptr;
    if (!ok) uc_emu_stop(engine);
}

std::string relocate_elf(Instance &instance, const uint8_t *bytes, size_t length, const Elf64_Ehdr &header,
                         const std::vector<Elf64_Phdr> &segments, const Elf64_Phdr &dynamic_segment,
                         uint64_t base, uint64_t min_vaddr, std::unordered_map<std::string, uint64_t> &exports) {
    const uint64_t span = [&] {
        uint64_t end = 0;
        for (const auto &segment : segments) if (segment.p_type == PT_LOAD && segment.p_memsz)
            end = std::max<uint64_t>(end, (static_cast<uint64_t>(segment.p_vaddr) + static_cast<uint64_t>(segment.p_memsz) + 0xfff) & ~uint64_t(0xfff));
        return end - min_vaddr;
    }();
    if (dynamic_segment.p_offset > length || dynamic_segment.p_filesz > length - dynamic_segment.p_offset ||
        dynamic_segment.p_filesz % sizeof(Elf64_Dyn)) return "ELF dynamic section is malformed";
    struct Dynamic { uint64_t rela{}, rela_size{}, rela_ent{sizeof(Elf64_Rela)}, jmp{}, jmp_size{}, plt{DT_RELA};
                     uint64_t sym{}, str{}, str_size{}, sym_ent{sizeof(Elf64_Sym)}, hash{}, gnu_hash{};
                     std::vector<uint64_t> needed_offsets; } d;
    const auto *entries = reinterpret_cast<const Elf64_Dyn *>(bytes + dynamic_segment.p_offset);
    const size_t count = dynamic_segment.p_filesz / sizeof(Elf64_Dyn);
    for (size_t i = 0; i < count && entries[i].d_tag != DT_NULL; ++i) {
        const auto &e = entries[i];
        switch (e.d_tag) {
            case DT_RELA: d.rela = e.d_un.d_ptr; break; case DT_RELASZ: d.rela_size = e.d_un.d_val; break;
            case DT_RELAENT: d.rela_ent = e.d_un.d_val; break; case DT_JMPREL: d.jmp = e.d_un.d_ptr; break;
            case DT_PLTRELSZ: d.jmp_size = e.d_un.d_val; break; case DT_PLTREL: d.plt = e.d_un.d_val; break;
            case DT_SYMTAB: d.sym = e.d_un.d_ptr; break; case DT_STRTAB: d.str = e.d_un.d_ptr; break;
            case DT_STRSZ: d.str_size = e.d_un.d_val; break; case DT_SYMENT: d.sym_ent = e.d_un.d_val; break;
            case DT_NEEDED: d.needed_offsets.emplace_back(e.d_un.d_val); break;
            case DT_HASH: d.hash = e.d_un.d_ptr; break;
            case DT_GNU_HASH: d.gnu_hash = e.d_un.d_ptr; break;
        }
    }
    const uint64_t image_base = base;
    if ((d.rela_size || d.jmp_size || d.sym) && (!d.sym || !d.str || d.sym_ent != sizeof(Elf64_Sym) ||
        d.str < min_vaddr || d.str - min_vaddr >= span || d.str_size > span - (d.str - min_vaddr) ||
        d.sym < min_vaddr || d.sym - min_vaddr >= span)) return "ELF dynamic symbol/string tables are missing or out of bounds";
    auto read_relas = [&](uint64_t address, uint64_t size, std::vector<Elf64_Rela> &out) {
        if (!size) return true;
        if (size % sizeof(Elf64_Rela) || address < min_vaddr || address - min_vaddr > span || size > span - (address - min_vaddr)) return false;
        const size_t old = out.size(); out.resize(old + size / sizeof(Elf64_Rela));
        return uc_mem_read(instance.engine, base + address - min_vaddr, out.data() + old, size) == UC_ERR_OK;
    };
    std::vector<Elf64_Rela> relas;
    if ((d.rela_size && d.rela_ent != sizeof(Elf64_Rela)) ||
        (d.jmp_size && (d.plt != DT_RELA || d.jmp_size % sizeof(Elf64_Rela))) ||
        !read_relas(d.rela, d.rela_size, relas) || !read_relas(d.jmp, d.jmp_size, relas)) return "ELF RELA relocation tables are malformed or out of bounds";
    if (d.sym > UINT64_MAX - span) return "ELF dynamic symbol table address overflows";
    std::unordered_map<std::string, uint64_t> symbol_addresses;
    std::vector<Elf64_Sym> symbol_table;
    size_t symbol_count = 0;
    if (!d.needed_offsets.empty()) {
        std::string needed = "ELF DT_NEEDED dependencies are not loaded recursively:";
        bool first_needed = true;
        for (const uint64_t offset : d.needed_offsets) {
            if (offset >= d.str_size) return "ELF DT_NEEDED string offset is out of bounds";
            std::string name;
            if (!read_guest_string(instance, base + d.str - min_vaddr + offset, image_base, span, &name))
                return "ELF DT_NEEDED name is unterminated";
            needed += first_needed ? " " : ", ";
            first_needed = false;
            needed += name;
        }
        instance.last_elf_info = std::move(needed);
    }
    if (d.hash) {
        uint32_t hash_header[2]{};
        if (d.hash < min_vaddr || d.hash - min_vaddr > span ||
            !guest_read(instance, base + d.hash - min_vaddr, hash_header, sizeof(hash_header), base, span))
            return "ELF DT_HASH is out of bounds";
        symbol_count = hash_header[1];
        if (symbol_count > (span - (d.sym - min_vaddr)) / sizeof(Elf64_Sym)) return "ELF DT_HASH symbol count is out of bounds";
    } else if (d.gnu_hash) {
        uint32_t header_words[4]{};
        if (d.gnu_hash < min_vaddr || d.gnu_hash - min_vaddr > span ||
            !guest_read(instance, base + d.gnu_hash - min_vaddr, header_words, sizeof(header_words), base, span))
            return "ELF DT_GNU_HASH header is out of bounds";
        const uint64_t bucket_count = header_words[0];
        const uint64_t symbol_offset = header_words[1];
        const uint64_t bloom_count = header_words[2];
        const uint64_t buckets_offset = d.gnu_hash + sizeof(header_words) + bloom_count * sizeof(uint64_t);
        if (bucket_count > span / sizeof(uint32_t) || bloom_count > span / sizeof(uint64_t) ||
            buckets_offset < d.gnu_hash || buckets_offset < min_vaddr || buckets_offset - min_vaddr > span ||
            bucket_count * sizeof(uint32_t) > span - (buckets_offset - min_vaddr))
            return "ELF DT_GNU_HASH buckets are out of bounds";
        uint64_t maximum_symbol = symbol_offset ? symbol_offset - 1 : 0;
        for (uint64_t bucket = 0; bucket < bucket_count; ++bucket) {
            uint32_t symbol_index = 0;
            if (!guest_read(instance, base + buckets_offset - min_vaddr + bucket * sizeof(symbol_index),
                            &symbol_index, sizeof(symbol_index), base, span)) return "cannot read ELF DT_GNU_HASH bucket";
            if (symbol_index < symbol_offset) continue;
            uint64_t chain_index = symbol_index - symbol_offset;
            for (;;) {
                const uint64_t chain_address = buckets_offset + bucket_count * sizeof(uint32_t) + chain_index * sizeof(uint32_t);
                uint32_t chain = 0;
                if (chain_address < buckets_offset || chain_address < min_vaddr || chain_address - min_vaddr > span ||
                    !guest_read(instance, base + chain_address - min_vaddr, &chain, sizeof(chain), base, span))
                    return "ELF DT_GNU_HASH chain is out of bounds";
                maximum_symbol = std::max<uint64_t>(maximum_symbol, static_cast<uint64_t>(symbol_offset) + chain_index);
                if (chain & 1) break;
                if (++chain_index > span / sizeof(uint32_t)) return "ELF DT_GNU_HASH chain is unterminated";
            }
        }
        symbol_count = maximum_symbol + 1;
        if (symbol_count > (span - (d.sym - min_vaddr)) / sizeof(Elf64_Sym))
            return "ELF DT_GNU_HASH symbol count is out of bounds";
    } else {
        uint64_t rela_symbol_count = 0;
        for (const auto &relocation : relas) rela_symbol_count = std::max<uint64_t>(rela_symbol_count, ELF64_R_SYM(relocation.r_info));
        symbol_count = static_cast<size_t>(rela_symbol_count + 1);
        if (symbol_count > (span - (d.sym - min_vaddr)) / sizeof(Elf64_Sym)) return "ELF dynamic symbol table is out of bounds";
    }
    if (symbol_count) {
        symbol_table.resize(symbol_count);
        if (!guest_read(instance, base + d.sym - min_vaddr, symbol_table.data(), symbol_count * sizeof(Elf64_Sym), base, span))
            return "cannot read ELF dynamic symbol table";
    }
    for (const auto &symbol : symbol_table) {
        if (symbol.st_name >= d.str_size) continue;
        std::string name;
        if (!read_guest_string(instance, base + d.str - min_vaddr + symbol.st_name, image_base, span, &name)) continue;
        if (name.empty()) continue;
        if (symbol.st_shndx == SHN_UNDEF) continue;
        if (symbol.st_shndx != SHN_ABS && (symbol.st_value < min_vaddr || symbol.st_value >= min_vaddr + span)) continue;
        const uint64_t address = symbol.st_shndx == SHN_ABS ? symbol.st_value : base + symbol.st_value - min_vaddr;
        if (symbol.st_shndx != SHN_UNDEF) symbol_addresses.emplace(name, address);
        const unsigned bind = ELF64_ST_BIND(symbol.st_info);
        if (bind != STB_LOCAL && symbol.st_shndx != SHN_UNDEF) exports.emplace(name, address);
    }
    std::vector<std::pair<uint64_t, uint64_t>> writes;
    std::unordered_set<std::string> relocated_imports;
    for (const auto &r : relas) {
        const uint32_t type = ELF64_R_TYPE(r.r_info);
        const uint64_t symidx = ELF64_R_SYM(r.r_info);
        if (type == R_AARCH64_NONE) continue;
        if (r.r_offset < min_vaddr || span < sizeof(uint64_t) || r.r_offset - min_vaddr > span - sizeof(uint64_t)) return "ELF relocation target is out of bounds";
        uint64_t value = 0;
        if (type == R_AARCH64_RELATIVE && !symidx) {
            if (r.r_addend < 0 || static_cast<uint64_t>(r.r_addend) < min_vaddr || static_cast<uint64_t>(r.r_addend) >= min_vaddr + span) return "ELF relative relocation addend is outside the image";
            value = base + static_cast<uint64_t>(r.r_addend) - min_vaddr;
        } else if (type == R_AARCH64_ABS64 || type == R_AARCH64_GLOB_DAT || type == R_AARCH64_JUMP_SLOT) {
            if (symidx >= symbol_table.size()) return "ELF import symbol index is out of bounds";
            const auto &symbol = symbol_table[symidx];
            if (symbol.st_name >= d.str_size) return "ELF import symbol name offset is out of bounds";
            std::string name;
            if (!read_guest_string(instance, base + d.str - min_vaddr + symbol.st_name, image_base, span, &name)) return "ELF import symbol name is unterminated";
            if (symbol.st_shndx != SHN_UNDEF) {
                const auto found = symbol_addresses.find(name);
                if (found == symbol_addresses.end()) return "defined dynamic symbol cannot be resolved: " + name;
                value = found->second + static_cast<uint64_t>(r.r_addend);
            } else {
                const auto binding = instance.imports.find(name);
                if (binding == instance.imports.end()) return "unbound ELF import: " + name;
                if (binding->second.address == 0) return "ELF import stub has no guest address: " + name;
                relocated_imports.emplace(name);
                value = binding->second.address;
            }
        } else return "unsupported ELF relocation type " + std::to_string(type);
        writes.emplace_back(base + r.r_offset - min_vaddr, value);
    }
    for (const auto &entry : symbol_addresses) exports.emplace(entry.first, entry.second);
    for (const auto &write : writes) if (uc_mem_write(instance.engine, write.first, &write.second, sizeof(write.second)) != UC_ERR_OK)
        return "failed applying ELF relocation";
    for (const auto &name : relocated_imports) instance.imports.at(name).used = true;
    (void)header;
    return {};
}

int l_close(lua_State *L) {
    const auto *host = host_for(L);
    if (!host) return 0;
    auto *slot = static_cast<InstanceSlot *>(host->luaL_testudata(L, 1, kMetatable));
    if (slot && *slot) {
        if ((*slot)->owner != L && g_callback_instance != *slot) return fail(L, host, "Emu instance belongs to another Lua thread");
        if (g_callback_instance == *slot) return fail(L, host, "cannot close Emu from its import callback");
        if ((*slot)->close_requested) return fail(L, host, "Emu instance is being reset");
        if ((*slot)->running) return fail(L, host, "cannot close a running Emu instance");
        std::lock_guard<std::mutex> lock(g_mutex);
        close_instance_locked(*slot);
    }
    host->lua_pushboolean(L, 1);
    return 1;
}

int l_gc(lua_State *L) {
    const auto *host = host_for(L);
    // LuaJIT may run finalizers on a coroutine sharing the owner's registry.
    if (!host) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_hosts.empty()) host = g_hosts.begin()->second.api;
    }
    if (!host) return 0;
    lua_State *state = g_callback_instance && g_callback_instance->owner != L ? g_callback_instance->owner : L;
    if (g_callback_instance) host = g_callback_instance->host;
    auto *slot = static_cast<InstanceSlot *>(host->luaL_testudata(state, 1, kMetatable));
    if (slot && *slot && !(*slot)->running) {
        std::lock_guard<std::mutex> lock(g_mutex);
        close_instance_locked(*slot);
        delete *slot;
        *slot = nullptr;
    } else if (slot && *slot && (*slot)->running) {
        (*slot)->close_requested = true;
        uc_emu_stop((*slot)->engine);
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
    if (instance->running) return fail(L, host, "cannot map memory while Emu is running");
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
    if (instance->running) return fail(L, host, "cannot load an ELF while Emu is running");
    const uint8_t *bytes = nullptr;
    size_t length = 0;
    void *handle = nullptr;
    bool image_mapped = false;
    uint64_t mapped_base = 0;
    uint64_t mapped_span = 0;
    std::string load_error;
    if (!host->try_read_bytes(L, 2, &bytes, &length, &handle)) {
        host->lua_pushnil(L);
        host->lua_pushstring(L, "expected ELF file bytes");
        return 2;
    }
    auto fail = [&](const char *message) {
        load_error = message;
        if (handle) { host->free_bytes(handle); handle = nullptr; }
        if (image_mapped) { uc_mem_unmap(instance->engine, mapped_base, mapped_span); image_mapped = false; }
        host->lua_pushnil(L);
        host->lua_pushlstring(L, load_error.data(), load_error.size());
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
        return fail("ELF image is too large for the guest image arena");
    const uint64_t required_span = (span + 0xfff) & ~uint64_t(0xfff);
    if (required_span < span || instance->image_arena_used > kImageArenaSize - required_span)
        return fail("guest address space exhausted");
    if (instance->image_arena_base > UINT64_MAX - instance->image_arena_used - required_span)
        return fail("guest image address overflows");
    const uint64_t base = instance->image_arena_base + instance->image_arena_used;
    mapped_base = base;
    mapped_span = span;
    const auto map_result = uc_mem_map(instance->engine, base, span, UC_PROT_ALL);
    if (map_result != UC_ERR_OK) {
        return fail(uc_strerror(map_result));
    }
    image_mapped = true;
    mapped_base = base;
    mapped_span = span;
    std::vector<uint8_t> zeros(4096, 0);
    for (const auto &segment : segments) {
        if (segment.p_type != PT_LOAD || segment.p_memsz == 0) continue;
        const uint64_t destination = base + segment.p_vaddr - min_vaddr;
        if (segment.p_filesz && uc_mem_write(instance->engine, destination, bytes + segment.p_offset, segment.p_filesz) != UC_ERR_OK) {
            return fail("failed copying ELF load segment");
        }
        uint64_t remaining = segment.p_memsz - segment.p_filesz;
        uint64_t zero_address = destination + segment.p_filesz;
        while (remaining) {
            const size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, zeros.size()));
            if (uc_mem_write(instance->engine, zero_address, zeros.data(), chunk) != UC_ERR_OK)
                return fail("failed zero-initializing ELF segment");
            zero_address += chunk;
            remaining -= chunk;
        }
    }
    const Elf64_Phdr *dynamic_segment = nullptr;
    for (const auto &segment : segments) {
        if (segment.p_type == PT_DYNAMIC) {
            dynamic_segment = &segment;
            break;
        }
    }
    std::unordered_map<std::string, uint64_t> exports;
    if (dynamic_segment) {
        instance->last_elf_info.clear();
        const uint64_t old_stub_used = instance->stub_used;
        const auto error = relocate_elf(*instance, bytes, length, header, segments, *dynamic_segment,
                                        base, min_vaddr, exports);
        if (!error.empty()) { instance->stub_used = old_stub_used; return fail(error.c_str()); }
    }
    if (header.e_entry && (header.e_entry < min_vaddr || header.e_entry >= max_vaddr))
        return fail("ELF entry point is outside the image");
    if (handle) host->free_bytes(handle);
    instance->image_arena_used += required_span;
    for (const auto &symbol : exports) instance->symbols.insert_or_assign(symbol.first, symbol.second);
    host->push_ptr(L, static_cast<uintptr_t>(header.e_entry ? base + (header.e_entry - min_vaddr) : base));
    return 1;
}

int l_load_elf_file(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    if (instance->running) return fail(L, host, "cannot load an ELF while Emu is running");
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
    const auto result = instance->running && g_callback_instance != instance
        ? UC_ERR_RESOURCE : uc_mem_write(instance->engine, address, bytes, length);
    if (handle) host->free_bytes(handle);
    host->lua_pushboolean(L, result == UC_ERR_OK);
    return 1;
}

int l_plugin_info(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    host->lua_pushlstring(L, instance->last_elf_info.data(), instance->last_elf_info.size());
    return 1;
}

int l_stub_import(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    size_t name_length = 0;
    const char *name = host->lua_tolstring(L, 2, &name_length);
    uint64_t return_value = 0;
    if (!name || name_length == 0 || name_length > 512) return fail(L, host, "expected import symbol name");
    const std::string symbol(name, name_length);
    const bool callback = host->lua_type(L, 3) == SPLYRA_LUA_TFUNCTION;
    const auto existing_binding = instance->imports.find(symbol);
    if (existing_binding != instance->imports.end() && existing_binding->second.used)
        return fail(L, host, "cannot rebind an import after its ELF relocation was applied");
    if (!callback && !read_address(L, 3, &return_value))
        return fail(L, host, "expected import symbol and an integer, Ptr, or Lua function");
    if (instance->running) return fail(L, host, "cannot change import bindings while Emu is running");
    auto existing = instance->imports.find(symbol);
    int reference = SPLYRA_LUA_NOREF;
    if (callback) {
        host->lua_pushvalue(L, 3);
        reference = host->luaL_ref(L, SPLYRA_LUA_REGISTRYINDEX);
    }
    if (existing != instance->imports.end() && existing->second.used)
        return fail(L, host, "cannot rebind an import after its ELF relocation was applied");
    if (existing == instance->imports.end()) {
        if (instance->stub_used > kStubArenaSize - kStubSize) {
            if (reference != SPLYRA_LUA_NOREF) host->luaL_unref(L, SPLYRA_LUA_REGISTRYINDEX, reference);
            return fail(L, host, "guest import trampoline arena exhausted");
        }
        ImportStub stub{};
        stub.instance = instance;
        stub.address = instance->stub_base + instance->stub_used;
        stub.ref = reference;
        uint32_t code[5];
        code[0] = callback ? 0xd4200020u : (0xd2800000u | (static_cast<uint32_t>(return_value & 0xffff) << 5));
        for (unsigned shift = 16, index = 1; shift <= 48; shift += 16, ++index)
            code[index] = 0xf2800000u | ((shift / 16) << 21) | (static_cast<uint32_t>((return_value >> shift) & 0xffff) << 5);
        code[4] = 0xd65f03c0u;
        if (uc_mem_write(instance->engine, stub.address, code, callback ? sizeof(uint32_t) : sizeof(code)) != UC_ERR_OK) {
            if (reference != SPLYRA_LUA_NOREF) host->luaL_unref(L, SPLYRA_LUA_REGISTRYINDEX, reference);
            return fail(L, host, "failed installing guest import trampoline");
        }
        instance->stub_used += kStubSize;
        existing = instance->imports.emplace(symbol, stub).first;
        existing->second.instance = instance;
        if (callback) {
            if (uc_hook_add(instance->engine, &existing->second.hook, UC_HOOK_CODE,
                            reinterpret_cast<void *>(on_import_code), &existing->second,
                            existing->second.address, existing->second.address + 3) != UC_ERR_OK) {
                host->luaL_unref(L, SPLYRA_LUA_REGISTRYINDEX, reference);
                instance->imports.erase(existing);
                instance->stub_used -= kStubSize;
                return fail(L, host, "failed registering Lua import callback");
            }
        }
    } else {
        if (!callback) instance->fixed_returns[symbol] = return_value;
        if (existing->second.ref != SPLYRA_LUA_NOREF) host->luaL_unref(L, SPLYRA_LUA_REGISTRYINDEX, existing->second.ref);
        existing->second.ref = reference;
        existing->second.instance = instance;
        if (!callback) {
            instance->fixed_returns[symbol] = return_value;
            uint32_t code[5];
            code[0] = 0xd2800000u | (static_cast<uint32_t>(return_value & 0xffff) << 5);
            for (unsigned shift = 16, index = 1; shift <= 48; shift += 16, ++index)
                code[index] = 0xf2800000u | ((shift / 16) << 21) | (static_cast<uint32_t>((return_value >> shift) & 0xffff) << 5);
            code[4] = 0xd65f03c0u;
            if (uc_mem_write(instance->engine, existing->second.address, code, sizeof(code)) != UC_ERR_OK)
                return fail(L, host, "failed writing fixed-return import stub");
        } else {
            instance->fixed_returns.erase(symbol);
            const uint32_t brk = 0xd4200020u;
            if (uc_mem_write(instance->engine, existing->second.address, &brk, sizeof(brk)) != UC_ERR_OK) {
                host->luaL_unref(L, SPLYRA_LUA_REGISTRYINDEX, reference);
                return fail(L, host, "failed writing Lua import trampoline");
            }
        }
        // Keep the per-symbol code hook attached across handler replacement. Its
        // user pointer refers to the stable ImportStub stored in this map node.
        if (callback && !existing->second.hook && uc_hook_add(instance->engine, &existing->second.hook, UC_HOOK_CODE,
                                    reinterpret_cast<void *>(on_import_code), &existing->second,
                                    existing->second.address, existing->second.address + 3) != UC_ERR_OK) {
            existing->second.ref = SPLYRA_LUA_NOREF;
            host->luaL_unref(L, SPLYRA_LUA_REGISTRYINDEX, reference);
            return fail(L, host, "failed registering Lua import callback");
        }
    }
    host->lua_pushboolean(L, 1);
    return 1;
}

int l_symbol(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    size_t length = 0;
    const char *name = host->lua_tolstring(L, 2, &length);
    if (!name || !length) return fail(L, host, "expected exported symbol name");
    const auto found = instance->symbols.find(std::string(name, length));
    if (found == instance->symbols.end()) return fail(L, host, "ELF exported symbol not found");
    host->push_ptr(L, static_cast<uintptr_t>(found->second));
    return 1;
}

int l_call(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    const int lua_base = host->lua_gettop(L);
    uint64_t target = 0;
    if (host->lua_type(L, 2) == SPLYRA_LUA_TSTRING) {
        size_t length = 0;
        const char *name = host->lua_tolstring(L, 2, &length);
        const auto found = name ? instance->symbols.find(std::string(name, length)) : instance->symbols.end();
        if (found == instance->symbols.end()) return fail(L, host, "ELF exported symbol not found");
        target = found->second;
    } else if (!read_address(L, 2, &target)) return fail(L, host, "expected guest address or exported symbol name");
    if (instance->running) return fail(L, host, "Emu instance is already running");
    uint64_t sp = instance->stack_base + instance->stack_size - 16;
    sp &= ~uint64_t(15);
    const uint64_t sentinel = instance->sentinel;
    if (uc_reg_write(instance->engine, UC_ARM64_REG_SP, &sp) != UC_ERR_OK ||
        uc_reg_write(instance->engine, UC_ARM64_REG_X30, &sentinel) != UC_ERR_OK)
        return fail(L, host, "cannot initialize guest call registers");
    for (int reg : {UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
                    UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_X6, UC_ARM64_REG_X7}) {
        const uint64_t zero = 0;
        if (uc_reg_write(instance->engine, reg, &zero) != UC_ERR_OK) return fail(L, host, "cannot initialize guest argument registers");
    }
    if (host->lua_type(L, 3) == SPLYRA_LUA_TTABLE) {
        for (int i = 1; i <= 8; ++i) {
            host->lua_rawgeti(L, 3, i);
            if (host->lua_type(L, -1) == SPLYRA_LUA_TNIL) { host->lua_settop(L, lua_base); break; }
            uint64_t value = 0;
            if (!read_value(L, -1, &value, true)) { host->lua_settop(L, lua_base); return fail(L, host, "uc:call arguments must be integer or Ptr values"); }
            host->lua_settop(L, lua_base);
            const int registers[] = {UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
                                     UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_X6, UC_ARM64_REG_X7};
            uc_reg_write(instance->engine, registers[i - 1], &value);
        }
    } else if (host->lua_type(L, 3) != SPLYRA_LUA_TNIL && host->lua_gettop(L) >= 3)
        return fail(L, host, "uc:call arguments must be an array table");
    uint64_t timeout = 5000, instructions = 5000000;
    if (host->lua_type(L, 4) == SPLYRA_LUA_TTABLE) {
        host->lua_getfield(L, 4, "timeoutMs"); if (host->lua_type(L, -1) == SPLYRA_LUA_TNUMBER) timeout = std::max<splyra_lua_Integer>(1, host->lua_tointeger(L, -1)); host->lua_settop(L, -2);
        host->lua_getfield(L, 4, "maxInsn"); if (host->lua_type(L, -1) == SPLYRA_LUA_TNUMBER) instructions = std::max<splyra_lua_Integer>(1, host->lua_tointeger(L, -1)); host->lua_settop(L, -2);
    }
    instance->callback_error.clear(); instance->running = true;
    const int self_ref = retain_active_self(L, instance);
    uc_err result = uc_emu_start(instance->engine, target, sentinel, timeout * 1000, instructions);
    instance->running = false;
    if (instance->close_requested) {
        std::lock_guard<std::mutex> lock(g_mutex);
        close_instance_locked(instance);
        if (g_instances.empty()) g_next_address_space = 0x10000000;
    }
    release_active_self(instance, self_ref);
    if (instance->closed) return fail(L, host, "Emu instance was closed during guest call");
    if (result != UC_ERR_OK || !instance->callback_error.empty()) {
        if (!instance->callback_error.empty()) return fail(L, host, instance->callback_error.c_str());
        return fail(L, host, uc_strerror(result));
    }
    uint64_t value = 0;
    if (uc_reg_read(instance->engine, UC_ARM64_REG_X0, &value) != UC_ERR_OK) return fail(L, host, "cannot read guest call result");
    push_u64_value(L, host, value);
    return 1;
}

int l_mem_read(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    if (instance->running && g_callback_instance != instance)
        return fail(L, host, "cannot read guest memory while Emu is running");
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
    push_u64_value(L, host, value);
    return 1;
}

int l_reg_write(lua_State *L) {
    auto *instance = check_instance(L);
    if (!instance) return 0;
    const auto *host = host_for(L);
    const auto reg = host->lua_tointeger(L, 2);
    uint64_t value = 0;
    if (reg < 0 || reg > 30 || !read_value(L, 3, &value, true))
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
    if (instance->running) return fail(L, host, "Emu instance is already running");
    uint64_t start = 0;
    if (!read_address(L, 2, &start)) return host->luaL_error(L, "expected a start address (Ptr, integer, or hex string)");
    const int top = host->lua_gettop(L);
    uint64_t stop = 0;
    if (top >= 3 && host->lua_type(L, 3) != SPLYRA_LUA_TNIL && !read_address(L, 3, &stop))
        return host->luaL_error(L, "expected a stop address (Ptr, integer, hex string, or nil)");
    splyra_lua_Integer timeout_ms = 5000;
    if (top >= 4 && host->lua_type(L, 4) != SPLYRA_LUA_TNIL) {
        if (host->lua_type(L, 4) != SPLYRA_LUA_TNUMBER)
            return host->luaL_error(L, "timeoutMs must be an integer");
        timeout_ms = std::max<splyra_lua_Integer>(1, host->lua_tointeger(L, 4));
    }
    splyra_lua_Integer max_instructions = 5000000;
    if (top >= 5 && host->lua_type(L, 5) != SPLYRA_LUA_TNIL) {
        if (host->lua_type(L, 5) != SPLYRA_LUA_TNUMBER)
            return host->luaL_error(L, "maxInsn must be an integer");
        max_instructions = std::max<splyra_lua_Integer>(1, host->lua_tointeger(L, 5));
    }
    instance->callback_error.clear();
    instance->running = true;
    const int self_ref = retain_active_self(L, instance);
    const uc_err result = uc_emu_start(instance->engine, start, stop, static_cast<uint64_t>(timeout_ms) * 1000,
                                       static_cast<size_t>(max_instructions));
    instance->running = false;
    if (instance->close_requested) {
        std::lock_guard<std::mutex> lock(g_mutex);
        close_instance_locked(instance);
        if (g_instances.empty()) g_next_address_space = 0x10000000;
    }
    release_active_self(instance, self_ref);
    if (instance->closed) return fail(L, host, "Emu instance was closed during guest call");
    if (!instance->callback_error.empty()) return fail(L, host, instance->callback_error.c_str());
    if (result != UC_ERR_OK) {
        host->lua_pushnil(L);
        char error[96];
        std::snprintf(error, sizeof(error), "%s (start=0x%llx stop=0x%llx)", uc_strerror(result),
                      static_cast<unsigned long long>(start), static_cast<unsigned long long>(stop));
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
    {"symbol", l_symbol}, {"call", l_call}, {"info", l_plugin_info},
    {"reg", l_reg_read}, {"setReg", l_reg_write}, {"run", l_run}, {"loadElf", l_load_elf},
    {"loadElfFile", l_load_elf_file}, {nullptr, nullptr}
};

int l_new(lua_State *L) {
    const auto *host = host_for(L);
    if (!host) return 0;
    ensure_reset_callback(L, host);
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
    auto **slot = static_cast<InstanceSlot *>(host->lua_newuserdata(L, sizeof(InstanceSlot)));
    auto *instance = new Instance{};
    *slot = instance;
    instance->owner = L;
    instance->host = host;
    instance->heap_size = (heap_size + 0xfff) & ~uint64_t(0xfff);
    instance->stack_size = (stack_size + 0xfff) & ~uint64_t(0xfff);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        instance->heap_base = g_next_address_space;
        instance->stack_base = g_next_address_space + 0x08000000;
        instance->image_arena_base = g_next_address_space + 0x10000000;
        instance->stub_base = instance->image_arena_base + kImageArenaSize;
        instance->tls_base = instance->stub_base + kStubArenaSize;
        instance->sentinel = instance->stack_base - 0x1000;
        g_next_address_space += kAddressSpaceStride;
    }
    auto result = uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &instance->engine);
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, instance->heap_base, instance->heap_size, UC_PROT_ALL);
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, instance->stack_base, instance->stack_size, UC_PROT_ALL);
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, instance->stub_base, kStubArenaSize, UC_PROT_ALL);
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, instance->tls_base, kPageSize, UC_PROT_READ | UC_PROT_WRITE);
    if (result == UC_ERR_OK) {
        const uint64_t canary = kTlsStackCanary;
        result = uc_mem_write(instance->engine, instance->tls_base + kTlsCanaryOffset, &canary, sizeof(canary));
    }
    if (result == UC_ERR_OK) {
        const uint64_t tpidr = instance->tls_base;
        result = uc_reg_write(instance->engine, UC_ARM64_REG_TPIDR_EL0, &tpidr);
    }
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, instance->sentinel, kPageSize, UC_PROT_ALL);
    if (result == UC_ERR_OK) {
        uint64_t stack_pointer = instance->stack_base + instance->stack_size - 16;
        result = uc_reg_write(instance->engine, UC_ARM64_REG_SP, &stack_pointer);
    }
    if (result != UC_ERR_OK) {
        if (instance->engine) uc_close(instance->engine);
        delete instance;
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
    for (auto *instance : g_instances) {
        if (instance->running) {
            instance->close_requested = true;
            uc_emu_stop(instance->engine);
        }
    }
    if (std::any_of(g_instances.begin(), g_instances.end(), [](const Instance *item) { return item->running; }))
        return;
    for (auto it = g_instances.begin(); it != g_instances.end();) {
        Instance *instance = *it;
        close_instance_locked(instance);
        it = g_instances.begin();
    }
    g_next_address_space = 0x10000000;
}

void reset_instances_for_state(void *user) {
    auto *state = static_cast<lua_State *>(user);
    std::lock_guard<std::mutex> lock(g_mutex);
    for (;;) {
        const auto found = std::find_if(g_instances.begin(), g_instances.end(),
                                        [state](const Instance *item) { return item->owner == state; });
        if (found == g_instances.end()) break;
        Instance *instance = *found;
        if (instance->running) {
            instance->close_requested = true;
            uc_emu_stop(instance->engine);
            return;
        }
        close_instance_locked(instance);
    }
    if (g_instances.empty()) g_next_address_space = 0x10000000;
}

void ensure_reset_callback(lua_State *L, const SplyraHostApi *host) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto found = g_hosts.find(L);
    if (found == g_hosts.end() || found->second.reset_registered) return;
    if (host->register_reset_cb(reset_instances_for_state, L)) found->second.reset_registered = true;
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
        g_hosts[L] = HostState{host, false};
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
    return 1;
}

extern "C" const SplyraPluginMeta *splyra_plugin_meta(void) { return &kMeta; }
extern "C" __attribute__((visibility("default"))) const char *splyra_plugin_manifest_json(void) {
    static const char kManifestJson[] =
        "{"
        "\"schema\":1,"
        "\"id\":\"dev.splyra.emu\","
        "\"name\":\"Splyra Emu\","
        "\"version\":\"" SPLYRA_EMU_VERSION "\","
        "\"summary\":\"Unicorn 2.1.4 AArch64 offline ELF & shellcode emulator\","
        "\"license\":\"GPL-2.0-only\","
        "\"repository\":\"splyra-dev/splyra-emu\","
        "\"abiVersion\":1,"
        "\"abis\":[\"arm64-v8a\"],"
        "\"runtime\":{\"modes\":[\"sandbox\"],\"minAndroidApi\":24},"
        "\"permissions\":[\"native.dlopen\",\"fs.read\"],"
        "\"capabilities\":[\"lua.module\"],"
        "\"exports\":{\"modules\":[{\"name\":\"Emu\",\"kind\":\"native\",\"library\":\"libsplyra_emu.so\",\"preload\":true}]},"
        "\"update\":{\"provider\":\"github_release\",\"repo\":\"splyra-dev/splyra-emu\",\"assetPattern\":\"splyra-emu-*-arm64-v8a.zip\"}"
        "}";
    return kManifestJson;
}
extern "C" void splyra_plugin_deinit(void) { reset_instances_for_all(nullptr); }
