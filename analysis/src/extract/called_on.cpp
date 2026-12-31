#include "called_on.hpp"

#include "analysis/extract/python_cls.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using parse::type_of;

bool is_static(TSNode function, std::string_view source) {
    if (parse::node_text(parse::field(function, "name"), source) == "__new__") {
        return false;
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
        if (name == "staticmethod" || name == "abstractstaticmethod") {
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
    for (auto* const cls : named) {
        const auto function = parse::parent_of(cls->list);
        const auto next = std::ranges::lower_bound(given, ts_node_start_byte(function));
        const bool again = next != given.end() && *next < ts_node_end_byte(function);
        cls->called_on = !again && type_of(function) == "function_definition" &&
                         first_of_its_list(*cls) && !is_static(function, source);
    }
}

} // namespace ulsp::analysis::extract::detail
