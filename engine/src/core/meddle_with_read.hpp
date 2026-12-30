// For the tests of core/mapped_file.cpp and of who maps a file: somebody who saves it, or takes a
// part of it away, while it is read, without a race.
#ifndef ULSP_ENGINE_SRC_CORE_MEDDLE_WITH_READ_HPP
#define ULSP_ENGINE_SRC_CORE_MEDDLE_WITH_READ_HPP

#include <atomic>

namespace ulsp::core {

/// Called before each piece of a file is read, 1 MiB at most, and (POSIX) between the mapping of
/// a file and the first look at it. Null but in a test.
extern std::atomic<void (*)()> meddle_with_read;

} // namespace ulsp::core

#endif // ULSP_ENGINE_SRC_CORE_MEDDLE_WITH_READ_HPP
