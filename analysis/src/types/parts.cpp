// What a rule's `name`, `value`, ... select in a node: a field, or, where the
// grammar gives none, a path of child types and tokens.
#include "analysis/parse/children.hpp"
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
    const auto id = index_.field_id(name);
    return id == 0 ? part(n, name) : ts_node_child_by_field_id(n, id);
}

TSNode Generator::part(TSNode n, std::string_view path) const {
    while (!path.empty() && !ts_node_is_null(n)) {
        const auto cut = std::min(path.find('/'), path.size());
        const auto step = path.substr(0, cut);
        path.remove_prefix(std::min(cut + 1, path.size()));
        if (const auto id = index_.field_id(step); id != 0) {
            n = ts_node_child_by_field_id(n, id);
            continue;
        }
        TSNode found{};
        bool next = false;
        for (const TSNode c : parse::children(n)) {
            const bool same = step == ts_node_type(c) || (step == "*" && ts_node_is_named(c));
            if (ts_node_is_named(c) && (same || next) && !ts_node_is_extra(c)) {
                found = c;
                break;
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
    each_child(n, [&](TSNode c, const char* held) {
        if (held != nullptr && held == name && ts_node_is_named(c)) {
            out.push_back(c);
        }
    });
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
    auto children = parse::named_children(n);
    out.reserve(children.size());
    if (children.size() < kWide) { // read by index: no cursor is opened
        for (const TSNode c : children) {
            if (!ts_node_is_extra(c)) {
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
