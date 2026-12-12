// Mapped snapshots share deletion on Windows while excluding content writers.
#include "graph-lite.h"

#include "model_test_support.h"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>
#include <windows.h>

TEST(GraphLitePersistenceWindows, LoadSharesDeleteWithAnotherHandle) {
    TempFile file("published.bin");
    GraphPtr graph = make_graph();
    const graph_lite_id node = add_node(graph.get(), 42);
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);

    HANDLE remover = CreateFileA(file.path.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(remover, INVALID_HANDLE_VALUE);
    graph_lite_graph* raw = nullptr;
    const auto status = graph_lite_load(file.path.c_str(), &raw, nullptr);
    EXPECT_TRUE(CloseHandle(remover));
    ASSERT_EQ(status, GRAPH_LITE_OK);
    GraphPtr loaded(raw);
    graph_lite_tag tag = 0;
    EXPECT_EQ(graph_lite_node_tag(loaded.get(), node, &tag), GRAPH_LITE_OK);
    EXPECT_EQ(tag, 42U);
}

TEST(GraphLitePersistenceWindows, LoadRefusesAHandleThatCanWriteTheMappedBytes) {
    TempFile file("writable.bin");
    GraphPtr graph = make_graph();
    add_node(graph.get(), 42);
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);

    HANDLE writer = CreateFileA(file.path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(writer, INVALID_HANDLE_VALUE);
    graph_lite_graph* raw = nullptr;
    const auto blocked = graph_lite_load(file.path.c_str(), &raw, nullptr);
    EXPECT_TRUE(CloseHandle(writer));
    EXPECT_EQ(blocked, GRAPH_LITE_ERR_IO);
    ASSERT_EQ(raw, nullptr);

    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    const GraphPtr loaded(raw);
}
