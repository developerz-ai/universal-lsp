// For the tests of core/mapped_file.cpp: somebody who saves a file while it is read, without a
// race.
#ifndef ULSP_ENGINE_SRC_CORE_MEDDLE_WITH_READ_HPP
#define ULSP_ENGINE_SRC_CORE_MEDDLE_WITH_READ_HPP

#include <atomic>

namespace ulsp::core {

/// Called before each piece of a file is read, 1 MiB at most. Null but in a test.
extern std::atomic<void (*)()> meddle_with_read;

} // namespace ulsp::core

#endif // ULSP_ENGINE_SRC_CORE_MEDDLE_WITH_READ_HPP
