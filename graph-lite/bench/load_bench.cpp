// Warm-load benchmark for persistence format v2: build a 1M-node, 5M-edge
// graph, save it once, then time loads from the page cache. No timing assertions.
// Use --write-fixture parent-dir once and --load-image path with each build
// to compare loads of the very same file. Linux and macOS only for peak RSS.
#include "graph-lite.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

extern char** environ;

namespace {

constexpr uint64_t kNodes = 1000000;
constexpr uint64_t kEdges = 5000000;
constexpr int kRuns = 9;
constexpr uint64_t kSeed = 12345;

using Clock = std::chrono::steady_clock;
using GraphPtr = std::unique_ptr<graph_lite_graph, decltype(&graph_lite_graph_destroy)>;

int fail(const char* what, graph_lite_status status) {
    std::fprintf(stderr, "load_bench: %s: %s\n", what, graph_lite_status_string(status));
    return 1;
}

// mkdtemp creates the run's own directory with owner-only permissions.
std::string fresh_dir(const std::filesystem::path& parent) {
    std::string pattern = (parent / "graph_lite_load_bench_XXXXXX").string();
    if (::mkdtemp(pattern.data()) == nullptr)
        throw std::system_error(errno, std::generic_category(), "mkdtemp " + pattern);
    return pattern;
}

// Remove only the run's image and its empty directory. A directory replaced
// under the same name is never touched; nothing is removed recursively.
class Cleanup {
public:
    explicit Cleanup(const std::string& dir)
        : dir_(dir), fd_(::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)) {
        if (fd_ < 0)
            throw std::system_error(errno, std::generic_category(), "open " + dir);
        if (::fstat(fd_, &ours_) != 0) {
            const int error = errno;
            ::close(fd_);
            throw std::system_error(error, std::generic_category(), "stat " + dir);
        }
    }

    Cleanup(const Cleanup&) = delete;
    Cleanup& operator=(const Cleanup&) = delete;
    Cleanup(Cleanup&&) = delete;
    Cleanup& operator=(Cleanup&&) = delete;

    ~Cleanup() {
        if (!keep_)
            (void)::unlinkat(fd_, kImage, 0);
        ::close(fd_);
        if (keep_)
            return;

        struct stat by_name {};

        if (::lstat(dir_.c_str(), &by_name) == 0 && by_name.st_dev == ours_.st_dev &&
            by_name.st_ino == ours_.st_ino)
            (void)::rmdir(dir_.c_str());
    }

    void keep_image() noexcept { keep_ = true; }

    static constexpr const char* kImage = "load_bench.bin";

private:
    std::string dir_;
    int fd_;
    bool keep_ = false;

    struct stat ours_ {};
};

uint64_t peak_rss_bytes() {
#ifdef __linux__
    // Linux getrusage can carry the pre-exec high-water mark. VmHWM belongs
    // to the current address space, created for the load alone.
    std::ifstream status("/proc/self/status");
    for (std::string field; status >> field;) {
        if (field == "VmHWM:") {
            uint64_t kib = 0;
            std::string unit;
            if (status >> kib >> unit && unit == "kB" && kib <= UINT64_MAX / 1024)
                return kib * 1024;
            return 0;
        }
        status.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    }
    return 0;
#elif defined(__APPLE__)
    struct rusage usage {};

    if (::getrusage(RUSAGE_SELF, &usage) != 0 || usage.ru_maxrss <= 0)
        return 0;
    return static_cast<uint64_t>(usage.ru_maxrss); // macOS reports bytes
#else
    return 0; // no supported peak RSS source on this platform
#endif
}

// Time loads separately from the memory sample.
int measure_peak(const char* path) {
    graph_lite_graph* raw = nullptr;
    if (const auto s = graph_lite_load(path, &raw, nullptr); s != GRAPH_LITE_OK)
        return fail("load for peak RSS", s);
    const GraphPtr loaded(raw, graph_lite_graph_destroy);
    const uint64_t peak = peak_rss_bytes();
    if (peak == 0) {
        std::fputs("load_bench: peak RSS unavailable\n", stderr);
        return 1;
    }
    std::printf("load peak RSS: %" PRIu64 " bytes (fresh process, one warm load; includes resident "
                "pages of the file mapping, retained heap, transient scratch and runtime)\n",
                peak);
    return std::fflush(stdout) == EOF ? 1 : 0;
}

int write_fixture(const char* path) {
    graph_lite_graph* raw = nullptr;
    if (const auto s = graph_lite_graph_create(&raw); s != GRAPH_LITE_OK)
        return fail("create", s);
    const GraphPtr g(raw, graph_lite_graph_destroy);
    std::mt19937_64 rng(kSeed);
    std::vector<graph_lite_id> nodes(kNodes);
    for (auto& id : nodes)
        if (const auto s = graph_lite_add_node(g.get(), rng() % 16, &id); s != GRAPH_LITE_OK)
            return fail("add_node", s);
    for (uint64_t i = 0; i < kEdges; ++i) {
        graph_lite_id edge = 0;
        const auto s = graph_lite_add_edge(g.get(), nodes[rng() % kNodes], nodes[rng() % kNodes],
                                           rng() % 8, &edge);
        if (s != GRAPH_LITE_OK)
            return fail("add_edge", s);
    }
    if (const auto s = graph_lite_save(g.get(), path, nullptr); s != GRAPH_LITE_OK)
        return fail("save", s);
    return 0;
}

int measure_loads(char* executable, std::string path) {
    const auto size = std::filesystem::file_size(path);
    std::vector<double> ms;
    for (int run = 0; run <= kRuns; ++run) { // run 0 warms the page cache
        graph_lite_graph* loaded = nullptr;
        const auto start = Clock::now();
        const auto s = graph_lite_load(path.c_str(), &loaded, nullptr);
        const auto stop = Clock::now();
        if (s != GRAPH_LITE_OK)
            return fail("load", s);
        if (run == 0)
            std::printf("file: %ju bytes, %zu nodes, %zu edges\n", size,
                        graph_lite_node_count(loaded), graph_lite_edge_count(loaded));
        graph_lite_graph_destroy(loaded);
        if (run > 0)
            ms.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
    }
    std::sort(ms.begin(), ms.end());
    std::printf("warm load: min %.1f ms, median %.1f ms, max %.1f ms (%d runs)\n", ms.front(),
                ms[ms.size() / 2], ms.back(), kRuns);
    if (std::fflush(stdout) == EOF)
        return 1;
    char mode[] = "--load-peak";
    char* args[] = {executable, mode, path.data(), nullptr};
    pid_t child = -1;
    if (const int error = ::posix_spawnp(&child, executable, nullptr, nullptr, args, environ);
        error != 0)
        throw std::system_error(error, std::generic_category(), "spawn peak RSS process");
    int status = 0;
    pid_t waited = -1;
    do {
        waited = ::waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited < 0)
        throw std::system_error(errno, std::generic_category(), "wait for peak RSS process");
    if (WIFSIGNALED(status)) {
        std::fprintf(stderr, "load_bench: peak RSS process killed by signal %d\n",
                     WTERMSIG(status));
        return 1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::fprintf(stderr, "load_bench: peak RSS process failed (wait status %d)\n", status);
        return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view mode = argc > 1 ? argv[1] : "";
        if (argc == 3 && mode == "--load-peak")
            return measure_peak(argv[2]);
        if (argc == 3 && mode == "--load-image")
            return measure_loads(argv[0], argv[2]);
        const bool write_only = argc == 3 && mode == "--write-fixture";
        if (!write_only && (argc > 2 || mode.starts_with("--"))) {
            std::fputs("usage: graph_lite_load_bench [parent-dir | --write-fixture parent-dir | "
                       "--load-image path]\n",
                       stderr);
            return 2;
        }
        const auto parent = argc > 1 ? std::filesystem::path(argv[write_only ? 2 : 1])
                                     : std::filesystem::temp_directory_path();
        const std::string dir = fresh_dir(std::filesystem::absolute(parent));
        Cleanup cleanup(dir);
        const std::string path = dir + "/" + Cleanup::kImage;
        if (const int result = write_fixture(path.c_str()); result != 0)
            return result;
        if (write_only) {
            if (std::puts(path.c_str()) == EOF || std::fflush(stdout) == EOF)
                return 1;
            cleanup.keep_image();
            return 0;
        }
        return measure_loads(argv[0], path);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "load_bench: %s\n", error.what());
        return 1;
    }
}
