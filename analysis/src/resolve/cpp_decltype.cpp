#include "analysis/grammars.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "cpp_decltype_name.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "file_record.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <string>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;

static bool class_kind(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type;
}

static TSNode find_decltype(TSNode node) {
    if (std::string_view(ts_node_type(node)) == "decltype")
        return node;
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto found = find_decltype(ts_node_named_child(node, i));
        if (!ts_node_is_null(found))
            return found;
    }
    return {};
}

static TSNode unwrap(TSNode node) {
    while (std::string_view(ts_node_type(node)) == "parenthesized_expression" &&
           ts_node_named_child_count(node) == 1) {
        node = ts_node_named_child(node, 0);
    }
    return node;
}

static std::string_view decltype_expression(std::string_view text) {
    const auto* grammar = find_grammar("cpp");
    if (!grammar)
        return {};
    constexpr std::string_view prefix = "using T = ";
    const std::string source = std::string(prefix) + std::string(text) + ";";
    auto tree = parse::parse({grammar->language, source, nullptr, {}}, {});
    if (!tree || ts_node_has_error(ts_tree_root_node(tree.value().get())))
        return {};
    const auto node = find_decltype(ts_tree_root_node(tree.value().get()));
    if (ts_node_is_null(node))
        return {};
    TSNode expression{};
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto child = ts_node_named_child(node, i);
        if (std::string_view(ts_node_type(child)) == "comment")
            continue;
        if (!ts_node_is_null(expression))
            return {};
        expression = child;
    }
    expression = unwrap(expression);
    if (ts_node_is_null(expression) || ts_node_start_byte(expression) < prefix.size() ||
        ts_node_end_byte(expression) > prefix.size() + text.size())
        return {};
    return text.substr(ts_node_start_byte(expression) - prefix.size(),
                       ts_node_end_byte(expression) - ts_node_start_byte(expression));
}

static std::string_view void_comma_result(std::string_view text) {
    const auto* grammar = find_grammar("cpp");
    if (!grammar)
        return {};
    constexpr std::string_view prefix = "using T = ";
    const std::string source = std::string(prefix) + std::string(text) + ";";
    auto tree = parse::parse({grammar->language, source, nullptr, {}}, {});
    if (!tree || ts_node_has_error(ts_tree_root_node(tree.value().get())))
        return {};
    const auto decltype_node = find_decltype(ts_tree_root_node(tree.value().get()));
    if (ts_node_is_null(decltype_node) || ts_node_named_child_count(decltype_node) != 1)
        return {};
    const auto comma = unwrap(ts_node_named_child(decltype_node, 0));
    if (std::string_view(ts_node_type(comma)) != "comma_expression")
        return {};
    const auto left = unwrap(ts_node_child_by_field_name(comma, "left", 4));
    if (std::string_view(ts_node_type(left)) != "call_expression")
        return {};
    const auto function = ts_node_child_by_field_name(left, "function", 8);
    if (ts_node_is_null(function) ||
        std::string_view(ts_node_type(function)) != "template_function")
        return {};
    const auto name = ts_node_child_by_field_name(function, "name", 4);
    const auto arguments = ts_node_child_by_field_name(function, "arguments", 9);
    if (ts_node_is_null(name) || ts_node_is_null(arguments) ||
        std::string_view(source).substr(ts_node_start_byte(name),
                                        ts_node_end_byte(name) - ts_node_start_byte(name)) !=
            "static_cast")
        return {};
    TSNode type{};
    for (std::uint32_t i = 0; i < ts_node_named_child_count(arguments); ++i) {
        const auto child = ts_node_named_child(arguments, i);
        if (std::string_view(ts_node_type(child)) == "comment")
            continue;
        if (!ts_node_is_null(type) || std::string_view(ts_node_type(child)) != "type_descriptor")
            return {};
        type = child;
    }
    if (ts_node_is_null(type))
        return {};
    const auto primitive = ts_node_child_by_field_name(type, "type", 4);
    if (ts_node_is_null(primitive) ||
        std::string_view(ts_node_type(primitive)) != "primitive_type" ||
        std::string_view(source).substr(ts_node_start_byte(primitive),
                                        ts_node_end_byte(primitive) -
                                            ts_node_start_byte(primitive)) != "void" ||
        !ts_node_is_null(ts_node_child_by_field_name(type, "declarator", 10)))
        return {};
    const auto right = unwrap(ts_node_child_by_field_name(comma, "right", 5));
    if (ts_node_is_null(right) || ts_node_start_byte(right) < prefix.size() ||
        ts_node_end_byte(right) > prefix.size() + text.size())
        return {};
    return text.substr(ts_node_start_byte(right) - prefix.size(),
                       ts_node_end_byte(right) - ts_node_start_byte(right));
}

void CppLookup::associated(CppFound& found, std::uint32_t call, std::string_view name,
                           const From& at) {
    const auto function = [&](SymRef t) {
        const auto kind = rec(t.file).surface().defs.kind[t.def];
        return kind == DefKind::function || kind == DefKind::method;
    };
    if (found.hidden ||
        (found.any() && !(found.in_namespace && std::ranges::all_of(found.targets, function)))) {
        return; // a member, a local or a non-function: no argument-dependent lookup
    }
    const auto& cpp = *lookup_.facts_.cpp;
    const auto rows = std::ranges::equal_range(cpp.argument_call, call);
    std::vector<std::string> spaces;
    bool unknown = false;
    for (auto row = rows.begin(); row != rows.end(); ++row) {
        const auto type = lookup_.facts_.str(
            cpp.argument_type[static_cast<std::size_t>(row - cpp.argument_call.begin())]);
        if (type.starts_with('@'))
            continue;
        unknown = unknown || type == "?";
        const auto visit = [&](const auto& self, std::string_view text, std::string prefix,
                               const From& place, int depth) -> void {
            text.remove_prefix(std::min(cpp_skip_trivia(text), text.size()));
            const auto paren =
                text.starts_with("decltype") ? cpp_skip_trivia(text, 8) : std::string_view::npos;
            if (paren != text.npos && text[paren] == '(' && depth <= 16) {
                const auto structural_result = void_comma_result(text);
                auto expression =
                    structural_result.empty() ? decltype_expression(text) : structural_result;
                if (expression.empty()) {
                    unknown = true;
                    return;
                }
                bool require_pointer = false;
                if (const auto comma = cpp_top_comma(expression); comma != std::string_view::npos) {
                    if (const auto result = comma_type(expression, comma, place)) {
                        self(self, *result, {}, place, depth + 1);
                        return;
                    }
                    auto left = expression.substr(0, comma);
                    const auto last = left.find_last_not_of(" \t\n\r");
                    if (last != std::string_view::npos) {
                        left = left.substr(0, last + 1);
                    }
                    bool scalar = left == "true" || left == "false" || left == "nullptr" ||
                                  (!left.empty() &&
                                   left.find_first_not_of("0123456789") == std::string_view::npos);
                    const auto left_split = left.rfind("::");
                    if (!scalar && left_split != std::string_view::npos &&
                        left.find_first_not_of(
                            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_"
                            "0123456789:") == std::string_view::npos) {
                        const auto owners = resolve_path(left.substr(0, left_split), place);
                        bool seen = false;
                        scalar = !owners.uncertain && owners.found.size() == 1;
                        for (const auto& owner : owners.found) {
                            for (const auto file : unit_->tu.files()) {
                                const auto& facts = rec(file).surface();
                                const auto& bindings = facts.bindings;
                                for (std::size_t i = 0; i < bindings.size(); ++i) {
                                    const auto scope = bindings.scope[i];
                                    const auto scope_name =
                                        scope == extract::kNone ? std::string_view{}
                                        : scope < facts.defs.size()
                                            ? facts.str(facts.defs.qualified_name[scope])
                                            : std::string_view{};
                                    if (scope_name != owner.space ||
                                        facts.str(bindings.name[i]) !=
                                            left.substr(left_split + 2) ||
                                        i >= bindings.at.size() ||
                                        !shown(file, bindings.at[i], place)) {
                                        continue;
                                    }
                                    const auto type_name = facts.str(bindings.type[i]);
                                    const auto last_type = type_name.find_last_not_of(" \t\n\r");
                                    seen = true;
                                    scalar = scalar && last_type != std::string_view::npos &&
                                             (type_name[last_type] == '*' || type_name == "int" ||
                                              type_name == "bool" || type_name == "char" ||
                                              type_name == "float" || type_name == "double" ||
                                              type_name == "short" || type_name == "long" ||
                                              type_name == "unsigned" || type_name == "signed");
                                }
                            }
                        }
                        scalar = scalar && seen;
                    }
                    if (scalar) {
                        expression.remove_prefix(comma + 1);
                        const auto start = expression.find_first_not_of(" \t\n\r");
                        if (start != std::string_view::npos) {
                            expression.remove_prefix(start);
                            require_pointer = true;
                        }
                    }
                }
                const auto normalized = cpp_decltype_name(expression);
                if (!normalized) {
                    unknown = true;
                    return;
                }
                expression = *normalized;
                const auto split = expression.rfind("::");
                if (split == std::string_view::npos) {
                    const auto& facts = rec(place.file).surface();
                    const auto binding = local_binding(expression, place);
                    if (binding.visible) {
                        if (!binding.row) {
                            unknown = true;
                            return;
                        }
                        const auto binding_row = *binding.row;
                        const auto binding_type = facts.str(facts.bindings.type[binding_row]);
                        const auto type_end = binding_type.find_last_not_of(" \t\n\r");
                        if (require_pointer &&
                            (type_end == std::string_view::npos || binding_type[type_end] != '*')) {
                            unknown = true;
                            return;
                        }
                        const auto offset = facts.bindings.at[binding_row];
                        const From declaration{.file = place.file,
                                               .offset = offset,
                                               .point = unit_->tu.first_in(place.file, offset),
                                               .owner = place.owner};
                        self(self, binding_type, {}, declaration, depth + 1);
                        return;
                    }
                }
                auto scopes = split == std::string_view::npos
                                  ? Scopes{.found = {{.space = place.owner, .type = {}}}}
                                  : resolve_path(expression.substr(0, split), place);
                if (split == std::string_view::npos) {
                    auto owner = place.owner;
                    while (!owner.empty()) {
                        owner = std::string(cpp_parent(owner));
                        scopes.found.push_back({.space = owner, .type = {}});
                    }
                }
                const auto value_name =
                    split == std::string_view::npos ? expression : expression.substr(split + 2);
                bool matched = false;
                for (const auto& scope : scopes.found) {
                    if (matched && split == std::string_view::npos) {
                        break;
                    }
                    for (const auto file : unit_->tu.files()) {
                        const auto& facts = rec(file).surface();
                        const auto& bindings = facts.bindings;
                        for (std::size_t i = 0; i < bindings.size(); ++i) {
                            const auto owner = bindings.scope[i];
                            if (owner != extract::kNone && owner >= facts.defs.size()) {
                                continue;
                            }
                            const auto owner_name =
                                owner == extract::kNone
                                    ? std::string_view{}
                                    : facts.str(facts.defs.qualified_name[owner]);
                            if (owner_name != scope.space ||
                                facts.str(bindings.name[i]) != value_name ||
                                i >= bindings.at.size() || !shown(file, bindings.at[i], place)) {
                                continue;
                            }
                            matched = true;
                            const auto binding_type = facts.str(bindings.type[i]);
                            if (require_pointer) {
                                const auto type_end = binding_type.find_last_not_of(" \t\n\r");
                                if (type_end == std::string_view::npos ||
                                    binding_type[type_end] != '*') {
                                    unknown = true;
                                    continue;
                                }
                            }
                            const auto offset = bindings.at[i];
                            const From declaration{.file = file,
                                                   .offset = offset,
                                                   .point = unit_->tu.first_in(file, offset),
                                                   .owner = scope.space};
                            self(self, binding_type, {}, declaration, depth + 1);
                        }
                    }
                }
                unknown = unknown || !matched || scopes.uncertain;
                return;
            }
            if (depth <= 16 &&
                cpp_function_type_parts(
                    text, [&](std::string_view part) { self(self, part, {}, place, depth + 1); },
                    unknown)) {
                return;
            }
            cpp_visit_type(text, unknown, depth, [&](std::string_view path, std::size_t open) {
                const auto normalized = cpp_normalize_path(path);
                // An enclosing class is associated, but not its template arguments or bases.
                if (open != std::string_view::npos) {
                    const auto close =
                        cpp_template_arguments(text, open, [](auto, auto) { return true; });
                    if (close != std::string_view::npos) {
                        const auto next = cpp_skip_trivia(text, close + 1);
                        if (next != std::string_view::npos && text.substr(next).starts_with("::")) {
                            const auto member =
                                cpp_normalize_path(cpp_type_name(text.substr(next + 2)));
                            const auto owners = resolve_path(prefix + normalized, place);
                            for (const auto& scope : owners.found) {
                                for (const auto cls : scope.type) {
                                    const auto parameter = cpp_member_alias_parameter(
                                        rec(cls.file).surface(), cls.def, member);
                                    if (parameter) {
                                        bool supplied = false;
                                        cpp_template_arguments(
                                            text, open, [&](std::size_t index, auto arg) {
                                                if (index == *parameter &&
                                                    cpp_argument_present(arg)) {
                                                    supplied = true;
                                                    self(self, arg, {}, place, depth + 1);
                                                }
                                                return true;
                                            });
                                        if (!supplied) {
                                            template_defaults(cls, *parameter, place,
                                                              [&](auto arg, const auto& site) {
                                                                  self(self, arg, {}, site,
                                                                       depth + 1);
                                                              });
                                        }
                                        return;
                                    }
                                }
                            }
                            self(self, text.substr(next + 2), prefix + normalized + "::", place,
                                 depth + 1);
                            return;
                        }
                    }
                }
                if (!prefix.empty()) {
                    const auto owners = resolve_path(prefix.substr(0, prefix.size() - 2), place);
                    for (const auto& scope : owners.found) {
                        for (const auto cls : scope.type) {
                            const auto& facts = rec(cls.file).surface();
                            const auto& aliases = *facts.cpp;
                            for (std::size_t i = 0; i < aliases.member_alias_owner.size(); ++i) {
                                if (aliases.member_alias_owner[i] != cls.def ||
                                    facts.str(aliases.member_alias_name[i]) != normalized) {
                                    continue;
                                }
                                const auto offset = facts.defs.name_range[cls.def].bytes.begin;
                                const From declaration{
                                    .file = cls.file,
                                    .offset = offset,
                                    .point = unit_->tu.first_in(cls.file, offset),
                                    .owner =
                                        std::string(facts.str(facts.defs.qualified_name[cls.def]))};
                                self(self, facts.str(aliases.member_alias_target[i]), {},
                                     declaration, depth + 1);
                            }
                        }
                    }
                }
                std::optional<std::string_view> kinds;
                bool known = false;
                {
                    const auto resolved = resolve_path(prefix + normalized, place);
                    for (const auto& scope : resolved.found) {
                        for (const auto symbol : scope.type) {
                            known = true;
                            associated_spaces(symbol, spaces, unknown, 0, found, name, place);
                            const auto& declaration = rec(symbol.file);
                            for (const auto& entry :
                                 ws_.names.by_qname(declaration.def_qname[symbol.def])) {
                                const auto ref = entry.ref;
                                const auto& other = rec(ref.file).surface();
                                if (!cpp_matching_template_declaration(
                                        entry, symbol, declaration.family, class_kind, [&](auto r) {
                                            return shown(r.file,
                                                         other.defs.name_range[r.def].bytes.end,
                                                         place);
                                        })) {
                                    continue;
                                }
                                cpp_template_facts<From>(
                                    kinds, unknown, unit_->tu, ref, other, text, open, place, self,
                                    [&](auto actual_name, const auto& where) {
                                        return resolve_path(actual_name, where);
                                    },
                                    [&](auto file) -> const auto& { return rec(file).surface(); },
                                    [&](auto parameter, const auto& accept) {
                                        template_defaults(symbol, parameter, place, accept);
                                    },
                                    depth);
                            }
                        }
                    }
                    unknown = unknown || (!known && !normalized.starts_with("std::") &&
                                          !cpp_fundamental_type(normalized));
                }
                // std::function's sole template parameter is a type, even without its declaration.
                if (!kinds && normalized == "std::function") {
                    kinds = "t";
                }
                if (open != std::string_view::npos && depth < 16) {
                    cpp_template_arguments(text, open, [&](std::size_t i, std::string_view arg) {
                        const char kind = kinds && i < kinds->size() ? (*kinds)[i] : '?';
                        if (kind == '?' && !cpp_unknown_type_argument(arg) &&
                            possible_function_type(arg, place)) {
                            unknown = true;
                            self(self, arg, {}, place, depth + 1);
                        }
                        return cpp_single_argument(kind);
                    });
                }
                cpp_member_arguments(
                    text, open, kinds.value_or(std::string_view{}), unknown, prefix, normalized,
                    [&](auto arg, auto owner) { self(self, arg, owner, place, depth + 1); });
            });
        };
        visit(visit, type, {}, at, 0);
    }
    CppFound added;
    for (const auto& space : spaces) {
        merge(added, declared(space, name, RefContext::call, at));
    }
    // Preserve ordinary lookup certainty and deduplicate cross-file declarations.
    std::erase_if(added.targets, [&](SymRef t) {
        return !function(t) || std::ranges::any_of(found.targets, [&](SymRef f) {
            return f == t ||
                   (f.file == root_ && t.file != root_ && same_function(f, t).value_or(false));
        });
    });
    added.hidden = false;
    if (!added.targets.empty()) {
        added.uncertain = added.uncertain || unknown || !unit_->tu.complete();
        add_definitions(added);
        merge(found, std::move(added));
    }
}

/// The classes and namespaces `type` associates, including its bases.
void CppLookup::associated_spaces(SymRef type, std::vector<std::string>& spaces, bool& unknown,
                                  int depth, CppFound& friends, std::string_view name,
                                  const From& at) {
    constexpr int max_bases = 4;
    const auto& record = rec(type.file);
    const auto& facts = record.surface();
    associated_friends(friends, type, name, at);
    auto owner = facts.defs.parent[type.def];
    while (owner != extract::kNone && facts.defs.kind[owner] != DefKind::module) {
        owner = facts.defs.parent[owner];
    }
    std::string space(owner == extract::kNone ? std::string_view{}
                                              : facts.str(facts.defs.qualified_name[owner]));
    // An inline namespace is looked up with the one around it.
    for (auto around = unit_->inlined.find(std::string(cpp_parent(space)));
         !space.empty() && around != unit_->inlined.end() &&
         std::ranges::find(around->second, space) != around->second.end();
         around = unit_->inlined.find(std::string(cpp_parent(space)))) {
        space = around->first;
    }
    if (std::ranges::find(spaces, space) == spaces.end()) {
        spaces.push_back(std::move(space));
    }
    Lookup there(ws_, type.file, facts, lookup_.consulted_, lookup_.stems_);
    for (const auto r : record.bases.find(type.def)) {
        const auto base = depth < max_bases ? there.proven_base(r) : std::nullopt;
        if (base && *base != type) {
            associated_spaces(*base, spaces, unknown, depth + 1, friends, name, at);
        } else {
            unknown = true;
        }
    }
}
} // namespace ulsp::analysis::resolve
