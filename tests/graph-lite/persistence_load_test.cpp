#include "graph-lite.h"

#include "model_test_support.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#elif defined(__linux__) && !defined(__SANITIZE_ADDRESS__)
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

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

void make_sparse(const std::string& path, uint64_t size) {
#ifdef _WIN32
    HANDLE handle = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(handle, INVALID_HANDLE_VALUE);
    DWORD returned = 0;
    const BOOL ok =
        DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr);
    CloseHandle(handle);
    ASSERT_TRUE(ok);
#endif
    std::filesystem::resize_file(path, size);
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
        make_sparse(file.path, uint64_t{1} << 40);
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
    make_sparse(file.path, uint64_t{1} << 40);
    graph_lite_graph* raw = nullptr;
    uint64_t offset = 999;
    EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
    EXPECT_EQ(offset, 0u);
}

TEST(GraphLitePersistence, RejectsInvalidFixedHeaderBeforeBody) {
    TempFile file("invalid-header.bin");
    auto bytes = read_file(fixture_path());
    bytes.resize(64);
    constexpr uint64_t size = 128 * 1024 * 1024;
    for (size_t bad : {size_t{10}, size_t{11}, size_t{12}, size_t{13}, size_t{14}, size_t{15}}) {
        auto header = bytes;
        header[bad] = 0x80;
        for (unsigned i = 0; i < 8; ++i) {
            header[16 + i] = static_cast<unsigned char>(size >> (8 * i));
            header[56 + i] = static_cast<unsigned char>((size - 120) >> (8 * i));
            header[32 + i] = header[40 + i] = header[48 + i] = 0;
        }
        uint64_t hash = 14695981039346656037ULL;
        for (size_t i = 0; i < 24; ++i)
            hash = (hash ^ header[i]) * 1099511628211ULL;
        for (unsigned i = 0; i < 8; ++i)
            header[24 + i] = static_cast<unsigned char>(hash >> (8 * i));
        write_file(file.path, header);
        make_sparse(file.path, size);
        graph_lite_graph* raw = nullptr;
        uint64_t offset = 0;
        EXPECT_EQ(graph_lite_load(file.path.c_str(), &raw, &offset), GRAPH_LITE_ERR_CORRUPT);
        EXPECT_EQ(offset, bad < 12 ? 10u : bad);
        EXPECT_EQ(raw, nullptr);
    }
}

TEST(GraphLitePersistence, NonemptySectionChecksumReportsFooterByte) {
    TempFile file("checksum.bin");
    const auto original = read_file(fixture_path());
    ASSERT_GT(original.size(), 120u);
    for (size_t section = 0; section < 4; ++section) {
        for (size_t byte = 0; byte < 8; ++byte) {
            auto bytes = original;
            const size_t damaged = bytes.size() - 56 + 16 + 8 * section + byte;
            bytes[damaged] ^= 1;
            write_file(file.path, bytes);
            uint64_t offset = 0;
            graph_lite_graph* graph = nullptr;
            EXPECT_EQ(graph_lite_load(file.path.c_str(), &graph, &offset), GRAPH_LITE_ERR_CORRUPT);
            EXPECT_EQ(offset, damaged) << "section " << section << ", byte " << byte;
            EXPECT_EQ(graph, nullptr);
        }
    }
}

TEST(GraphLitePersistence, FileChecksumReportsFooterByte) {
    TempFile file("file-checksum.bin");
    const auto original = read_file(fixture_path());
    ASSERT_GT(original.size(), 120u);
    for (size_t byte = 0; byte < 8; ++byte) {
        auto bytes = original;
        const size_t damaged = bytes.size() - 8 + byte;
        bytes[damaged] ^= 1;
        write_file(file.path, bytes);
        uint64_t offset = 0;
        graph_lite_graph* graph = nullptr;
        EXPECT_EQ(graph_lite_load(file.path.c_str(), &graph, &offset), GRAPH_LITE_ERR_CORRUPT);
        EXPECT_EQ(offset, damaged) << "byte " << byte;
        EXPECT_EQ(graph, nullptr);
    }
}

#ifndef _WIN32
TEST(GraphLitePersistence, RejectsOversizedImageBeforeReplacement) {
    TempFile file("limit.bin");
    GraphPtr graph = make_graph();
    const auto node = add_node(graph.get(), 1);
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto before = read_file(file.path);
    const std::string value(256ULL * 1024 * 1024, 'x');
    ASSERT_EQ(graph_lite_set_string(graph.get(), GRAPH_LITE_NODE, node, "k", value.c_str()),
              GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr),
              GRAPH_LITE_ERR_OUT_OF_MEMORY);
    EXPECT_EQ(read_file(file.path), before);
}

TEST(GraphLitePersistence, EmptySectionChecksumReportsFooterByte) {
    TempFile file("empty.bin");
    graph_lite_graph* graph = nullptr;
    ASSERT_EQ(graph_lite_graph_create(&graph), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_save(graph, file.path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph_destroy(graph);
    const auto original = read_file(file.path);
    for (size_t section = 0; section < 4; ++section) {
        for (size_t byte = 0; byte < 8; ++byte) {
            auto bytes = original;
            const size_t damaged = bytes.size() - 56 + 16 + 8 * section + byte;
            bytes[damaged] ^= 1;
            write_file(file.path, bytes);
            uint64_t offset = 0;
            graph = nullptr;
            EXPECT_EQ(graph_lite_load(file.path.c_str(), &graph, &offset), GRAPH_LITE_ERR_CORRUPT);
            EXPECT_EQ(offset, damaged);
            EXPECT_EQ(graph, nullptr);
        }
    }
}
#endif

#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__)
TEST(GraphLitePersistence, RejectsOversizedConsistentSparseFileBeforeScanning) {
    TempFile file("oversized.bin");
    auto header = read_file(fixture_path());
    header.resize(64);
    constexpr uint64_t size = (uint64_t{1} << 40) + 120;
    for (unsigned i = 0; i < 8; ++i) {
        header[16 + i] = static_cast<unsigned char>(size >> (8 * i));
        header[32 + i] = static_cast<unsigned char>(((size - 120) / 16) >> (8 * i));
        header[40 + i] = header[48 + i] = header[56 + i] = 0;
    }
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < 24; ++i)
        hash = (hash ^ header[i]) * 1099511628211ULL;
    for (unsigned i = 0; i < 8; ++i)
        header[24 + i] = static_cast<unsigned char>(hash >> (8 * i));
    write_file(file.path, header);
    make_sparse(file.path, size);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        ::alarm(3);
        graph_lite_graph* graph = nullptr;
        uint64_t offset = 999;
        const auto status = graph_lite_load(file.path.c_str(), &graph, &offset);
        ::_exit(status == GRAPH_LITE_ERR_OUT_OF_MEMORY && graph == nullptr && offset == 16 ? 0 : 1);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST(GraphLitePersistence, RejectsCorruptBodyUnderMemoryLimit) {
    TempFile file("large-corrupt.bin");
    auto header = read_file(fixture_path());
    header.resize(64);
    constexpr uint64_t size = 64 * 1024 * 1024;
    for (unsigned i = 0; i < 8; ++i) {
        header[16 + i] = static_cast<unsigned char>(size >> (8 * i));
        header[56 + i] = static_cast<unsigned char>((size - 120) >> (8 * i));
        header[32 + i] = header[40 + i] = header[48 + i] = 0;
    }
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < 24; ++i)
        hash = (hash ^ header[i]) * 1099511628211ULL;
    for (unsigned i = 0; i < 8; ++i)
        header[24 + i] = static_cast<unsigned char>(hash >> (8 * i));
    write_file(file.path, header);
    make_sparse(file.path, size);
    std::vector<unsigned char> footer(56, 0);
    const uint64_t empty_hash = 14695981039346656037ULL;
    uint64_t pool_hash = empty_hash;
    for (uint64_t i = 0; i < size - 120; ++i)
        pool_hash *= 1099511628211ULL;
    for (size_t section = 0; section < 4; ++section) {
        const uint64_t digest = section == 3 ? pool_hash : empty_hash;
        for (unsigned i = 0; i < 8; ++i)
            footer[16 + section * 8 + i] = static_cast<unsigned char>(digest >> (8 * i));
    }
    uint64_t file_hash = empty_hash;
    for (const auto byte : header)
        file_hash = (file_hash ^ byte) * 1099511628211ULL;
    for (uint64_t i = 0; i < size - 120; ++i)
        file_hash *= 1099511628211ULL;
    for (size_t i = 0; i < 48; ++i)
        file_hash = (file_hash ^ footer[i]) * 1099511628211ULL;
    for (unsigned i = 0; i < 8; ++i)
        footer[48 + i] = static_cast<unsigned char>(file_hash >> (8 * i));
    {
        std::fstream stream(file.path, std::ios::binary | std::ios::in | std::ios::out);
        ASSERT_TRUE(stream.good());
        stream.seekp(static_cast<std::streamoff>(size - 56));
        stream.write(reinterpret_cast<const char*>(footer.data()),
                     static_cast<std::streamsize>(footer.size()));
        stream.seekp(64);
        stream.put('\x01');
        ASSERT_TRUE(stream.good());
    }
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        const rlimit limit{32 * 1024 * 1024, 32 * 1024 * 1024};
        if (::setrlimit(RLIMIT_AS, &limit) != 0)
            ::_exit(2);
        graph_lite_graph* graph = nullptr;
        uint64_t offset = 0;
        const auto result = graph_lite_load(file.path.c_str(), &graph, &offset);
        ::_exit(result == GRAPH_LITE_ERR_CORRUPT && offset == 64 && graph == nullptr ? 0 : 1);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
#endif
