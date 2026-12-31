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
#include <deque>
#include <iterator>

namespace ulsp::indexer {
namespace {

using namespace analysis::extract;
namespace parse = analysis::parse;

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
        auto entry = trim(text.substr(0, end));
        if (entry.starts_with('[')) {
            char quote = 0;
            for (std::size_t i = 0; i < entry.size(); ++i) {
                const auto c = entry[i];
                if (quote != 0) {
                    if (c == quote) {
                        quote = 0;
                    } else if (c == '\\' && quote == '"') {
                        ++i;
                    }
                } else if (c == '\'' || c == '"') {
                    quote = c;
                } else if (c == '#') {
                    entry = trim(entry.substr(0, i));
                    break;
                }
            }
        }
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

struct ElixirAlias {
    std::string alias;
    std::string library;
};

void elixir_aliases(std::string_view text, std::string_view target, std::vector<ElixirAlias>& out) {
    if (target.empty()) {
        return;
    }
    const auto prefix = "alias " + std::string(target) + ", as:";
    const auto callback = text.find("defmacro __using__");
    const auto quote = text.find("quote do", callback);
    const auto found = text.find(prefix, quote);
    if (found == std::string_view::npos) {
        return;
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

std::optional<MutationBlocker> elixir_use(const MutationDefinition& from, const std::string& path,
                                          std::string_view bytes, std::string_view target,
                                          std::span<const ElixirAlias> aliases,
                                          const NameScan& scan) {
    const auto prefix = "alias " + std::string(target) + ", as:";
    std::string local;
    std::uint32_t line = 0;
    const auto name = from.facts.str(from.facts.defs.name[from.def]);
    std::vector<const ElixirAlias*> used;
    for (const auto& alias : aliases) {
        if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
            return MutationBlocker{"mutation evidence scan stopped", path, 1};
        }
        if (word(bytes, "use " + alias.library)) {
            used.push_back(&alias);
        }
    }
    auto text = bytes;
    while (!text.empty()) {
        if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
            return MutationBlocker{"mutation evidence scan stopped", path, line + 1};
        }
        ++line;
        const auto end = text.find('\n');
        const auto now = trim(text.substr(0, end));
        if (now.starts_with("defmodule ")) {
            local.clear();
        } else if (now.starts_with(prefix)) {
            local = trim(now.substr(prefix.size()));
        }
        const auto mentions = [&](std::string_view alias) {
            return !alias.empty() && word(now, std::string(alias) + '.' + std::string(name));
        };
        if (now.starts_with("@spec ") && mentions(local)) {
            return MutationBlocker{"Elixir spec refers to the type through an alias", path, line};
        }
        for (const auto* alias : used) {
            if (mentions(alias->alias)) {
                return MutationBlocker{"Elixir macro can inject the alias used here", path, line};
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
        return lang == "swift";
    }
    if (l == "csharp" && !names_type(from.facts.defs.kind[from.def])) {
        return false;
    }
    return (l == "csharp" || l == "gdscript" || l == "elixir" || l == "typescript" || l == "tsx" ||
            l == "objc") &&
           lang == l;
}

} // namespace

std::optional<MutationBlocker> mutation_uses(const IndexSnapshot& snap,
                                             std::span<const MutationDefinition> definitions,
                                             const NameScan& scan,
                                             std::optional<std::string_view> destination) {
    struct Subject {
        const MutationDefinition* from;
        std::string_view name;
        std::string_view owner;
        std::vector<ElixirAlias> aliases;
        bool wrapped = false;
        bool builtin_wrapper = false;
        bool global = false;
    };

    std::vector<Subject> subjects;
    for (const auto& from : definitions) {
        const auto& facts = from.facts;
        const auto parent = facts.defs.parent[from.def];
        const auto owner =
            parent == kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[parent]);
        std::string_view declaration;
        if (facts.language == "swift" && holds_value(facts.defs.kind[from.def])) {
            const auto range = facts.defs.range[from.def].bytes;
            const auto name = facts.defs.name_range[from.def].bytes;
            declaration = from.text.substr(range.begin, name.begin - range.begin);
        }
        const bool wrapped = declaration.find('@') != std::string_view::npos;
        const bool builtin_wrapper = word(declaration, "State") || word(declaration, "Binding");
        subjects.push_back({&from,
                            facts.str(facts.defs.name[from.def]),
                            owner,
                            {},
                            wrapped,
                            builtin_wrapper,
                            facts.is_script()});
    }

    struct HeldFile {
        std::uint32_t file;
        FileText text;
        std::unique_ptr<SyntaxText> syntax;
    };

    std::deque<HeldFile> files;
    constexpr std::size_t max_parse_bytes = std::size_t{16} * 1024 * 1024;
    auto budget = std::min(scan.most_parsed, max_parse_bytes);
    // Keep each mapping or live buffer alive once, including Elixir providers used below.
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& rec = *snap.files()[file];
        if ((scan.only && !std::ranges::binary_search(*scan.only, file)) ||
            !std::ranges::any_of(subjects, [&](const auto& subject) {
                return relevant(*subject.from, rec.language(), rec.path);
            })) {
            continue;
        }
        if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
            return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
        }
        files.push_back({file, FileText(scan, rec.path), {}});
        const auto& text = files.back().text;
        if (!text.present()) {
            return MutationBlocker{"mutation evidence could not be read", rec.path, 1};
        }
        if (rec.language() == "elixir") {
            for (auto& subject : subjects) {
                if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
                    return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
                }
                elixir_aliases(text.view(), subject.owner, subject.aliases);
            }
        }
        if (rec.language() == "typescript" || rec.language() == "tsx") {
            for (auto& subject : subjects) {
                if (subject.global || subject.from->path != rec.path) {
                    continue;
                }
                auto& syntax = files.back().syntax;
                if (!syntax) {
                    const auto* language = snap.languages().find(rec.language());
                    if (!language) {
                        continue;
                    }
                    if (text.view().size() > budget) {
                        return MutationBlocker{"mutation evidence exceeds the scan budget",
                                               rec.path, 1};
                    }
                    budget -= text.view().size();
                    syntax = std::make_unique<SyntaxText>(*language, snap.languages(), text.view(),
                                                          scan.stop);
                }
                const auto* tree = syntax->covering(0, scan.stop);
                if (!tree) {
                    return MutationBlocker{"mutation evidence could not be parsed", rec.path, 1};
                }
                const auto name = subject.from->facts.defs.name_range[subject.from->def].bytes;
                auto node = ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()),
                                                              name.begin, name.end);
                for (; !ts_node_is_null(node); node = ts_node_parent(node)) {
                    if (analysis::parse::type_of(node) == "ambient_declaration" &&
                        analysis::parse::node_text(node, text.view())
                            .starts_with("declare global")) {
                        subject.global = true;
                        break;
                    }
                }
            }
        }
    }
    for (auto& held : files) {
        const auto& rec = *snap.files()[held.file];
        const auto bytes = held.text.view();
        std::vector<const Subject*> candidates;
        for (const auto& subject : subjects) {
            const auto& from = *subject.from;
            const auto& facts = from.facts;
            const auto name = subject.name;
            if (!relevant(from, rec.language(), rec.path)) {
                continue;
            }
            if ((facts.language == "typescript" || facts.language == "tsx") && !subject.global) {
                continue;
            }
            if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
                return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
            }
            if (facts.language == "python" && rec.path != from.path &&
                module_name(rec.path) == module_name(from.path) && rec.extracted) {
                if (core::hash128(bytes) != rec.content) {
                    return MutationBlocker{"matching Python stub or implementation changed",
                                           rec.path, 1};
                }
                const auto& stub = rec.extracted->facts();
                for (std::uint32_t d = 0; d < stub.defs.size(); ++d) {
                    if (stub.str(stub.defs.qualified_name[d]) ==
                        facts.str(facts.defs.qualified_name[from.def])) {
                        return MutationBlocker{
                            "Python stub and implementation are not edited together", rec.path,
                            stub.defs.name_range[d].start_line + 1};
                    }
                }
            }
            if (rec.path == "pyproject.toml") {
                if (auto reason = script_entry(from, name, rec.path, bytes)) {
                    return reason;
                }
                continue;
            }
            if (facts.language == "gdscript" && rec.path != from.path && rec.extracted &&
                bytes.find("extends \"res://" + std::string(from.path) + '"') !=
                    std::string_view::npos) {
                if (core::hash128(bytes) != rec.content) {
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
            if (subject.wrapped && (word(bytes, std::string("$") + std::string(name)) ||
                                    word(bytes, std::string("_") + std::string(name)) ||
                                    (rec.path == from.path && subject.builtin_wrapper))) {
                return MutationBlocker{
                    "wrapped property may have generated backing or projection names", rec.path, 1};
            }
            if (facts.language == "swift") {
                if ((name == "description" || destination == "description") &&
                    holds_value(facts.defs.kind[from.def]) && !subject.owner.empty() &&
                    (facts.defs.modifiers[from.def] & modifier::static_) == 0) {
                    if (!rec.extracted || core::hash128(bytes) != rec.content) {
                        return MutationBlocker{
                            "Swift runtime hook conformance could not be checked", rec.path, 1};
                    }
                    const auto& other = rec.extracted->facts();
                    for (std::uint32_t r = 0; r < other.refs.size(); ++r) {
                        if (other.refs.context[r] != RefContext::inherit) {
                            continue;
                        }
                        const auto owner = other.refs.enclosing[r];
                        // Any supertype can transitively require description, including
                        // protocols supplied outside the indexed workspace.
                        // A cross-file extension may have no local owner row.
                        // Without a proven owner it cannot exclude this type.
                        if (owner == kNone ||
                            other.str(other.defs.qualified_name[owner]) == subject.owner) {
                            return MutationBlocker{"runtime hook conformance may be declared here",
                                                   rec.path, other.refs.range[r].start_line + 1};
                        }
                    }
                }
                continue;
            }
            const bool c = facts.language == "c" || facts.language == "cpp";
            const auto short_name =
                name.ends_with("Attribute") ? name.substr(0, name.size() - 9) : name;
            if (c ? bytes.find('#') == std::string_view::npos
                  : bytes.find(name) == std::string_view::npos &&
                        (facts.language != "csharp" ||
                         bytes.find(short_name) == std::string_view::npos)) {
                continue;
            }
            if (facts.language == "elixir" && !subject.owner.empty()) {
                if (auto reason =
                        elixir_use(from, rec.path, bytes, subject.owner, subject.aliases, scan)) {
                    return reason;
                }
                continue;
            }
            candidates.push_back(&subject);
        }
        if (candidates.empty()) {
            continue;
        }
        const auto* language = snap.languages().find(rec.language());
        if (!language) {
            continue;
        }
        if (!held.syntax) {
            if (bytes.size() > budget) {
                return MutationBlocker{"mutation evidence exceeds the scan budget", rec.path, 1};
            }
            budget -= bytes.size();
            held.syntax =
                std::make_unique<SyntaxText>(*language, snap.languages(), bytes, scan.stop);
        }
        const auto* tree = held.syntax->covering(0, scan.stop);
        if (!tree) {
            return MutationBlocker{"mutation evidence could not be parsed", rec.path, 1};
        }
        std::vector<TSNode> pending{ts_tree_root_node(tree->tree.get())};
        while (!pending.empty()) {
            if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
                return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
            }
            const auto current = pending.back();
            pending.pop_back();
            for (const auto* subject : candidates) {
                if (auto reason = mutation_node_hazard(*subject->from, rec.path, bytes,
                                                       rec.language(), current);
                    !reason.empty()) {
                    return MutationBlocker{std::string(reason), rec.path,
                                           ts_node_start_point(current).row + 1};
                }
            }
            const auto first_child = std::ssize(pending);
            for (const auto child : parse::named_children(current)) {
                pending.push_back(child);
            }
            std::reverse(pending.begin() + first_child, pending.end());
        }
        held.syntax.reset();
    }
    return std::nullopt;
}

} // namespace ulsp::indexer
