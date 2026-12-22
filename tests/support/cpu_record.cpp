// Linked into every suite (tests/CMakeLists.txt, ulsp_add_test): as the test
// program ends, the CPU it and the children it reaped used — user + system,
// every thread — is written for the per-test budget (scripts/lib/ctest-cpu.ts),
// under ULSP_TEST_CPU_DIR (ctest sets it for each test) in the directory of the
// run ULSP_TEST_CPU_RUN names (the gate's test step, scripts/ctest.ts, sets it).
// Without both, as by hand or a plain ctest, a suite writes nothing.
//
// A test's wall time is no bound on its CPU: one that runs a pool on four
// threads for 3 s burns 12 s (issue #393). So the budget reads this, from the
// gate's own ctest run, instead.
//
// One record per gtest filter, published whole (a temporary file, renamed), so a
// test killed while writing leaves none, never a part of one:
//   <dir>/<run>/<fnv-1a of the filter>.json  {"filter": "...", "cpu": s}
//
// Windows has no getrusage(RUSAGE_CHILDREN): nothing is recorded there, and the
// budget refuses to run rather than judge a test by a part of its CPU.
#if !defined(_WIN32)

#include <gtest/gtest.h>
#include <sys/resource.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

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

/// A run id is a path component: letters, digits and dashes (a UUID).
bool is_run_id(std::string_view run) {
    if (run.empty()) {
        return false;
    }
    for (const char c : run) {
        if (std::isalnum(static_cast<unsigned char>(c)) == 0 && c != '-') {
            return false;
        }
    }
    return true;
}

/// Says why on stderr and leaves no record: the budget then names the test
/// that has none, which is louder than a record of a part of its CPU.
void record() {
    const char* dir = std::getenv("ULSP_TEST_CPU_DIR");
    const char* run = std::getenv("ULSP_TEST_CPU_RUN");
    if (dir == nullptr || *dir == '\0' || run == nullptr || *run == '\0') {
        return;
    }
    if (!is_run_id(run)) {
        std::fprintf(stderr,
                     "cpu_record: ULSP_TEST_CPU_RUN='%s' is no run id; no CPU record written\n",
                     run);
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
    const auto into = std::filesystem::path(dir) / run;
    const auto path = into / (hex_fnv1a(filter) + ".json");
    auto temporary = path;
    temporary += ".tmp" + std::to_string(::getpid());
    std::error_code error;
    std::filesystem::create_directories(into, error);
    if (!error) {
        std::ofstream out(temporary, std::ios::trunc);
        out << "{\"filter\":" << json_string(filter) << ",\"cpu\":" << cpu << "}\n";
        out.close();
        if (out) {
            std::filesystem::rename(temporary, path, error);
        } else {
            error = std::make_error_code(std::errc::io_error);
        }
    }
    if (error) {
        std::filesystem::remove(temporary, error);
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
