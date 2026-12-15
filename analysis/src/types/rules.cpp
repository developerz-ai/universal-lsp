#include "analysis/types/rules.hpp"

#include "analysis/official_plugins.hpp"
#include "analysis/support/bytes.hpp"
#include "analysis/support/strings.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <memory>
#include <mutex>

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

void put_strings(BytesOut& out, const std::vector<std::string>& list) {
    out.varint(list.size());
    for (const auto& s : list) {
        out.str(s);
    }
}

std::vector<std::string> get_strings(BytesIn& in) {
    std::vector<std::string> list(in.count(1));
    for (auto& s : list) {
        s = std::string(in.str());
    }
    return list;
}

template <class Enum>
Enum get_enum(BytesIn& in, Enum last, const char* what) {
    const auto value = in.pod<std::uint8_t>();
    if (value > static_cast<std::uint8_t>(last)) {
        in.fail(std::string(what) + " " + std::to_string(value) + " is not one this engine knows");
    }
    return static_cast<Enum>(value);
}

bool get_bool(BytesIn& in) {
    const auto value = in.pod<std::uint8_t>();
    if (value > 1) {
        in.fail("flag " + std::to_string(value) + " is neither 0 nor 1");
    }
    return value != 0;
}

/// Every language's rules, saved: what the process holds until a language's
/// first file asks for them.
StringMap<std::string> load_all() {
    StringMap<std::string> out;
    const auto plugins = official_plugins();
    for (const auto& p : *plugins) {
        if (!p.rules.types) {
            continue;
        }
        const auto rules = from_plugin(*p.rules.types);
        check(rules, p.origin);
        const std::string saved = save(rules);
        for (const auto& language : p.manifest.languages) {
            out.insert_or_assign(language.id, saved);
        }
    }
    return out;
}

struct Builtin {
    const StringMap<std::string> saved = load_all();
    std::mutex mutex;
    StringMap<std::unique_ptr<const TypeRules>> built;
};

Builtin& builtin() {
    static Builtin all;
    return all;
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
    Builtin& all = builtin();
    const auto saved = all.saved.find(language_id);
    if (saved == all.saved.end()) {
        return nullptr;
    }
    const std::lock_guard lock(all.mutex);
    auto it = all.built.find(language_id);
    if (it == all.built.end()) {
        it = all.built
                 .emplace(std::string(language_id),
                          std::make_unique<const TypeRules>(restore(saved->second)))
                 .first;
    }
    return it->second.get();
}

std::string builtin_type_fingerprint(std::string_view language_id) {
    const Builtin& all = builtin();
    const auto saved = all.saved.find(language_id);
    return saved == all.saved.end() ? std::string{} : fingerprint(restore(saved->second));
}

std::size_t builtin_type_rules_built() {
    Builtin& all = builtin();
    const std::lock_guard lock(all.mutex);
    return all.built.size();
}

// The structured bindings name every member: a field added to NodeRule or
// TypeRules stops this compiling until it is saved and restored here.
std::string save(const TypeRules& rules) {
    BytesOut out;
    const auto& [style, nodes, metatables, nullish, opaque, array_type, promise_type, primitives,
                 optional_type, union_type, closed_classes, object_members, strict_arity] = rules;
    out.pod(static_cast<std::uint8_t>(style));
    out.varint(nodes.size());
    for (const NodeRule& rule : nodes) {
        const auto& [node, role, form, type, name, annotation, value, names, values, local_under,
                     parameters, result, body, type_parameters, object, property, callee, arguments,
                     field, key, shorthand, extends, modifier, operators, assign, optional,
                     method] = rule;
        out.pod(static_cast<std::uint8_t>(role));
        out.pod(static_cast<std::uint8_t>(form));
        out.pod(static_cast<std::uint8_t>((assign ? 1U : 0U) | (optional ? 2U : 0U) |
                                          (method ? 4U : 0U)));
        for (const std::string* text :
             {&node,      &type,        &name,       &annotation, &value, &names,
              &values,    &local_under, &parameters, &result,     &body,  &type_parameters,
              &object,    &property,    &callee,     &arguments,  &field, &key,
              &shorthand, &extends,     &modifier}) {
            out.str(*text);
        }
        put_strings(out, operators);
    }
    out.varint(metatables.size());
    for (const MetatableRule& m : metatables) {
        const auto& [call, argument] = m;
        out.str(call);
        out.varint(argument);
    }
    put_strings(out, nullish);
    put_strings(out, opaque);
    out.str(array_type);
    out.str(promise_type);
    put_strings(out, primitives);
    out.str(optional_type);
    out.str(union_type);
    out.pod(static_cast<std::uint8_t>(closed_classes ? 1 : 0));
    put_strings(out, object_members);
    out.pod(static_cast<std::uint8_t>(strict_arity ? 1 : 0));
    return out.take();
}

TypeRules restore(std::string_view saved) {
    BytesIn in(saved, "types::restore");
    TypeRules rules;
    rules.style = get_enum(in, Style::python, "style");
    rules.nodes.resize(in.count(3 + 21 + 1));
    for (NodeRule& rule : rules.nodes) {
        rule.role = get_enum(in, Role::declares, "role");
        rule.form = get_enum(in, AnnotationForm::literal, "form");
        const auto flags = in.pod<std::uint8_t>();
        if (flags > 7U) {
            in.fail("rule flags " + std::to_string(flags) + " hold stray bits");
        }
        rule.assign = (flags & 1U) != 0;
        rule.optional = (flags & 2U) != 0;
        rule.method = (flags & 4U) != 0;
        for (std::string* text :
             {&rule.node,       &rule.type,     &rule.name,      &rule.annotation,
              &rule.value,      &rule.names,    &rule.values,    &rule.local_under,
              &rule.parameters, &rule.result,   &rule.body,      &rule.type_parameters,
              &rule.object,     &rule.property, &rule.callee,    &rule.arguments,
              &rule.field,      &rule.key,      &rule.shorthand, &rule.extends,
              &rule.modifier}) {
            *text = std::string(in.str());
        }
        rule.operators = get_strings(in);
    }
    rules.metatables.resize(in.count(2));
    for (MetatableRule& m : rules.metatables) {
        m.call = std::string(in.str());
        const auto argument = in.varint();
        if (argument > 0xffffffffU) {
            in.fail("metatable argument " + std::to_string(argument) + " does not fit 32 bits");
        }
        m.argument = static_cast<std::uint32_t>(argument);
    }
    rules.nullish = get_strings(in);
    rules.opaque = get_strings(in);
    rules.array_type = std::string(in.str());
    rules.promise_type = std::string(in.str());
    rules.primitives = get_strings(in);
    rules.optional_type = std::string(in.str());
    rules.union_type = std::string(in.str());
    rules.closed_classes = get_bool(in);
    rules.object_members = get_strings(in);
    rules.strict_arity = get_bool(in);
    in.expect_done();
    return rules;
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
