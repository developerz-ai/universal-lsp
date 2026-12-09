#include "analysis/types/rules.hpp"

#include "analysis/grammars.hpp"
#include "analysis/support/strings.hpp"
#include "engine/plugin/registry.hpp"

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

// One row per node type; `operator` rows may share one (each gives its
// operators' type), `literal` rows too (each gives its prefixes' type), and
// one `annotation` row may sit beside another (what the node means inside a
// type annotation).
void check(const TypeRules& rules, std::string_view origin) {
    for (std::size_t i = 0; i < rules.nodes.size(); ++i) {
        for (std::size_t k = 0; k < i; ++k) {
            const auto& a = rules.nodes[i];
            const auto& b = rules.nodes[k];
            const bool operators = (a.role == Role::operator_ && b.role == Role::operator_) ||
                                   (a.role == Role::literal && b.role == Role::literal);
            const bool annotation = (a.role == Role::annotation) != (b.role == Role::annotation);
            if (a.node == b.node && !operators && !annotation) {
                throw core::ConfigError("types::builtin_type_rules",
                                        std::string(origin) + " names node type \"" + a.node +
                                            "\" twice",
                                        "merge the two rows: a node type has one role");
            }
        }
    }
}

StringMap<TypeRules> load_all() {
    StringMap<TypeRules> out;
    plugin::LoadOptions options;
    for (const auto& grammar : grammars()) {
        options.official_grammars.emplace_back(grammar.id);
    }
    for (const auto& p : plugin::load_official_plugins(options)) {
        if (!p.rules.types) {
            continue;
        }
        auto rules = from_plugin(*p.rules.types);
        check(rules, p.origin);
        for (const auto& language : p.manifest.languages) {
            out.insert_or_assign(language.id, rules);
        }
    }
    return out;
}

} // namespace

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
    for (const auto& m : tables.metatables) {
        out.metatables.push_back({.call = m.call, .argument = m.argument});
    }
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
                             .operators = n.operators,
                             .assign = n.assign,
                             .optional = n.optional,
                             .method = n.method});
    }
    return out;
}

const TypeRules* builtin_type_rules(std::string_view language_id) {
    static const StringMap<TypeRules> all = load_all();
    const auto it = all.find(language_id);
    return it == all.end() ? nullptr : &it->second;
}

std::string fingerprint(const TypeRules& rules) {
    std::string out(plugin::type_style_names[static_cast<std::size_t>(rules.style)]);
    auto add = [&out](std::string_view part) {
        out += std::to_string(part.size());
        out += ':';
        out += part;
    };
    for (const auto& n : rules.nodes) {
        add(n.node);
        add(plugin::type_role_names[static_cast<std::size_t>(n.role)]);
        add(plugin::type_form_names[static_cast<std::size_t>(n.form)]);
        for (const auto* f : {&n.type,     &n.name,      &n.annotation,      &n.value,
                              &n.names,    &n.values,    &n.local_under,     &n.parameters,
                              &n.result,   &n.body,      &n.type_parameters, &n.object,
                              &n.property, &n.callee,    &n.arguments,       &n.field,
                              &n.key,      &n.shorthand, &n.extends,         &n.modifier}) {
            add(*f);
        }
        for (const auto& op : n.operators) {
            add(op);
        }
        add(std::to_string((n.assign ? 1 : 0) | (n.optional ? 2 : 0) | (n.method ? 4 : 0)));
    }
    for (const auto& m : rules.metatables) {
        add(m.call);
        add(std::to_string(m.argument));
    }
    for (const auto* list :
         {&rules.nullish, &rules.opaque, &rules.primitives, &rules.object_members}) {
        for (const auto& s : *list) {
            add(s);
        }
        add("|");
    }
    add(rules.array_type);
    add(rules.promise_type);
    add(rules.optional_type);
    add(rules.union_type);
    add(rules.closed_classes ? "closed" : "open");
    add(rules.strict_arity ? "strict" : "loose");
    return out;
}

} // namespace ulsp::analysis::types
