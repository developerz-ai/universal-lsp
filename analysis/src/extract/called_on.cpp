#include "called_on.hpp"

#include "analysis/extract/python_cls.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "text_scan.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using parse::type_of;

/// What else this file calls `staticmethod`, and what it makes one: `static` of `import
/// staticmethod as static` and of `static = staticmethod`, `go` of `go = staticmethod(go)`. In
/// order.
std::vector<std::string_view> static_names(std::string_view source) {
    constexpr std::string_view word = "staticmethod";
    std::vector<std::string_view> out;
    for (auto at = source.find(word); at != std::string_view::npos;
         at = source.find(word, at + word.size())) {
        const auto behind = static_cast<std::uint32_t>(at + word.size());
        const auto as = skip_fwd(source, behind, space);
        if (as > behind && ident_starting_at(source, as) == "as") {
            out.push_back(ident_starting_at(source, skip_fwd(source, as + 2, space)));
        }
        const auto begin = skip_back(source, static_cast<std::uint32_t>(at), // `builtins.`
                                     [](char c) { return ident(c) || c == '.'; });
        const auto equals = skip_back(source, begin, space);
        if (equals > 0 && source[equals - 1] == '=') {
            out.push_back(ident_ending_at(source, skip_back(source, equals - 1, space)));
        }
    }
    std::ranges::sort(out);
    return out;
}

/// `others` are static_names().
bool is_static(TSNode function, std::string_view source,
               const std::vector<std::string_view>& others) {
    const auto called = parse::node_text(parse::field(function, "name"), source);
    if (called == "__new__") {
        return false;
    }
    if (std::ranges::binary_search(others, called)) {
        return true;
    }
    const auto around = parse::parent_of(function);
    if (type_of(around) != "decorated_definition") {
        return false;
    }
    for (const TSNode each : parse::named_children(around)) {
        if (type_of(each) != "decorator") {
            continue;
        }
        // `@abc.abstractstaticmethod` as well; a comment behind it is in the decorator.
        auto name = parse::node_text(ts_node_named_child(each, 0), source);
        name = name.substr(name.rfind('.') + 1); // the whole where there is no dot
        if (name == "staticmethod" || name == "abstractstaticmethod" ||
            std::ranges::binary_search(others, name)) {
            return true;
        }
    }
    return false;
}

/// `cls` is the first of its list, and no `*cls`: not the first is any class that is handed on
/// (`contribute_to_class(self, cls, name)`).
bool first_of_its_list(const RawParam& cls) {
    for (const TSNode each : parse::named_children(cls.list)) {
        if (!ts_node_is_extra(each)) {
            return cls.keyword_shape && ts_node_start_byte(each) == ts_node_start_byte(cls.name);
        }
    }
    return false;
}

} // namespace

void find_called_on(std::span<RawParam> params, const parse::LocalsIndex& locals,
                    std::string_view source) {
    std::vector<RawParam*> named; // few files have one
    std::vector<std::uint32_t> declared;
    for (auto& each : params) {
        if (parse::node_text(each.name, source) == kCls) {
            named.push_back(&each);
            declared.push_back(ts_node_start_byte(each.name));
        }
    }
    if (named.empty()) {
        return;
    }
    std::ranges::sort(declared);
    std::vector<std::uint32_t> given; // where the name is given to something else
    for (const auto& each : locals.definitions()) {
        if (each.name == kCls && !std::ranges::binary_search(declared, each.position)) {
            given.push_back(each.position);
        }
    }
    std::ranges::sort(given);
    const auto others = static_names(source);
    for (auto* const cls : named) {
        const auto function = parse::parent_of(cls->list);
        const auto next = std::ranges::lower_bound(given, ts_node_start_byte(function));
        const bool again = next != given.end() && *next < ts_node_end_byte(function);
        cls->called_on = !again && type_of(function) == "function_definition" &&
                         first_of_its_list(*cls) && !is_static(function, source, others);
    }
}

} // namespace ulsp::analysis::extract::detail
