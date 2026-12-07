#include "engine/plugin/budget.hpp"

#include <lua.hpp>

#include <cstdlib>

namespace ulsp::plugin {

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
    lua_sethook(state_, &Meter::on_count, LUA_MASKCOUNT, static_cast<int>(instructions));
}

void Meter::disarm() noexcept {
    lua_sethook(state_, nullptr, 0, 0);
}

void Meter::exhaust() noexcept {
    overrun_ = Overrun::instructions;
    // Sticky: every further instruction raises, so a `pcall` inside the
    // callback cannot swallow the overrun and keep going.
    lua_sethook(state_, &Meter::on_count, LUA_MASKCOUNT, 1);
}

void Meter::on_count(lua_State* state, lua_Debug* /*debug*/) {
    Meter* meter = *static_cast<Meter**>(lua_getextraspace(state));
    meter->exhaust();
    lua_pushliteral(state, "plugin budget exceeded");
    lua_error(state); // longjmps out; this frame holds nothing to destroy
}

} // namespace ulsp::plugin
