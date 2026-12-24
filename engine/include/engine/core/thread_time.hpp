// Processor time of the calling thread: what a budget is measured in, so that a
// loaded machine takes nothing from it.
#ifndef ULSP_ENGINE_CORE_THREAD_TIME_HPP
#define ULSP_ENGINE_CORE_THREAD_TIME_HPP

#include <chrono>

namespace ulsp::core {

std::chrono::nanoseconds thread_cpu_time() noexcept;

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_THREAD_TIME_HPP
