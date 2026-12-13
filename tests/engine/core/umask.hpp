// A umask of the test's own, so no suite depends on the machine's: 0022 on a CI
// runner, 0002 wherever each user has a private group (Debian, Ubuntu, Fedora).
#ifndef ULSP_TESTS_ENGINE_CORE_UMASK_HPP
#define ULSP_TESTS_ENGINE_CORE_UMASK_HPP

#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace ulsp::test {

#if defined(_WIN32)
class UmaskScope {
public:
    explicit UmaskScope(unsigned /*mask*/) {}
};
#else
class UmaskScope {
public:
    explicit UmaskScope(unsigned mask) : previous_(::umask(static_cast<mode_t>(mask))) {}

    ~UmaskScope() { ::umask(previous_); }

    UmaskScope(const UmaskScope&) = delete;
    UmaskScope& operator=(const UmaskScope&) = delete;

private:
    mode_t previous_;
};
#endif

/// A suite whose every test runs under each umask of `umasks()`.
class UmaskTest : public ::testing::TestWithParam<unsigned> {
    UmaskScope umask_{GetParam()};
};

/// Named by value: `/2` runs under 0002, `/18` under 0022. Windows has no umask to vary.
inline auto umasks() {
#if defined(_WIN32)
    return ::testing::Values(0U);
#else
    return ::testing::Values(0002U, 0022U);
#endif
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_UMASK_HPP
