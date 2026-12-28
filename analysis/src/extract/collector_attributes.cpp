// Python declares an instance's attributes by assigning them: `self.side = 1`. Which of those
// assignments is the definition, for a class has one `side` however often it is assigned.
// One with a type, `self.side: int`, declares it whatever a base has. One without, in a class
// with a base, is that base's where its body declares it, and that may be in another file:
// modifier::handed leaves it to the resolver (Lookup::find_member).
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

struct Home {
    TSNode cls{};
    TSNode method{}; // the function of the class it is in; null: in the class's body
};

/// The class around `node`, through a method and one function in it at most.
Home home_of(TSNode node) {
    constexpr int most_functions = 2;
    Home out;
    int functions = 0;
    for (auto up = parse::parent_of(node); !ts_node_is_null(up); up = parse::parent_of(up)) {
        const std::string_view type = ts_node_type(up);
        if (type == "class_definition") {
            out.cls = up;
            return out;
        }
        if (type == "function_definition") {
            out.method = up;
            if (++functions > most_functions) {
                break;
            }
        }
    }
    return {};
}

/// Whether a base may declare the attribute: any but `object`.
bool has_base(TSNode cls, std::string_view source) {
    for (const TSNode base :
         parse::named_children(ts_node_child_by_field_name(cls, "superclasses", 12))) {
        if (std::string_view(ts_node_type(base)) != "keyword_argument" && !ts_node_is_extra(base) &&
            parse::node_text(base, source) != "object") {
            return true;
        }
    }
    return false;
}

/// `name` is the `side` of `self.side`: no other grammar's member is written so.
bool attribute_name(TSNode name) {
    const auto around = parse::parent_of(name);
    return !ts_node_is_null(around) && std::string_view(ts_node_type(around)) == "attribute";
}

/// `self.side: int = 1`, `self.side: int`.
bool says_type(TSNode assignment) {
    return !ts_node_is_null(ts_node_child_by_field_name(assignment, "type", 4));
}

/// `__own`, which Python calls `_Till__own`: no other class's.
bool of_its_class(std::string_view name) {
    return name.starts_with("__") && !name.ends_with("__");
}

} // namespace

void Collector::keep_attributes() {
    const auto is_attribute = [](const RawDef& d) { return d.member && attribute_name(d.name); };
    if (std::ranges::none_of(defs_, is_attribute)) {
        return;
    }
    using Attribute = std::pair<const void*, std::string_view>; // the class's node, the name
    std::pmr::set<Attribute> declared(scratch_);
    for (const auto& d : defs_) {
        if (d.route != nullptr || is_attribute(d)) {
            continue;
        }
        if (const auto home = home_of(d.node);
            !ts_node_is_null(home.cls) && ts_node_is_null(home.method)) {
            declared.emplace(home.cls.id, parse::node_text(d.name, source_));
        }
    }
    // Beside a base the first that says a type; then the first in `__init__`, else the first.
    using Place = std::tuple<bool, bool, std::uint32_t>;
    std::pmr::map<Attribute, Place> first(scratch_);
    std::pmr::map<const void*, bool> based(scratch_);
    const auto beside_a_base = [&](TSNode cls) {
        const auto [base, asked] = based.try_emplace(cls.id, false);
        if (asked) {
            base->second = has_base(cls, source_);
        }
        return base->second;
    };
    const auto placed = [&](const RawDef& d) -> std::pair<Attribute, Place> {
        const auto home = home_of(d.node);
        if (ts_node_is_null(home.cls) || ts_node_is_null(home.method)) {
            return {};
        }
        const auto method = ts_node_child_by_field_name(home.method, "name", 4);
        return {{home.cls.id, parse::node_text(d.name, source_)},
                {beside_a_base(home.cls) && !says_type(d.node),
                 parse::node_text(method, source_) != "__init__", ts_node_start_byte(d.name)}};
    };
    for (const auto& d : defs_) {
        if (!is_attribute(d)) {
            continue;
        }
        const auto [attribute, place] = placed(d);
        if (attribute.first == nullptr || declared.contains(attribute)) {
            continue; // the class body says what it is: a value, a property
        }
        const auto [known, added] = first.try_emplace(attribute, place);
        known->second = std::min(known->second, place);
    }
    std::erase_if(defs_, [&](RawDef& d) {
        if (!is_attribute(d)) {
            return false;
        }
        const auto [attribute, place] = placed(d);
        const auto known = first.find(attribute);
        d.assigned = known != first.end() && known->second == place;
        d.handed = std::get<0>(place) && !of_its_class(attribute.second);
        return !d.assigned;
    });
}

} // namespace ulsp::analysis::extract::detail
