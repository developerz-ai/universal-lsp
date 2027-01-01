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
    const auto out = raw_field(n, name);
    return index_.wrapping_declarators() ? named_by(out) : out;
}

TSNode Generator::raw_field(TSNode n, const std::string& name) const {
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

std::vector<Declarator> Generator::side_by_side(TSNode n, const NodeRule& r) {
    std::vector<Declarator> out;
    const auto cut = r.name.find('/');
    if (cut == std::string::npos || index_.field_id(r.name.substr(0, cut)) == 0) {
        return out;
    }
    const auto first = std::string_view(r.name).substr(0, cut);
    const auto rest = std::string_view(r.name).substr(cut + 1);
    const auto is = [](TSNode c, const char* held, const std::string& key) {
        return !key.empty() && ((held != nullptr && held == key) || ts_node_type(c) == key);
    };
    each_child(n, [&](TSNode c, const char* held) {
        if (!ts_node_is_named(c)) {
            return;
        }
        if (held != nullptr && held == first) {
            out.push_back({.whole = c, .name = part(c, rest), .note = {}, .value = {}});
        } else if (!out.empty() && is(c, held, r.value)) {
            out.back().value = c;
        } else if (!out.empty() && is(c, held, r.annotation)) {
            out.back().note = c;
        }
    });
    if (out.size() < 2) {
        out.clear();
    }
    return out;
}

bool Generator::modified(TSNode m, const std::string& modifier) const {
    if (modifier.empty()) {
        return false;
    }
    const auto its_name = [&](TSNode c) { // a script's `static() { }`
        const auto* r = rule(m);
        return r != nullptr && ts_node_eq(c, raw_field(m, r->name));
    };
    for (const TSNode c : parse::children(m)) {
        if (ts_node_is_named(c) && rule(c) != nullptr) {
            continue; // PHP `function tag(): static`: a type
        }
        if (text(c) == modifier && !its_name(c)) {
            return true;
        }
        if (!ts_node_is_named(c)) {
            continue;
        }
        for (const TSNode token : parse::children(c)) {
            // A token, or a node holding only it (Swift's `property_modifier`).
            if (ts_node_named_child_count(token) == 0 && text(token) == modifier) {
                return true;
            }
        }
    }
    return false;
}

parse::TreeCursor& Generator::cursor() {
    if (!cursor_) {
        throw core::InvariantError("types::Generator::cursor", "no tree is being read",
                                   "call it from run(), which opens the cursor");
    }
    return *cursor_;
}

std::vector<Child> Generator::all(TSNode n) {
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
