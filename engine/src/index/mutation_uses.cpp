#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "index/file_text.hpp"
#include "index/mutation_safety.hpp"
#include "index/syntax_text.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>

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

std::optional<MutationBlocker> script_entry(const MutationDefinition& from, std::string_view name,
                                            const std::string& path, std::string_view text) {
    const auto target = module_name(from.path) + ':' + std::string(name);
    bool scripts = false;
    std::uint32_t line = 1;
    while (!text.empty()) {
        const auto end = text.find('\n');
        const auto entry = trim(text.substr(0, end));
        if (entry.starts_with('[')) {
            scripts = entry == "[project.scripts]" || entry == "[project.gui-scripts]" ||
                      entry.starts_with("[project.entry-points.");
        } else if (const auto eq = entry.find('='); scripts && eq != std::string_view::npos) {
            const auto value = trim(entry.substr(eq + 1));
            if (value.starts_with('"') || value.starts_with('\'')) {
                const auto last = value.find(value.front(), 1);
                const bool found = last != std::string_view::npos;
                if (found && unquote(value.substr(0, last + 1)) == target) {
                    return MutationBlocker{"Python entry point names the definition", path, line};
                }
            }
        }
        if (end == std::string_view::npos) {
            break;
        }
        text.remove_prefix(end + 1);
        ++line;
    }
    return std::nullopt;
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
    if (e.language == "swift" && e.path == e.from.path && kind == "property_declaration") {
        const auto name = e.from.facts.defs.name_range[e.from.def].bytes;
        if (ts_node_start_byte(node) <= name.begin && name.end <= ts_node_end_byte(node) &&
            source.starts_with('@')) {
            const auto annotation = source.substr(0, name.begin - ts_node_start_byte(node));
            if (word(annotation, "State") || word(annotation, "Binding") ||
                e.text.find(std::string("$") + std::string(e.name)) != std::string_view::npos ||
                word(e.text, std::string("_") + std::string(e.name))) {
                return "wrapped property may have generated backing or projection names";
            }
        }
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

struct ElixirAlias {
    std::string alias;
    std::string library;
};

std::vector<ElixirAlias> elixir_aliases(const IndexSnapshot& snap, const MutationDefinition& from,
                                        std::string_view target, const NameScan& scan) {
    if (from.facts.language != "elixir" || target.empty()) {
        return {};
    }
    const auto prefix = "alias " + std::string(target) + ", as:";
    std::vector<ElixirAlias> out;
    for (const auto& rec : snap.files()) {
        if (rec->language() != "elixir" || scan.stop.stop_requested() ||
            (scan.expired && scan.expired())) {
            continue;
        }
        const FileText file(scan, rec->path);
        const auto text = file.view();
        const auto callback = text.find("defmacro __using__");
        const auto quote = text.find("quote do", callback);
        const auto found = text.find(prefix, quote);
        if (found == std::string_view::npos) {
            continue;
        }
        const auto tail = text.substr(found + prefix.size());
        const auto alias = trim(tail.substr(0, tail.find('\n')));
        const auto start = text.find("defmodule ");
        if (start != std::string_view::npos && !alias.empty()) {
            const auto module = text.substr(start + 10);
            out.push_back(
                {std::string(alias), std::string(module.substr(0, module.find_first_of(" \t\n")))});
        }
    }
    return out;
}

std::optional<MutationBlocker> elixir_use(const Evidence& e, std::string_view target,
                                          std::span<const ElixirAlias> aliases) {
    const auto prefix = "alias " + std::string(target) + ", as:";
    std::string local;
    std::uint32_t line = 0;
    auto text = e.text;
    while (!text.empty()) {
        ++line;
        const auto end = text.find('\n');
        const auto now = trim(text.substr(0, end));
        if (now.starts_with("defmodule ")) {
            local.clear();
        } else if (now.starts_with(prefix)) {
            local = trim(now.substr(prefix.size()));
        }
        const auto mentions = [&](std::string_view alias) {
            return !alias.empty() && word(now, std::string(alias) + '.' + std::string(e.name));
        };
        if (now.starts_with("@spec ") && mentions(local)) {
            return MutationBlocker{"Elixir spec refers to the type through an alias", e.path, line};
        }
        for (const auto& alias : aliases) {
            if (mentions(alias.alias) && word(e.text, "use " + alias.library)) {
                return MutationBlocker{"Elixir macro can inject the alias used here", e.path, line};
            }
        }
        if (end == std::string_view::npos) {
            break;
        }
        text.remove_prefix(end + 1);
    }
    return std::nullopt;
}

bool relevant(const MutationDefinition& from, std::string_view lang, std::string_view path) {
    const auto l = from.facts.language;
    if (l == "cpp" || l == "c") {
        return lang == "c" || lang == "cpp";
    }
    if (l == "python") {
        return lang == "python" || path == "pyproject.toml";
    }
    if (l == "swift") {
        return path == from.path;
    }
    return (l == "csharp" || l == "gdscript" || l == "elixir" || l == "typescript" || l == "tsx" ||
            l == "objc") &&
           lang == l;
}

} // namespace

std::optional<MutationBlocker> mutation_uses(const IndexSnapshot& snap,
                                             const MutationDefinition& from, const NameScan& scan) {
    const auto& facts = from.facts;
    const auto name = facts.str(facts.defs.name[from.def]);
    const auto parent = facts.defs.parent[from.def];
    const auto owner = parent == kNone ? std::string_view{} : facts.str(facts.defs.name[parent]);
    const auto qualified_owner =
        parent == kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[parent]);
    const auto aliases = elixir_aliases(snap, from, qualified_owner, scan);
    constexpr std::size_t max_parse_bytes = std::size_t{16} * 1024 * 1024;
    auto budget = std::min(scan.most_parsed, max_parse_bytes);
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& rec = *snap.files()[file];
        if (!relevant(from, rec.language(), rec.path) ||
            (scan.only && !std::ranges::binary_search(*scan.only, file))) {
            continue;
        }
        if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
            return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
        }
        const FileText text(scan, rec.path);
        if (!text.present()) {
            return MutationBlocker{"mutation evidence could not be read", rec.path, 1};
        }
        if (facts.language == "python" && rec.path != from.path &&
            module_name(rec.path) == module_name(from.path) && rec.extracted) {
            if (core::hash128(text.view()) != rec.content) {
                return MutationBlocker{"matching Python stub or implementation changed", rec.path,
                                       1};
            }
            const auto& stub = rec.extracted->facts();
            for (std::uint32_t d = 0; d < stub.defs.size(); ++d) {
                if (stub.str(stub.defs.qualified_name[d]) ==
                    facts.str(facts.defs.qualified_name[from.def])) {
                    return MutationBlocker{"Python stub and implementation are not edited together",
                                           rec.path, stub.defs.name_range[d].start_line + 1};
                }
            }
        }
        if (rec.path == "pyproject.toml") {
            if (auto reason = script_entry(from, name, rec.path, text.view())) {
                return reason;
            }
            continue;
        }
        if (facts.language == "gdscript" && rec.path != from.path && rec.extracted &&
            text.view().find("extends \"res://" + std::string(from.path) + '"') !=
                std::string_view::npos) {
            if (core::hash128(text.view()) != rec.content) {
                return MutationBlocker{"potential GDScript override changed", rec.path, 1};
            }
            const auto& child = rec.extracted->facts();
            for (std::uint32_t d = 0; d < child.defs.size(); ++d) {
                if (callable(child.defs.kind[d]) && child.str(child.defs.name[d]) == name) {
                    return MutationBlocker{"GDScript override may need a joint edit", rec.path,
                                           child.defs.name_range[d].start_line + 1};
                }
            }
        }
        const bool c = facts.language == "c" || facts.language == "cpp";
        const auto bytes = text.view();
        if (c ? bytes.find('#') == std::string_view::npos
              : bytes.find(name) == std::string_view::npos && facts.language != "csharp") {
            continue;
        }
        if (facts.language == "elixir" && parent != kNone) {
            const Evidence e{from, name, owner, rec.path, bytes, rec.language()};
            if (auto reason = elixir_use(e, qualified_owner, aliases)) {
                return reason;
            }
            continue;
        }
        const auto* language = snap.languages().find(rec.language());
        if (!language) {
            continue;
        }
        if (bytes.size() > budget) {
            return MutationBlocker{"mutation evidence exceeds the scan budget", rec.path, 1};
        }
        budget -= bytes.size();
        const SyntaxText syntax(*language, snap.languages(), bytes, scan.stop);
        const auto* tree = syntax.covering(0, scan.stop);
        if (!tree) {
            return MutationBlocker{"mutation evidence could not be parsed", rec.path, 1};
        }
        const Evidence e{from, name, owner, rec.path, bytes, rec.language()};
        std::vector<TSNode> pending{ts_tree_root_node(tree->tree.get())};
        while (!pending.empty()) {
            if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
                return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
            }
            const auto current = pending.back();
            pending.pop_back();
            if (auto reason = node_hazard(e, current); !reason.empty()) {
                return MutationBlocker{std::string(reason), rec.path,
                                       ts_node_start_point(current).row + 1};
            }
            const auto first_child = std::ssize(pending);
            for (const auto child : parse::named_children(current)) {
                pending.push_back(child);
            }
            // Keep the first blocker in source order on the LIFO stack.
            std::reverse(pending.begin() + first_child, pending.end());
        }
    }
    return std::nullopt;
}

} // namespace ulsp::indexer
