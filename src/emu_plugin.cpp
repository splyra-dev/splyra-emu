#include "splyra_plugin.h"
#include <unicorn/unicorn.h>
#include <unicorn/arm64.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace {
constexpr const char *kMetatable = "Splyra.Emu.Instance.v1";
constexpr uint64_t kDefaultHeap = 4 * 1024 * 1024;
constexpr uint64_t kDefaultStack = 1024 * 1024;
constexpr uint64_t kHeapBase = 0x10000000;
constexpr uint64_t kStackBase = 0x70000000;
const SplyraPluginMeta kMeta{1, "splyra-emu", "Emu", "0.1.0", "ARM64 Unicorn execution plugin"};
const SplyraHostApi *g_host;
std::mutex g_mutex;

struct Instance {
    uc_engine *engine{};
    uint64_t heap_size{};
    uint64_t stack_size{};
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

int l_is_available(lua_State *L) {
    g_host->lua_pushboolean(L, 1);
    return 1;
}

Instance *check_instance(lua_State *L) {
    auto *instance = static_cast<Instance *>(g_host->luaL_checkudata(L, 1, kMetatable));
    if (!instance || instance->closed) {
        g_host->luaL_error(L, "Emu instance is closed");
        return nullptr;
    }
    return instance;
}

bool read_address(lua_State *L, int index, uint64_t *address) {
    uintptr_t value = 0;
    if (g_host->try_read_ptr(L, index, &value)) {
        *address = value;
        return true;
    }
    if (g_host->lua_type(L, index) == SPLYRA_LUA_TNUMBER) {
        const auto number = g_host->lua_tonumber(L, index);
        if (number >= 0 && number <= 9007199254740991.0) {
            *address = static_cast<uint64_t>(number);
            return true;
        }
    }
    return false;
}

int l_close(lua_State *L) {
    auto *instance = static_cast<Instance *>(g_host->luaL_testudata(L, 1, kMetatable));
    if (instance) close_instance(instance);
    g_host->lua_pushboolean(L, 1);
    return 1;
}

int l_gc(lua_State *L) {
    auto *instance = static_cast<Instance *>(g_host->luaL_testudata(L, 1, kMetatable));
    if (instance) {
        close_instance(instance);
        instance->~Instance();
    }
    return 0;
}

int l_alloc(lua_State *L) {
    auto *instance = check_instance(L);
    const auto size = g_host->lua_tointeger(L, 2);
    if (size <= 0 || static_cast<uint64_t>(size) > instance->heap_size - instance->heap_used) {
        g_host->lua_pushnil(L);
        g_host->lua_pushstring(L, "virtual heap exhausted or invalid allocation size");
        return 2;
    }
    const uint64_t aligned = (static_cast<uint64_t>(size) + 15) & ~uint64_t(15);
    if (aligned > instance->heap_size - instance->heap_used) {
        g_host->lua_pushnil(L);
        g_host->lua_pushstring(L, "virtual heap exhausted");
        return 2;
    }
    const auto address = kHeapBase + instance->heap_used;
    instance->heap_used += aligned;
    g_host->push_ptr(L, static_cast<uintptr_t>(address));
    return 1;
}

int l_map(lua_State *L) {
    auto *instance = check_instance(L);
    uint64_t address = 0;
    const auto size_arg = g_host->lua_tointeger(L, 3);
    const splyra_lua_Integer permissions = g_host->lua_gettop(L) >= 4
        ? g_host->lua_tointeger(L, 4)
        : static_cast<splyra_lua_Integer>(UC_PROT_ALL);
    if (!read_address(L, 2, &address) || size_arg <= 0 || permissions < 1 || permissions > 7) {
        g_host->lua_pushnil(L);
        g_host->lua_pushstring(L, "expected address, positive size and permissions 1..7");
        return 2;
    }
    const uint64_t size = (static_cast<uint64_t>(size_arg) + 0xfff) & ~uint64_t(0xfff);
    const auto result = uc_mem_map(instance->engine, address, size, static_cast<uint32_t>(permissions));
    if (result != UC_ERR_OK) {
        g_host->lua_pushnil(L);
        g_host->lua_pushstring(L, uc_strerror(result));
        return 2;
    }
    g_host->lua_pushboolean(L, 1);
    return 1;
}

int l_mem_write(lua_State *L) {
    auto *instance = check_instance(L);
    uint64_t address = 0;
    const uint8_t *bytes = nullptr;
    size_t length = 0;
    void *handle = nullptr;
    if (!read_address(L, 2, &address) || !g_host->try_read_bytes(L, 3, &bytes, &length, &handle)) {
        g_host->lua_pushnil(L);
        g_host->lua_pushstring(L, "expected an address and byte string");
        return 2;
    }
    const auto result = uc_mem_write(instance->engine, address, bytes, length);
    if (handle) g_host->free_bytes(handle);
    g_host->lua_pushboolean(L, result == UC_ERR_OK);
    return 1;
}

int l_mem_read(lua_State *L) {
    auto *instance = check_instance(L);
    uint64_t address = 0;
    const auto length_arg = g_host->lua_tointeger(L, 3);
    if (!read_address(L, 2, &address) || length_arg < 0 || length_arg > 16 * 1024 * 1024) {
        g_host->lua_pushnil(L);
        g_host->lua_pushstring(L, "invalid address or read length");
        return 2;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(length_arg));
    const auto result = uc_mem_read(instance->engine, address, bytes.data(), bytes.size());
    if (result != UC_ERR_OK) {
        g_host->lua_pushnil(L);
        g_host->lua_pushstring(L, uc_strerror(result));
        return 2;
    }
    g_host->lua_pushlstring(L, reinterpret_cast<const char *>(bytes.data()), bytes.size());
    return 1;
}

int l_reg_read(lua_State *L) {
    auto *instance = check_instance(L);
    const auto reg = g_host->lua_tointeger(L, 2);
    if (reg < 0 || reg > 30) return g_host->luaL_error(L, "register index must be 0..30");
    int register_id = UC_ARM64_REG_X0 + static_cast<int>(reg);
    uint64_t value = 0;
    const auto result = uc_reg_read(instance->engine, register_id, &value);
    if (result != UC_ERR_OK) {
        g_host->lua_pushnil(L);
        g_host->lua_pushstring(L, uc_strerror(result));
        return 2;
    }
    g_host->push_ptr(L, static_cast<uintptr_t>(value));
    return 1;
}

int l_reg_write(lua_State *L) {
    auto *instance = check_instance(L);
    const auto reg = g_host->lua_tointeger(L, 2);
    uint64_t value = 0;
    if (reg < 0 || reg > 30 || !read_address(L, 3, &value))
        return g_host->luaL_error(L, "expected register index 0..30 and Ptr/integer value");
    const auto result = uc_reg_write(instance->engine, UC_ARM64_REG_X0 + static_cast<int>(reg), &value);
    g_host->lua_pushboolean(L, result == UC_ERR_OK);
    return 1;
}

int l_run(lua_State *L) {
    auto *instance = check_instance(L);
    uint64_t start = 0;
    if (!read_address(L, 2, &start)) return g_host->luaL_error(L, "expected a Splyra.Ptr start address");
    const auto timeout_ms = g_host->lua_gettop(L) >= 3 ? std::max<splyra_lua_Integer>(1, g_host->lua_tointeger(L, 3)) : 5000;
    const auto max_instructions = g_host->lua_gettop(L) >= 4 ? std::max<splyra_lua_Integer>(1, g_host->lua_tointeger(L, 4)) : 5000000;
    const auto result = uc_emu_start(instance->engine, start, 0, static_cast<uint64_t>(timeout_ms) * 1000, static_cast<size_t>(max_instructions));
    if (result != UC_ERR_OK) {
        g_host->lua_pushnil(L);
        g_host->lua_pushstring(L, uc_strerror(result));
        return 2;
    }
    g_host->lua_pushboolean(L, 1);
    return 1;
}

struct Method { const char *name; splyra_lua_CFunction fn; };
const Method kMethods[] = {
    {"close", l_close}, {"alloc", l_alloc}, {"map", l_map}, {"write", l_mem_write}, {"read", l_mem_read},
    {"reg", l_reg_read}, {"setReg", l_reg_write}, {"run", l_run}, {nullptr, nullptr}
};

int l_new(lua_State *L) {
    size_t arch_len = 0;
    const char *arch = g_host->lua_tolstring(L, 1, &arch_len);
    if (!arch || std::string(arch, arch_len) != "arm64") return g_host->luaL_error(L, "only arm64 emulation is supported");
    uint64_t heap_size = kDefaultHeap, stack_size = kDefaultStack;
    if (g_host->lua_type(L, 2) == SPLYRA_LUA_TTABLE) {
        g_host->lua_getfield(L, 2, "heapSize");
        if (g_host->lua_type(L, -1) == SPLYRA_LUA_TNUMBER) heap_size = static_cast<uint64_t>(g_host->lua_tointeger(L, -1));
        g_host->lua_settop(L, -2);
        g_host->lua_getfield(L, 2, "stackSize");
        if (g_host->lua_type(L, -1) == SPLYRA_LUA_TNUMBER) stack_size = static_cast<uint64_t>(g_host->lua_tointeger(L, -1));
        g_host->lua_settop(L, -2);
    }
    if (!heap_size || !stack_size || heap_size > 256ULL * 1024 * 1024 || stack_size > 64ULL * 1024 * 1024)
        return g_host->luaL_error(L, "heapSize or stackSize is outside supported limits");
    auto *instance = new (g_host->lua_newuserdata(L, sizeof(Instance))) Instance{};
    instance->heap_size = (heap_size + 0xfff) & ~uint64_t(0xfff);
    instance->stack_size = (stack_size + 0xfff) & ~uint64_t(0xfff);
    auto result = uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &instance->engine);
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, kHeapBase, instance->heap_size, UC_PROT_ALL);
    if (result == UC_ERR_OK) result = uc_mem_map(instance->engine, kStackBase, instance->stack_size, UC_PROT_ALL);
    if (result == UC_ERR_OK) {
        uint64_t stack_pointer = kStackBase + instance->stack_size - 16;
        result = uc_reg_write(instance->engine, UC_ARM64_REG_SP, &stack_pointer);
    }
    if (result != UC_ERR_OK) {
        if (instance->engine) uc_close(instance->engine);
        instance->~Instance();
        return g_host->luaL_error(L, "failed to initialize Unicorn: %s", uc_strerror(result));
    }
    g_host->luaL_getmetatable(L, kMetatable);
    g_host->lua_setmetatable(L, -2);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_instances.push_back(instance);
    }
    return 1;
}

void reset_instances(void *) {
    std::lock_guard<std::mutex> lock(g_mutex);
    while (!g_instances.empty()) close_instance(g_instances.back());
}

void set_function(lua_State *L, int table, const char *name, splyra_lua_CFunction fn) {
    g_host->lua_pushcclosure(L, fn, 0);
    g_host->lua_setfield(L, table, name);
}
}

extern "C" int splyra_plugin_init(lua_State *L, const SplyraHostApi *host, const char *) {
    if (!L || !host || host->abi_version < SPLYRA_PLUGIN_ABI_VERSION || host->struct_size < sizeof(SplyraHostApi)) return -1;
    g_host = host;
    g_host->luaL_newmetatable(L, kMetatable);
    const int meta = g_host->lua_gettop(L);
    for (const auto *method = kMethods; method->name; ++method) set_function(L, meta, method->name, method->fn);
    set_function(L, meta, "__gc", l_gc);
    g_host->lua_createtable(L, 0, 2);
    const int module = g_host->lua_gettop(L);
    set_function(L, module, "isAvailable", l_is_available);
    set_function(L, module, "new", l_new);
    g_host->lua_remove(L, meta);
    g_host->register_reset_cb(reset_instances, nullptr);
    return 1;
}

extern "C" const SplyraPluginMeta *splyra_plugin_meta(void) { return &kMeta; }
extern "C" void splyra_plugin_deinit(void) { reset_instances(nullptr); }
