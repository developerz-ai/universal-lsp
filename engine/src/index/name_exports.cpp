// The names a file hands a definition out by, when they are not its own: `export default
// make`, `export { make as open }`, `module.exports = make`, Lua's `return make`. Who
// imports it then never writes `make`, so neither the resolver nor a search for the name
// finds the use: what is left to see is the import (NameUses::aliases).
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::kNone;
using analysis::parse::node_text;

namespace {

/// The module itself, and what an import takes that names nothing in it.
constexpr std::string_view whole_module = "default";

TSNode field(TSNode node, std::string_view name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

bool has_token(TSNode node, std::string_view token) {
    return std::ranges::any_of(analysis::parse::children(node), [&](TSNode child) {
        return !ts_node_is_named(child) && std::string_view(ts_node_type(child)) == token;
    });
}

std::string_view unquoted(std::string_view text) {
    const bool quoted = text.size() >= 2 && (text.front() == '"' || text.front() == '\'');
    return quoted ? text.substr(1, text.size() - 2) : text;
}

/// What an assignment to `left` hands out: `exports.open` is `open`, `module.exports` the
/// module. Nothing for a place that is no export. Any table of a Lua file may be the one
/// it returns.
std::optional<std::string_view> handed_out(std::string_view left, bool lua) {
    if (lua) {
        const auto dot = left.rfind('.');
        return dot == std::string_view::npos ? std::nullopt : std::optional(left.substr(dot + 1));
    }
    if (left.starts_with("module.")) {
        left.remove_prefix(std::string_view("module.").size());
    }
    if (!left.starts_with("exports")) {
        return std::nullopt;
    }
    left.remove_prefix(std::string_view("exports").size());
    if (left.empty()) {
        return whole_module;
    }
    if (left.starts_with("[") && left.ends_with("]")) {
        return unquoted(left.substr(1, left.size() - 2));
    }
    return left.starts_with('.') ? std::optional(left.substr(1, left.find('.', 1) - 1))
                                 : std::nullopt;
}

/// Whether what is inside a node of this type is no part of the value around it.
bool encloses(std::string_view type) {
    return type.ends_with("_statement") || type.ends_with("_declaration") ||
           type.ends_with("_declarator") || type.ends_with("_body") || type.ends_with("block") ||
           type.ends_with("_definition") || type.find("function") != std::string_view::npos ||
           type.find("class") != std::string_view::npos || type == "program" || type == "chunk";
}

} // namespace

std::optional<std::string> NameSyntax::read_export(std::uint32_t begin, std::uint32_t end) {
    const Tree* tree = covering(begin);
    if (tree == nullptr || !tree->tree) {
        return std::nullopt;
    }
    const std::string_view name = text_.substr(begin, end - begin);
    const bool lua = tree->language->id() == "lua" || tree->language->id() == "luau";
    TSNode node =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), begin, end);
    if (ts_node_is_null(node)) {
        return std::nullopt;
    }
    // The key its value has in the outermost object around it: `{ open: make }`.
    std::string_view key;
    if (std::string_view(ts_node_type(node)).find("shorthand") != std::string_view::npos) {
        key = name;
    }
    const auto by = [&](std::string_view other) {
        return other == name ? std::nullopt : std::optional(std::string(other));
    };
    for (TSNode up = analysis::parse::parent_of(node); !ts_node_is_null(up);
         node = up, up = analysis::parse::parent_of(up)) {
        const std::string_view type = ts_node_type(up);
        if (type == "export_specifier") {
            const TSNode alias = field(up, "alias");
            const TSNode statement = analysis::parse::parent_of(analysis::parse::parent_of(up));
            const bool ours = ts_node_is_null(field(statement, "source"));
            return ts_node_is_null(alias) || !ours ? std::nullopt
                                                   : by(unquoted(node_text(alias, text_)));
        }
        if (type == "export_statement") {
            const bool value = has_token(up, "default") || has_token(up, "=");
            return value && key != name ? by(whole_module) : std::nullopt;
        }
        if (type == "return_statement" && lua) {
            const TSNode above = analysis::parse::parent_of(up);
            const bool returned = std::string_view(ts_node_type(above)) == "chunk";
            return returned ? by(key.empty() ? whole_module : key) : std::nullopt;
        }
        if (type == "assignment_expression" || type == "assignment_statement") {
            const TSNode left = lua ? ts_node_named_child(up, 0) : field(up, "left");
            if (ts_node_eq(left, node)) {
                return std::nullopt;
            }
            if (const auto place = handed_out(node_text(left, text_), lua)) {
                return by(*place == whole_module && !key.empty() ? key : *place);
            }
        }
        if (type == "pair" || (type == "field" && lua)) {
            const TSNode said = field(up, lua ? "name" : "key");
            if (!ts_node_is_null(said) && ts_node_eq(said, node)) {
                return std::nullopt;
            }
            key = ts_node_is_null(said) ? key : unquoted(node_text(said, text_));
            continue;
        }
        // `export default make()`, `new Make()`, `make.with(1)`: something else is.
        for (const std::string_view part : {"function", "constructor", "object"}) {
            const TSNode used = field(up, part);
            if (!ts_node_is_null(used) && ts_node_eq(used, node)) {
                return std::nullopt;
            }
        }
        // `export default function make() {}`: the name of what is handed out.
        const TSNode named = field(up, "name");
        const bool defines = !ts_node_is_null(named) && ts_node_eq(named, node) &&
                             (type.find("function") != std::string_view::npos ||
                              type.find("class") != std::string_view::npos);
        if (!defines && type != "assignment_expression" && encloses(type)) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::vector<std::string> FileNames::exported_as(const NameSubject& subject) {
    std::vector<std::string> out;
    if (subject.name == module_function && language_->id() != "lua") {
        return {std::string(whole_module)}; // `module.exports = () => {}`
    }
    const auto& defs = facts_->defs;
    for (auto at = text_.find(subject.name); at != std::string_view::npos;
         at = text_.find(subject.name, at + 1)) {
        const auto begin = static_cast<std::uint32_t>(at);
        const auto end = begin + static_cast<std::uint32_t>(subject.name.size());
        if (!whole_word(text_, begin, end)) {
            continue;
        }
        const auto inside = enclosing(begin);
        // At the top of the file, or the name of what stands there.
        const auto around = inside == kNone ? kNone : defs.parent[inside];
        const bool top = inside == kNone ||
                         (begin < defs.name_range[inside].bytes.end &&
                          (around == kNone || facts_->str(defs.name[around]) == module_function));
        if (!top) {
            continue;
        }
        if (auto said = syntax().exported_as(begin, end);
            said && std::ranges::find(out, *said) == out.end()) {
            out.push_back(std::move(*said));
        }
    }
    return out;
}

std::vector<std::uint32_t> FileNames::imports_of(std::uint32_t file,
                                                 const std::vector<std::string>& names) {
    std::vector<std::uint32_t> out;
    const auto& imports = facts_->imports;
    const auto named = [&](std::string_view name) {
        return std::ranges::find(names, name) != names.end();
    };
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        if (outside(facts_->str(imports.spec[i]))) {
            continue;
        }
        if (const auto files = targets(i); std::ranges::find(files, file) == files.end()) {
            continue;
        }
        const auto at = imports.range[i].bytes;
        const auto code = text_.substr(at.begin, at.end - at.begin);
        bool takes = false;
        if (imports.bound_count[i] == 0) {
            // `import './store'` only runs it, `export * from './store'` leaves the
            // default out, and `import('./store').then(...)` can use all of it.
            const bool runs = code.starts_with("import") && !code.starts_with("import(");
            takes =
                imports.reexport[i] != 0
                    ? std::ranges::any_of(names, [](const auto& n) { return n != whole_module; })
                    : !runs;
        }
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto bound = facts_->str(imports.bound_names[imports.first_bound[i] + k]);
            const auto taken = facts_->str(imports.exported_names[imports.first_bound[i] + k]);
            const bool all = taken.empty() || taken == analysis::extract::kWholeModule;
            takes = takes || (all ? bound != "*" : named(taken));
        }
        if (takes) {
            out.push_back(at.begin);
        }
    }
    return out;
}

bool holds_module(std::string_view text, std::string_view name) {
    const auto after = [&](std::size_t at) {
        return text.substr(std::min(text.find_first_not_of(" \t\r\n", at), text.size()));
    };
    for (auto at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1)) {
        if (at > 0 && name_byte(text[at - 1])) {
            continue;
        }
        auto rest = after(at + name.size());
        if (!rest.starts_with('=')) {
            continue;
        }
        rest = after(static_cast<std::size_t>(rest.data() - text.data()) + 1);
        if (rest.starts_with("await")) {
            rest = after(static_cast<std::size_t>(rest.data() - text.data()) + 5);
        }
        if (rest.starts_with("import(") || rest.starts_with("require(")) {
            return true;
        }
    }
    return false;
}

bool NameSyntax::beside_import(const Tree& tree, std::uint32_t begin, std::uint32_t end) const {
    TSNode node = ts_node_descendant_for_byte_range(ts_tree_root_node(tree.tree.get()), begin, end);
    while (!ts_node_is_null(node)) {
        const std::string_view type = ts_node_type(node);
        if (type.ends_with("_statement") || type.ends_with("_declaration")) {
            const auto code = node_text(node, text_);
            return code.find("import(") != std::string_view::npos ||
                   code.find("require(") != std::string_view::npos;
        }
        node = analysis::parse::parent_of(node);
    }
    return false;
}

} // namespace ulsp::indexer
