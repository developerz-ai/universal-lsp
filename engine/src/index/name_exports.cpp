// The names a file hands a definition out by, when they are not its own: `export default
// make`, `export { make as open }`, `module.exports = make`, Lua's `return make`. Who
// imports it then never writes `make`, so neither the resolver nor a search for the name
// finds the use: what is left to see is the import (NameUses::aliases).
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "index/module_objects.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>
#include <tuple>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::parse::node_text;
using analysis::parse::type_of;
using syntax::becomes_module;
using syntax::field;
using syntax::handed_out;
using syntax::has_token;
using syntax::holder_of;
using syntax::is_module;
using syntax::unquoted;
using syntax::whole_module;

namespace {

/// The name of `var open = exports.open = function () {}`, for the assignment in it: the variable
/// `name` has what is assigned.
std::optional<TSNode> declared_by(TSNode assignment, std::string_view name, std::string_view text) {
    TSNode up = analysis::parse::parent_of(assignment);
    while (!ts_node_is_null(up) &&
           (std::string_view(ts_node_type(up)) == "assignment_expression" ||
            std::string_view(ts_node_type(up)) == "parenthesized_expression")) {
        up = analysis::parse::parent_of(up);
    }
    if (ts_node_is_null(up) || std::string_view(ts_node_type(up)) != "variable_declarator") {
        return std::nullopt;
    }
    const TSNode declared = field(up, "name");
    return node_text(declared, text) == name ? std::optional(declared) : std::nullopt;
}

/// Whether `key` of the Lua field `entry` is a value and no name: `{ [open] = 1 }`.
bool computed(TSNode entry, TSNode key) {
    return has_token(entry, "[") && std::string_view(ts_node_type(key)) == "identifier";
}

/// Whether what is inside a node of this type is no part of the value around it.
bool encloses(std::string_view type) {
    return type.ends_with("_statement") || type.ends_with("_declaration") ||
           type.ends_with("_declarator") || type.ends_with("_body") || type.ends_with("block") ||
           type.ends_with("_definition") || type.find("function") != std::string_view::npos ||
           type.find("class") != std::string_view::npos || type == "program" || type == "chunk";
}

/// Whether nobody takes what the call at bytes [begin, end) gives, `require('./store');` or `await
/// import('./store');`: it is there for what the module runs.
bool only_runs(NameSyntax& syntax, std::string_view text, std::uint32_t begin, std::uint32_t end) {
    constexpr std::string_view await = "await";
    const auto last = text.substr(0, begin).find_last_not_of(" \t\r\n") + 1; // npos + 1 is 0
    if (text.substr(0, last).ends_with(await)) {
        begin = static_cast<std::uint32_t>(last - await.size());
    }
    const auto above = syntax.node(begin, end).above;
    return above == "expression_statement" || above == "chunk" || above == "block"; // Lua has two
}

} // namespace

syntax::ModuleVariables& NameSyntax::module_of(const Tree& tree) {
    const bool lua = tree.language->id() == "lua" || tree.language->id() == "luau";
    return modules_.try_emplace(&tree, ts_tree_root_node(tree.tree.get()), text_, lua)
        .first->second;
}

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
            if (!ts_node_is_null(said) && (ts_node_eq(said, node) || computed(up, said))) {
                return std::nullopt;
            }
            key = ts_node_is_null(said) ? key : unquoted(node_text(said, text_));
            continue;
        }
        // `const api = { open: make }; module.exports = api;`
        if (type == "variable_declarator" && ts_node_eq(field(up, "value"), node) &&
            is_module(field(up, "name"), module_of(*tree))) {
            return by(key.empty() ? whole_module : key);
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

bool NameSyntax::may_hand_out(std::uint32_t begin, std::uint32_t end) {
    // From the root of the tree to a place takes as long as there are comments in the way.
    if (const auto place = told(begin, end); place && place->kind == NamePlace::Kind::text) {
        return false;
    }
    // `open(1)`, `= open`: a key stands behind a brace, a comma, an accessor or a word (`async`).
    const auto code = code_before(begin);
    const bool lua = speech(language_.id()) == speech("lua"); // `{ a = 1; open = 2 }`
    return code != 0 && (lua || text_[code - 1] != ';') &&
           std::string_view("()=+-|&?<>!~^%").find(text_[code - 1]) == std::string_view::npos;
}

std::optional<std::uint32_t> NameSyntax::key_beside(std::string_view name, std::uint32_t at) {
    const Tree* tree = covering(at);
    if (tree == nullptr || !tree->tree || !is_script(tree->language->id())) {
        return std::nullopt;
    }
    TSNode own = analysis::parse::parent_of(
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), at, at + 1));
    if (!ts_node_is_null(own) && type_of(own) == "string") { // `{ 'load'() {} }`
        own = analysis::parse::parent_of(own);
    }
    const TSNode object = ts_node_is_null(own) ? own : analysis::parse::parent_of(own);
    if (ts_node_is_null(object) || type_of(object) != "object") {
        return std::nullopt;
    }
    for (const TSNode each : analysis::parse::named_children(object)) {
        const auto type = type_of(each);
        const TSNode key = type == "pair"                ? field(each, "key")
                           : type == "method_definition" ? field(each, "name")
                                                         : each; // `{ load() {}, fetch }`
        if (!ts_node_is_null(key) && !ts_node_eq(each, own) &&
            unquoted(node_text(key, text_)) == name) {
            return ts_node_start_byte(key);
        }
    }
    return std::nullopt;
}

std::optional<HandOut> NameSyntax::hand_out(std::uint32_t begin, std::uint32_t end) {
    const Tree* tree = covering(begin);
    if (tree == nullptr || !tree->tree) {
        return std::nullopt;
    }
    const bool lua = tree->language->id() == "lua" || tree->language->id() == "luau";
    const TSNode root = ts_tree_root_node(tree->tree.get());
    TSNode node = ts_node_descendant_for_byte_range(root, begin, end);
    TSNode up = ts_node_is_null(node) ? node : analysis::parse::parent_of(node);
    if (ts_node_is_null(up)) {
        return std::nullopt;
    }
    if (std::string_view(ts_node_type(node)).starts_with("string_") ||
        std::string_view(ts_node_type(node)) == "string") { // `exports['open']`, `{ 'open': make }`
        if (std::string_view(ts_node_type(up)) == "string") {
            node = std::exchange(up, analysis::parse::parent_of(up));
        }
        if (unquoted(node_text(node, text_)) != text_.substr(begin, end - begin) ||
            ts_node_is_null(up)) {
            return std::nullopt;
        }
    }
    const auto of = [](TSNode value) {
        return std::pair(ts_node_start_byte(value), ts_node_end_byte(value));
    };
    const std::string_view type = ts_node_type(up);
    if (std::string_view(ts_node_type(node)) == "shorthand_property_identifier") {
        return HandOut{.given = true,
                       .module = becomes_module(up, module_of(*tree)),
                       .value = of(node),
                       .holder = holder_of(up, text_, lua)};
    }
    if (type == "method_definition" && ts_node_eq(field(up, "name"), node)) { // `{ open() {} }`
        const TSNode object = analysis::parse::parent_of(up);
        return HandOut{.given = true,
                       .module = becomes_module(object, module_of(*tree)),
                       .value = of(node),
                       .holder = holder_of(object, text_, lua)};
    }
    if (type == "export_specifier") { // `export { open }`
        const TSNode statement = analysis::parse::parent_of(analysis::parse::parent_of(up));
        const bool own =
            ts_node_is_null(field(up, "alias")) && ts_node_is_null(field(statement, "source"));
        return own ? std::optional(HandOut{.given = true, .module = true, .value = of(node)})
                   : std::nullopt;
    }
    if (type == "pair" || (type == "field" && lua)) {
        const TSNode key = field(up, lua ? "name" : "key");
        const TSNode value = field(up, "value");
        if (ts_node_is_null(key) || ts_node_is_null(value) || !ts_node_eq(key, node) ||
            computed(up, key)) {
            return std::nullopt;
        }
        const TSNode object = analysis::parse::parent_of(up);
        return HandOut{.given = true,
                       .module = becomes_module(object, module_of(*tree)),
                       .value = of(value),
                       .holder = holder_of(object, text_, lua)};
    }
    constexpr std::array members{std::tuple("member_expression", "object", "property"),
                                 std::tuple("subscript_expression", "object", "index"),
                                 std::tuple("dot_index_expression", "table", "field"),
                                 std::tuple("bracket_index_expression", "table", "field")};
    for (const auto& [member, whole, part] : members) {
        if (type != member) {
            continue;
        }
        const TSNode object = field(up, whole);
        const TSNode named = field(up, part);
        if (ts_node_is_null(object) || ts_node_is_null(named) || !ts_node_eq(named, node)) {
            return std::nullopt;
        }
        const bool module =
            is_module(object, module_of(*tree)) && !local(*tree, object); // no parameter `api`
        const auto through = node_text(object, text_);
        const auto holder = std::ranges::all_of(through, name_byte) ? through : std::string_view{};
        if (!module && holder.empty()) {
            return std::nullopt;
        }
        const TSNode above = analysis::parse::parent_of(up);
        const TSNode statement = lua ? analysis::parse::parent_of(above) : above;
        const std::string_view written = analysis::parse::type_of(statement);
        const bool given =
            lua ? written == "assignment_statement" &&
                      ts_node_eq(ts_node_named_child(statement, 0), above)
                : written == "assignment_expression" && ts_node_eq(field(statement, "left"), up);
        const TSNode value = !given ? TSNode{}
                             : lua  ? ts_node_named_child(statement, 1)
                                    : field(statement, "right");
        if (ts_node_is_null(value)) {
            return HandOut{.module = module, .holder = holder};
        }
        return HandOut{
            .given = true,
            .module = module,
            .value =
                of(declared_by(statement, text_.substr(begin, end - begin), text_).value_or(value)),
            .holder = holder};
    }
    return std::nullopt;
}

bool FileNames::has_its_own(const NameSubject& subject) const {
    return !subject.in_file(file_) && tables().has_at_top(subject.name);
}

std::map<std::uint32_t, HandOut> FileNames::hand_outs(const NameSubject& subject) {
    std::map<std::uint32_t, HandOut> out;
    for (auto at = text_.find(subject.name); at != std::string_view::npos && !unread();
         at = text_.find(subject.name, at + 1)) {
        const auto begin = static_cast<std::uint32_t>(at);
        const auto end = begin + static_cast<std::uint32_t>(subject.name.size());
        auto place = whole_word(text_, begin, end) && syntax().may_hand_out(begin, end)
                         ? syntax().hand_out(begin, end)
                         : std::nullopt;
        if (!place) {
            continue;
        }
        for (const auto def : named_at(begin)) {
            const auto node = node_of(def);
            const bool ours = node != kNoIndex && subject.has_node(node);
            place->defines = place->defines || ours;
            place->another = place->another || !ours;
        }
        out.emplace(begin, *place);
    }
    return out;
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
        // At the top of the file, or the name of what stands there, or in what a variable holds:
        // `const api = { open: make }`.
        const auto around = inside == kNone ? kNone : defs.parent[inside];
        const bool value =
            inside != kNone && around == kNone &&
            (defs.kind[inside] == DefKind::constant || defs.kind[inside] == DefKind::variable);
        const bool top = inside == kNone || value ||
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
            // `import './store'` and `require('./store');` only run it, `export * from
            // './store'` leaves the default out, and `import('./store').then(...)` can use all.
            const bool runs =
                (code.starts_with("import") && !code.starts_with("import(")) ||
                (imports.reexport[i] == 0 && only_runs(syntax(), text_, at.begin, at.end));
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

std::string_view NameSyntax::taken_out_of(const Tree& tree, std::uint32_t begin,
                                          std::uint32_t end) const {
    if (!tree.tree) {
        return {};
    }
    const TSNode node =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree.tree.get()), begin, end);
    TSNode up = ts_node_is_null(node) ? node : analysis::parse::parent_of(node);
    if (ts_node_is_null(up)) {
        return {};
    }
    const std::string_view type = ts_node_type(up);
    if (type == "pair_pattern" ? ts_node_eq(field(up, "key"), node)
                               : type == "object_assignment_pattern") { // `{ run = 1 }`
        up = analysis::parse::parent_of(up);
    }
    if (std::string_view(ts_node_type(up)) != "object_pattern") {
        return {};
    }
    const TSNode around = analysis::parse::parent_of(up);
    const std::string_view kind = analysis::parse::type_of(around);
    const TSNode value = kind == "variable_declarator"     ? field(around, "value")
                         : kind == "assignment_expression" ? field(around, "right")
                                                           : TSNode{};
    return !ts_node_is_null(value) && std::string_view(ts_node_type(value)) == "identifier"
               ? node_text(value, text_)
               : std::string_view{};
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
