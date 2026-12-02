#include "graph-lite.h"

#include "model_test_support.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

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
