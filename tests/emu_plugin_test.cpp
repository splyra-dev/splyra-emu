#include "splyra_plugin.h"
extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}
#include <dlfcn.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>
#include <sstream>
#include <cstdlib>

namespace {
void get_metatable(lua_State *L, const char *name) { luaL_getmetatable(L, name); }
void *plugin_handle;
using Init = int (*)(lua_State *, const SplyraHostApi *, const char *);
using Deinit = void (*)();
void (*reset_callback)(void *);
void *reset_user;
int push_ptr(lua_State *L, uintptr_t address) {
    if (!address) { lua_pushnil(L); return 1; }
    auto *value = static_cast<uintptr_t *>(lua_newuserdata(L, sizeof(address)));
    *value = address;
    luaL_newmetatable(L, "TestPtr");
    lua_pushcfunction(L, [](lua_State *state) {
        std::ostringstream out;
        out << "0x" << std::hex << *static_cast<uintptr_t *>(lua_touserdata(state, 1));
        const auto value = out.str(); lua_pushlstring(state, value.data(), value.size()); return 1;
    });
    lua_setfield(L, -2, "__tostring");
    lua_pushcfunction(L, [](lua_State *state) {
        const int pointer_index = lua_isuserdata(state, 1) ? 1 : 2;
        const int number_index = pointer_index == 1 ? 2 : 1;
        const uintptr_t base = *static_cast<uintptr_t *>(lua_touserdata(state, pointer_index));
        const uintptr_t offset = static_cast<uintptr_t>(luaL_checkinteger(state, number_index));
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
    if (lua_isnumber(L, index)) { *value = static_cast<uintptr_t>(lua_tointeger(L, index)); return 1; }
    if (lua_isstring(L, index)) { try { *value = static_cast<uintptr_t>(std::stoull(lua_tostring(L, index), nullptr, 0)); return 1; } catch (...) { return 0; } }
    if (lua_isuserdata(L, index)) { auto *value_ptr = static_cast<uintptr_t *>(lua_touserdata(L, index)); if (!value_ptr) return 0; *value = *value_ptr; return 1; }
    return 0;
}
int read_bytes(lua_State *L, int index, const uint8_t **bytes, size_t *length, void **handle) {
    if (!lua_isstring(L, index)) return 0;
    *bytes = reinterpret_cast<const uint8_t *>(lua_tolstring(L, index, length)); *handle = nullptr; return 1;
}
void free_bytes(void *) {}
int register_reset(void (*callback)(void *), void *user) { reset_callback = callback; reset_user = user; return 1; }
int run(lua_State *L, const std::string &script) {
    if (luaL_dostring(L, script.c_str()) == 0) return 0;
    std::cerr << lua_tostring(L, -1) << '\n';
    return 1;
}
}

int main() {
    lua_State *L = luaL_newstate(); luaL_openlibs(L);
    const char *plugin_path = std::getenv("SPLYRA_EMU_PLUGIN_PATH");
    plugin_handle = dlopen(plugin_path ? plugin_path : SPLYRA_EMU_PLUGIN_PATH, RTLD_NOW | RTLD_LOCAL);
    if (!plugin_handle) { std::cerr << dlerror() << '\n'; return 1; }
    auto init = reinterpret_cast<Init>(dlsym(plugin_handle, "splyra_plugin_init"));
    auto deinit = reinterpret_cast<Deinit>(dlsym(plugin_handle, "splyra_plugin_deinit"));
    SplyraHostApi host{};
    host.abi_version = 1; host.struct_size = sizeof(host); host.runtime_mode = SPLYRA_RUNTIME_SANDBOX;
    host.lua_gettop = lua_gettop; host.lua_settop = lua_settop; host.lua_pushvalue = lua_pushvalue;
    host.lua_remove = lua_remove; host.lua_type = lua_type; host.lua_typename = lua_typename;
    host.lua_pushnil = lua_pushnil; host.lua_pushboolean = lua_pushboolean; host.lua_pushinteger = lua_pushinteger;
    host.lua_pushnumber = lua_pushnumber; host.lua_pushlstring = lua_pushlstring; host.lua_pushstring = lua_pushstring;
    host.lua_pushlightuserdata = lua_pushlightuserdata; host.lua_pushcclosure = lua_pushcclosure;
    host.lua_toboolean = lua_toboolean; host.lua_tointeger = lua_tointeger; host.lua_tonumber = lua_tonumber;
    host.lua_tolstring = lua_tolstring; host.lua_touserdata = lua_touserdata; host.lua_createtable = lua_createtable;
    host.lua_gettable = lua_gettable; host.lua_settable = lua_settable; host.lua_getfield = lua_getfield;
    host.lua_setfield = lua_setfield; host.lua_rawget = lua_rawget; host.lua_rawset = lua_rawset;
    host.lua_rawgeti = lua_rawgeti; host.lua_rawseti = lua_rawseti; host.lua_next = lua_next; host.lua_objlen = lua_objlen;
    host.lua_newuserdata = lua_newuserdata; host.luaL_newmetatable = luaL_newmetatable; host.luaL_getmetatable = get_metatable;
    host.lua_setmetatable = lua_setmetatable; host.lua_getmetatable = lua_getmetatable; host.luaL_checkudata = luaL_checkudata;
    host.luaL_testudata = luaL_testudata; host.luaL_ref = luaL_ref; host.luaL_unref = luaL_unref;
    host.lua_pcall = lua_pcall; host.lua_error = lua_error; host.luaL_error = luaL_error;
    host.lock_lua = [] {}; host.unlock_lua = [] {}; host.push_ptr = push_ptr; host.try_read_ptr = try_ptr;
    host.try_read_bytes = read_bytes; host.free_bytes = free_bytes; host.register_reset_cb = register_reset;
    if (!init || !deinit || !init(L, &host, "Emu")) return 1;
    lua_setglobal(L, "Emu");
    std::ifstream input(SPLYRA_EMU_FIXTURE_PATH, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    lua_pushlstring(L, bytes.data(), bytes.size()); lua_setglobal(L, "fixture_bytes");
    const std::string integration =
        "local uc,ne=Emu.new('arm64'); assert(uc,ne or 'new'); assert(uc:stubImport('emu_add', function(_,a) return 42 end), 'bind add'); "
        "local b1,e1=uc:stubImport('emu_mul', 1); assert(b1,e1 or 'first mul'); "
        "local b2,e2=uc:stubImport('emu_mul', function(_,a) return 6 end); assert(b2,e2 or 'replace mul before relocation'); "
        "local entry,le=uc:loadElf(fixture_bytes); assert(entry, le or 'load ELF'); local r,e=uc:call(entry); assert(r, e or 'entry call'); assert(tostring(r)==\"0x6\", tostring(r)); "
        "local bad,be=uc:stubImport('emu_mul', 1); assert(bad==nil and be and be:find('relocation',1,true)); "
        "local s,se=uc:symbol('fixture_callback_entry'); assert(s,se or 'callback export'); local vc,ec=uc:call(s); assert(vc, ec or 'callback call'); assert(tostring(vc)==\"0x2a\", tostring(vc)); "
        "assert(uc:close())";
    if (run(L, integration)) return 1;
    if (!reset_callback) return 1;
    lua_gc(L, LUA_GCCOLLECT, 0);
    reset_callback(reset_user);
    reset_callback(reset_user);
    const std::string after_reset = "local uc=assert(Emu.new('arm64')); assert(uc:close())";
    if (run(L, after_reset)) return 1;
    deinit(); lua_close(L); dlclose(plugin_handle);
    std::cout << "ELF JUMP_SLOT, callback, export and reset integration passed\n";
    return 0;
}
