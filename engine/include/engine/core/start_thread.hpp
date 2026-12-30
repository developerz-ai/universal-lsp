// A thread, or an error that says which limit to raise.
#ifndef ULSP_ENGINE_CORE_START_THREAD_HPP
#define ULSP_ENGINE_CORE_START_THREAD_HPP

#include <system_error>
#include <thread>
#include <utility>

namespace ulsp::core {

namespace detail {

[[noreturn]] void no_thread(const std::system_error& refused);

} // namespace detail

/// A `std::jthread` of `body`. Throws IoError where the system gives this process no more: at a
/// container's `pids.max`, a service's `TasksMax`, `ulimit -u`.
template <class F>
std::jthread start_thread(F&& body) {
    try {
        return std::jthread(std::forward<F>(body));
    } catch (const std::system_error& refused) {
        detail::no_thread(refused);
    }
}

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_START_THREAD_HPP
