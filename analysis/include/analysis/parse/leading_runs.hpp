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
/// slower, never wrong. So is text this does not read as a sequence of patterns,
/// a `type` that is not a plain named node of `language` (unknown, `_`, a
/// supertype), and a `@capture` the rest of the pattern puts on a node too.
LiftedQuery lift_leading_runs(std::string_view query, const TSLanguage* language);

/// The runs before nodes of the subtree a query runs on. A node's parent comes
/// from parse::parent_of: a step or two under the ParentCache extraction keeps,
/// a walk from the root without one.
class LeadingRunIndex {
public:
    /// `root` is the node the query runs on: its own siblings are not in reach.
    explicit LeadingRunIndex(TSNode root) : root_(root) {}

    /// The longest run of named `type` siblings directly before `node`, in
    /// document order; empty when there is none, or `node` is the root.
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

    struct Place {
        std::uint32_t begin; // the parent's first named child in nodes_
        std::uint32_t at;    // this one
    };

    static Key key(TSNode node) { return {node.id, ts_node_start_byte(node)}; }

    /// `parent`'s named children, each by its place among them.
    void read_children(TSNode parent);

    TSNode root_;
    std::vector<TSNode> nodes_; // the named children of every parent read, one after another
    std::unordered_map<Key, Place, KeyHash> places_;
    std::unordered_set<Key, KeyHash> parents_read_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LEADING_RUNS_HPP
