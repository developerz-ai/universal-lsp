// A variable of this process's environment as a test sets it, put back after it.
#ifndef ULSP_TESTS_ENGINE_UPDATE_ENVIRONMENT_HPP
#define ULSP_TESTS_ENGINE_UPDATE_ENVIRONMENT_HPP

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <utility>

namespace ulsp::test {

class Variable {
public:
    /// "" is unset, to everything that reads one of ours.
    Variable(std::string name, const std::string& value) : name_(std::move(name)) {
        if (const char* before = std::getenv(name_.c_str())) { // NOLINT(concurrency-mt-unsafe)
            before_ = before;
        }
        set(value);
    }

    ~Variable() { set(before_); }

    Variable(const Variable&) = delete;
    Variable& operator=(const Variable&) = delete;
    Variable(Variable&&) = delete;
    Variable& operator=(Variable&&) = delete;

private:
    void set(const std::string& value) const {
#if defined(_WIN32)
        EXPECT_EQ(::_putenv_s(name_.c_str(), value.c_str()), 0);
#else
        EXPECT_EQ(::setenv(name_.c_str(), value.c_str(), 1), 0); // NOLINT(concurrency-mt-unsafe)
#endif
    }

    std::string name_;
    std::string before_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_UPDATE_ENVIRONMENT_HPP
