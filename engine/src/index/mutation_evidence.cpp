#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/path_encoding.hpp"
#include "index/mutation_safety.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::indexer {
namespace {

using namespace analysis::extract;
namespace parse = analysis::parse;

std::string_view spelling(TSNode node, std::string_view text) {
    return parse::node_text(node, text);
}

bool word(std::string_view text, std::string_view name) {
    if (name.empty()) {
        return false;
    }
    const auto continues = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    };
    for (auto at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1)) {
        const auto end = at + name.size();
        if ((at == 0 || !continues(text[at - 1])) &&
            (end == text.size() || !continues(text[end]))) {
            return true;
        }
    }
    return false;
}

std::string_view trim(std::string_view s) {
    const auto start = s.find_first_not_of(" \t\r\n");
    return start == std::string_view::npos
               ? std::string_view{}
               : s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
}

std::string_view unquote(std::string_view text) {
    if (text.size() >= 2 && (text.front() == '"' || text.front() == '\'') &&
        text.back() == text.front()) {
        return text.substr(1, text.size() - 2);
    }
    return {};
}

bool macro_call(std::string_view text, std::string_view macro, std::string_view argument) {
    for (auto at = text.find(macro); !macro.empty() && at != std::string_view::npos;
         at = text.find(macro, at + macro.size())) {
        const auto previous = at == 0 ? ' ' : text[at - 1];
        if (std::isalnum(static_cast<unsigned char>(previous)) != 0 || previous == '_') {
            continue;
        }
        const auto tail = trim(text.substr(at + macro.size()));
        const auto end = tail.find(')');
        const bool call = tail.starts_with('(') && end != std::string_view::npos;
        if (call && trim(tail.substr(1, end - 1)) == argument) {
            return true;
        }
    }
    return false;
}

std::string module_name(std::string_view path) {
    auto module = core::path_to_utf8(core::path_from_utf8(path).replace_extension());
    std::ranges::replace(module, '/', '.');
    if (module.ends_with(".__init__")) {
        module.resize(module.size() - 9);
    }
    return module;
}

struct Evidence {
    const MutationDefinition& from;
    std::string_view name;
    std::string_view owner;
    const std::string& path;
    std::string_view text;
    std::string_view language;
};

std::string_view python_string(const Evidence& e, TSNode node, std::string_view source) {
    const auto value = unquote(source);
    const auto parent = ts_node_parent(node);
    if (e.owner.empty() && (value == module_name(e.from.path) + '.' + std::string(e.name)) &&
        parse::type_of(parent) == "argument_list") {
        const auto call = ts_node_parent(parent);
        const auto function = parse::field(call, "function");
        const auto callee = spelling(function, e.text);
        if (callee == "unittest.mock.patch" || callee == "mock.patch" ||
            (callee == "patch" &&
             e.text.find("from unittest.mock import patch") != std::string_view::npos)) {
            return "Python patch target names the definition";
        }
    }
    if (e.path == e.from.path && value == e.name &&
        names_type(e.from.facts.defs.kind[e.from.def])) {
        if (parse::type_of(parent) == "argument_list") {
            const auto function = parse::field(ts_node_parent(parent), "function");
            const auto callee = spelling(function, e.text);
            if (callee == "typing.cast" ||
                (callee == "cast" &&
                 e.text.find("from typing import cast") != std::string_view::npos)) {
                return "Python cast type string names the definition";
            }
        }
        if (parse::type_of(parent) == "keyword_argument" &&
            spelling(parse::field(parent, "name"), e.text) == "bound") {
            const auto call = ts_node_parent(ts_node_parent(parent));
            const auto function = parse::field(call, "function");
            const auto callee = spelling(function, e.text);
            if (callee == "typing.TypeVar" ||
                (callee == "TypeVar" &&
                 e.text.find("from typing import TypeVar") != std::string_view::npos)) {
                return "Python type bound string names the definition";
            }
        }
    }
    return {};
}

std::string_view attribute(const Evidence& e, TSNode node) {
    const auto n = e.name.ends_with("Attribute") ? e.name.substr(0, e.name.size() - 9) : e.name;
    const auto tag = parse::field(node, "name");
    const auto full = spelling(tag, e.text);
    const auto stem = full.substr(0, full.find('<'));
    const auto dot = stem.rfind('.');
    const auto simple = stem.substr(dot + 1);
    const auto parent = e.from.facts.defs.parent[e.from.def];
    std::string_view scope;
    if (parent != kNone) {
        scope = e.from.facts.str(e.from.facts.defs.qualified_name[parent]);
    }
    const bool qualified = dot != std::string_view::npos;
    const bool matching_scope = qualified ? stem.substr(0, dot) == scope : e.path == e.from.path;
    if ((simple == n || simple == e.name) && matching_scope) {
        return "attribute spelling has no proven exact edit";
    }
    return {};
}

std::string_view preprocessor(const Evidence& e, std::string_view kind, std::string_view source) {
    if (kind == "preproc_include" && e.from.path.ends_with(".c") &&
        (e.from.facts.defs.modifiers[e.from.def] & modifier::static_) != 0) {
        const auto quoted = source.find('"');
        const auto end = quoted == std::string_view::npos ? quoted : source.find('"', quoted + 1);
        if (end != std::string_view::npos) {
            const auto parent = core::path_from_utf8(e.path).parent_path();
            const auto include = core::path_from_utf8(source.substr(quoted + 1, end - quoted - 1));
            const auto target = (parent / include).lexically_normal();
            const auto rest = e.text.substr(
                static_cast<std::size_t>(source.data() - e.text.data()) + source.size());
            if (target == core::path_from_utf8(e.from.path) && word(rest, e.name)) {
                return "included C static has a use in the includer";
            }
        }
    }
    if (kind == "preproc_function_def") {
        const auto paste = source.find("##");
        const auto args = source.find('(');
        const auto close = source.find(')', args);
        if (close < paste && paste != std::string_view::npos && source.starts_with("#define ")) {
            const auto parameter = trim(source.substr(args + 1, close - args - 1));
            const auto left = trim(source.substr(close + 1, paste - close - 1));
            const auto right = trim(source.substr(paste + 2));
            const auto macro = trim(source.substr(8, args - 8));
            const auto offset = static_cast<std::size_t>(source.data() - e.text.data());
            const auto after = offset + source.size();
            if (right == parameter && !left.empty() && e.name.starts_with(left) &&
                macro_call(e.text.substr(after), macro, e.name.substr(left.size()))) {
                return "token paste can generate the selected name";
            }
        }
    }
    const auto& defs = e.from.facts.defs;
    const auto owner = defs.parent[e.from.def];
    if (kind == "preproc_def" && e.path == e.from.path && owner != kNone &&
        names_type(defs.kind[owner]) && holds_value(defs.kind[e.from.def])) {
        const auto start = source.find_first_not_of(" \t", 8);
        const auto end = source.find_first_of(" \t", start);
        if (source.starts_with("#define ") && end != std::string_view::npos &&
            source.find(';', end) != std::string_view::npos) {
            const auto definition = e.text.substr(defs.name_range[owner].bytes.end);
            const auto end_of_type = definition.find('}');
            if (end_of_type != std::string_view::npos && word(source.substr(end), e.name) &&
                word(definition.substr(0, end_of_type), source.substr(start, end - start))) {
                return "macro member declaration can generate the selected member";
            }
        }
    }
    return {};
}

bool global_augmentation(const Evidence& e, TSNode node) {
    const auto kind = parse::type_of(node);
    if (kind != "interface_declaration" && kind != "class_declaration") {
        return false;
    }
    const auto name = spelling(parse::field(node, "name"), e.text);
    if (name != (e.owner.empty() ? e.name : e.owner)) {
        return false;
    }
    auto parent = ts_node_parent(node);
    if (parse::type_of(parent) == "statement_block") {
        parent = ts_node_parent(parent);
    }
    if (parse::type_of(parent) != "ambient_declaration" ||
        !spelling(parent, e.text).starts_with("declare global")) {
        return false;
    }
    if (e.owner.empty()) {
        return names_type(e.from.facts.defs.kind[e.from.def]);
    }
    for (const auto member : parse::named_children(parse::field(node, "body"))) {
        if (spelling(parse::field(member, "name"), e.text) == e.name) {
            return true;
        }
    }
    return false;
}

std::string_view node_hazard(const Evidence& e, TSNode node) {
    const auto kind = parse::type_of(node);
    const auto source = spelling(node, e.text);
    if ((e.language == "c" || e.language == "cpp") && kind.starts_with("preproc_")) {
        return preprocessor(e, kind, source);
    }
    if (e.language == "python" && kind == "string") {
        return python_string(e, node, source);
    }
    if (e.language == "csharp" && kind == "attribute" &&
        names_type(e.from.facts.defs.kind[e.from.def])) {
        return attribute(e, node);
    }
    if ((e.language == "typescript" || e.language == "tsx") && global_augmentation(e, node)) {
        return "global augmentation may declare another part of the symbol";
    }
    if (kind == "message_expression" && !e.owner.empty() &&
        spelling(parse::field(node, "receiver"), e.text) == e.owner) {
        const auto method = parse::field(node, "method");
        if (spelling(method, e.text) == e.name) {
            return "Objective-C message has no proven selector edit";
        }
    }
    return {};
}

} // namespace

std::string_view mutation_node_hazard(const MutationDefinition& from, const std::string& path,
                                      std::string_view text, std::string_view language,
                                      TSNode node) {
    const auto& facts = from.facts;
    const auto parent = facts.defs.parent[from.def];
    const auto owner = parent == kNone ? std::string_view{} : facts.str(facts.defs.name[parent]);
    return node_hazard({from, facts.str(facts.defs.name[from.def]), owner, path, text, language},
                       node);
}

} // namespace ulsp::indexer
