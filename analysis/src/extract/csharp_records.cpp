#include "csharp_records.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"

namespace ulsp::analysis::extract::detail {
namespace {

/// Some named child of `node` of type `type` for which `fn` holds.
template <class Fn>
bool any_child(TSNode node, std::string_view type, Fn&& fn) {
    for (const TSNode child : parse::named_children(node)) {
        if (ts_node_type(child) == type && fn(child)) {
            return true;
        }
    }
    return false;
}

TSNode name_of(TSNode node) {
    return ts_node_child_by_field_name(node, "name", 4);
}

bool named(TSNode node, std::string_view name, std::string_view source) {
    const auto found = name_of(node);
    return !ts_node_is_null(found) && parse::node_text(found, source) == name;
}

/// The body of `type` declares a property or field `name`.
bool declares(TSNode type, std::string_view name, std::string_view source) {
    const auto is = [&](TSNode node) { return named(node, name, source); };
    return any_child(type, "declaration_list", [&](TSNode body) {
        return any_child(body, "property_declaration", is) ||
               any_child(body, "field_declaration", [&](TSNode field) {
                   return any_child(field, "variable_declaration", [&](TSNode v) {
                       return any_child(v, "variable_declarator", is);
                   });
               });
    });
}

bool contains(TSNode outer, TSNode inner) {
    return ts_node_start_byte(outer) <= ts_node_start_byte(inner) &&
           ts_node_end_byte(inner) <= ts_node_end_byte(outer);
}

/// `fn(node, parent)` for every node under `root`, in document order: the
/// parent from the walk, as parse::parent_of() would go back and forth for it.
template <class Fn>
void each_node(TSNode root, std::pmr::memory_resource* scratch, Fn&& fn) {
    parse::TreeCursor cursor(root);
    std::pmr::vector<TSNode> above(scratch);
    for (;;) {
        const auto node = cursor.node();
        fn(node, above.empty() ? TSNode{} : above.back());
        if (ts_tree_cursor_goto_first_child(cursor.get())) {
            above.push_back(node);
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return;
            }
            above.pop_back();
        }
    }
}

/// What `base`, a record this file shows, makes of a parameter `name` handed to it.
RecordParameter handed_to(TSNode base, std::string_view name, std::string_view source) {
    const auto any = [](TSNode) { return true; };
    if (declares(base, name, source) || any_child(base, "parameter_list", [&](TSNode list) {
            return any_child(list, "parameter", [&](TSNode p) { return named(p, name, source); });
        })) {
        return RecordParameter::elsewhere;
    }
    // A base of its own, or another part, may have it.
    if (any_child(base, "base_list", any) || any_child(base, "modifier", [&](TSNode m) {
            return parse::node_text(m, source) == "partial";
        })) {
        return RecordParameter::handed;
    }
    return RecordParameter::property;
}

} // namespace

TSNode CsharpRecords::visible(TSNode record, std::string_view base, std::string_view source) {
    if (tree_ != record.tree) {
        tree_ = record.tree;
        by_name_.clear();
        each_node(ts_tree_root_node(record.tree), by_name_.get_allocator().resource(),
                  [&](TSNode node, TSNode parent) {
                      if (std::string_view(ts_node_type(node)) == "record_declaration") {
                          if (const auto name = name_of(node); !ts_node_is_null(name)) {
                              by_name_[parse::node_text(name, source)].push_back({node, parent});
                          }
                      }
                  });
    }
    const auto found = by_name_.find(base);
    if (found == by_name_.end()) {
        return {};
    }
    TSNode only{};
    for (const auto& [candidate, scope] : found->second) {
        if (!ts_node_is_null(scope) && contains(scope, record)) {
            if (!ts_node_is_null(only)) {
                return {}; // two of that name: which one is meant is not read here
            }
            only = candidate;
        }
    }
    return only;
}

RecordParameter CsharpRecords::classify(TSNode def, TSNode name, std::string_view source) {
    if (std::string_view(ts_node_type(def)) != "parameter") {
        return RecordParameter::property;
    }
    const auto record = parse::parent_of(parse::parent_of(def));
    if (ts_node_is_null(record) || std::string_view(ts_node_type(record)) != "record_declaration") {
        return RecordParameter::property;
    }
    const auto text = parse::node_text(name, source);
    if (declares(record, text, source)) {
        return RecordParameter::elsewhere;
    }
    const auto handed = [&](TSNode argument) {
        const auto value = parse::last_named_child(argument);
        return !ts_node_is_null(value) && std::string_view(ts_node_type(value)) == "identifier" &&
               parse::node_text(value, source) == text;
    };
    auto out = RecordParameter::property;
    any_child(record, "base_list", [&](TSNode bases) {
        return any_child(bases, "primary_constructor_base_type", [&](TSNode base) {
            if (!any_child(base, "argument_list", [&](TSNode arguments) {
                    return any_child(arguments, "argument", handed);
                })) {
                return false;
            }
            const auto type = ts_node_child_by_field_name(base, "type", 4);
            if (ts_node_is_null(type)) {
                out = RecordParameter::elsewhere;
                return true;
            }
            const auto shown = visible(record, parse::node_text(type, source), source);
            out = ts_node_is_null(shown) ? RecordParameter::handed : handed_to(shown, text, source);
            return true;
        });
    });
    return out;
}

} // namespace ulsp::analysis::extract::detail
