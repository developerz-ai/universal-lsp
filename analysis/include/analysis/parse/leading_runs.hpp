// A pattern that opens with a repeated sibling — tags.scm's doc comments,
// `((comment)* @doc . (function_declaration ...) ...)` — costs tree-sitter
// time quadratic in the length of a run of those siblings: every in-progress
// match holds the whole run as its captures, and each node entered copies and
// compares those lists. 8 000 comment lines in one file took seconds.
//
// Such a pattern is compiled without its leading run: `@doc` moves onto the
// node the run stands before, and the run is read off the tree instead: the
// children of that node's parent, once per parent. A match is the same as
// tree-sitter's: the longest run of named `(comment)` siblings directly before
// that node (anonymous siblings between them do not break it), in order.
#ifndef ULSP_ANALYSIS_PARSE_LEADING_RUNS_HPP
#define ULSP_ANALYSIS_PARSE_LEADING_RUNS_HPP

#include "analysis/parse/ts_handles.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ulsp::analysis::parse {

struct Capture;

struct LeadingRun {
    std::size_t pattern_start = 0; // the byte the pattern starts at in the query's text
    std::string node_type;         // `comment` of `(comment)* @doc .`
    std::string capture;           // `doc`
};

struct LiftedQuery {
    /// The query without the leading runs, as long as the query was: every
    /// pattern starts at the byte it started at.
    std::string text;
    std::vector<LeadingRun> runs; // in the order of their patterns
};

/// Rewrites each top-level `((type)* @capture . NODE ...)` of `query` to
/// `(NODE @capture ...)`. A pattern not of exactly that shape is left as it is:
/// slower, never wrong. So is text this does not read as a sequence of patterns.
LiftedQuery lift_leading_runs(std::string_view query);

/// The runs before nodes of one tree. A node's parent comes from
/// parse::parent_of: a step or two under the ParentCache extraction keeps,
/// a walk from the root without one.
class LeadingRunIndex {
public:
    /// A run is any sequence of named siblings whose type is one of `types`.
    explicit LeadingRunIndex(std::span<const std::string> types) : types_(types) {}

    /// The longest run of named `type` siblings directly before `node`, in
    /// document order; empty when there is none.
    std::span<const TSNode> before(TSNode node, std::string_view type);

    /// In a match of a lifted pattern `capture` is on the node the run stands
    /// before: puts the run there instead, first, as tree-sitter would have.
    void put(std::uint32_t capture, std::string_view type, std::vector<Capture>& captures);

private:
    struct Key {
        const void* id;
        std::uint32_t start;

        bool operator==(const Key&) const = default;
    };

    struct KeyHash {
        std::size_t operator()(const Key& k) const noexcept {
            return std::hash<const void*>{}(k.id) ^ (std::size_t{k.start} * 0x9e3779b97f4a7c15U);
        }
    };

    struct Range {
        std::uint32_t begin;
        std::uint32_t end;
    };

    static Key key(TSNode node) { return {node.id, ts_node_start_byte(node)}; }

    /// Every run among `parent`'s children, by the node after it.
    void read_children(TSNode parent);

    std::span<const std::string> types_;
    std::vector<TSNode> nodes_; // every run, one after another
    std::unordered_map<Key, Range, KeyHash> runs_;
    std::unordered_set<Key, KeyHash> parents_read_;
    std::vector<TSNode> open_; // the run being read
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LEADING_RUNS_HPP
