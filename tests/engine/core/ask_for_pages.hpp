// Whether this kernel can be asked for a page before it is read (Linux 5.14). A test of what
// becomes of a lost page asks this and not the code it tests: that one says "readable" where it
// cannot ask, and so it would where it was broken.
#ifndef ULSP_TESTS_ENGINE_CORE_ASK_FOR_PAGES_HPP
#define ULSP_TESTS_ENGINE_CORE_ASK_FOR_PAGES_HPP

#include <gtest/gtest.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>

namespace ulsp::test {

inline bool pages_can_be_asked_for() {
    constexpr int populate_read = 22; // MADV_POPULATE_READ, which older C libraries do not name
    const auto page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    void* const own = ::mmap(nullptr, page, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    EXPECT_NE(own, MAP_FAILED);
    const bool unknown = ::madvise(own, page, populate_read) != 0 && errno == EINVAL;
    ::munmap(own, page);
    return !unknown;
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_ASK_FOR_PAGES_HPP
