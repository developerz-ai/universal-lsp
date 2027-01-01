#include "analysis/types/rules.hpp"

#include "engine/core/error.hpp"

#include <algorithm>

namespace ulsp::analysis::types {
namespace {

template <class Enum, std::size_t N>
Enum parse(const std::array<std::string_view, N>& names, const std::string& text,
           std::string_view what) {
    const auto it = std::find(names.begin(), names.end(), text);
    if (it == names.end()) {
        throw core::ConfigError("types::from_plugin",
                                std::string(what) + " \"" + text +
                                    "\" is not one this engine knows",
                                "use a name docs/plugins/schema.md lists for `types`");
    }
    return static_cast<Enum>(it - names.begin());
}

std::vector<WrapperRule> wrappers_of(const plugin::TypeRuleTables& tables) {
    std::vector<WrapperRule> out;
    for (const auto& w : tables.wrappers) {
        out.push_back({.types = w.types,
                       .argument = w.argument,
                       .gives = w.gives,
                       .keeps = w.keeps,
                       .makes = {},
                       .passes = w.passes,
                       .wraps = w.wraps,
                       .through = w.through});
        for (const auto& m : w.makes) {
            out.back().makes.push_back({.type = m.type, .by = m.by});
        }
    }
    if (tables.style == "c") {
        return out; // a definition's type is a name there, and an array has none
    }
    const auto also = [&](const std::string& type, const std::vector<std::string>& gives) {
        if (type.empty()) {
            return;
        }
        const auto row = std::ranges::find_if(out, [&](const WrapperRule& w) {
            return std::ranges::find(w.types, type) != w.types.end();
        });
        if (row == out.end()) {
            WrapperRule made;
            made.types = {type};
            made.gives = gives;
            out.push_back(std::move(made));
        } else {
            row->gives.insert(row->gives.end(), gives.begin(), gives.end());
        }
    };
    also(tables.promise_type, {"await"});
    also(tables.array_type, {"[]", "for"});
    return out;
}

} // namespace

bool TypeRules::wraps(std::string_view method) const {
    return std::ranges::any_of(wrappers, [&](const WrapperRule& w) {
        return std::ranges::find(w.wraps, method) != w.wraps.end();
    });
}

const WrapperRule* TypeRules::wrapper(std::string_view name) const {
    // C# library rules wrap a single value or a key and value. A qualified
    // nominal identity is not evidence of one of these library types.
    std::uint32_t arity = 0;
    if (style == Style::csharp && name.find('`') != std::string_view::npos) {
        if (name.find_first_of(":.\\") != std::string_view::npos) {
            return nullptr;
        }
        arity = name.ends_with("`1") ? 1U : name.ends_with("`2") ? 2U : 0U;
        if (arity == 0 || name.find('`') != name.size() - 2) {
            return nullptr;
        }
        name.remove_suffix(2);
    }
    const auto path = name.find_last_of(":.\\");
    name = path == std::string_view::npos ? name : name.substr(path + 1);
    const auto row = std::ranges::find_if(wrappers, [&](const WrapperRule& w) {
        return (arity == 0 || w.argument == arity) &&
               std::ranges::find(w.types, name) != w.types.end();
    });
    return row == wrappers.end() ? nullptr : &*row;
}

std::optional<std::string_view> TypeRules::library_block(std::string_view callee) const {
    for (const std::string_view each : library_self) {
        const auto colon = std::min(each.find(':'), each.size());
        if (each.substr(0, colon) == callee) {
            return each.substr(std::min(colon + 1, each.size()));
        }
    }
    return std::nullopt;
}

TypeRules from_plugin(const plugin::TypeRuleTables& tables) {
    TypeRules out;
    out.style = parse<Style>(plugin::type_style_names, tables.style, "style");
    out.nullish = tables.nullish;
    out.opaque = tables.opaque;
    out.array_type = tables.array_type;
    out.promise_type = tables.promise_type;
    out.primitives = tables.primitives;
    out.optional_type = tables.optional_type;
    out.union_type = tables.union_type;
    out.closed_classes = tables.closed_classes;
    out.object_members = tables.object_members;
    out.strict_arity = tables.strict_arity;
    out.nested_types = tables.nested_types;
    out.open_classes = tables.open_classes;
    out.agreeing_writes = tables.agreeing_writes;
    out.self_calls = tables.self_calls;
    out.constructor = tables.constructor;
    out.class_factories = tables.class_factories;
    out.visibility_calls = tables.visibility_calls;
    out.ancestor_calls = tables.ancestor_calls;
    out.never = tables.never;
    out.returns_receiver = tables.returns_receiver;
    out.rebinds_self = tables.rebinds_self;
    out.library_self = tables.library_self;
    out.implicit_parameters = tables.implicit_parameters;
    out.static_receivers = tables.static_receivers;
    out.bare_members = tables.bare_members;
    out.self_name = tables.self_name;
    out.properties_apart = tables.properties_apart;
    out.doc_types = tables.doc_types;
    for (const auto& a : tables.attributes) {
        out.attributes.push_back(
            {.call = a.call, .prefix = a.prefix, .reads = a.reads, .writes = a.writes});
    }
    for (const auto& m : tables.metatables) {
        out.metatables.push_back({.call = m.call, .argument = m.argument});
    }
    for (const auto& m : tables.mutating) {
        out.mutating.push_back({.type = m.type, .methods = m.methods});
    }
    out.self_type = tables.self_type;
    out.wrappers = wrappers_of(tables);
    for (const auto& n : tables.nodes) {
        out.nodes.push_back({.node = n.node,
                             .role = parse<Role>(plugin::type_role_names, n.role, "role"),
                             .form = n.form.empty() ? AnnotationForm::wrapper
                                                    : parse<AnnotationForm>(plugin::type_form_names,
                                                                            n.form, "form"),
                             .type = n.type,
                             .name = n.name,
                             .annotation = n.annotation,
                             .value = n.value,
                             .names = n.names,
                             .values = n.values,
                             .local_under = n.local_under,
                             .parameters = n.parameters,
                             .result = n.result,
                             .body = n.body,
                             .type_parameters = n.type_parameters,
                             .object = n.object,
                             .property = n.property,
                             .callee = n.callee,
                             .arguments = n.arguments,
                             .field = n.field,
                             .key = n.key,
                             .shorthand = n.shorthand,
                             .extends = n.extends,
                             .modifier = n.modifier,
                             .present = n.present,
                             .absent = n.absent,
                             .operators = n.operators,
                             .alternatives = n.alternatives,
                             .assign = n.assign,
                             .optional = n.optional,
                             .method = n.method,
                             .isolated = n.isolated,
                             .constant = n.constant,
                             .mixin = n.mixin,
                             .block = n.block});
    }
    return out;
}

std::string fingerprint(const TypeRules& rules) {
    std::string out(plugin::type_style_names[static_cast<std::size_t>(rules.style)]);
    auto add = [&out](std::string_view part) {
        out += std::to_string(part.size());
        out += ':';
        out += part;
    };
    // Each list after its length: two lists side by side are never one longer one.
    const auto add_all = [&](const std::vector<std::string>& list) {
        add(std::to_string(list.size()));
        for (const auto& s : list) {
            add(s);
        }
    };
    add(std::to_string(rules.nodes.size()));
    for (const auto& n : rules.nodes) {
        add(n.node);
        add(plugin::type_role_names[static_cast<std::size_t>(n.role)]);
        add(plugin::type_form_names[static_cast<std::size_t>(n.form)]);
        for (const auto* f : {&n.type,     &n.name,      &n.annotation,      &n.value,
                              &n.names,    &n.values,    &n.local_under,     &n.parameters,
                              &n.result,   &n.body,      &n.type_parameters, &n.object,
                              &n.property, &n.callee,    &n.arguments,       &n.field,
                              &n.key,      &n.shorthand, &n.extends,         &n.modifier,
                              &n.present,  &n.absent}) {
            add(*f);
        }
        add_all(n.operators);
        add_all(n.alternatives);
        add(std::to_string((n.assign ? 1 : 0) | (n.optional ? 2 : 0) | (n.method ? 4 : 0) |
                           (n.isolated ? 8 : 0) | (n.constant ? 16 : 0) | (n.mixin ? 32 : 0) |
                           (n.block ? 64 : 0)));
    }
    add(std::to_string(rules.metatables.size()));
    for (const auto& m : rules.metatables) {
        add(m.call);
        add(std::to_string(m.argument));
    }
    for (const auto* list :
         {&rules.nullish, &rules.opaque, &rules.primitives, &rules.object_members,
          &rules.class_factories, &rules.visibility_calls, &rules.ancestor_calls, &rules.never,
          &rules.returns_receiver, &rules.rebinds_self, &rules.library_self,
          &rules.implicit_parameters}) {
        add_all(*list);
    }
    add(rules.array_type);
    add(rules.promise_type);
    add(rules.optional_type);
    add(rules.union_type);
    add(rules.closed_classes ? "closed" : "open");
    add(rules.strict_arity ? "strict" : "loose");
    add(rules.nested_types);
    add(rules.constructor);
    add(rules.self_name);
    add(std::to_string((rules.open_classes ? 1 : 0) | (rules.agreeing_writes ? 2 : 0) |
                       (rules.self_calls ? 4 : 0) | (rules.static_receivers ? 8 : 0) |
                       (rules.bare_members ? 16 : 0) | (rules.properties_apart ? 32 : 0) |
                       (rules.doc_types ? 64 : 0)));
    add(std::to_string(rules.attributes.size()));
    for (const auto& a : rules.attributes) {
        add(a.call);
        add(a.prefix);
        add(std::to_string((a.reads ? 1 : 0) | (a.writes ? 2 : 0)));
    }
    // Last, and only when there are some: a language without them hashes what it did.
    if (!rules.mutating.empty()) {
        add(std::to_string(rules.mutating.size()));
        for (const auto& m : rules.mutating) {
            add(m.type);
            add_all(m.methods);
        }
    }
    if (!rules.self_type.empty() || !rules.wrappers.empty()) {
        add(rules.self_type);
        add(std::to_string(rules.wrappers.size()));
        for (const auto& w : rules.wrappers) {
            add(std::to_string(w.argument) + (w.through ? "through" : ""));
            for (const auto* list : {&w.types, &w.gives, &w.keeps, &w.passes, &w.wraps}) {
                add_all(*list);
            }
            add(std::to_string(w.makes.size()));
            for (const auto& m : w.makes) {
                add(m.type);
                add_all(m.by);
            }
        }
    }
    return out;
}

} // namespace ulsp::analysis::types
