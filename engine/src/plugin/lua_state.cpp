#include "engine/plugin/lua_state.hpp"

#include "engine/plugin/sandbox.hpp"

#include <lua.hpp>

#include <algorithm>
#include <climits>
#include <utility>

namespace ulsp::plugin {
namespace {

constexpr int max_depth = 32;
constexpr std::size_t max_message = 512;
constexpr std::size_t max_arguments = 16;
/// What a plugin's values may take up once copied out of Lua, where a table or a
/// string used a thousand times is stored once and costs its memory budget once.
constexpr std::size_t max_unfolded_bytes = std::size_t{16} << 20U;

// ---- Protected trampolines: no C++ object with a destructor lives in these
// frames, because a Lua error longjmps straight through them.

struct ChunkRun {
    const char* source;
    std::size_t size;
    const char* name; // "@<origin>"
};

/// Leaves plugin.lua's returned table on the stack.
void run_chunk(lua_State* L, const ChunkRun& run) {
    if (luaL_loadbufferx(L, run.source, run.size, run.name, "t") != LUA_OK) {
        lua_error(L);
    }
    push_sandbox_env(L);
    lua_setupvalue(L, -2, 1);
    lua_call(L, 0, 1);
    if (lua_type(L, -1) != LUA_TTABLE) {
        luaL_error(L, "plugin.lua must return a table, got %s", luaL_typename(L, -1));
    }
}

int open_trampoline(lua_State* L) {
    open_sandbox(L);
    return 0;
}

int load_trampoline(lua_State* L) {
    run_chunk(L, *static_cast<const ChunkRun*>(lua_touserdata(L, 1)));
    return 1;
}

struct PinRun {
    ChunkRun chunk;
    const CallbackPath* paths;
    std::size_t count;
    int* refs;
};

int pin_trampoline(lua_State* L) {
    const auto& run = *static_cast<const PinRun*>(lua_touserdata(L, 1));
    run_chunk(L, run.chunk);
    const int root = lua_gettop(L);
    for (std::size_t i = 0; i < run.count; ++i) {
        lua_pushvalue(L, root);
        for (const PathKey& key : run.paths[i].keys) {
            if (lua_type(L, -1) != LUA_TTABLE) {
                lua_pushnil(L);
                break;
            }
            if (const auto* name = std::get_if<std::string>(&key)) {
                lua_pushlstring(L, name->data(), name->size());
                lua_rawget(L, -2);
            } else {
                lua_rawgeti(L, -1, std::get<std::int64_t>(key));
            }
            lua_remove(L, -2);
        }
        if (lua_type(L, -1) != LUA_TFUNCTION) {
            return luaL_error(L,
                              "%s is not a function when plugin.lua runs again; plugin.lua must "
                              "build the same table on every run",
                              run.paths[i].display.c_str());
        }
        run.refs[i] = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    return 0;
}

struct CallRun {
    int ref;
    const Value* args;
    std::size_t count;
};

void push_value(lua_State* L, const Value& value) {
    if (const auto* b = std::get_if<bool>(&value)) {
        lua_pushboolean(L, *b ? 1 : 0);
    } else if (const auto* i = std::get_if<std::int64_t>(&value)) {
        lua_pushinteger(L, *i);
    } else if (const auto* d = std::get_if<double>(&value)) {
        lua_pushnumber(L, *d);
    } else if (const auto* s = std::get_if<std::string>(&value)) {
        lua_pushlstring(L, s->data(), s->size());
    } else if (const auto* list = std::get_if<std::vector<std::string>>(&value)) {
        lua_createtable(L, static_cast<int>(std::min<std::size_t>(list->size(), INT_MAX)), 0);
        lua_Integer n = 0;
        for (const std::string& item : *list) {
            lua_pushlstring(L, item.data(), item.size());
            lua_rawseti(L, -2, ++n);
        }
    } else {
        lua_pushnil(L);
    }
}

int call_trampoline(lua_State* L) {
    const auto& run = *static_cast<const CallRun*>(lua_touserdata(L, 1));
    if (run.count > max_arguments) {
        return luaL_error(L, "a callback takes at most %d arguments",
                          static_cast<int>(max_arguments));
    }
    luaL_checkstack(L, static_cast<int>(run.count) + 2, "callback arguments");
    lua_rawgeti(L, LUA_REGISTRYINDEX, run.ref);
    for (std::size_t i = 0; i < run.count; ++i) {
        push_value(L, run.args[i]);
    }
    lua_call(L, static_cast<int>(run.count), 1);
    const int type = lua_type(L, -1);
    if (type == LUA_TTABLE) {
        const lua_Unsigned n = lua_rawlen(L, -1);
        lua_Unsigned keys = 0;
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            ++keys;
            lua_pop(L, 1);
        }
        std::size_t bytes = 0;
        for (lua_Unsigned i = 1; i <= n && keys == n; ++i) {
            if (lua_rawgeti(L, -1, static_cast<lua_Integer>(i)) != LUA_TSTRING) {
                keys = n + 1;
            }
            bytes += sizeof(std::string) + lua_rawlen(L, -1);
            lua_pop(L, 1);
            if (bytes > max_unfolded_bytes) {
                return luaL_error(L, "callback returned more than %d bytes of strings",
                                  static_cast<int>(max_unfolded_bytes));
            }
        }
        if (keys != n) {
            return luaL_error(L, "callback returned a table that is not a list of strings");
        }
    } else if (type != LUA_TNIL && type != LUA_TBOOLEAN && type != LUA_TNUMBER &&
               type != LUA_TSTRING) {
        return luaL_error(L,
                          "callback returned a %s; return nil, a boolean, a number, a string "
                          "or a list of strings",
                          lua_typename(L, type));
    }
    return 1;
}

// ---- Unprotected readers: they only read values already on the stack and
// never allocate inside Lua.

/// Restores the stack height on scope exit, whatever was thrown.
class StackGuard {
public:
    explicit StackGuard(lua_State* L) noexcept : L_(L), top_(lua_gettop(L)) {}

    ~StackGuard() { lua_settop(L_, top_); }

    StackGuard(const StackGuard&) = delete;
    StackGuard& operator=(const StackGuard&) = delete;
    StackGuard(StackGuard&&) = delete;
    StackGuard& operator=(StackGuard&&) = delete;

private:
    lua_State* L_;
    int top_;
};

std::string error_text(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TSTRING) {
        return std::string("(a ") + luaL_typename(L, index) + " was raised as the error)";
    }
    std::size_t len = 0;
    const char* text = lua_tolstring(L, index, &len);
    std::string out(text, std::min(len, max_message));
    if (len > max_message) {
        out += "...";
    }
    return out;
}

std::string display(const std::vector<PathKey>& path) {
    std::string out;
    for (const PathKey& key : path) {
        if (const auto* name = std::get_if<std::string>(&key)) {
            out += (out.empty() ? "" : ".") + *name;
        } else {
            out += "[" + std::to_string(std::get<std::int64_t>(key)) + "]";
        }
    }
    return out;
}

class TreeReader {
public:
    TreeReader(lua_State* L, std::string_view origin, std::vector<CallbackPath>& callbacks)
        : L_(L), origin_(origin), callbacks_(callbacks) {}

    Tree read(int index) {
        index = lua_absindex(L_, index);
        charge(sizeof(Tree));
        switch (lua_type(L_, index)) {
        case LUA_TBOOLEAN:
            return {lua_toboolean(L_, index) != 0};
        case LUA_TNUMBER:
            if (lua_isinteger(L_, index) != 0) {
                return {static_cast<std::int64_t>(lua_tointeger(L_, index))};
            }
            return {lua_tonumber(L_, index)};
        case LUA_TSTRING: {
            std::size_t len = 0;
            const char* text = lua_tolstring(L_, index, &len);
            charge(len);
            return {std::string(text, len)};
        }
        case LUA_TFUNCTION:
            callbacks_.push_back({.keys = path_, .display = display(path_)});
            return {FunctionSlot{static_cast<std::uint32_t>(callbacks_.size() - 1)}};
        case LUA_TTABLE:
            return {table(index)};
        default:
            fail(std::string("holds a ") + luaL_typename(L_, index) +
                     ", which plugin.lua cannot return",
                 "use strings, numbers, booleans, tables and functions only");
        }
    }

private:
    [[noreturn]] void fail(const std::string& problem, const std::string& fix) const {
        fail_at(origin_, path_.empty() ? "(root)" : display(path_), problem, fix);
    }

    void charge(std::size_t bytes) {
        bytes_ += bytes;
        if (bytes_ > max_unfolded_bytes) {
            fail("unfolds to more than " + std::to_string(max_unfolded_bytes) +
                     " bytes: a table or string used many times counts each time",
                 "return the rules themselves, without repeating a shared table");
        }
    }

    Table table(int index) {
        const void* identity = lua_topointer(L_, index);
        if (std::find(open_.begin(), open_.end(), identity) != open_.end()) {
            fail("refers back to a table that contains it", "build a tree, not a cycle");
        }
        if (static_cast<int>(open_.size()) >= max_depth || lua_checkstack(L_, 4) == 0) {
            fail("nests tables deeper than " + std::to_string(max_depth), "flatten the table");
        }
        open_.push_back(identity);
        Table out;
        std::vector<std::pair<std::string, Tree>> fields;
        std::int64_t count = 0;
        std::int64_t highest = 0;
        lua_pushnil(L_);
        while (lua_next(L_, index) != 0) {
            if (lua_type(L_, -2) == LUA_TSTRING) {
                std::size_t len = 0;
                const char* key = lua_tolstring(L_, -2, &len);
                charge(len);
                path_.emplace_back(std::string(key, len));
                fields.emplace_back(std::string(key, len), read(-1));
                path_.pop_back();
            } else if (lua_isinteger(L_, -2) != 0 && lua_tointeger(L_, -2) >= 1) {
                ++count;
                highest = std::max<std::int64_t>(highest, lua_tointeger(L_, -2));
            } else {
                lua_pop(L_, 1);
                fail("has a key that is neither a name nor a list position (1, 2, ...)",
                     "use string keys or a plain list");
            }
            lua_pop(L_, 1);
        }
        if (count != highest) {
            fail("is a list with holes (" + std::to_string(count) + " items, highest index " +
                     std::to_string(highest) + ")",
                 "number list items 1..n without gaps");
        }
        for (std::int64_t i = 1; i <= highest; ++i) {
            lua_rawgeti(L_, index, i);
            path_.emplace_back(i);
            out.items.push_back(read(-1));
            path_.pop_back();
            lua_pop(L_, 1);
        }
        std::sort(fields.begin(), fields.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& [key, value] : fields) {
            out.keys.push_back(std::move(key));
            out.values.push_back(std::move(value));
        }
        open_.pop_back();
        return out;
    }

    lua_State* L_;
    std::string_view origin_;
    std::vector<CallbackPath>& callbacks_;
    std::vector<PathKey> path_;
    std::vector<const void*> open_;
    std::size_t bytes_ = 0;
};

Value read_value(lua_State* L, int index) {
    switch (lua_type(L, index)) {
    case LUA_TBOOLEAN:
        return lua_toboolean(L, index) != 0;
    case LUA_TNUMBER:
        if (lua_isinteger(L, index) != 0) {
            return static_cast<std::int64_t>(lua_tointeger(L, index));
        }
        return lua_tonumber(L, index);
    case LUA_TSTRING: {
        std::size_t len = 0;
        const char* text = lua_tolstring(L, index, &len);
        return std::string(text, len);
    }
    case LUA_TTABLE: { // call_trampoline verified: a list of strings
        std::vector<std::string> list;
        const lua_Unsigned n = lua_rawlen(L, index);
        for (lua_Unsigned i = 1; i <= n; ++i) {
            lua_rawgeti(L, index, static_cast<lua_Integer>(i));
            std::size_t len = 0;
            const char* text = lua_tolstring(L, -1, &len);
            list.emplace_back(text, len);
            lua_pop(L, 1);
        }
        return list;
    }
    default:
        return std::monostate{};
    }
}

void check_budget(std::uint64_t value, std::string_view field) {
    if (value == 0 || value > INT_MAX) {
        throw core::ConfigError("plugin::LuaState",
                                "budget " + std::string(field) + " = " + std::to_string(value) +
                                    " is outside 1.." + std::to_string(INT_MAX),
                                "pick an instruction count Lua's count hook can hold");
    }
}

/// Which budget a failed run ran out of: the hook fired, or an allocation failed
/// for good (Lua already collected and retried). `none` for any other failure.
Overrun overrun(int status, const Meter& meter) {
    if (status != LUA_OK &&
        (meter.overrun() == Overrun::instructions || meter.overrun() == Overrun::cpu_time)) {
        return meter.overrun();
    }
    return status == LUA_ERRMEM ? Overrun::memory : Overrun::none;
}

std::string cpu_text(const Budget& budget) {
    return std::to_string(budget.cpu_time.count()) + " ms of CPU time";
}

} // namespace

void close_lua(lua_State* state) noexcept {
    lua_close(state);
}

LuaState::LuaState(const Budget& budget) : meter_(std::make_unique<Meter>(budget)) {
    check_budget(budget.instructions, "instructions");
    check_budget(budget.load_instructions, "load_instructions");
    state_.reset(lua_newstate(&Meter::allocate, meter_.get()));
    if (!state_) {
        throw core::BudgetExceeded("plugin::LuaState",
                                   "Lua cannot start within memory_bytes = " +
                                       std::to_string(budget.memory_bytes),
                                   "raise the plugin memory budget");
    }
    meter_->attach(state_.get());
    lua_State* L = state_.get();
    lua_pushcfunction(L, open_trampoline);
    if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
        const std::string why = error_text(L, -1);
        throw core::BudgetExceeded("plugin::LuaState", "opening the sandbox failed: " + why,
                                   "raise the plugin memory budget");
    }
}

Chunk LuaState::load(std::string_view source, std::string_view origin) {
    lua_State* L = state_.get();
    const StackGuard guard(L);
    const std::string name = "@" + std::string(origin);
    ChunkRun run{.source = source.data(), .size = source.size(), .name = name.c_str()};
    int status = LUA_OK;
    {
        const MeteredRun metered(*meter_, meter_->budget().load_instructions);
        lua_pushcfunction(L, load_trampoline);
        lua_pushlightuserdata(L, &run);
        status = lua_pcall(L, 1, 1, 0);
    }
    if (const Overrun what = overrun(status, *meter_); what != Overrun::none) {
        lua_gc(L, LUA_GCCOLLECT);
        throw core::BudgetExceeded(std::string(origin),
                                   "plugin.lua ran out of its load budget (" +
                                       (what == Overrun::instructions ? std::string("instructions")
                                        : what == Overrun::memory     ? std::string("memory")
                                                                  : cpu_text(meter_->budget())) +
                                       ")",
                                   "build the manifest with plain tables; do work in callbacks");
    }
    if (status != LUA_OK) {
        throw core::PluginError(std::string(origin), error_text(L, -1),
                                "fix the Lua error in plugin.lua");
    }
    Chunk chunk;
    chunk.root = TreeReader(L, origin, chunk.callbacks).read(-1);
    return chunk;
}

std::vector<int> LuaState::pin(std::string_view source, std::string_view origin,
                               std::span<const CallbackPath> paths) {
    lua_State* L = state_.get();
    const StackGuard guard(L);
    const std::string name = "@" + std::string(origin);
    std::vector<int> refs(paths.size(), LUA_NOREF);
    PinRun run{.chunk = {.source = source.data(), .size = source.size(), .name = name.c_str()},
               .paths = paths.data(),
               .count = paths.size(),
               .refs = refs.data()};
    int status = LUA_OK;
    {
        const MeteredRun metered(*meter_, meter_->budget().load_instructions);
        lua_pushcfunction(L, pin_trampoline);
        lua_pushlightuserdata(L, &run);
        status = lua_pcall(L, 1, 0, 0);
    }
    if (overrun(status, *meter_) != Overrun::none) {
        throw core::BudgetExceeded(std::string(origin),
                                   "plugin.lua ran out of budget while loading on a worker thread",
                                   "all plugins together must fit the per-thread memory budget");
    }
    if (status != LUA_OK) {
        throw core::PluginError(std::string(origin), error_text(L, -1),
                                "make plugin.lua deterministic: same table every run");
    }
    return refs;
}

core::Result<Value> LuaState::call(int ref, std::span<const Value> args, std::string_view label) {
    lua_State* L = state_.get();
    const StackGuard guard(L);
    CallRun run{.ref = ref, .args = args.data(), .count = args.size()};
    int status = LUA_OK;
    {
        const MeteredRun metered(*meter_, meter_->budget().instructions);
        lua_pushcfunction(L, call_trampoline);
        lua_pushlightuserdata(L, &run);
        status = lua_pcall(L, 1, 1, 0);
    }
    if (const Overrun what = overrun(status, *meter_); what != Overrun::none) {
        lua_gc(L, LUA_GCCOLLECT); // hand back what the runaway grabbed
        return core::fail(core::BudgetExceeded(
            std::string(label),
            what == Overrun::memory ? "callback exceeded the state's memory budget of " +
                                          std::to_string(meter_->budget().memory_bytes) + " bytes"
            : what == Overrun::cpu_time
                ? "callback exceeded its budget of " + cpu_text(meter_->budget())
                : "callback exceeded its budget of " +
                      std::to_string(meter_->budget().instructions) + " instructions",
            "the construct resolves to unknown; make the callback smaller or move the work "
            "into declarative rules"));
    }
    if (status != LUA_OK) {
        return core::fail(
            core::PluginError(std::string(label), error_text(L, -1),
                              "fix the callback; until then this resolves to unknown"));
    }
    return read_value(L, -1);
}

} // namespace ulsp::plugin
