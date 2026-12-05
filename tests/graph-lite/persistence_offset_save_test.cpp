#include "graph-lite.h"

#include "model_test_support.h"

#include <gtest/gtest.h>

#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(__linux__)
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
struct TempFile {
    TempFile() {
        std::string name = (std::filesystem::temp_directory_path() / "gl_offset_XXXXXX").string();
        char* dir = ::mkdtemp(name.data());
        if (!dir)
            throw std::runtime_error("cannot create test directory");
        directory = dir;
        path = (std::filesystem::path(directory) / "graph.bin").string();
    }

    ~TempFile() { std::filesystem::remove_all(directory); }

    std::string directory;
    std::string path;
};

std::vector<char> read_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
} // namespace

#if defined(__linux__)
const char* observed_destination = nullptr;
bool write_observed = false;
bool destination_absent_during_write = false;

extern "C" ssize_t write(int fd, const void* data, size_t size) {
    using Function = ssize_t (*)(int, const void*, size_t);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "write"));
    if (observed_destination) {
        struct stat info {};

        write_observed = true;
        destination_absent_during_write =
            ::lstat(observed_destination, &info) == -1 && errno == ENOENT;
        errno = EIO;
        return -1;
    }
    return real(fd, data, size);
}

// Simulate a staging name that collides with the destination basename. The
// sequence must skip it: creating the destination as a staging file would
// expose partial bytes and delete them if the write failed.
std::string alias_staging;
int alias_retries = 0;

extern "C" int mkdirat(int dir, const char* path, mode_t mode) {
    using Function = int (*)(int, const char*, mode_t);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "mkdirat"));
    const int result = real(dir, path, mode);
    if (result == 0 && std::getenv("GRAPH_LITE_TEST_STAGING_COLLISION") && alias_staging.empty())
        alias_staging = path;
    return result;
}

extern "C" int fstatat(int dir, const char* path, struct stat* info, int flags) {
    using Function = int (*)(int, const char*, struct stat*, int);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "fstatat"));
    if (std::getenv("GRAPH_LITE_TEST_STAGING_COLLISION") && !alias_staging.empty() &&
        std::strstr(path, "\xc2\xad") && alias_retries == 0) {
        ++alias_retries;
        return real(dir, alias_staging.c_str(), info, flags);
    }
    return real(dir, path, info, flags);
}

extern "C" int openat(int dir, const char* path, int flags, ...) {
    using Function = int (*)(int, const char*, int, ...);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "openat"));
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        mode = static_cast<mode_t>(va_arg(args, int));
        va_end(args);
    }
    return real(dir, path, flags, mode);
}

TEST(GraphLiteOffsetSave, CollisionStagingNameDoesNotCreateTheDestination) {
    TempFile file;
    const std::string staging = (std::filesystem::path(file.directory) /
                                 (".graph-\xc2\xadlite-" + std::to_string(::getpid()) + "-0"))
                                    .string();
    setenv("GRAPH_LITE_TEST_STAGING_COLLISION", "1", 1);

    struct Reset {
        ~Reset() { unsetenv("GRAPH_LITE_TEST_STAGING_COLLISION"); }
    } reset;

    GraphPtr graph = make_graph();
    add_node(graph.get(), 1);
    observed_destination = staging.c_str();
    const auto collision_result = graph_lite_save(graph.get(), staging.c_str(), nullptr);
    observed_destination = nullptr;
    ASSERT_EQ(collision_result, GRAPH_LITE_ERR_IO);
    EXPECT_EQ(alias_retries, 1);
    EXPECT_TRUE(write_observed);
    EXPECT_TRUE(destination_absent_during_write);
    EXPECT_FALSE(std::filesystem::exists(staging));
    const std::string variant = (std::filesystem::path(file.directory) /
                                 (".GRAPH-LITE-" + std::to_string(::getpid()) + "-0"))
                                    .string();
    EXPECT_EQ(graph_lite_save(graph.get(), variant.c_str(), nullptr), GRAPH_LITE_OK);
    EXPECT_TRUE(std::filesystem::exists(variant));

    observed_destination = file.path.c_str();
    const auto result = graph_lite_save(graph.get(), file.path.c_str(), nullptr);
    observed_destination = nullptr;
    EXPECT_EQ(result, GRAPH_LITE_ERR_IO);
    EXPECT_TRUE(write_observed);
    EXPECT_TRUE(destination_absent_during_write);
    EXPECT_FALSE(std::filesystem::exists(file.path));
}
#endif

TEST(GraphLiteOffsetSave, RejectsOversizedKeyAndStringOffsetsWithoutReplacingSnapshot) {
    TempFile file;
    GraphPtr original = make_graph();
    add_node(original.get(), 9);
    ASSERT_EQ(graph_lite_save(original.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto old_bytes = read_file(file.path);
    ASSERT_FALSE(old_bytes.empty());
    for (bool key_offset : {false, true}) {
        SCOPED_TRACE(key_offset);
        GraphPtr graph = make_graph();
        const auto node = add_node(graph.get(), 1);
        if (key_offset) {
            const std::string long_value(100, 'x');
            ASSERT_EQ(
                graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, node, "a", long_value.c_str()),
                GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_set_int(graph.get(), GRAPH_LITE_NODE, node, "b", 1),
                      GRAPH_LITE_OK);
        } else {
            const std::string long_key(80, 'k');
            ASSERT_EQ(graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, node, long_key.c_str(),
                                            "value"),
                      GRAPH_LITE_OK);
        }
        EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr),
                  GRAPH_LITE_ERR_OUT_OF_MEMORY);
        EXPECT_EQ(read_file(file.path), old_bytes);
        graph_lite_graph* loaded = nullptr;
        ASSERT_EQ(graph_lite_load(file.path.c_str(), &loaded, nullptr), GRAPH_LITE_OK);
        GraphPtr result(loaded);
    }
}
