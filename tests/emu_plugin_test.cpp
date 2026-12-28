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
#include <cstring>
#include <elf.h>

namespace {
void get_metatable(lua_State *L, const char *name) { luaL_getmetatable(L, name); }
void *plugin_handle;
using Init = int (*)(lua_State *, const SplyraHostApi *, const char *);
using Deinit = void (*)();
void (*reset_callback)(void *);
void *reset_user;
void force_gnu_hash_only(std::string *elf) {
    Elf64_Ehdr header{};
    std::memcpy(&header, elf->data(), sizeof(header));
    std::vector<Elf64_Phdr> segments(header.e_phnum);
    std::memcpy(segments.data(), elf->data() + header.e_phoff, segments.size() * sizeof(Elf64_Phdr));
    for (const auto &segment : segments) {
        if (segment.p_type != PT_DYNAMIC) continue;
        auto *entries = reinterpret_cast<Elf64_Dyn *>(elf->data() + segment.p_offset);
        const size_t count = segment.p_filesz / sizeof(Elf64_Dyn);
        for (size_t i = 0; i < count && entries[i].d_tag != DT_NULL; ++i)
            if (entries[i].d_tag == DT_HASH) entries[i].d_tag = DT_DEBUG;
    }
}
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
    const int type = lua_type(L, index);
    if (type == LUA_TUSERDATA) {
        auto *value_ptr = static_cast<uintptr_t *>(lua_touserdata(L, index));
        if (!value_ptr) return 0;
        *value = *value_ptr;
        return 1;
    }
    if (type == LUA_TSTRING) {
        try { *value = static_cast<uintptr_t>(std::stoull(lua_tostring(L, index), nullptr, 0)); return 1; } catch (...) { return 0; }
    }
    if (type == LUA_TNUMBER) {
        *value = static_cast<uintptr_t>(lua_tointeger(L, index));
        return 1;
    }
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
    auto manifest_json_fn = reinterpret_cast<const char *(*)()>(dlsym(plugin_handle, "splyra_plugin_manifest_json"));
    if (!manifest_json_fn) { std::cerr << "missing splyra_plugin_manifest_json\n"; return 1; }
    const std::string manifest_json = manifest_json_fn();
    if (manifest_json.find("\"schema\":1") == std::string::npos ||
        manifest_json.find("\"id\":\"dev.splyra.emu\"") == std::string::npos) {
        std::cerr << "invalid manifest json: " << manifest_json << '\n';
        return 1;
    }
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
    host.log_msg = [](int, const char *, const char *, size_t) {};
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
    if (run(L, "local emu=assert(Emu.new('arm64')); "
               "assert(emu:stubImport('emu_add', 0)); "
               "assert(emu:stubImport('emu_mul', 0x112233445566)); "
               "local entry=assert(emu:loadElf(fixture_bytes)); "
               "local result,error=emu:call(entry); assert(result,error); "
               "assert(tostring(result)=='0x112233445566', tostring(result)); "
               "local fixed=assert(emu:symbol('fixture_fixed_entry')); "
               "local fixed_result,fixed_error=emu:call(fixed); assert(fixed_result,fixed_error); "
               "assert(tostring(fixed_result)=='0x112233445566', tostring(fixed_result)); assert(emu:close())")) return 1;
    if (run(L, "local a=assert(Emu.new('arm64')); local b=assert(Emu.new('arm64')); "
               "local c=assert(Emu.new('arm64')); a=nil; b=nil; c=nil; collectgarbage();")) return 1;
    reset_callback(reset_user);
    std::ifstream gnu_input(SPLYRA_EMU_FIXTURE_PATH, std::ios::binary);
    std::string gnu_bytes((std::istreambuf_iterator<char>(gnu_input)), std::istreambuf_iterator<char>());
    force_gnu_hash_only(&gnu_bytes);
    lua_pushlstring(L, gnu_bytes.data(), gnu_bytes.size()); lua_setglobal(L, "gnu_hash_fixture_bytes");
    if (run(L, "local emu=assert(Emu.new('arm64')); assert(emu:stubImport('emu_add',42)); "
               "assert(emu:stubImport('emu_mul',6)); assert(emu:loadElf(gnu_hash_fixture_bytes)); "
               "assert(emu:symbol('fixture_callback_entry')); assert(emu:close())")) return 1;
    std::ifstream needed_input(SPLYRA_EMU_FIXTURE_PATH, std::ios::binary);
    std::string needed_bytes((std::istreambuf_iterator<char>(needed_input)), std::istreambuf_iterator<char>());
    Elf64_Ehdr needed_header{};
    std::memcpy(&needed_header, needed_bytes.data(), sizeof(needed_header));
    std::vector<Elf64_Phdr> needed_segments(needed_header.e_phnum);
    std::memcpy(needed_segments.data(), needed_bytes.data() + needed_header.e_phoff, needed_segments.size() * sizeof(Elf64_Phdr));
    for (const auto &segment : needed_segments) {
        if (segment.p_type != PT_DYNAMIC) continue;
        auto *entries = reinterpret_cast<Elf64_Dyn *>(needed_bytes.data() + segment.p_offset);
        const size_t count = segment.p_filesz / sizeof(Elf64_Dyn);
        for (size_t i = 0; i < count; ++i) {
            if (entries[i].d_tag == DT_NULL) {
                entries[i].d_tag = DT_NEEDED;
                entries[i].d_un.d_val = 1;
                entries[i + 1].d_tag = DT_NULL;
                break;
            }
        }
        break;
    }
    lua_pushlstring(L, needed_bytes.data(), needed_bytes.size()); lua_setglobal(L, "needed_fixture_bytes");
    if (run(L, "local emu=assert(Emu.new('arm64')); assert(emu:stubImport('emu_add',42)); "
        "assert(emu:stubImport('emu_mul',6)); assert(emu:loadElf(needed_fixture_bytes)); "
               "assert(emu:info():find('fixture_entry',1,true), emu:info()); assert(emu:close())")) return 1;
    if (!reset_callback) return 1;
    if (run(L, "local emu=assert(Emu.new('arm64')); local address=assert(emu:alloc(16)); "
               "assert(emu:stubImport('emu_add', function(self,args) "
               "assert(self:write(address,'callback')); "
               "local co_ok = coroutine.wrap(function() "
               "assert(self:read(address,8)=='callback'); "
               "assert(self:setReg(9, 0)); assert(self:reg(9)==0); "
               "return true end)(); assert(co_ok); return 42 end)); "
               "assert(emu:stubImport('emu_mul',0)); local main_entry=assert(emu:loadElf(fixture_bytes)); "
               "local zero_ret, zero_err = emu:call(main_entry); "
               "assert(zero_ret==0 and zero_err==nil, tostring(zero_ret)..':'..tostring(zero_err)); "
               "local cb_entry=assert(emu:symbol('fixture_callback_entry')); "
               "local cb_ret, cb_err = emu:call(cb_entry); "
               "assert(tostring(cb_ret)=='0x2a' and cb_err==nil, tostring(cb_ret)..':'..tostring(cb_err)); "
               "assert(emu:setReg(0, 0)); assert(emu:reg(0)==0); "
               "assert(emu:read(address,8)=='callback'); assert(emu:close())")) return 1;
    // Test TPIDR_EL0 stack canary initialization (mrs x0, tpidr_el0; ldr x0, [x0, #0x28]; ret)
    if (run(L, "local emu=assert(Emu.new('arm64')); local code=0x70000000; "
               "assert(emu:map(code, 0x1000, 7)); "
               "assert(emu:write(code, '\\x40\\xd0\\x3b\\xd5\\x00\\x14\\x40\\xf9\\xc0\\x03\\x5f\\xd6')); "
               "local canary, cerr = emu:call(code); "
               "assert(canary, cerr); assert(tostring(canary)=='0x53504c5952414300', tostring(canary)); "
               "assert(emu:close())")) return 1;
    // Test uc:run positional arguments: numeric stop, nil stop, and 0 stop
    // movz x0, #42; add x0, x0, #1; movz x0, #99; b .
    if (run(L, "local emu=assert(Emu.new('arm64')); local code=0x70000000; "
               "assert(emu:map(code, 0x1000, 7)); "
               "assert(emu:write(code, '\\x40\\x05\\x80\\xd2\\x00\\x04\\x00\\x91\\x60\\x0c\\x80\\xd2\\x00\\x00\\x00\\x14')); "
               "assert(emu:setReg(0, 0)); assert(emu:run(code, code + 8, 1000, 100)); "
               "assert(tostring(emu:reg(0))=='0x2b', tostring(emu:reg(0))); "
               "assert(emu:setReg(0, 0)); assert(emu:run(code, nil, 1000, 2)); "
               "assert(tostring(emu:reg(0))=='0x2b', tostring(emu:reg(0))); "
               "assert(emu:setReg(0, 0)); assert(emu:run(code, 0, 1000, 3)); "
               "assert(tostring(emu:reg(0))=='0x63', tostring(emu:reg(0))); "
               "assert(emu:close())")) return 1;
    reset_callback(reset_user);
    reset_callback(reset_user);
    const std::string after_reset = "local a=assert(Emu.new('arm64')); local b=assert(Emu.new('arm64')); "
                                    "local c=assert(Emu.new('arm64'));";
    if (run(L, after_reset)) return 1;
    reset_callback(reset_user);
    if (run(L, "collectgarbage(); collectgarbage(); local emu=assert(Emu.new('arm64')); assert(emu:close())")) return 1;
#ifdef SPLYRA_EMU_SOURCE_DIR
    if (run(L, "local wrap = assert(loadfile('" SPLYRA_EMU_SOURCE_DIR "/lua/init.lua')); "
               "local wrapped = assert(wrap(Emu, { pluginId = 'dev.splyra.emu' })); "
               "assert(type(wrapped.version()) == 'string'); "
               "local cfg = wrapped.config(); "
               "assert(cfg.defaultHeapMb == 4 and cfg.defaultStackMb == 1); "
               "local emu = assert(wrapped.new('arm64')); "
               "local ok, err = wrapped.stubLibc(emu); "
               "assert(ok == true, err); "
               "assert(emu:close())")) return 1;
#endif
    deinit(); lua_close(L); dlclose(plugin_handle);
    std::cout << "ELF JUMP_SLOT, callback, export and reset integration passed\n";
    return 0;
}
