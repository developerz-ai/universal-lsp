#include "tree_reads.hpp"

#include <tree_sitter/api.h>

#include <cstdint>

namespace {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the wrappers count into it
ulsp::analysis::test::TreeReads g_reads;

} // namespace

namespace ulsp::analysis::test {

TreeReads tree_reads() noexcept {
    return g_reads;
}

void reset_tree_reads() noexcept {
    g_reads = {};
}

} // namespace ulsp::analysis::test

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp):
// the linker's names
extern "C" {
TSNode __real_ts_node_child(TSNode node, std::uint32_t index);
TSNode __real_ts_node_named_child(TSNode node, std::uint32_t index);
const char* __real_ts_node_field_name_for_child(TSNode node, std::uint32_t index);
const char* __real_ts_node_field_name_for_named_child(TSNode node, std::uint32_t index);
std::uint32_t __real_ts_node_start_byte(TSNode node);
TSNode __real_ts_node_child_by_field_id(TSNode node, TSFieldId field);
TSNode __real_ts_node_child_by_field_name(TSNode node, const char* name, std::uint32_t length);
TSNode __real_ts_node_parent(TSNode node);
TSNode __real_ts_node_next_sibling(TSNode node);
TSNode __real_ts_node_prev_sibling(TSNode node);
TSNode __real_ts_node_next_named_sibling(TSNode node);
TSNode __real_ts_node_prev_named_sibling(TSNode node);
TSNode __real_ts_node_descendant_for_byte_range(TSNode node, std::uint32_t begin,
                                                std::uint32_t end);
bool __real_ts_tree_cursor_goto_first_child(TSTreeCursor* cursor);
bool __real_ts_tree_cursor_goto_next_sibling(TSTreeCursor* cursor);

std::uint32_t __wrap_ts_node_start_byte(TSNode node) {
    ++g_reads.start_reads;
    return __real_ts_node_start_byte(node);
}

TSNode __wrap_ts_node_child(TSNode node, std::uint32_t index) {
    g_reads.index_steps += std::uint64_t{index} + 1;
    return __real_ts_node_child(node, index);
}

TSNode __wrap_ts_node_named_child(TSNode node, std::uint32_t index) {
    g_reads.index_steps += std::uint64_t{index} + 1;
    return __real_ts_node_named_child(node, index);
}

const char* __wrap_ts_node_field_name_for_child(TSNode node, std::uint32_t index) {
    g_reads.index_steps += std::uint64_t{index} + 1;
    return __real_ts_node_field_name_for_child(node, index);
}

const char* __wrap_ts_node_field_name_for_named_child(TSNode node, std::uint32_t index) {
    g_reads.index_steps += std::uint64_t{index} + 1;
    return __real_ts_node_field_name_for_named_child(node, index);
}

TSNode __wrap_ts_node_child_by_field_id(TSNode node, TSFieldId field) {
    g_reads.walk_steps += ts_node_child_count(node) + 1;
    return __real_ts_node_child_by_field_id(node, field);
}

TSNode __wrap_ts_node_child_by_field_name(TSNode node, const char* name, std::uint32_t length) {
    g_reads.walk_steps += ts_node_child_count(node) + 1;
    return __real_ts_node_child_by_field_name(node, name, length);
}
}

namespace {

/// A descent from `node` to the smallest node holding [begin, end) scans each
/// level's children from the first: charged every child it passes.
std::uint64_t descent_cost(TSNode node, std::uint32_t begin, std::uint32_t end) {
    std::uint64_t cost = 1;
    TSTreeCursor cursor = ts_tree_cursor_new(node);
    bool inside = true;
    while (inside && __real_ts_tree_cursor_goto_first_child(&cursor)) {
        inside = false;
        do {
            ++cost;
            const TSNode child = ts_tree_cursor_current_node(&cursor);
            inside = __real_ts_node_start_byte(child) <= begin && end <= ts_node_end_byte(child);
        } while (!inside && __real_ts_tree_cursor_goto_next_sibling(&cursor));
    }
    ts_tree_cursor_delete(&cursor);
    return cost;
}

/// tree-sitter finds a node's parent by that descent from the root, and a sibling by
/// finding the parent first: the width of every level above the node, not of its own.
std::uint64_t parent_cost(TSNode node) {
    return descent_cost(ts_tree_root_node(node.tree), __real_ts_node_start_byte(node),
                        ts_node_end_byte(node));
}

} // namespace

extern "C" {
TSNode __wrap_ts_node_parent(TSNode node) {
    g_reads.walk_steps += parent_cost(node);
    return __real_ts_node_parent(node);
}

TSNode __wrap_ts_node_next_sibling(TSNode node) {
    g_reads.walk_steps += parent_cost(node);
    return __real_ts_node_next_sibling(node);
}

TSNode __wrap_ts_node_prev_sibling(TSNode node) {
    g_reads.walk_steps += parent_cost(node);
    return __real_ts_node_prev_sibling(node);
}

TSNode __wrap_ts_node_next_named_sibling(TSNode node) {
    g_reads.walk_steps += parent_cost(node);
    return __real_ts_node_next_named_sibling(node);
}

TSNode __wrap_ts_node_prev_named_sibling(TSNode node) {
    g_reads.walk_steps += parent_cost(node);
    return __real_ts_node_prev_named_sibling(node);
}

TSNode __wrap_ts_node_descendant_for_byte_range(TSNode node, std::uint32_t begin,
                                                std::uint32_t end) {
    g_reads.walk_steps += descent_cost(node, begin, end);
    return __real_ts_node_descendant_for_byte_range(node, begin, end);
}

bool __wrap_ts_tree_cursor_goto_first_child(TSTreeCursor* cursor) {
    ++g_reads.walk_steps;
    return __real_ts_tree_cursor_goto_first_child(cursor);
}

bool __wrap_ts_tree_cursor_goto_next_sibling(TSTreeCursor* cursor) {
    ++g_reads.walk_steps;
    return __real_ts_tree_cursor_goto_next_sibling(cursor);
}
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
