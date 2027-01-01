#include "past_class.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

using parse::field;
using parse::type_of;
using Text = std::string_view;

bool is_comprehension(std::string_view type) {
    return type.ends_with("_comprehension") || type == "generator_expression";
}

/// Where the bodies of the classes start that have such code, sorted.
std::vector<std::uint32_t> bodies(const parse::LocalsIndex& locals, std::string_view source) {
    std::vector<std::uint32_t> out;
    const auto scopes = locals.scopes();
    const auto text = [&](std::uint32_t scope) { return source.substr(scopes[scope].begin); };
    const auto comprehends = [&](std::uint32_t scope) {
        const auto first = text(scope).substr(0, 1); // none of an empty body at the file's end
        return scope != 0 && !first.empty() && Text("[{(").find(first) != Text::npos;
    };
    for (std::uint32_t s = 1; s < scopes.size(); ++s) {
        if (!comprehends(s) && !text(s).starts_with("lambda")) {
            continue;
        }
        auto around = scopes[s].parent;
        while (around != 0 && !scopes[around].own &&
               ((!scopes[around].function && !comprehends(around)) ||
                locals.outside(around, scopes[s].begin))) {
            around = scopes[around].parent;
        }
        if (around != 0 && scopes[around].own) {
            out.push_back(scopes[around].begin);
        }
    }
    std::ranges::sort(out);
    const auto again = std::ranges::unique(out);
    out.erase(again.begin(), again.end());
    return out;
}

/// What the target of a `for` reads: `till` of `till.side, n`. A plain name is its own.
void read_by_target(TSNode target, std::vector<TSNode>& past) {
    std::vector<TSNode> open{target};
    while (!open.empty()) {
        const auto node = open.back();
        open.pop_back();
        const auto type = type_of(node);
        if (type == "attribute" || type == "subscript") {
            past.push_back(node);
        } else if (type == "pattern_list" || type.ends_with("_pattern")) {
            for (const TSNode part : parse::named_children(node)) {
                open.push_back(part);
            }
        }
    }
}

/// What of `node`, which is read in a class's body, is, last first: each to be looked through too.
void read_there(TSNode node, std::vector<TSNode>& open, std::vector<TSNode>& past) {
    const auto type = type_of(node);
    const bool function = type == "function_definition" || type == "lambda";
    if (is_comprehension(type)) {
        bool first = true;
        for (const TSNode part : parse::named_children(node)) {
            const bool enters = type_of(part) == "for_in_clause" && std::exchange(first, false);
            (enters ? open : past).push_back(enters ? field(part, "right") : part);
            if (enters) { // but for its target, which is filled once it is entered
                read_by_target(field(part, "left"), past);
            }
        }
        return;
    }
    const auto body = function || type == "class_definition" ? field(node, "body") : TSNode{};
    if (type == "lambda" && !ts_node_is_null(body)) {
        past.push_back(body);
    }
    const auto from = static_cast<std::ptrdiff_t>(open.size());
    for (const TSNode part : parse::named_children(node)) {
        if (ts_node_is_null(body) || !ts_node_eq(part, body)) {
            open.push_back(part);
        }
    }
    std::reverse(open.begin() + from, open.end());
}

} // namespace

std::vector<TSNode> past_class(TSNode root, const parse::LocalsIndex& locals,
                               std::string_view source) {
    std::vector<TSNode> past;
    const auto wanted = bodies(locals, source);
    std::vector<TSNode> around{wanted.empty() ? TSNode{} : root};
    std::vector<TSNode> open;
    while (!wanted.empty() && !around.empty()) {
        const auto node = around.back();
        around.pop_back();
        const auto next = std::ranges::lower_bound(wanted, ts_node_start_byte(node));
        if (next == wanted.end() || *next >= ts_node_end_byte(node)) {
            continue;
        }
        for (const TSNode part : parse::named_children(node)) {
            around.push_back(part);
        }
        if (type_of(node) == "class_definition" &&
            std::ranges::binary_search(wanted, ts_node_start_byte(field(node, "body")))) {
            open.push_back(field(node, "body"));
        }
        while (!open.empty()) {
            const auto part = open.back();
            open.pop_back();
            read_there(part, open, past);
        }
    }
    std::ranges::sort(past, {}, ts_node_start_byte);
    return past;
}

} // namespace ulsp::analysis::extract::detail
