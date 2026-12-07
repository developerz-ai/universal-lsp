// One PUC Lua 5.4 interpreter: sandboxed standard library (sandbox.hpp),
// metered by a `Meter` (budget.hpp). Not thread-safe — the registry keeps one
// per worker thread (registry.hpp), never shares one.
//
// Every Lua API call that can allocate runs inside `lua_pcall`: Lua is built as
// C, so an unprotected error would longjmp across C++ frames or abort in the
// panic handler. Callbacks see only plain values in and out (`Value`).
#ifndef ULSP_ENGINE_PLUGIN_LUA_STATE_HPP
#define ULSP_ENGINE_PLUGIN_LUA_STATE_HPP

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/plugin/budget.hpp"
#include "engine/plugin/schema.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ulsp::plugin {

/// What crosses into and out of a callback. `monostate` is Lua's nil.
using Value =
    std::variant<std::monostate, bool, std::int64_t, double, std::string, std::vector<std::string>>;

/// plugin.lua run once: its table as data, plus where each of its functions
/// sits (`FunctionSlot::slot` indexes `callbacks`).
struct Chunk {
    Tree root;
    std::vector<CallbackPath> callbacks;
};

/// `lua_close`, owned once by the handle below (core/handles.hpp).
void close_lua(lua_State* state) noexcept;

class LuaState {
public:
    /// Throws `ConfigError` for a budget outside Lua's range, `BudgetExceeded`
    /// when the interpreter cannot start inside `budget.memory_bytes`.
    explicit LuaState(const Budget& budget = {});

    lua_State* get() const noexcept { return state_.get(); }

    const Meter& meter() const noexcept { return *meter_; }

    /// Compiles `source` as text (never bytecode), runs it in a fresh sandbox
    /// environment within `load_instructions`, and copies the returned table
    /// out. `origin` names the file in errors. Throws `PluginError` for a Lua
    /// error or an unrepresentable value, `BudgetExceeded` on overrun.
    Chunk load(std::string_view source, std::string_view origin);

    /// Runs `source` again in this state and pins the function at each of
    /// `paths` in the Lua registry; returns the refs in order. A path that no
    /// longer leads to a function throws `PluginError`: plugin.lua must build the
    /// same table on every run.
    std::vector<int> pin(std::string_view source, std::string_view origin,
                         std::span<const CallbackPath> paths);

    /// Calls a pinned function within `instructions`. Failure is a `Result`:
    /// `BudgetExceeded` on overrun (the caller treats it as "unknown"),
    /// `PluginError` for a Lua error or a result outside `Value`. `label` names
    /// the callback in the error ("lua: imports.resolvers[1].fn").
    core::Result<Value> call(int ref, std::span<const Value> args, std::string_view label);

private:
    std::unique_ptr<Meter> meter_; // declared first: outlives the state that allocates through it
    core::Handle<lua_State, close_lua> state_;
};

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_LUA_STATE_HPP
