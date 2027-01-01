#include "analysis/extract/csharp_type_identity.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <cctype>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract {
namespace {

bool identifier(unsigned char c) {
    return c >= 0x80 || std::isalnum(c) != 0 || c == '_';
}

void spaces(std::string_view& text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1);
    }
}

std::string_view word(std::string_view& text) {
    if (text.starts_with('@')) {
        text.remove_prefix(1);
    }
    std::size_t n = 0;
    while (n < text.size() && identifier(static_cast<unsigned char>(text[n]))) {
        ++n;
    }
    const auto name = text.substr(0, n);
    text.remove_prefix(n);
    return name;
}

// Only commas directly in the type argument list count. In particular tuple
// and array-rank commas do not, and a nested construction is one argument.
bool arguments(std::string_view& text, unsigned& arity) {
    std::vector<char> closes{'>'};
    bool has_type = false;
    arity = 1;
    text.remove_prefix(1);
    while (!text.empty()) {
        const auto c = text.front();
        text.remove_prefix(1);
        if (c == closes.back()) {
            closes.pop_back();
            if (closes.empty()) {
                return has_type;
            }
        } else if (c == '>' || c == ')' || c == ']') {
            return false;
        } else if (c == ',' && closes.size() == 1) {
            if (!has_type) {
                return false;
            }
            ++arity;
            has_type = false;
        } else if (c == '<' || c == '(' || c == '[') {
            closes.push_back(c == '<' ? '>' : c == '(' ? ')' : ']');
        } else if (identifier(static_cast<unsigned char>(c))) {
            has_type = true;
        }
    }
    return false;
}

std::string path(std::string_view text, bool type) {
    std::string out;
    spaces(text);
    if (text.starts_with("global::")) {
        out = "global::";
        text.remove_prefix(8);
    }
    for (;;) {
        spaces(text);
        const auto name = word(text);
        if (name.empty()) {
            return {};
        }
        out += name;
        spaces(text);
        if (type) {
            out += '`';
            unsigned count = 0;
            if (text.starts_with('`')) {
                text.remove_prefix(1);
                const auto end = text.find_first_not_of("0123456789");
                if (end == 0 || text.empty()) {
                    return {};
                }
                out += text.substr(0, end);
                text.remove_prefix(end == std::string_view::npos ? text.size() : end);
            } else {
                if (text.starts_with('<') && !arguments(text, count)) {
                    return {};
                }
                out += std::to_string(count);
            }
            spaces(text);
        }
        if (text.empty()) {
            return out;
        }
        if (text.starts_with('.')) {
            text.remove_prefix(1);
        } else if (type && text.starts_with("::")) {
            text.remove_prefix(2);
        } else {
            return {};
        }
        out += '.';
    }
}

bool declares_type(std::string_view kind) {
    return kind == "class_declaration" || kind == "struct_declaration" ||
           kind == "interface_declaration" || kind == "record_declaration" ||
           kind == "enum_declaration" || kind == "delegate_declaration";
}

std::string qualify(std::string owner, std::string_view member) {
    if (!owner.empty() && owner != "global::") {
        owner += '.';
    }
    return owner + std::string(member);
}

std::string syntax_type(TSNode node, std::string_view source, unsigned depth) {
    if (ts_node_is_null(node) || depth == 0 || ts_node_is_missing(node) ||
        ts_node_has_error(node)) {
        return {};
    }
    const auto kind = parse::type_of(node);
    if (kind == "identifier") {
        return path(parse::node_text(node, source), true);
    }
    if (kind == "generic_name") {
        std::string key;
        for (const auto child : parse::named_children(node)) {
            if (parse::type_of(child) == "identifier") {
                key = path(parse::node_text(child, source), false);
            } else if (parse::type_of(child) == "type_argument_list" && !key.empty()) {
                unsigned arity = 0;
                for (const auto arg : parse::named_children(child)) {
                    arity += ts_node_is_extra(arg) ? 0U : 1U;
                }
                return arity == 0 ? std::string{} : key + '`' + std::to_string(arity);
            }
        }
        return {};
    }
    if (kind == "qualified_name" || kind == "alias_qualified_name" ||
        kind == "member_access_expression") {
        const auto right = parse::field(node, "name");
        auto left = parse::field(node, kind == "qualified_name"         ? "qualifier"
                                       : kind == "alias_qualified_name" ? "alias"
                                                                        : "expression");
        if (ts_node_is_null(left)) {
            for (const auto child : parse::named_children(node)) {
                if (!ts_node_is_extra(child) && !ts_node_eq(child, right)) {
                    left = child;
                    break;
                }
            }
        }
        const auto member = syntax_type(right, source, depth - 1);
        const auto owner =
            kind == "alias_qualified_name" && parse::node_text(left, source) == "global"
                ? "global::"
                : syntax_type(left, source, depth - 1);
        return owner.empty() || member.empty() ? std::string{} : qualify(owner, member);
    }
    return {};
}

} // namespace

std::string csharp_written(std::string_view text) {
    return path(text, true);
}

std::string csharp_type(TSNode syntax, std::string_view source) {
    return syntax_type(syntax, source, 64);
}

std::string csharp_reference(TSNode name, std::string_view source) {
    if (ts_node_is_null(name)) {
        return {};
    }
    auto node = name;
    for (auto parent = parse::parent_of(node); !ts_node_is_null(parent);
         parent = parse::parent_of(node)) {
        const auto kind = parse::type_of(parent);
        if (kind == "generic_name" ||
            ((kind == "qualified_name" || kind == "alias_qualified_name") &&
             ts_node_eq(node, parse::field(parent, "name")))) {
            node = parent;
        } else {
            break;
        }
    }
    return csharp_type(node, source);
}

std::string csharp_ref_identity(TSNode name, TSNode owner, RefContext context,
                                std::string_view source) {
    if (context == RefContext::type || context == RefContext::inherit ||
        context == RefContext::instantiate) {
        return csharp_reference(name, source);
    }
    auto member = name;
    auto parent = parse::parent_of(member);
    if (parse::type_of(parent) == "generic_name") {
        member = parent;
        parent = parse::parent_of(parent);
    }
    if (parse::type_of(parent) == "member_access_expression" &&
        ts_node_eq(member, parse::field(parent, "name"))) {
        const auto expression = parse::field(parent, "expression");
        if (parse::type_of(expression) == "object_creation_expression") {
            if (auto key = csharp_type(parse::field(expression, "type"), source); !key.empty()) {
                return std::string(kCSharpInstance) + key;
            }
        }
        return csharp_type(expression, source);
    }
    const auto kind = parse::type_of(parent);
    const auto initializer = parse::parent_of(parent);
    const auto creation = parse::parent_of(initializer);
    const auto typed = kind == "assignment_expression" &&
                               parse::type_of(initializer) == "initializer_expression" &&
                               parse::type_of(creation) == "object_creation_expression"
                           ? parse::field(creation, "type")
                       : kind == "subpattern" ? owner
                                              : TSNode{};
    if (auto key = csharp_type(typed, source); !key.empty()) {
        return std::string(kCSharpInstance) + key;
    }
    return {};
}

std::string csharp_declaration(TSNode declaration, std::string_view source) {
    if (!declares_type(parse::type_of(declaration))) {
        return {};
    }
    std::vector<std::string> parts;
    for (auto node = declaration; !ts_node_is_null(node); node = parse::parent_of(node)) {
        const auto kind = parse::type_of(node);
        if (declares_type(kind)) {
            auto part = path(parse::node_text(parse::field(node, "name"), source), false);
            if (part.empty()) {
                return {};
            }
            TSNode list{};
            for (const auto child : parse::named_children(node)) {
                if (parse::type_of(child) == "type_parameter_list") {
                    list = child;
                    break;
                }
            }
            if (!ts_node_is_null(list) && ts_node_has_error(list)) {
                return {};
            }
            unsigned arity = 0;
            for (const auto param : parse::named_children(list)) {
                arity += parse::type_of(param) == "type_parameter" ? 1U : 0U;
            }
            parts.push_back(part + '`' + std::to_string(arity));
        } else if (kind == "namespace_declaration" || kind == "file_scoped_namespace_declaration") {
            auto space = path(parse::node_text(parse::field(node, "name"), source), false);
            if (space.empty()) {
                return {};
            }
            parts.push_back(std::move(space));
        } else if (kind == "compilation_unit") {
            // A file-scoped namespace precedes all type declarations. Stop at
            // the first member, not at the declaration whose key we are building.
            for (const auto child : parse::named_children(node)) {
                const auto child_kind = parse::type_of(child);
                if (child_kind == "file_scoped_namespace_declaration" &&
                    ts_node_end_byte(child) <= ts_node_start_byte(declaration)) {
                    const auto space = parse::field(child, "name");
                    auto key = path(parse::node_text(space, source), false);
                    if (key.empty()) {
                        return {};
                    }
                    parts.push_back(std::move(key));
                    break;
                }
                if (declares_type(child_kind) || child_kind == "namespace_declaration" ||
                    ts_node_start_byte(child) >= ts_node_start_byte(declaration)) {
                    break;
                }
            }
        }
    }
    std::string out;
    for (auto part = parts.rbegin(); part != parts.rend(); ++part) {
        out = qualify(std::move(out), *part);
    }
    return out;
}

std::string_view csharp_leaf(std::string_view key) {
    return key.substr(key.find_last_of(".:") + 1);
}

std::string csharp_unqualified(std::string_view key) {
    std::string out;
    if (key.starts_with("global::")) {
        key.remove_prefix(8);
    }
    while (!key.empty()) {
        const auto dot = key.find('.');
        out = qualify(std::move(out), key.substr(0, dot).substr(0, key.find('`')));
        key.remove_prefix(dot == std::string_view::npos ? key.size() : dot + 1);
    }
    return out;
}

bool csharp_matches(std::string_view declaration, std::string_view requested) {
    if (declaration.empty() || requested.empty() ||
        csharp_leaf(declaration).find('`') == std::string_view::npos) {
        return false;
    }
    while (!declaration.empty() && !requested.empty()) {
        const auto d = declaration.find('.'), r = requested.find('.');
        const auto defined = declaration.substr(0, d), written = requested.substr(0, r);
        if (defined != written &&
            (defined.find('`') != std::string_view::npos || !written.ends_with("`0") ||
             defined != written.substr(0, written.size() - 2))) {
            return false;
        }
        declaration.remove_prefix(d == std::string_view::npos ? declaration.size() : d + 1);
        requested.remove_prefix(r == std::string_view::npos ? requested.size() : r + 1);
    }
    return declaration.empty() && requested.empty();
}

} // namespace ulsp::analysis::extract
