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
bool inspect_staging = false;
std::string staging_name;

extern "C" int mkdirat(int dir, const char* path, mode_t mode) {
    using Function = int (*)(int, const char*, mode_t);
    static auto real = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "mkdirat"));
    if (inspect_staging)
        staging_name = path;
    return real(dir, path, mode);
}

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

TEST(GraphLiteOffsetSave, FailedWriteDoesNotCreateTheDestination) {
    TempFile file;
    GraphPtr graph = make_graph();
    add_node(graph.get(), 1);
    observed_destination = file.path.c_str();
    const auto result = graph_lite_save(graph.get(), file.path.c_str(), nullptr);
    observed_destination = nullptr;
    EXPECT_EQ(result, GRAPH_LITE_ERR_IO);
    EXPECT_TRUE(write_observed);
    EXPECT_TRUE(destination_absent_during_write);
    EXPECT_FALSE(std::filesystem::exists(file.path));
}

TEST(GraphLiteOffsetSave, StagingUsesAnUnambiguousShortName) {
    TempFile file;
    GraphPtr graph = make_graph();
    inspect_staging = true;
    const auto result = graph_lite_save(graph.get(), file.path.c_str(), nullptr);
    inspect_staging = false;
    ASSERT_EQ(result, GRAPH_LITE_OK);
    ASSERT_EQ(staging_name.size(), 8u);
    EXPECT_EQ(staging_name[0], 'G');
    EXPECT_EQ(staging_name.find_first_not_of("0123456789ABCDEF", 1), std::string::npos);
}

TEST(GraphLiteOffsetSave, RejectsReservedStagingDestinationsBeforeCreatingEntries) {
    TempFile file;
    GraphPtr graph = make_graph();
    for (const char* name :
         {".graph-lite-123-0", ".GRAPH-LITE-123-0", ".graph-\xc2\xadlite-123-0", "g123ABCD"}) {
        SCOPED_TRACE(name);
        const auto path = (std::filesystem::path(file.directory) / name).string();
        EXPECT_EQ(graph_lite_save(graph.get(), path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
        EXPECT_TRUE(std::filesystem::is_empty(file.directory));
    }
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
