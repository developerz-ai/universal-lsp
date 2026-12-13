// A umask of the test's own, so no suite depends on the machine's: 0022 on a CI
// runner, 0002 wherever each user has a private group (Debian, Ubuntu, Fedora).
#ifndef ULSP_TESTS_ENGINE_CORE_UMASK_HPP
#define ULSP_TESTS_ENGINE_CORE_UMASK_HPP

#include <gtest/gtest.h>

#if !defined(_WIN32)
#include "core/private_dir_parent.hpp"

#include <sys/stat.h>
#include <unistd.h>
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

/// Whether directories made under 0002 can be staged in here: the account files
/// show this process's group to be its user's alone. Not on macOS, nor on a
/// machine whose users share a primary group.
inline bool private_group() {
#if defined(_WIN32)
    return true;
#else
    return core::detail::is_private_group({}, ::geteuid(), ::getegid());
#endif
}

/// For suites that stage in directories they make with the umask. What is
/// refused, and that it is, does not depend on the machine:
/// private_dir_parent_test and InstallHomeTest.
class StagingUmaskTest : public UmaskTest {
protected:
    void SetUp() override {
        if (GetParam() == 0002U && !private_group()) {
            GTEST_SKIP()
                << "under umask 0002 this machine's directories are open to a shared group";
        }
    }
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
