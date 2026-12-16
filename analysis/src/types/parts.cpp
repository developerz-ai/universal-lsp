// What a rule's `name`, `value`, ... select in a node: a field, or, where the
// grammar gives none, a path of child types and tokens.
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

std::string_view Generator::text(TSNode n) const {
    if (ts_node_is_null(n)) {
        return {}; // an absent field: no text
    }
    const auto b = ts_node_start_byte(n);
    const auto e = ts_node_end_byte(n);
    return b <= e && e <= source_.size() ? source_.substr(b, e - b) : std::string_view{};
}

TSNode Generator::field(TSNode n, const std::string& name) const {
    if (name.empty() || ts_node_is_null(n)) {
        return TSNode{};
    }
    const auto id = fields_.find(std::string_view(name));
    return id == fields_.end() ? part(n, name) : ts_node_child_by_field_id(n, id->second);
}

TSNode Generator::part(TSNode n, std::string_view path) const {
    while (!path.empty() && !ts_node_is_null(n)) {
        const auto cut = std::min(path.find('/'), path.size());
        const auto step = path.substr(0, cut);
        path.remove_prefix(std::min(cut + 1, path.size()));
        if (const auto id = fields_.find(step); id != fields_.end()) {
            n = ts_node_child_by_field_id(n, id->second);
            continue;
        }
        const auto count = ts_node_child_count(n);
        TSNode found{};
        bool next = false;
        for (std::uint32_t i = 0; i < count && ts_node_is_null(found); ++i) {
            const auto c = ts_node_child(n, i);
            const bool same = step == ts_node_type(c) || (step == "*" && ts_node_is_named(c));
            if (ts_node_is_named(c) && (same || next) && !ts_node_is_extra(c)) {
                found = c;
            }
            next = next || (same && !ts_node_is_named(c));
        }
        n = found;
    }
    return n;
}

std::vector<TSNode> Generator::fields(TSNode n, const std::string& name) {
    std::vector<TSNode> out;
    if (name.empty() || ts_node_is_null(n)) {
        return out;
    }
    for (const auto& c : all(n)) {
        if (c.field != nullptr && c.field == name && ts_node_is_named(c.node)) {
            out.push_back(c.node);
        }
    }
    return out;
}

parse::TreeCursor& Generator::cursor() {
    if (!cursor_) {
        throw core::InvariantError("types::Generator::cursor", "no tree is being read",
                                   "call it from run(), which opens the cursor");
    }
    return *cursor_;
}

std::vector<Generator::Child> Generator::all(TSNode n) {
    std::vector<Child> out;
    if (ts_node_is_null(n)) {
        return out;
    }
    out.reserve(ts_node_child_count(n));
    auto& here = cursor();
    auto* at = here.get();
    ts_tree_cursor_reset(at, n);
    for (bool more = ts_tree_cursor_goto_first_child(at); more;
         more = ts_tree_cursor_goto_next_sibling(at)) {
        out.push_back({.node = here.node(), .field = ts_tree_cursor_current_field_name(at)});
    }
    return out;
}

std::vector<TSNode> Generator::named(TSNode n) {
    std::vector<TSNode> out;
    if (ts_node_is_null(n)) {
        return out;
    }
    const auto count = ts_node_named_child_count(n);
    out.reserve(count);
    // ts_node_named_child counts from the first child every time: a wide node
    // is read with a cursor, which steps from one sibling to the next. Opening
    // it costs more than the few short walks of a node narrower than this.
    constexpr std::uint32_t kWide = 6;
    if (count < kWide) {
        for (std::uint32_t i = 0; i < count; ++i) {
            if (const auto c = ts_node_named_child(n, i); !ts_node_is_extra(c)) {
                out.push_back(c);
            }
        }
        return out;
    }
    auto& here = cursor();
    auto* at = here.get();
    ts_tree_cursor_reset(at, n);
    for (bool more = ts_tree_cursor_goto_first_child(at); more;
         more = ts_tree_cursor_goto_next_sibling(at)) {
        if (const auto c = here.node(); ts_node_is_named(c) && !ts_node_is_extra(c)) {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace ulsp::analysis::types::detail
