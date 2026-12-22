#include "query_predicates.hpp"

#include "analysis/parse/locals.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <algorithm>
#include <regex>

namespace ulsp::analysis::parse::detail {
namespace {

bool text_test(const Predicate& p, std::string_view text) {
    switch (p.op) {
    case PredicateOp::eq:
    case PredicateOp::any_of:
        return p.literals.contains(text);
    case PredicateOp::not_eq_:
    case PredicateOp::not_any_of:
        return !p.literals.contains(text);
    case PredicateOp::match:
        return p.regex ? std::regex_search(text.begin(), text.end(), *p.regex)
                       : p.literals.contains(text);
    case PredicateOp::not_match:
        return p.regex ? !std::regex_search(text.begin(), text.end(), *p.regex)
                       : !p.literals.contains(text);
    default:
        return true;
    }
}

// Through the extraction's ParentCache: ts_node_parent walks from the root,
// along each level's children from the first, so a capture in each of a
// file's thousands of top-level declarations cost their square.
bool has_ancestor(TSNode node, const TextSet& types) {
    for (TSNode up = parent_of(node); !ts_node_is_null(up); up = parent_of(up)) {
        if (types.contains(std::string_view(ts_node_type(up)))) {
            return true;
        }
    }
    return false;
}

/// The first token of `node`'s last child: what tells a nesting apart where the
/// grammar names two in one type (Swift's `a[0]` and `a()` are both a
/// `call_expression`; `[` and `(` open their suffixes). Empty for a leaf.
std::string_view closing_part(TSNode node) {
    TreeCursor cursor(node);
    if (!ts_tree_cursor_goto_first_child(cursor.get())) {
        return {};
    }
    while (ts_tree_cursor_goto_next_sibling(cursor.get())) {
    }
    while (ts_tree_cursor_goto_first_child(cursor.get())) {
    }
    return ts_node_type(cursor.node());
}

/// Past only ancestors of type `through` that close as `node` does (`a[0][1]`
/// passes the outer `[1]`, `a[0]()` stops at the `()`), the next is one of `types`.
bool has_ancestor_through(TSNode node, std::string_view through, const TextSet& types) {
    const auto shape = closing_part(node);
    TSNode up = parent_of(node);
    while (!ts_node_is_null(up) && std::string_view(ts_node_type(up)) == through) {
        if (closing_part(up) != shape) {
            return false;
        }
        up = parent_of(up);
    }
    return !ts_node_is_null(up) && types.contains(std::string_view(ts_node_type(up)));
}

} // namespace

bool satisfies(const Predicate& p, std::span<const Capture> captures, std::string_view source,
               const LocalsIndex* locals) {
    if (p.op == PredicateOp::strip || p.op == PredicateOp::select_adjacent) {
        return true;
    }
    if (p.op == PredicateOp::is_local || p.op == PredicateOp::is_not_local) {
        // tree-sitter-tags semantics: tests the @name capture (every capture
        // when the pattern has none).
        const bool want_local = p.op == PredicateOp::is_local;
        for (const auto& c : captures) {
            if (p.capture != kNoCapture && c.id != p.capture) {
                continue;
            }
            const bool local = locals != nullptr && locals->is_local(c.node, source);
            if (local != want_local) {
                return false;
            }
        }
        return true;
    }
    if (p.op == PredicateOp::has_ancestor || p.op == PredicateOp::not_has_ancestor) {
        for (const auto& c : captures) {
            if (c.id == p.capture &&
                has_ancestor(c.node, p.literals) != (p.op == PredicateOp::has_ancestor)) {
                return false;
            }
        }
        return true;
    }
    if (p.op == PredicateOp::has_ancestor_through) {
        return std::ranges::all_of(captures, [&](const Capture& c) {
            return c.id != p.capture || has_ancestor_through(c.node, p.through, p.literals);
        });
    }
    for (const auto& c : captures) {
        if (c.id != p.capture) {
            continue;
        }
        const auto text = node_text(c.node, source);
        if (p.other_capture != kNoCapture) {
            const bool want_equal = p.op == PredicateOp::eq;
            for (const auto& o : captures) {
                if (o.id == p.other_capture && (node_text(o.node, source) == text) != want_equal) {
                    return false;
                }
            }
        } else if (!text_test(p, text)) {
            return false;
        }
    }
    return true;
}

void select_adjacent(const Predicate& p, std::vector<Capture>& captures) {
    const auto anchor = std::ranges::find(captures, p.other_capture, &Capture::id);
    if (anchor == captures.end()) {
        return;
    }
    std::uint32_t next_row = ts_node_start_point(anchor->node).row;
    bool detached = false; // everything before a gap is detached too
    for (std::size_t i = captures.size(); i-- > 0;) {
        if (captures[i].id != p.capture) {
            continue;
        }
        const auto end_row = ts_node_end_point(captures[i].node).row;
        detached = detached || end_row + 1 < next_row || end_row > next_row;
        next_row = ts_node_start_point(captures[i].node).row;
        if (detached) {
            captures[i].id = kNoCapture;
        }
    }
    std::erase_if(captures, [](const Capture& c) { return c.id == kNoCapture; });
}

} // namespace ulsp::analysis::parse::detail
