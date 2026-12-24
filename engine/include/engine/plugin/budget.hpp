// What one Lua state may spend: VM instructions per callback (a count hook),
// the thread's CPU time per callback, and bytes for the whole state (a custom
// lua_Alloc). A runaway callback — an infinite loop, unbounded recursion, a
// gigabyte string — trips one of them and resolves to "unknown"; it never hangs
// a worker or grows the daemon (docs/spec.md §7, docs/plugins/authoring.md
// "Budgets").
//
// Instructions are what a plugin is held to: the count is the same on every
// machine. CPU time is the backstop for what the count cannot see, the work
// behind one instruction (`a .. b` and `a == b` on megabytes, a C function). It
// is the thread's own, so a busy or suspended machine does not spend it.
//
// An overrun of either is sticky until the next `arm`: the hook re-fires on
// every instruction, so Lua code cannot `pcall` its way past its own budget. A
// memory refusal is not: Lua retries a failed allocation after an emergency
// collection, so a refusal counts only when the run then fails — and a loop
// that keeps catching refusals runs into the instruction budget instead.
#ifndef ULSP_ENGINE_PLUGIN_BUDGET_HPP
#define ULSP_ENGINE_PLUGIN_BUDGET_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>

struct lua_State;
struct lua_Debug;

namespace ulsp::plugin {

struct Budget {
    /// VM instructions one callback invocation may execute.
    std::uint32_t instructions = 100'000;
    /// VM instructions a plugin.lua top level may execute while loading.
    std::uint32_t load_instructions = 10'000'000;
    /// CPU time of the thread one run may take, a callback's or a load's. Far above
    /// what the instructions cost, so that they decide wherever they can.
    std::chrono::milliseconds cpu_time{2000};
    /// Bytes the whole state may hold, every loaded plugin included.
    std::size_t memory_bytes = std::size_t{64} << 20U;
};

enum class Overrun : std::uint8_t { none, instructions, cpu_time, memory };

/// Accounting for one state. The allocator and the hook reach it through raw
/// pointers, so it never moves: `LuaState` holds it by `unique_ptr`.
class Meter {
public:
    explicit Meter(const Budget& budget) noexcept : budget_(budget) {}

    ~Meter() = default;
    Meter(const Meter&) = delete;
    Meter& operator=(const Meter&) = delete;
    Meter(Meter&&) = delete;
    Meter& operator=(Meter&&) = delete;

    /// The state's `lua_Alloc`; `ud` is the Meter. Refuses growth past the cap.
    static void* allocate(void* ud, void* block, std::size_t old_size,
                          std::size_t new_size) noexcept;

    /// Binds the state so the count hook can find this meter.
    void attach(lua_State* state) noexcept;

    /// Starts a metered run of at most `instructions`; clears the last overrun.
    void arm(std::uint32_t instructions) noexcept;

    /// Stops metering instructions. The memory cap stays on.
    void disarm() noexcept;

    /// Raises a Lua error once the run is out of CPU time. For a C function the hook
    /// cannot see into, before its work: only inside a protected call.
    static void check_cpu_time(lua_State* state);

    /// Since the last `arm`: `instructions` or `cpu_time` once the hook fired, else
    /// `memory` if any allocation was refused, else `none`.
    Overrun overrun() const noexcept { return overrun_; }

    std::size_t bytes_in_use() const noexcept { return used_; }

    const Budget& budget() const noexcept { return budget_; }

private:
    static void on_count(lua_State* state, lua_Debug* debug);
    [[noreturn]] void exhaust(lua_State* state, Overrun why);
    void hook_after(std::uint32_t instructions) noexcept;

    Budget budget_;
    std::size_t used_ = 0;
    std::uint32_t left_ = 0;     // instructions not yet handed to the hook
    std::uint32_t counting_ = 0; // instructions until the hook fires
    std::chrono::nanoseconds cpu_deadline_ = std::chrono::nanoseconds::max();
    Overrun overrun_ = Overrun::none;
    lua_State* state_ = nullptr;
};

/// Arms `meter` for one run; disarms on scope exit, whatever happened.
class MeteredRun {
public:
    MeteredRun(Meter& meter, std::uint32_t instructions) noexcept : meter_(meter) {
        meter_.arm(instructions);
    }

    ~MeteredRun() { meter_.disarm(); }

    MeteredRun(const MeteredRun&) = delete;
    MeteredRun& operator=(const MeteredRun&) = delete;
    MeteredRun(MeteredRun&&) = delete;
    MeteredRun& operator=(MeteredRun&&) = delete;

private:
    Meter& meter_;
};

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_BUDGET_HPP
