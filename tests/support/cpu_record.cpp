// Linked into every suite (tests/CMakeLists.txt, ulsp_add_test): as the test
// program ends, the CPU it and the children it reaped used — user + system,
// every thread — is written where ULSP_TEST_CPU_DIR says, for the per-test
// budget (scripts/lib/ctest-cpu.ts). ctest sets the variable for each test;
// run by hand, a suite writes nothing.
//
// A test's wall time is no bound on its CPU: one that runs a pool on four
// threads for 3 s burns 12 s (issue #393). So the budget reads this, from the
// gate's own ctest run, instead.
//
// One record per gtest filter, overwritten by the next run of it:
//   <dir>/<fnv-1a of the filter>.json  {"filter": "...", "cpu": s, "at": ms since the epoch}
//
// Windows has no getrusage(RUSAGE_CHILDREN): nothing is recorded there, and the
// budget refuses to run rather than judge a test by a part of its CPU.
#if !defined(_WIN32)

#include <gtest/gtest.h>
#include <sys/resource.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

double seconds(const timeval& t) {
    return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_usec) / 1e6;
}

std::string hex_fnv1a(std::string_view text) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char c : text) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    }
    char out[17];
    std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(hash));
    return out;
}

std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        if (static_cast<unsigned char>(c) < 0x20) {
            char escaped[7];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", static_cast<unsigned>(c));
            out += escaped;
            continue;
        }
        out += c;
    }
    return out + "\"";
}

/// Says why on stderr and leaves no record: the budget then names the test
/// that has none, which is louder than a record of a part of its CPU.
void record() {
    const char* dir = std::getenv("ULSP_TEST_CPU_DIR");
    if (dir == nullptr || *dir == '\0') {
        return;
    }
    rusage self{};
    rusage children{};
    if (::getrusage(RUSAGE_SELF, &self) != 0 || ::getrusage(RUSAGE_CHILDREN, &children) != 0) {
        std::fprintf(stderr, "cpu_record: getrusage failed: %s; no CPU record written\n",
                     std::strerror(errno));
        return;
    }
    const double cpu = seconds(self.ru_utime) + seconds(self.ru_stime) +
                       seconds(children.ru_utime) + seconds(children.ru_stime);
    const std::string filter = GTEST_FLAG_GET(filter);
    const auto at = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    const auto path = std::filesystem::path(dir) / (hex_fnv1a(filter) + ".json");
    std::ofstream out(path, std::ios::trunc);
    out << "{\"filter\":" << json_string(filter) << ",\"cpu\":" << cpu << ",\"at\":" << at << "}\n";
    out.close();
    if (error || !out) {
        std::fprintf(stderr, "cpu_record: cannot write %s; no CPU record written\n",
                     path.string().c_str());
    }
}

class CpuRecorder : public testing::EmptyTestEventListener {
    void OnTestProgramEnd(const testing::UnitTest& /*unit*/) override { record(); }
};

// gtest owns what it is handed; the program's UnitTest outlives every test.
const bool kRegistered = [] {
    testing::UnitTest::GetInstance()->listeners().Append(
        new CpuRecorder); // NOLINT(cppcoreguidelines-owning-memory): gtest takes ownership
    return true;
}();

} // namespace

#endif
