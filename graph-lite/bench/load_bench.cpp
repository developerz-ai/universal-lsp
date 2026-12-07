// Warm-load benchmark for persistence format v2: build a 1M-node, 5M-edge
// graph, save it once, then time loads from the page cache — map, checksum
// every byte, structural checks, point the base arrays into the mapping.
// Prints measurements; asserts nothing about them.
//
// Build and run (release preset, RelWithDebInfo):
//   cmake --preset release && cmake --build --preset release --target graph_lite_load_bench
//   ./build/release/graph-lite/graph_lite_load_bench [parent-dir]
//
// The image goes in a fresh owner-only directory this run creates under
// parent-dir (default: the system temp directory), so no existing file is ever
// replaced or deleted. POSIX only, like the mkdtemp it relies on.
#include "graph-lite.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

constexpr uint64_t kNodes = 1000000;
constexpr uint64_t kEdges = 5000000;
constexpr int kRuns = 9;
constexpr uint64_t kSeed = 12345;

using Clock = std::chrono::steady_clock;

int fail(const char* what, graph_lite_status status) {
    std::fprintf(stderr, "load_bench: %s: %s\n", what, graph_lite_status_string(status));
    return 1;
}

// The run's own directory: mkdtemp creates it owner-only in one step, under a
// name nobody else holds, so no other user can have put anything in it.
std::string fresh_dir(const std::filesystem::path& parent) {
    std::string pattern = (parent / "graph_lite_load_bench_XXXXXX").string();
    if (::mkdtemp(pattern.data()) == nullptr)
        throw std::system_error(errno, std::generic_category(), "mkdtemp " + pattern);
    return pattern;
}

// Cleans up exactly what the run made, through a descriptor opened on the
// directory it created: the image (only this user can write in that
// directory, so any image there is this run's), then the directory if empty. A directory renamed or
// replaced under the same name meanwhile is never the one touched; nothing is removed recursively.
class Cleanup {
public:
    explicit Cleanup(const std::string& dir)
        : dir_(dir), fd_(::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)) {
        if (fd_ < 0 || ::fstat(fd_, &ours_) != 0)
            throw std::system_error(errno, std::generic_category(), "open " + dir);
    }

    Cleanup(const Cleanup&) = delete;
    Cleanup& operator=(const Cleanup&) = delete;
    Cleanup(Cleanup&&) = delete;
    Cleanup& operator=(Cleanup&&) = delete;

    ~Cleanup() {
        (void)::unlinkat(fd_, kImage, 0);
        ::close(fd_);

        // rmdir by name only while the name still is our directory; rmdir
        // itself refuses one that is not empty.
        struct stat by_name {};

        if (::lstat(dir_.c_str(), &by_name) == 0 && by_name.st_dev == ours_.st_dev &&
            by_name.st_ino == ours_.st_ino)
            (void)::rmdir(dir_.c_str());
    }

    static constexpr const char* kImage = "load_bench.bin";

private:
    std::string dir_;
    int fd_;

    struct stat ours_ {};
};

int run(int argc, char** argv) {
    const std::string dir = fresh_dir(argc > 1 ? std::filesystem::path(argv[1])
                                               : std::filesystem::temp_directory_path());
    Cleanup cleanup(dir);
    const std::string path = dir + "/" + Cleanup::kImage;
    graph_lite_graph* g = nullptr;
    if (const auto s = graph_lite_graph_create(&g); s != GRAPH_LITE_OK)
        return fail("create", s);
    std::mt19937_64 rng(kSeed);
    std::vector<graph_lite_id> nodes(kNodes);
    for (auto& id : nodes)
        if (const auto s = graph_lite_add_node(g, rng() % 16, &id); s != GRAPH_LITE_OK)
            return fail("add_node", s);
    for (uint64_t i = 0; i < kEdges; ++i) {
        graph_lite_id edge = 0;
        const auto s =
            graph_lite_add_edge(g, nodes[rng() % kNodes], nodes[rng() % kNodes], rng() % 8, &edge);
        if (s != GRAPH_LITE_OK)
            return fail("add_edge", s);
    }
    uint64_t size = 0;
    if (const auto s = graph_lite_save(g, path.c_str(), &size); s != GRAPH_LITE_OK)
        return fail("save", s);
    graph_lite_graph_destroy(g);

    std::vector<double> ms;
    for (int run = 0; run <= kRuns; ++run) { // run 0 warms the page cache
        graph_lite_graph* loaded = nullptr;
        const auto start = Clock::now();
        const auto s = graph_lite_load(path.c_str(), &loaded, nullptr);
        const auto stop = Clock::now();
        if (s != GRAPH_LITE_OK)
            return fail("load", s);
        graph_lite_graph_destroy(loaded);
        if (run > 0)
            ms.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
    }
    std::sort(ms.begin(), ms.end());
    std::printf("file: %" PRIu64 " bytes, %" PRIu64 " nodes, %" PRIu64 " edges\n", size, kNodes,
                kEdges);
    std::printf("warm load: min %.1f ms, median %.1f ms, max %.1f ms (%d runs)\n", ms.front(),
                ms[ms.size() / 2], ms.back(), kRuns);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) { // a filesystem failure: say which, and stop
        std::fprintf(stderr, "load_bench: %s\n", error.what());
        return 1;
    }
}
