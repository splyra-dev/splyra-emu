#include "splyra_plugin.h"
extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace {

void get_metatable(lua_State *L, const char *name) { luaL_getmetatable(L, name); }
void (*reset_callback)(void *) = nullptr;
void *reset_user = nullptr;

int push_ptr(lua_State *L, uintptr_t address) {
    if (!address) {
        lua_pushnil(L);
        return 1;
    }
    auto *value = static_cast<uintptr_t *>(lua_newuserdata(L, sizeof(address)));
    *value = address;
    luaL_newmetatable(L, "TestPtr");
    lua_pushcfunction(L, [](lua_State *state) {
        std::ostringstream out;
        out << "0x" << std::hex << *static_cast<uintptr_t *>(lua_touserdata(state, 1));
        const auto s = out.str();
        lua_pushlstring(state, s.data(), s.size());
        return 1;
    });
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, [](lua_State *state) {
        const int pointer_index = lua_isuserdata(state, 1) ? 1 : 2;
        const int number_index = pointer_index == 1 ? 2 : 1;
        const uintptr_t base = *static_cast<uintptr_t *>(lua_touserdata(state, pointer_index));
        const uintptr_t offset = lua_isuserdata(state, number_index)
            ? *static_cast<uintptr_t *>(lua_touserdata(state, number_index))
            : static_cast<uintptr_t>(luaL_checkinteger(state, number_index));
        auto *result = static_cast<uintptr_t *>(lua_newuserdata(state, sizeof(uintptr_t)));
        *result = base + offset;
        luaL_getmetatable(state, "TestPtr");
        lua_setmetatable(state, -2);
        return 1;
    });
    lua_setfield(L, -2, "__add");
    lua_setmetatable(L, -2);
    return 1;
}

int try_ptr(lua_State *L, int index, uintptr_t *value) {
    // Match real Splyra helpers.checkAddr(): check lua_type() so numeric strings
    // like "0x53504c5952413033" keep full 64-bit precision (lua_isnumber returns
    // true for strings in LuaJIT and would truncate through IEEE-754 double).
    const int type = lua_type(L, index);
    if (type == LUA_TUSERDATA) {
        auto *value_ptr = static_cast<uintptr_t *>(lua_touserdata(L, index));
        if (!value_ptr) return 0;
        *value = *value_ptr;
        return 1;
    }
    if (type == LUA_TSTRING) {
        try {
            *value = static_cast<uintptr_t>(std::stoull(lua_tostring(L, index), nullptr, 0));
            return 1;
        } catch (...) {
            return 0;
        }
    }
    if (type == LUA_TNUMBER) {
        *value = static_cast<uintptr_t>(lua_tointeger(L, index));
        return 1;
    }
    return 0;
}

int read_bytes(lua_State *L, int index, const uint8_t **bytes, size_t *length, void **handle) {
    if (!lua_isstring(L, index)) return 0;
    *bytes = reinterpret_cast<const uint8_t *>(lua_tolstring(L, index, length));
    *handle = nullptr;
    return 1;
}

void free_bytes(void *) {}

int register_reset(void (*callback)(void *), void *user) {
    reset_callback = callback;
    reset_user = user;
    return 1;
}

int mock_bundle_read(lua_State *L) {
    size_t len = 0;
    const char *raw = lua_tolstring(L, 1, &len);
    if (!raw) {
        lua_pushnil(L);
        return 1;
    }
    const std::string path(raw, len);
    const std::string prefix = "libs/arm64-v8a/";
    if (path.compare(0, prefix.size(), prefix) != 0) {
        lua_pushnil(L);
        return 1;
    }
    const std::string file_path = std::string(SPLYRA_EMU_LABS_DIST_DIR) + "/" + path.substr(prefix.size());
    std::ifstream input(file_path, std::ios::binary);
    if (!input) {
        lua_pushnil(L);
        return 1;
    }
    std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    lua_pushlstring(L, bytes.data(), bytes.size());
    return 1;
}

struct LabCase {
    const char *id;
    const char *module;
    const char *script;
    const char *expected_flag;
};

} // namespace

int main() {
    using Init = int (*)(lua_State *, const SplyraHostApi *, const char *);
    using Deinit = void (*)();

    lua_State *L = luaL_newstate();
    luaL_openlibs(L);

    const char *plugin_path = std::getenv("SPLYRA_EMU_PLUGIN_PATH");
    void *plugin_handle = dlopen(plugin_path ? plugin_path : SPLYRA_EMU_PLUGIN_PATH, RTLD_NOW | RTLD_LOCAL);
    if (!plugin_handle) {
        std::cerr << "dlopen failed: " << dlerror() << '\n';
        return 1;
    }

    auto init = reinterpret_cast<Init>(dlsym(plugin_handle, "splyra_plugin_init"));
    auto deinit = reinterpret_cast<Deinit>(dlsym(plugin_handle, "splyra_plugin_deinit"));

    SplyraHostApi host{};
    host.abi_version = 1;
    host.struct_size = sizeof(host);
    host.runtime_mode = SPLYRA_RUNTIME_SANDBOX;
    host.lua_gettop = lua_gettop;
    host.lua_settop = lua_settop;
    host.lua_pushvalue = lua_pushvalue;
    host.lua_remove = lua_remove;
    host.lua_type = lua_type;
    host.lua_typename = lua_typename;
    host.lua_pushnil = lua_pushnil;
    host.lua_pushboolean = lua_pushboolean;
    host.lua_pushinteger = lua_pushinteger;
    host.lua_pushnumber = lua_pushnumber;
    host.lua_pushlstring = lua_pushlstring;
    host.lua_pushstring = lua_pushstring;
    host.lua_pushlightuserdata = lua_pushlightuserdata;
    host.lua_pushcclosure = lua_pushcclosure;
    host.lua_toboolean = lua_toboolean;
    host.lua_tointeger = lua_tointeger;
    host.lua_tonumber = lua_tonumber;
    host.lua_tolstring = lua_tolstring;
    host.lua_touserdata = lua_touserdata;
    host.lua_createtable = lua_createtable;
    host.lua_gettable = lua_gettable;
    host.lua_settable = lua_settable;
    host.lua_getfield = lua_getfield;
    host.lua_setfield = lua_setfield;
    host.lua_rawget = lua_rawget;
    host.lua_rawset = lua_rawset;
    host.lua_rawgeti = lua_rawgeti;
    host.lua_rawseti = lua_rawseti;
    host.lua_next = lua_next;
    host.lua_objlen = lua_objlen;
    host.lua_newuserdata = lua_newuserdata;
    host.luaL_newmetatable = luaL_newmetatable;
    host.luaL_getmetatable = get_metatable;
    host.lua_setmetatable = lua_setmetatable;
    host.lua_getmetatable = lua_getmetatable;
    host.luaL_checkudata = luaL_checkudata;
    host.luaL_testudata = luaL_testudata;
    host.luaL_ref = luaL_ref;
    host.luaL_unref = luaL_unref;
    host.lua_pcall = lua_pcall;
    host.lua_error = lua_error;
    host.luaL_error = luaL_error;
    host.log_msg = [](int, const char *, const char *, size_t) {};
    host.lock_lua = [] {};
    host.unlock_lua = [] {};
    host.push_ptr = push_ptr;
    host.try_read_ptr = try_ptr;
    host.try_read_bytes = read_bytes;
    host.free_bytes = free_bytes;
    host.register_reset_cb = register_reset;

    if (!init || !deinit || !init(L, &host, "Emu")) {
        std::cerr << "splyra_plugin_init failed\n";
        return 1;
    }

    // Register Emu in both global scope and package.loaded["Emu"].
    lua_pushvalue(L, -1);
    lua_setglobal(L, "Emu");
    lua_getglobal(L, "package");
    lua_getfield(L, -1, "loaded");
    lua_pushvalue(L, -3);
    lua_setfield(L, -2, "Emu");

    // Register mock Bundle module so Bundle.read("libs/arm64-v8a/...") works identically to Splyra.
    lua_createtable(L, 0, 1);
    lua_pushcfunction(L, mock_bundle_read);
    lua_setfield(L, -2, "read");
    lua_setfield(L, -2, "Bundle");
    lua_pop(L, 3); // pop loaded, package, Emu

    // Add examples/src/?.lua to package.path so src/main.lua can require each lab.
    lua_getglobal(L, "package");
    lua_getfield(L, -1, "path");
    const char *old_path = lua_tostring(L, -1);
    const std::string new_path = std::string(SPLYRA_EMU_EXAMPLES_DIR) + "/src/?.lua;" + (old_path ? old_path : "");
    lua_pop(L, 1);
    lua_pushlstring(L, new_path.data(), new_path.size());
    lua_setfield(L, -2, "path");
    lua_pop(L, 1);

    const std::vector<LabCase> labs = {
        {"01", "lab01_shellcode", "lab01_shellcode.lua", "SPLYRA{LAB01_SHELLCODE}"},
        {"02", "lab02_xtea_flag", "lab02_xtea_flag.lua", "SPLYRA{LAB02_XTEA_SO!!}"},
        {"03", "lab03_license_flag", "lab03_license_flag.lua", "SPLYRA{LAB03_STUB_WIN}"},
        {"04", "lab04_callback_flag", "lab04_callback_flag.lua", "SPLYRA{LAB04_LUA_CB!!}"},
        {"05", "lab05_bruteforce_flag", "lab05_bruteforce_flag.lua", "SPLYRA{LAB05_PIN_739!}"},
        {"06", "lab06_crackme_flag", "lab06_crackme_flag.lua", "SPLYRA{EMU_LAB_06_PASS}"},
    };

    // 1. Run each lab standalone and verify the exact returned Flag.
    for (const auto &lab : labs) {
        const std::string script_path = std::string(SPLYRA_EMU_EXAMPLES_DIR) + "/src/" + lab.script;
        lua_settop(L, 0);
        if (luaL_dofile(L, script_path.c_str()) != 0) {
            std::cerr << "Lab failed (" << lab.script << "): " << lua_tostring(L, -1) << '\n';
            deinit();
            lua_close(L);
            dlclose(plugin_handle);
            return 1;
        }
        const char *got = lua_tostring(L, -1);
        if (!got || std::strcmp(got, lab.expected_flag) != 0) {
            std::cerr << "Lab " << lab.id << " flag mismatch: expected '" << lab.expected_flag
                      << "', got '" << (got ? got : "<nil>") << "'\n";
            deinit();
            lua_close(L);
            dlclose(plugin_handle);
            return 1;
        }
        lua_settop(L, 0);
        if (reset_callback) {
            reset_callback(reset_user);
        }
    }

    // 2. Run examples/src/main.lua end-to-end and verify summary table.
    const std::string main_path = std::string(SPLYRA_EMU_EXAMPLES_DIR) + "/src/main.lua";
    lua_settop(L, 0);
    if (luaL_dofile(L, main_path.c_str()) != 0) {
        std::cerr << "examples/src/main.lua failed: " << lua_tostring(L, -1) << '\n';
        deinit();
        lua_close(L);
        dlclose(plugin_handle);
        return 1;
    }
    if (!lua_istable(L, -1)) {
        std::cerr << "examples/src/main.lua must return a table of flags\n";
        deinit();
        lua_close(L);
        dlclose(plugin_handle);
        return 1;
    }
    for (const auto &lab : labs) {
        lua_getfield(L, -1, lab.id);
        const char *got = lua_tostring(L, -1);
        if (!got || std::strcmp(got, lab.expected_flag) != 0) {
            std::cerr << "main.lua lab " << lab.id << " flag mismatch: expected '" << lab.expected_flag
                      << "', got '" << (got ? got : "<nil>") << "'\n";
            deinit();
            lua_close(L);
            dlclose(plugin_handle);
            return 1;
        }
        lua_pop(L, 1);
    }
    if (reset_callback) {
        reset_callback(reset_user);
    }

    deinit();
    lua_close(L);
    dlclose(plugin_handle);
    std::cout << "All 6 Emu Labs (Bundle + main.lua) unlocked expected Flags\n";
    return 0;
}
