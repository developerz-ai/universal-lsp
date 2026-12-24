#include "engine/plugin/budget.hpp"

#include "engine/core/thread_time.hpp"

#include <lua.hpp>

#include <algorithm>
#include <cstdlib>

namespace ulsp::plugin {
namespace {

/// Instructions between two looks at the clock.
constexpr std::uint32_t clock_step = 1'000;

} // namespace

void* Meter::allocate(void* ud, void* block, std::size_t old_size, std::size_t new_size) noexcept {
    auto* meter = static_cast<Meter*>(ud);
    // For a fresh block Lua passes the object's type tag as old_size, not a size.
    const std::size_t old_bytes = block == nullptr ? 0 : old_size;
    if (new_size == 0) {
        std::free(block);
        meter->used_ -= old_bytes;
        return nullptr;
    }
    if (new_size > old_bytes && new_size - old_bytes > meter->budget_.memory_bytes - meter->used_) {
        if (meter->overrun_ == Overrun::none) {
            meter->overrun_ = Overrun::memory;
        }
        return nullptr; // Lua collects and retries, then raises LUA_ERRMEM; the old block stays
                        // valid.
    }
    void* moved = std::realloc(block, new_size);
    if (moved != nullptr) {
        meter->used_ = meter->used_ - old_bytes + new_size;
    }
    return moved;
}

void Meter::attach(lua_State* state) noexcept {
    state_ = state;
    *static_cast<Meter**>(lua_getextraspace(state)) = this; // LUA_EXTRASPACE: one pointer
}

void Meter::arm(std::uint32_t instructions) noexcept {
    overrun_ = Overrun::none;
    left_ = instructions;
    cpu_deadline_ = core::thread_cpu_time() + budget_.cpu_time;
    hook_after(std::min(left_, clock_step));
}

void Meter::disarm() noexcept {
    cpu_deadline_ = std::chrono::nanoseconds::max();
    lua_sethook(state_, nullptr, 0, 0);
}

void Meter::hook_after(std::uint32_t instructions) noexcept {
    if (counting_ != instructions || lua_gethook(state_) == nullptr) {
        counting_ = instructions;
        lua_sethook(state_, &Meter::on_count, LUA_MASKCOUNT, static_cast<int>(instructions));
    }
}

void Meter::exhaust(lua_State* state, Overrun why) {
    overrun_ = why;
    left_ = 0;
    // Sticky: every further instruction raises, so a `pcall` inside the
    // callback cannot swallow the overrun and keep going.
    hook_after(1);
    lua_pushliteral(state, "plugin budget exceeded");
    lua_error(state); // longjmps out; this frame holds nothing to destroy
    std::abort();     // lua_error does not return, which its declaration cannot say
}

void Meter::check_cpu_time(lua_State* state) {
    Meter* meter = *static_cast<Meter**>(lua_getextraspace(state));
    if (core::thread_cpu_time() > meter->cpu_deadline_) {
        meter->exhaust(state, Overrun::cpu_time);
    }
}

void Meter::on_count(lua_State* state, lua_Debug* /*debug*/) {
    Meter* meter = *static_cast<Meter**>(lua_getextraspace(state));
    if (meter->left_ <= meter->counting_) {
        const bool again = meter->overrun_ == Overrun::cpu_time;
        meter->exhaust(state, again ? Overrun::cpu_time : Overrun::instructions);
    }
    meter->left_ -= meter->counting_;
    check_cpu_time(state);
    meter->hook_after(std::min(meter->left_, clock_step));
}

} // namespace ulsp::plugin
