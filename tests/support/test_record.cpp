// Linked into every suite (tests/CMakeLists.txt, ulsp_add_test). Says, as it goes, which test of
// this process begins, and how each ended and what it cost, to the file ULSP_TEST_RECORD names:
//   begin <name>
//   end <name> passed|failed|skipped <seconds> <CPU seconds, or - on Windows>
//
// scripts/ctest.ts runs many tests in one process and reads it: a process that ends between a
// `begin` and its `end` died in that test, and one that says nothing for too long hangs in it.
// Without the variable, as by hand or under a plain ctest, a suite writes nothing.
//
// CPU is user + system, every thread, and the children reaped: a test's time is no bound on it,
// one that runs a pool on four threads for 3 s burns 12 s (issue #393). All that a process burned
// since the test before counts for the next one, so what a suite sets up for its tests is in the
// first of them and nothing goes unseen.
#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <sys/resource.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <utility>

namespace {

double cpu_seconds() {
#if defined(_WIN32)
    return 0; // No getrusage(RUSAGE_CHILDREN): a part of the CPU is not the CPU.
#else
    const auto of = [](int who) {
        rusage used{};
        if (::getrusage(who, &used) != 0) {
            std::perror("test_record: getrusage");
            std::abort();
        }
        const auto seconds = [](const timeval& t) {
            return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_usec) / 1e6;
        };
        return seconds(used.ru_utime) + seconds(used.ru_stime);
    };
    return of(RUSAGE_SELF) + of(RUSAGE_CHILDREN);
#endif
}

class Recorder : public testing::EmptyTestEventListener {
public:
    explicit Recorder(std::string path) : path_(std::move(path)) {}

private:
    void OnTestStart(const testing::TestInfo& test) override {
        write("begin " + name(test) + '\n');
    }

    void OnTestEnd(const testing::TestInfo& test) override {
        const auto now = std::chrono::steady_clock::now();
        const double cpu = cpu_seconds();
        const char* outcome = test.result()->Failed()    ? " failed "
                              : test.result()->Skipped() ? " skipped "
                                                         : " passed ";
        std::string line = "end " + name(test) + outcome +
                           std::to_string(std::chrono::duration<double>(now - ended_).count());
#if defined(_WIN32)
        line += " -\n";
#else
        line += ' ' + std::to_string(cpu - cpu_) + '\n';
#endif
        write(line);
        ended_ = now;
        cpu_ = cpu;
    }

    static std::string name(const testing::TestInfo& test) {
        return std::string(test.test_suite_name()) + '.' + test.name();
    }

    // Opened for each line: no descriptor for a test to count, close or hand to a child.
    void write(const std::string& line) const {
        std::ofstream out(path_, std::ios::app | std::ios::binary);
        out << line << std::flush;
        if (!out) {
            std::fprintf(stderr, "test_record: cannot write %s\n", path_.c_str());
            std::abort();
        }
    }

    std::string path_;
    std::chrono::steady_clock::time_point ended_ = std::chrono::steady_clock::now();
    double cpu_ = 0; // Of the process from its start.
};

const bool kRegistered = [] {
    const char* named = std::getenv("ULSP_TEST_RECORD");
    if (named == nullptr || *named == '\0') {
        return false;
    }
    std::string path = named;
    // This process's file: a program a test starts may be a suite too.
#if defined(_WIN32)
    ::_putenv_s("ULSP_TEST_RECORD", "");
#else
    ::unsetenv("ULSP_TEST_RECORD");
#endif
    // gtest owns what it is handed; the program's UnitTest outlives every test.
    testing::UnitTest::GetInstance()->listeners().Append(
        new Recorder(std::move(path))); // NOLINT(cppcoreguidelines-owning-memory)
    return true;
}();

} // namespace
