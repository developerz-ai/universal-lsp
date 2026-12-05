#include "graph-lite.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::vector<unsigned char> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write_file(const std::string& path, const std::vector<unsigned char>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(out.good());
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

std::string fixture_path() {
    return std::string(GRAPH_LITE_FIXTURE_DIR) + "/persistence_v1.bin";
}

struct TempFile {
    explicit TempFile(const char* name) {
        for (unsigned i = 0; i < 128; ++i) {
            auto candidate = std::filesystem::temp_directory_path() /
                             ("gl_sparse_" + std::to_string(std::random_device{}()));
            if (std::filesystem::create_directory(candidate)) {
                directory = candidate;
                break;
            }
        }
        if (directory.empty())
            throw std::runtime_error("cannot create test directory");
        path = (directory / name).string();
    }

    ~TempFile() { std::filesystem::remove_all(directory); }

    std::filesystem::path directory;
    std::string path;
};
} // namespace

TEST(GraphLitePersistence, RefusesSparseOversizedNewerFileBeforeReadingBody) {
    TempFile file("large-newer.bin");
    auto bytes = read_file(fixture_path());
    bytes.resize(64);
    for (int version : {2, 3}) {
        bytes[8] = static_cast<unsigned char>(version);
        write_file(file.path, bytes);
        std::filesystem::resize_file(file.path, uint64_t{1} << 40);
        graph_lite_graph* raw = reinterpret_cast<graph_lite_graph*>(1);
        uint64_t offset = 0;
        EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset),
                  GRAPH_LITE_ERR_VERSION_MISMATCH);
        EXPECT_EQ(raw, nullptr);
        EXPECT_EQ(offset, 8u);
    }
}

TEST(GraphLitePersistence, RejectsSparseZeroFileWithoutReadingBody) {
    TempFile file("sparse.bin");
    write_file(file.path, {});
    std::filesystem::resize_file(file.path, uint64_t{1} << 40);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 999;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(offset, 0u);
}
