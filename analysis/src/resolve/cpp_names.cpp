#include "cpp_names.hpp"

#include "analysis/grammars.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "file_record.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace ulsp::analysis::resolve {

bool cpp_data_member_parts(TSNode root, std::string_view source,
                           const std::function<void(std::string_view)>& visit) {
    if (ts_node_named_child_count(root) != 2)
        return false;
    const auto alias = ts_node_named_child(root, 0);
    const auto expression = ts_node_named_child(root, 1);
    if (std::string_view(ts_node_type(alias)) != "alias_declaration" ||
        std::string_view(ts_node_type(expression)) != "expression_statement" ||
        ts_node_named_child_count(expression) != 1)
        return false;
    const auto descriptor = ts_node_child_by_field_name(alias, "type", 4);
    if (ts_node_is_null(descriptor) || ts_node_has_error(descriptor))
        return false;
    const auto qualified = ts_node_named_child(expression, 0);
    auto node = qualified;
    while (std::string_view(ts_node_type(node)) == "qualified_identifier")
        node = ts_node_child_by_field_name(node, "name", 4);
    if (std::string_view(ts_node_type(node)) != "pointer_type_declarator" ||
        ts_node_named_child_count(node) != 1 || !ts_node_is_missing(ts_node_named_child(node, 0)))
        return false;
    const auto start = ts_node_start_byte(qualified);
    const auto end = ts_node_start_byte(node);
    if (end < start + 2 || source.substr(end - 2, 2) != "::" || ts_node_end_byte(node) != end + 1 ||
        source[end] != '*')
        return false;
    visit(source.substr(ts_node_start_byte(descriptor),
                        ts_node_end_byte(descriptor) - ts_node_start_byte(descriptor)));
    visit(source.substr(start, end - start - 2));
    return true;
}

bool CppLookup::possible_function_type(std::string_view text, const From& at) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == text.npos || text[first] == '(' || text.find_first_of("{}=+/%!|^") != text.npos)
        return false;
    const auto result = cpp_normalize_path(cpp_type_name(text));
    if (result == "sizeof" || result == "alignof" || result == "decltype" || result == "noexcept")
        return false;
    if (result != "void" && result != "bool" && result != "char" && result != "short" &&
        result != "int" && result != "long" && result != "signed" && result != "unsigned" &&
        result != "float" && result != "double") {
        const auto scopes = resolve_path(result, at);
        if (std::ranges::none_of(scopes.found,
                                 [](const auto& scope) { return !scope.type.empty(); }) &&
            !scopes.found.empty())
            return false;
    }
    bool value = false;
    bool uncertain = false;
    const bool function = cpp_function_type_parts(
        text,
        [&](std::string_view part) {
            const auto name = cpp_normalize_path(cpp_type_name(part));
            const auto split = name.rfind("::");
            if (split == name.npos) {
                value = value || local_binding(name, at).visible;
                return;
            }
            const auto owners = resolve_path(name.substr(0, split), at);
            for (const auto& owner : owners.found) {
                for (const auto file : unit_->tu.files()) {
                    const auto& facts = rec(file).surface();
                    const auto& bindings = facts.bindings;
                    for (std::size_t i = 0; i < bindings.size(); ++i) {
                        const auto scope = bindings.scope[i];
                        const auto scope_name = scope < facts.defs.size()
                                                    ? facts.str(facts.defs.qualified_name[scope])
                                                    : std::string_view{};
                        value =
                            value || (scope_name == owner.space &&
                                      facts.str(bindings.name[i]) == name.substr(split + 2) &&
                                      i < bindings.at.size() && shown(file, bindings.at[i], at));
                    }
                }
            }
        },
        uncertain);
    return function && !uncertain && !value;
}

bool cpp_function_type_parts(std::string_view text,
                             const std::function<void(std::string_view)>& visit, bool& uncertain) {
    if (text.find('(') == std::string_view::npos && text.find("::*") == std::string_view::npos) {
        return false;
    }
    const auto* grammar = find_grammar("cpp");
    if (grammar == nullptr) {
        return false;
    }
    const std::string source = "using __ulsp = " + std::string(text) + ";";
    parse::ParserHandle parser{ts_parser_new()};
    if (!ts_parser_set_language(parser.get(), grammar->language)) {
        return false;
    }
    parse::TreeHandle tree{ts_parser_parse_string(parser.get(), nullptr, source.data(),
                                                  static_cast<std::uint32_t>(source.size()))};
    if (!tree) {
        return false;
    }
    const auto root = ts_tree_root_node(tree.get());
    if (cpp_data_member_parts(root, source, visit))
        return true;
    const auto alias = ts_node_named_child(root, 0);
    const auto descriptor = ts_node_child_by_field_name(alias, "type", 4);
    const auto declarator = ts_node_child_by_field_name(descriptor, "declarator", 10);
    auto has_function = [&](auto&& self, TSNode node) -> bool {
        if (std::string_view(ts_node_type(node)) == "abstract_function_declarator") {
            return true;
        }
        for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
            if (self(self, ts_node_named_child(node, i))) {
                return true;
            }
        }
        return false;
    };
    if (ts_node_is_null(declarator) || !has_function(has_function, declarator)) {
        return false;
    }
    uncertain = uncertain || ts_node_has_error(root);
    auto collect = [&](auto&& self, TSNode node) -> void {
        const auto kind = std::string_view(ts_node_type(node));
        if (kind == "type_descriptor" || kind == "parameter_declaration") {
            const auto type = ts_node_child_by_field_name(node, "type", 4);
            if (!ts_node_is_null(type)) {
                const auto start = ts_node_start_byte(type);
                auto part = std::string_view(source).substr(start, ts_node_end_byte(type) - start);
                if (part.ends_with("::")) {
                    part.remove_suffix(2);
                }
                visit(part);
            }
            const auto nested = ts_node_child_by_field_name(node, "declarator", 10);
            if (!ts_node_is_null(nested)) {
                self(self, nested);
            }
            return;
        }
        for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
            self(self, ts_node_named_child(node, i));
        }
    };
    collect(collect, descriptor);
    return true;
}

namespace {
using extract::DefKind;
using extract::FileFacts;
using extract::Span;

bool scope_kind(DefKind kind) {
    return kind == DefKind::module || kind == DefKind::class_ || kind == DefKind::interface ||
           kind == DefKind::type;
}

/// Innermost namespace or class around each offset in `at` (ascending).
template <class At, class Offset>
std::vector<Sid> owners(StringPool& strings, const FileFacts& facts, const std::vector<At>& at,
                        Offset&& offset) {
    std::vector<Sid> out;
    out.reserve(at.size());
    std::vector<std::uint32_t> open;
    std::uint32_t next = 0;
    const auto& defs = facts.defs;
    for (const auto& item : at) {
        const std::uint32_t begin = offset(item);
        while (next < defs.size() && defs.range[next].bytes.begin < begin) {
            if (scope_kind(defs.kind[next])) {
                open.push_back(next);
            }
            ++next;
        }
        // A path's segments (`namespace a::b {`) share one range: the last is
        // the innermost, and stays on top.
        std::erase_if(open, [&](std::uint32_t d) { return defs.range[d].bytes.end <= begin; });
        out.push_back(strings.intern(open.empty() ? std::string_view{}
                                                  : facts.str(defs.qualified_name[open.back()])));
    }
    return out;
}

template <class Fn>
void each_name(StringPool& strings, FileId file, const FileRecord& record, Fn&& fn) {
    const auto& facts = record.surface();
    if (facts.language != "cpp") {
        return;
    }
    const auto& own = *record.cpp_owners;
    const auto& aliases = facts.namespace_aliases;
    for (std::uint32_t i = 0; i < aliases.size(); ++i) {
        fn(strings.intern(facts.str(aliases.name[i])),
           CppName{file, i, CppName::Kind::alias, own.aliases[i]});
    }
    const auto& usings = facts.cpp->usings;
    for (std::uint32_t i = 0; i < usings.size(); ++i) {
        const auto kind =
            usings.enumerators[i] != 0 ? CppName::Kind::using_enum : CppName::Kind::using_name;
        fn(strings.intern(cpp_last(facts.str(usings.path[i]))),
           CppName{file, i, kind, own.usings[i]});
    }
    const auto& hidden = facts.cpp->hidden;
    for (std::uint32_t i = 0; i < hidden.size(); ++i) {
        fn(strings.intern(facts.str(hidden.name[i])),
           CppName{file, i, CppName::Kind::hidden, own.hidden[i]});
    }
    for (std::uint32_t i = 0; i < facts.cpp->macro.size(); ++i) {
        fn(strings.intern(facts.str(facts.cpp->macro[i])),
           CppName{file, i, CppName::Kind::macro, 0});
    }
}

} // namespace

void CppLookup::template_defaults(
    SymRef symbol, std::size_t parameter, const From& at,
    const std::function<void(std::string_view, const From&)>& visit) const {
    const auto& declaration = rec(symbol.file);
    for (const auto& entry : ws_.names.by_qname(declaration.def_qname[symbol.def])) {
        const auto ref = entry.ref;
        const auto& facts = rec(ref.file).surface();
        if (entry.family != declaration.family ||
            (entry.kind != DefKind::class_ && entry.kind != DefKind::interface &&
             entry.kind != DefKind::type) ||
            !shown(ref.file, facts.defs.name_range[ref.def].bytes.end, at))
            continue;
        const auto& cpp = *facts.cpp;
        for (std::size_t i = 0; i < cpp.template_default_owner.size(); ++i) {
            const auto def = cpp.template_definition[cpp.template_default_owner[i]];
            if (def != ref.def || cpp.template_default_parameter[i] != parameter)
                continue;
            const auto offset = facts.defs.name_range[def].bytes.begin;
            const From site{.file = ref.file,
                            .offset = offset,
                            .point = unit_->tu.last_in(ref.file, offset, at.point),
                            .owner =
                                std::string(cpp_parent(facts.str(facts.defs.qualified_name[def])))};
            visit(facts.str(cpp.template_default_type[i]), site);
        }
    }
}

std::string_view cpp_last(std::string_view path) {
    const auto cut = path.rfind("::");
    return cut == std::string_view::npos ? path : path.substr(cut + 2);
}

CppOwners cpp_owners(StringPool& strings, const FileFacts& facts) {
    const auto begin = [](Span at) { return at.begin; };
    return {
        .directives = owners(strings, facts, facts.namespace_directives.statement, begin),
        .aliases = owners(strings, facts, facts.namespace_aliases.statement, begin),
        .usings = owners(strings, facts, facts.cpp->usings.statement, begin),
        .hidden = owners(strings, facts, facts.cpp->hidden.at, [](std::uint32_t at) { return at; }),
    };
}

void CppNames::add(StringPool& strings, FileId file, const FileRecord& record) {
    each_name(strings, file, record,
              [&](Sid name, const CppName& entry) { names_[name].push_back(entry); });
}

void CppNames::remove(StringPool& strings, FileId file, const FileRecord& record) {
    each_name(strings, file, record, [&](Sid name, const CppName&) {
        if (const auto it = names_.find(name); it != names_.end()) {
            std::erase_if(it->second, [&](const CppName& e) { return e.file == file; });
            if (it->second.empty()) {
                names_.erase(it);
            }
        }
    });
}

std::span<const CppName> CppNames::by_name(Sid name) const {
    const auto it = names_.find(name);
    return it == names_.end() ? std::span<const CppName>{} : std::span<const CppName>(it->second);
}

std::vector<std::pair<Sid, CppName>> cpp_name_set(StringPool& strings, const FileRecord& record) {
    std::vector<std::pair<Sid, CppName>> out;
    each_name(strings, 0, record, [&](Sid name, CppName entry) {
        if (entry.kind == CppName::Kind::hidden || entry.kind == CppName::Kind::macro) {
            entry.row = 0; // the others are in include_signature(), order and all
            out.emplace_back(name, entry);
        }
    });
    std::ranges::sort(out);
    return out;
}

} // namespace ulsp::analysis::resolve
