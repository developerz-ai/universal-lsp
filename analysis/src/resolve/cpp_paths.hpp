#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_PATHS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_PATHS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "cpp_type_paths.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {
inline std::size_t cpp_top_comma(std::string_view text) {
    int depth = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '"' || text[i] == '\'' || text[i] == '/' || text[i] == '[' ||
            text[i] == '{') {
            return text.npos;
        }
        depth += text[i] == '(' ? 1 : text[i] == ')' ? -1 : 0;
        if (depth < 0)
            return text.npos;
        if (text[i] == ',' && depth == 0)
            return i;
    }
    return text.npos;
}

template <typename Facts>
std::optional<std::size_t> cpp_member_alias_parameter(const Facts& facts, std::uint32_t cls,
                                                      std::string_view member) {
    const auto& cpp = *facts.cpp;
    for (std::size_t i = 0; i < cpp.member_alias_owner.size(); ++i) {
        if (cpp.member_alias_owner[i] != cls || facts.str(cpp.member_alias_name[i]) != member)
            continue;
        const auto target = facts.str(cpp.member_alias_target[i]);
        for (std::size_t p = 0; p < cpp.template_parameter_owner.size(); ++p) {
            const auto row = cpp.template_parameter_owner[p];
            if (cpp.template_definition[row] == cls &&
                facts.str(cpp.template_parameter_name[p]) == target)
                return cpp.template_parameter_index[p];
        }
    }
    return std::nullopt;
}

template <typename Entry, typename Symbol, typename Family, typename IsClass, typename Shown>
bool cpp_matching_template_declaration(const Entry& entry, Symbol symbol, Family family,
                                       IsClass is_class, Shown shown) {
    return entry.family == family && is_class(entry.kind) &&
           (entry.ref == symbol || shown(entry.ref));
}

template <typename Facts>
bool has_body(const Facts& facts, std::uint32_t def) {
    return facts.defs.range[def].bytes.end > facts.defs.name_range[def].bytes.end;
}

inline std::string cpp_join(std::string_view scope, std::string_view name) {
    std::string out(scope);
    if (!out.empty()) {
        out += "::";
    }
    out += name;
    return out;
}

/// `a::b` -> `a`; `a` -> "".
inline std::string_view cpp_parent(std::string_view path) {
    const auto cut = path.rfind("::");
    return cut == std::string_view::npos ? std::string_view{} : path.substr(0, cut);
}

template <typename Unit, typename Facts>
void cpp_collect_inline_namespaces(Unit& unit, const Facts& facts) {
    for (const auto row : facts.cpp->inline_namespaces) {
        const std::string child(facts.str(facts.defs.qualified_name[row]));
        auto& children = unit.inlined[std::string(cpp_parent(child))];
        if (std::ranges::find(children, child) == children.end()) {
            children.push_back(child);
        }
    }
}

/// `scope` is `path` or encloses it.
inline bool cpp_encloses(std::string_view scope, std::string_view path) {
    return scope.empty() || (path.starts_with(scope) &&
                             (path.size() == scope.size() || path.substr(scope.size(), 2) == "::"));
}

/// The innermost scope enclosing both.
inline std::string_view cpp_common(std::string_view a, std::string_view b) {
    while (!cpp_encloses(a, b)) {
        a = cpp_parent(a);
    }
    return a;
}

template <typename Facts>
std::string_view cpp_template_kinds(const Facts& facts, std::uint32_t def) {
    const auto& cpp = *facts.cpp;
    for (std::size_t i = 0; i < cpp.template_definition.size(); ++i) {
        if (cpp.template_definition[i] == def) {
            return facts.str(cpp.template_kinds[i]);
        }
    }
    return {};
}

template <typename Facts>
bool cpp_is_function_template(const Facts& facts, std::uint32_t def) {
    return std::ranges::binary_search(facts.cpp->template_definition, def);
}

inline bool cpp_type_argument(char kind) {
    return kind != 'v' && kind != 'V';
}

template <typename Facts>
void cpp_merge_kinds(std::optional<std::string_view>& kinds, const Facts& facts, std::uint32_t def,
                     bool& unknown) {
    const auto candidate = cpp_template_kinds(facts, def);
    if (!kinds) {
        kinds = candidate;
    } else if (*kinds != candidate) {
        kinds = std::string_view{};
        unknown = true;
    }
}

inline bool cpp_single_argument(char kind) {
    return kind != 'T' && kind != 'V' && kind != 'M';
}

bool cpp_data_member_parts(TSNode root, std::string_view source,
                           const std::function<void(std::string_view)>& visit);

inline bool cpp_valid_member_function(TSNode root, std::string_view source) {
    if (cpp_data_member_parts(root, source, [](std::string_view) {}))
        return true;
    auto valid = [&](auto&& self, TSNode node) -> bool {
        if (std::string_view(ts_node_type(node)) == "ERROR")
            return false;
        if (ts_node_is_missing(node)) {
            auto qualified = ts_node_parent(node);
            if (std::string_view(ts_node_type(node)) != "type_identifier" ||
                std::string_view(ts_node_type(qualified)) != "qualified_identifier" ||
                ts_node_end_byte(node) >= source.size() || source[ts_node_end_byte(node)] != '*')
                return false;
            while (std::string_view(ts_node_type(ts_node_parent(qualified))) ==
                   "qualified_identifier")
                qualified = ts_node_parent(qualified);
            const auto parameter = ts_node_parent(qualified);
            const auto pointer = ts_node_child_by_field_name(parameter, "declarator", 10);
            const auto params = ts_node_parent(parameter);
            const auto inner = ts_node_parent(params);
            const auto outer = ts_node_parent(inner);
            return std::string_view(ts_node_type(parameter)) == "parameter_declaration" &&
                   std::string_view(ts_node_type(pointer)) == "abstract_pointer_declarator" &&
                   ts_node_start_byte(pointer) == ts_node_end_byte(node) &&
                   std::string_view(ts_node_type(params)) == "parameter_list" &&
                   ts_node_named_child_count(params) == 1 &&
                   std::string_view(ts_node_type(inner)) == "abstract_function_declarator" &&
                   std::string_view(ts_node_type(outer)) == "abstract_function_declarator" &&
                   ts_node_eq(ts_node_child_by_field_name(outer, "declarator", 10), inner);
        }
        for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i)
            if (!self(self, ts_node_child(node, i)))
                return false;
        return true;
    };
    return ts_node_has_error(root) && valid(valid, root);
}

std::optional<std::size_t>
cpp_syntax_arguments(std::string_view text, std::size_t open,
                     const std::function<bool(std::size_t, std::string_view)>& visit);

inline std::size_t
cpp_template_arguments(std::string_view text, std::size_t open,
                       const std::function<bool(std::size_t, std::string_view)>& visit) {
    return cpp_syntax_arguments(text, open, visit).value_or(std::string_view::npos);
}

inline std::size_t cpp_skip_trivia(std::string_view arg, std::size_t start = 0) {
    auto i = arg.find_first_not_of(" \t\r\n\f\v", start);
    while (i != std::string_view::npos &&
           (arg.substr(i).starts_with("/*") || arg.substr(i).starts_with("//"))) {
        const bool line = arg[i + 1] == '/';
        const auto end = arg.find(line ? "\n" : "*/", i + 2);
        i = end == std::string_view::npos
                ? end
                : arg.find_first_not_of(" \t\r\n\f\v", end + (line ? 1 : 2));
    }
    return i;
}

inline bool cpp_argument_present(std::string_view arg) {
    return cpp_skip_trivia(arg) != std::string_view::npos;
}

inline std::size_t cpp_argument_count(std::string_view text, std::size_t open) {
    if (open == std::string_view::npos) {
        return 0;
    }
    std::size_t count = 0;
    cpp_template_arguments(text, open, [&](std::size_t, std::string_view arg) {
        count += cpp_argument_present(arg);
        return true;
    });
    return count;
}

template <typename Facts, typename F>
void cpp_default_arguments(const Facts& facts, std::uint32_t def, std::size_t supplied,
                           std::uint32_t before, F visit) {
    const auto& cpp = *facts.cpp;
    for (std::size_t i = 0; i < cpp.template_default_owner.size(); ++i) {
        const auto owner = cpp.template_default_owner[i];
        if (facts.defs.name_range[cpp.template_definition[owner]].bytes.begin <= before &&
            facts.str(facts.defs.qualified_name[cpp.template_definition[owner]]) ==
                facts.str(facts.defs.qualified_name[def]) &&
            cpp.template_default_parameter[i] >= supplied) {
            visit(facts.str(cpp.template_default_type[i]), cpp.template_definition[owner]);
        }
    }
}

template <typename From, typename Unit, typename Symbol, typename Facts, typename F>
void cpp_visit_defaults(const Unit& unit, Symbol symbol, const Facts& facts, std::string_view text,
                        std::size_t open, F visit) {
    if (open == std::string_view::npos) {
        return;
    }
    cpp_default_arguments(facts, symbol.def, cpp_argument_count(text, open),
                          facts.defs.name_range[symbol.def].bytes.begin, [&](auto arg, auto def) {
                              const auto offset = facts.defs.name_range[def].bytes.begin;
                              const From declaration{.file = symbol.file,
                                                     .offset = offset,
                                                     .point = unit.first_in(symbol.file, offset),
                                                     .owner = std::string(cpp_parent(facts.str(
                                                         facts.defs.qualified_name[def])))};
                              visit(arg, declaration, def);
                          });
}

bool cpp_function_type_parts(std::string_view text,
                             const std::function<void(std::string_view)>& visit, bool& uncertain);

inline bool cpp_unknown_type_argument(std::string_view arg) {
    const auto first = cpp_skip_trivia(arg);
    if (first != std::string_view::npos && arg.substr(first).starts_with("decltype")) {
        const auto paren = cpp_skip_trivia(arg, first + 8);
        if (paren != std::string_view::npos && arg[paren] == '(')
            return true;
    }
    return arg.find_first_of("{}()=+/%!|^") == std::string_view::npos;
}

template <typename From, typename Unit, typename Symbol, typename Facts, typename F, typename R,
          typename Record, typename Defaults>
void cpp_template_facts(std::optional<std::string_view>& kinds, bool& unknown, const Unit& unit,
                        Symbol symbol, const Facts& facts, std::string_view text, std::size_t open,
                        const From& use, F visit, R resolve, Record record, Defaults defaults,
                        int depth) {
    cpp_merge_kinds(kinds, facts, symbol.def, unknown);
    cpp_visit_defaults<From>(
        unit, symbol, facts, text, open, [&](auto arg, const auto& site, auto default_def) {
            const auto& cpp = *facts.cpp;
            const auto evaluate = [&](const auto& self, std::string_view value, const From& place,
                                      int level,
                                      const std::function<void(decltype(symbol))>& accept) -> void {
                if (level > 16) {
                    unknown = true;
                    return;
                }
                const auto path = cpp_normalize_path(cpp_type_name(value));
                if (const auto nested = value.find('<'); nested != std::string_view::npos) {
                    std::optional<std::string_view> nested_kinds;
                    for (const auto& scope : resolve(path, place).found) {
                        for (const auto cls : scope.type) {
                            cpp_merge_kinds(nested_kinds, record(cls.file), cls.def, unknown);
                        }
                    }
                    cpp_template_arguments(
                        value, nested, [&](std::size_t index, std::string_view child) {
                            const auto child_kinds = nested_kinds.value_or(std::string_view{});
                            const char kind = index < child_kinds.size() ? child_kinds[index] : '?';
                            unknown = unknown || kind == '?';
                            if (cpp_type_argument(kind) &&
                                (kind != '?' || cpp_unknown_type_argument(child))) {
                                self(self, child, place, level + 1, accept);
                            }
                            return cpp_single_argument(kind);
                        });
                }
                const auto sep = path.find("::");
                const auto first = path.substr(0, sep);
                for (std::size_t i = 0; i < cpp.template_parameter_owner.size(); ++i) {
                    const auto owner = cpp.template_parameter_owner[i];
                    if (cpp.template_definition[owner] != default_def ||
                        facts.str(cpp.template_parameter_name[i]) != first) {
                        continue;
                    }
                    unknown = true;
                    const auto parameter = cpp.template_parameter_index[i];
                    const auto resolve_actual = [&](std::string_view actual,
                                                    const From& actual_site) {
                        if (sep == std::string_view::npos) {
                            self(self, actual, actual_site, level + 1, accept);
                            return;
                        }
                        const auto member = [&](auto cls) {
                            const auto& target = record(cls.file);
                            const auto& aliases = *target.cpp;
                            for (std::size_t a = 0; a < aliases.member_alias_owner.size(); ++a) {
                                if (aliases.member_alias_owner[a] != cls.def ||
                                    target.str(aliases.member_alias_name[a]) !=
                                        path.substr(sep + 2)) {
                                    continue;
                                }
                                const auto offset = target.defs.name_range[cls.def].bytes.begin;
                                const From alias_site{.file = cls.file,
                                                      .offset = offset,
                                                      .point = unit.first_in(cls.file, offset),
                                                      .owner = std::string(target.str(
                                                          target.defs.qualified_name[cls.def]))};
                                const auto follow = [&](const auto& next, std::string_view alias,
                                                        int alias_depth) -> void {
                                    if (alias_depth > 16) {
                                        unknown = true;
                                        return;
                                    }
                                    const auto name = cpp_normalize_path(cpp_type_name(alias));
                                    for (std::size_t b = 0; b < aliases.member_alias_owner.size();
                                         ++b) {
                                        if (aliases.member_alias_owner[b] == cls.def &&
                                            target.str(aliases.member_alias_name[b]) == name) {
                                            next(next, target.str(aliases.member_alias_target[b]),
                                                 alias_depth + 1);
                                            return;
                                        }
                                    }
                                    self(self, alias, alias_site, alias_depth, accept);
                                };
                                follow(follow, target.str(aliases.member_alias_target[a]),
                                       level + 1);
                            }
                        };
                        self(self, actual, actual_site, level + 1, member);
                    };
                    bool supplied = false;
                    cpp_template_arguments(
                        text, open, [&](std::size_t index, std::string_view actual) {
                            if (index == parameter && cpp_argument_present(actual)) {
                                supplied = true;
                                resolve_actual(actual, use);
                            }
                            return true;
                        });
                    if (!supplied) {
                        defaults(parameter, resolve_actual);
                    }
                    return;
                }
                // Member aliases are not definition rows. Look in the class that
                // declared the alias before trying ordinary type lookup.
                const auto owners = resolve(place.owner, place);
                for (const auto& scope : owners.found) {
                    for (const auto cls : scope.type) {
                        const auto& target = record(cls.file);
                        const auto& aliases = *target.cpp;
                        for (std::size_t a = 0; a < aliases.member_alias_owner.size(); ++a) {
                            if (aliases.member_alias_owner[a] == cls.def &&
                                target.str(aliases.member_alias_name[a]) == path) {
                                self(self, target.str(aliases.member_alias_target[a]), place,
                                     level + 1, accept);
                                return;
                            }
                        }
                    }
                }
                visit(visit, value, {}, place, depth + level + 1);
                const auto scopes = resolve(path, place);
                for (const auto& scope : scopes.found) {
                    for (const auto cls : scope.type) {
                        const auto& target = record(cls.file);
                        const auto& aliases = *target.cpp;
                        bool is_alias = false;
                        for (std::size_t a = 0; a < aliases.member_alias_owner.size(); ++a) {
                            if (aliases.member_alias_owner[a] != cls.def ||
                                target.str(aliases.member_alias_name[a]) !=
                                    target.str(target.defs.name[cls.def])) {
                                continue;
                            }
                            is_alias = true;
                            const auto offset = target.defs.name_range[cls.def].bytes.begin;
                            const From alias_site{.file = cls.file,
                                                  .offset = offset,
                                                  .point = unit.first_in(cls.file, offset),
                                                  .owner = std::string(cpp_parent(target.str(
                                                      target.defs.qualified_name[cls.def])))};
                            self(self, target.str(aliases.member_alias_target[a]), alias_site,
                                 level + 1, accept);
                        }
                        if (!is_alias) {
                            accept(cls);
                        }
                    }
                }
            };
            evaluate(evaluate, arg, site, 0, [](auto) {});
        });
}

template <typename F>
std::size_t cpp_associated_arguments(std::string_view text, std::size_t open,
                                     std::string_view kinds, bool& unknown, F visit) {
    return cpp_template_arguments(text, open, [&](std::size_t index, std::string_view arg) {
        const char kind = index < kinds.size() ? kinds[index] : '?';
        unknown = unknown || kind == '?';
        if (cpp_type_argument(kind) && (kind != '?' || cpp_unknown_type_argument(arg))) {
            visit(arg);
        }
        return cpp_single_argument(kind);
    });
}

template <typename F>
void cpp_visit_type(std::string_view text, bool& unknown, int depth, F visit) {
    if (depth > 16) {
        unknown = true;
    } else if (cpp_function_type_parts(
                   text,
                   [&](std::string_view part) { cpp_visit_type(part, unknown, depth + 1, visit); },
                   unknown)) {
        return;
    } else if (const auto path = cpp_type_name(text); !path.empty()) {
        const auto open =
            text.find('<', static_cast<std::size_t>(path.data() - text.data()) + path.size());
        visit(path, open);
    }
}

template <typename F>
void cpp_member_arguments(std::string_view text, std::size_t open, std::string_view kinds,
                          bool& unknown, const std::string& prefix, std::string_view path,
                          F visit) {
    if (open == std::string_view::npos) {
        return;
    }
    const auto close = cpp_associated_arguments(
        text, open, kinds, unknown, [&](std::string_view arg) { visit(arg, std::string{}); });
    if (close == std::string_view::npos) {
        return;
    }
    auto next = text.find_first_not_of(" \t\r\n\f\v", close + 1);
    while (next != std::string_view::npos &&
           (text.substr(next).starts_with("/*") || text.substr(next).starts_with("//"))) {
        const bool line = text[next + 1] == '/';
        const auto end = text.find(line ? "\n" : "*/", next + 2);
        next = end == std::string_view::npos
                   ? end
                   : text.find_first_not_of(" \t\r\n\f\v", end + (line ? 1 : 2));
    }
    if (next != std::string_view::npos && text.substr(next).starts_with("::")) {
        visit(text.substr(next + 2), prefix + std::string(path) + "::");
    }
}

/// `Box<T>::get` -> `Box::get`: a template's members are looked up by its name.
inline std::string cpp_untemplated(std::string_view path) {
    if (path.find('<') == std::string_view::npos) {
        return std::string(path);
    }
    std::string out;
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (path[i] == '<') {
            const auto end = cpp_template_arguments(path, i, [](auto, auto) { return true; });
            if (end != std::string_view::npos) {
                i = end;
                continue;
            }
        }
        out += path[i];
    }
    return out;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_PATHS_HPP
