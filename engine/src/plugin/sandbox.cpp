// Every function here runs inside lua_pcall and may longjmp out on a Lua error,
// so none of them holds a C++ object with a destructor.
#include "engine/plugin/sandbox.hpp"

#include <lua.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace ulsp::plugin {
namespace {

constexpr double max_pattern_cost = 1e8;
constexpr std::size_t max_load_bytes = std::size_t{1} << 20U;
constexpr lua_Integer max_move = lua_Integer{1} << 24U;

enum PatternFn : std::uint8_t { find_fn, match_fn, gmatch_fn, gsub_fn };

/// Unescaped quantifiers (`*`, `+`, `-`, `?`), back-references and `%b`: each
/// can multiply the matcher's backtracking by the subject length. Brackets are
/// skipped whole; this over-counts rather than under-counts.
int pattern_quantifiers(const char* p, std::size_t m) {
    int q = 0;
    std::size_t i = (m > 0 && p[0] == '^') ? 1 : 0;
    while (i < m) {
        const char c = p[i];
        if (c == '%' && i + 1 < m) {
            const char next = p[i + 1];
            if ((next >= '1' && next <= '9') || next == 'b') {
                ++q;
            }
            i += next == 'b' ? 4 : 2;
        } else if (c == '[') {
            std::size_t j = i + 1;
            if (j < m && p[j] == '^') {
                ++j;
            }
            do {
                j += (j < m && p[j] == '%') ? 2 : 1;
            } while (j < m && p[j] != ']');
            i = j + 1;
        } else {
            if (c == '*' || c == '+' || c == '-' || c == '?') {
                ++q;
            }
            ++i;
        }
    }
    return q;
}

int guarded_pattern(lua_State* L) {
    std::size_t n = 0;
    std::size_t m = 0;
    luaL_checklstring(L, 1, &n);
    const char* pattern = luaL_checklstring(L, 2, &m);
    const auto which = lua_tointeger(L, lua_upvalueindex(2));
    double cost = 0;
    if (which == find_fn && lua_toboolean(L, 4) != 0) {
        cost = static_cast<double>(n + 1) * static_cast<double>(m + 1);
    } else {
        const bool anchored = which != gmatch_fn && m > 0 && pattern[0] == '^';
        const int q = pattern_quantifiers(pattern, m);
        cost = std::pow(static_cast<double>(n + 1), q + (anchored ? 0 : 1));
    }
    if (cost > max_pattern_cost) {
        return luaL_error(L,
                          "pattern too costly for a plugin callback (%d-byte subject, pattern "
                          "'%s'); match a shorter string or use string.find(s, p, 1, true)",
                          static_cast<int>(n), pattern);
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
    return lua_gettop(L);
}

int guarded_rep(lua_State* L) {
    std::size_t l = 0;
    std::size_t lsep = 0;
    luaL_checklstring(L, 1, &l);
    luaL_checkinteger(L, 2);
    luaL_optlstring(L, 3, "", &lsep);
    if (l + lsep == 0) {
        lua_pushliteral(L, ""); // the stock rep would memcpy nothing n times
        return 1;
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, 1);
    return 1;
}

int guarded_move(lua_State* L) {
    const lua_Integer f = luaL_checkinteger(L, 2);
    const lua_Integer e = luaL_checkinteger(L, 3);
    if (e >= f && (f < 0 || e - f >= max_move)) {
        return luaL_error(L, "table.move range too large for a plugin callback");
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, 1);
    return 1;
}

int guarded_setmetatable(lua_State* L) {
    if (lua_type(L, 2) == LUA_TTABLE) {
        lua_pushliteral(L, "__gc");
        if (lua_rawget(L, 2) != LUA_TNIL) {
            return luaL_error(L, "__gc is refused in plugins: finalizers run outside the "
                                 "instruction budget");
        }
        lua_pop(L, 1);
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, 1);
    return 1;
}

int sandboxed_load(lua_State* L) {
    luaL_argexpected(L, lua_type(L, 1) == LUA_TSTRING, 1, "string (reader functions are refused)");
    std::size_t len = 0;
    const char* chunk = lua_tolstring(L, 1, &len);
    if (len > max_load_bytes) {
        return luaL_error(L, "load: chunk of %d bytes exceeds the plugin limit of 1 MiB",
                          static_cast<int>(len));
    }
    const char* name = luaL_optstring(L, 2, "=(load)");
    const bool has_env = !lua_isnone(L, 4);
    if (luaL_loadbufferx(L, chunk, len, name, "t") != LUA_OK) {
        luaL_pushfail(L);
        lua_insert(L, -2);
        return 2; // nil, message — load's own failure convention
    }
    if (has_env) {
        lua_pushvalue(L, 4);
    } else {
        push_sandbox_env(L);
    }
    lua_setupvalue(L, -2, 1); // a main chunk's first upvalue is _ENV
    return 1;
}

/// Replaces `table[name]` with `wrapper`, closing over the original (and `tag`).
void wrap(lua_State* L, int table, const char* name, lua_CFunction wrapper, int tag = -1) {
    lua_getfield(L, table, name);
    int upvalues = 1;
    if (tag >= 0) {
        lua_pushinteger(L, tag);
        upvalues = 2;
    }
    lua_pushcclosure(L, wrapper, upvalues);
    lua_setfield(L, table, name);
}

void open_lib(lua_State* L, const char* name, lua_CFunction open) {
    luaL_requiref(L, name, open, 1);
    lua_pop(L, 1);
}

} // namespace

void open_sandbox(lua_State* L) {
    open_lib(L, LUA_GNAME, luaopen_base);
    open_lib(L, LUA_STRLIBNAME, luaopen_string);
    open_lib(L, LUA_TABLIBNAME, luaopen_table);
    open_lib(L, LUA_MATHLIBNAME, luaopen_math);
    open_lib(L, LUA_UTF8LIBNAME, luaopen_utf8);

    luaL_requiref(L, LUA_OSLIBNAME, luaopen_os, 0); // not global: only clock survives
    lua_createtable(L, 0, 1);
    lua_getfield(L, -2, "clock");
    lua_setfield(L, -2, "clock");
    lua_setglobal(L, "os");
    lua_pop(L, 1);

    lua_pushglobaltable(L);
    const int g = lua_gettop(L);
    for (const char* name : {"dofile", "loadfile", "print", "collectgarbage"}) {
        lua_pushnil(L);
        lua_setfield(L, g, name);
    }
    lua_pushcfunction(L, sandboxed_load);
    lua_setfield(L, g, "load");
    wrap(L, g, "setmetatable", guarded_setmetatable);

    lua_getfield(L, g, LUA_STRLIBNAME);
    const int s = lua_gettop(L);
    lua_pushnil(L);
    lua_setfield(L, s, "dump");
    wrap(L, s, "find", guarded_pattern, find_fn);
    wrap(L, s, "match", guarded_pattern, match_fn);
    wrap(L, s, "gmatch", guarded_pattern, gmatch_fn);
    wrap(L, s, "gsub", guarded_pattern, gsub_fn);
    wrap(L, s, "rep", guarded_rep);
    lua_getfield(L, g, LUA_TABLIBNAME);
    wrap(L, lua_gettop(L), "move", guarded_move);

    // `("x"):find` reaches the same (wrapped) string table; hide the metatable
    // so no plugin can swap its __index for everyone.
    lua_pushliteral(L, "");
    lua_getmetatable(L, -1);
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_settop(L, g - 1);
}

void push_sandbox_env(lua_State* L) {
    lua_createtable(L, 0, 32);
    const int env = lua_gettop(L);
    lua_pushglobaltable(L);
    const int g = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, g) != 0) {
        if (lua_rawequal(L, -1, g) != 0) {
            lua_pop(L, 1);
            continue;
        }
        if (lua_type(L, -1) == LUA_TTABLE) { // a library: shallow copy
            lua_createtable(L, 0, 32);
            lua_pushnil(L);
            while (lua_next(L, -3) != 0) {
                lua_pushvalue(L, -2);
                lua_insert(L, -2);
                lua_rawset(L, -4);
            }
            lua_remove(L, -2);
        }
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_rawset(L, env);
    }
    lua_pop(L, 1);
    lua_pushvalue(L, env);
    lua_setfield(L, env, LUA_GNAME);
}

} // namespace ulsp::plugin
