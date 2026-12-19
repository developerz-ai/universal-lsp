// C# records: which positional parameters declare a property.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP

#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace csharp {

/// Some named child of `node` for which `fn` holds; of type `type`, when given.
template <class Fn>
bool any_child(TSNode node, std::string_view type, Fn&& fn) {
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto child = ts_node_named_child(node, i);
        if (ts_node_type(child) == type && fn(child)) {
            return true;
        }
    }
    return false;
}

inline bool named(TSNode node, std::string_view name, std::string_view source) {
    const auto found = ts_node_child_by_field_name(node, "name", 4);
    return !ts_node_is_null(found) && parse::node_text(found, source) == name;
}

/// The body of `type` declares a property or field `name`.
inline bool declares(TSNode type, std::string_view name, std::string_view source) {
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

/// `no`: this file has the whole record `base` beside `record` or around it,
/// and no `name` in it, so the base does not have that property. `yes`: the
/// property is there. `unknown`: the base is here but incomplete, or not here
/// at all (it may live in another file). A record with a base of its own, or in
/// parts, proves nothing either.
enum class BaseProperty : std::uint8_t { no, yes, unknown };

class RecordIndex {
public:
    const std::vector<TSNode>& records(TSNode scope, std::string_view name,
                                       std::string_view source) {
        auto [it, inserted] = scopes_.try_emplace({scope.tree, scope.id});
        if (inserted) {
            parse::TreeCursor cursor(scope);
            for (bool more = ts_tree_cursor_goto_first_child(cursor.get()); more;
                 more = ts_tree_cursor_goto_next_sibling(cursor.get())) {
                const auto node = cursor.node();
                if (std::string_view(ts_node_type(node)) != "record_declaration") {
                    continue;
                }
                const auto n = ts_node_child_by_field_name(node, "name", 4);
                if (!ts_node_is_null(n)) {
                    it->second[parse::node_text(n, source)].push_back(node);
                }
            }
        }
        const auto found = it->second.find(name);
        return found == it->second.end() ? empty_ : found->second;
    }

private:
    struct Key {
        const void* tree;
        const void* node;
        bool operator==(const Key&) const = default;
    };

    struct Hash {
        std::size_t operator()(const Key& key) const {
            return std::hash<const void*>{}(key.tree) ^ std::hash<const void*>{}(key.node);
        }
    };

    std::unordered_map<Key, std::unordered_map<std::string_view, std::vector<TSNode>>, Hash>
        scopes_;
    std::vector<TSNode> empty_;
};

inline BaseProperty base_property(TSNode record, std::string_view base, std::string_view name,
                                  TSNode parameter, std::string_view source, RecordIndex& index) {
    bool found = false;
    auto result = BaseProperty::unknown;
    const auto type = ts_node_child_by_field_name(parameter, "type", 4);
    const auto compatible = [&](TSNode member) {
        const auto other = ts_node_child_by_field_name(member, "type", 4);
        if (ts_node_is_null(type) || ts_node_is_null(other)) {
            return false;
        }
        const auto text = parse::node_text(type, source);
        // Only built-in types can be proven identical without workspace lookup.
        constexpr std::string_view builtins[] = {"bool",  "byte",   "sbyte",   "short",  "ushort",
                                                 "int",   "uint",   "long",    "ulong",  "char",
                                                 "float", "double", "decimal", "string", "object"};
        for (const auto builtin : builtins) {
            if (text == builtin && text == parse::node_text(other, source)) {
                return true;
            }
        }
        return false;
    };
    for (auto scope = parse::parent_of(record); !ts_node_is_null(scope);
         scope = parse::parent_of(scope)) {
        for (const auto node : index.records(scope, base, source)) {
            const auto any = [](TSNode) { return true; };
            if (found || any_child(node, "base_list", any) ||
                any_child(node, "modifier",
                          [&](TSNode m) { return parse::node_text(m, source) == "partial"; })) {
                return BaseProperty::unknown;
            }
            found = true;
            result = BaseProperty::no;
            any_child(node, "parameter_list", [&](TSNode list) {
                return any_child(list, "parameter", [&](TSNode p) {
                    if (!named(p, name, source)) {
                        return false;
                    }
                    result = compatible(p) ? BaseProperty::yes : BaseProperty::unknown;
                    return true;
                });
            });
            any_child(node, "declaration_list", [&](TSNode body) {
                return any_child(body, "property_declaration", [&](TSNode property) {
                    if (!named(property, name, source)) {
                        return false;
                    }
                    const auto inaccessible = any_child(property, "modifier", [&](TSNode modifier) {
                        const auto text = parse::node_text(modifier, source);
                        return text == "private" || text == "abstract" || text == "static";
                    });
                    const auto accessible = any_child(property, "modifier", [&](TSNode modifier) {
                        const auto text = parse::node_text(modifier, source);
                        return text == "public" || text == "protected";
                    });
                    result = accessible && !inaccessible && compatible(property)
                                 ? BaseProperty::yes
                                 : BaseProperty::unknown;
                    return true;
                });
            });
            if (result == BaseProperty::no && declares(node, name, source)) {
                result = BaseProperty::unknown;
            }
        }
    }
    return found ? result : BaseProperty::unknown;
}

} // namespace csharp

/// `parameter`, called `name`, is a record's and its property is another's:
/// the body declares one, or `record Item(int Id) : Entity(Id)` hands it to
/// the base, whose `Id` the record then has unless the base is seen without it.
inline csharp::BaseProperty record_property_elsewhere(TSNode parameter, TSNode name,
                                                      std::string_view source,
                                                      csharp::RecordIndex& index) {
    if (std::string_view(ts_node_type(parameter)) != "parameter") {
        return csharp::BaseProperty::no;
    }
    const auto record = parse::parent_of(parse::parent_of(parameter));
    if (ts_node_is_null(record) || std::string_view(ts_node_type(record)) != "record_declaration") {
        return csharp::BaseProperty::no;
    }
    const auto text = parse::node_text(name, source);
    using csharp::any_child;
    if (csharp::declares(record, text, source)) {
        return csharp::BaseProperty::yes;
    }
    auto verdict = csharp::BaseProperty::unknown;
    bool has_base = false;
    any_child(record, "base_list", [&](TSNode bases) {
        has_base = true;
        return any_child(bases, "primary_constructor_base_type", [&](TSNode base) {
            const auto type = ts_node_child_by_field_name(base, "type", 4);
            // An unseen base may be another file's record with this property:
            // keep the parameter so its definition is not lost.
            if (ts_node_is_null(type)) {
                verdict = csharp::BaseProperty::unknown;
            } else {
                verdict = csharp::base_property(record, parse::node_text(type, source), text,
                                                parameter, source, index);
            }
            return verdict != csharp::BaseProperty::no;
        });
    });
    return has_base ? verdict : csharp::BaseProperty::no;
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CSHARP_RECORDS_HPP
