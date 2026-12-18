// Walking the stack a signal interrupted. Async-signal-safe.
#ifndef ULSP_ENGINE_SRC_CRASH_UNWIND_HPP
#define ULSP_ENGINE_SRC_CRASH_UNWIND_HPP

#include "crash/record.hpp"

namespace ulsp::crash::detail {

/// The stack of the code `context` (a signal handler's third argument)
/// interrupted, into `out`. Call it from the handler itself, at any depth. Leaves
/// `context` as it was.
void unwind(void* context, const Module& module, Frames& out) noexcept;

} // namespace ulsp::crash::detail

#endif // ULSP_ENGINE_SRC_CRASH_UNWIND_HPP
