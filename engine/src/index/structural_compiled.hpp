// StructuralPattern's compiled query and how its matches are collected:
// shared by the pattern (structural.cpp) and the rules that filter its
// matches on the same tree (structural_rules.cpp). Not installed.
#ifndef ULSP_ENGINE_SRC_INDEX_STRUCTURAL_COMPILED_HPP
#define ULSP_ENGINE_SRC_INDEX_STRUCTURAL_COMPILED_HPP

#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/index/structural.hpp"

#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::indexer {

struct StructuralPattern::Compiled {
    std::unique_ptr<analysis::parse::CompiledQuery> query;
    std::uint32_t match = analysis::parse::kNoCapture;

    /// What `collect` keeps of a match's metavariables.
    enum class Bindings : std::uint8_t {
        none,   // a rule's: only where it matched matters
        ranges, // names and byte ranges; the text is copied later, if at all
        text,   // complete
    };

    /// The matches under `root`, a tree of `text`, in document order.
    std::vector<Match> collect(TSNode root, std::string_view text, std::size_t limit,
                               const std::stop_token& stop, Bindings bindings) const {
        std::vector<Match> out;
        std::vector<TSNode> nodes; // of `out`
        analysis::parse::RunOptions options;
        options.stop = stop;
        analysis::parse::run_query(
            *query, root, text, options, [&](const analysis::parse::Match& m) {
                if (out.size() >= limit) {
                    return;
                }
                Match found;
                for (const auto& c : m.captures) {
                    if (c.id == match) {
                        found.start_byte = ts_node_start_byte(c.node);
                        found.end_byte = ts_node_end_byte(c.node);
                        found.start_line = ts_node_start_point(c.node).row;
                        found.end_line = ts_node_end_point(c.node).row;
                        nodes.push_back(c.node);
                        continue;
                    }
                    if (bindings == Bindings::none) {
                        continue;
                    }
                    const std::string_view name = query->capture_name(c.id);
                    if (!name.starts_with('_') && name.find("__") == std::string_view::npos) {
                        found.bindings.push_back({std::string(name),
                                                  {},
                                                  ts_node_start_byte(c.node),
                                                  ts_node_end_byte(c.node)});
                    }
                }
                out.push_back(std::move(found));
            });
        if (nodes.size() == out.size()) { // always: the query captures its match
            set_depths(root, nodes, out, stop);
        }
        if (bindings == Bindings::text) {
            copy_text(out, text);
        }
        return out;
    }

    /// Fills each binding's text from its range; returns the bytes copied.
    static std::size_t copy_text(std::vector<Match>& matches, std::string_view text) {
        std::size_t copied = 0;
        for (Match& m : matches) {
            for (Binding& b : m.bindings) {
                b.text = b.start_byte >= b.end_byte || b.end_byte > text.size()
                             ? std::string{}
                             : std::string(text.substr(b.start_byte, b.end_byte - b.start_byte));
                copied += b.text.size();
            }
        }
        return copied;
    }

    /// Each match's depth, in one walk of the tree down to the last matched
    /// node — not a climb to the root per match, which is quadratic on deep
    /// nesting.
    static void set_depths(TSNode root, const std::vector<TSNode>& nodes, std::vector<Match>& out,
                           const std::stop_token& stop) {
        std::unordered_multimap<const void*, std::size_t> wanted;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            wanted.emplace(nodes[i].id, i);
        }
        std::size_t left = nodes.size();
        std::size_t visited = 0;
        std::uint32_t depth = 0;
        analysis::parse::TreeCursor cursor(root);
        while (left != 0) {
            constexpr std::size_t every = 4096;
            if (visited++ % every == 0 && stop.stop_requested()) {
                return;
            }
            const TSNode at = ts_tree_cursor_current_node(cursor.get());
            const auto [first, last] = wanted.equal_range(at.id);
            for (auto it = first; it != last; ++it) {
                if (ts_node_eq(nodes[it->second], at)) {
                    out[it->second].depth = depth;
                    --left;
                }
            }
            if (ts_tree_cursor_goto_first_child(cursor.get())) {
                ++depth;
                continue;
            }
            while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
                if (!ts_tree_cursor_goto_parent(cursor.get())) {
                    return;
                }
                --depth;
            }
        }
    }
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_STRUCTURAL_COMPILED_HPP
