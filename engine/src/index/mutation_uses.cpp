#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/path_encoding.hpp"
#include "index/attribute_names.hpp"
#include "index/cleared_files.hpp"
#include "index/file_now.hpp"
#include "index/file_text.hpp"
#include "index/mutation_safety.hpp"
#include "index/mutation_text.hpp"
#include "index/name_syntax.hpp"
#include "index/syntax_text.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <utility>

namespace ulsp::indexer {
namespace {

using namespace analysis::extract;
namespace parse = analysis::parse;
constexpr std::string_view kGlobal = "declare global";
constexpr std::string_view kDescription = "description"; // of Swift's CustomStringConvertible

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
                                          std::string_view bytes,
                                          std::span<const ElixirAlias> aliases,
                                          const NameScan& scan) {
    std::uint32_t line = 0;
    const auto name = from.facts.str(from.facts.defs.name[from.def]);
    std::vector<const ElixirAlias*> used;
    for (const auto& alias : aliases) {
        if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
            return MutationBlocker{"mutation evidence scan stopped", path, 1};
        }
        if (has_word(bytes, "use " + alias.library)) {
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
        const auto mentions = [&](std::string_view alias) {
            return !alias.empty() && has_word(now, std::string(alias) + '.' + std::string(name));
        };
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

/// Whether a definition of TypeScript is a global one: of a script, or in a `declare global`. True
/// where its text could not be read.
bool is_global(const IndexSnapshot& snap, const MutationDefinition& of, const NameScan& scan) {
    if (of.facts.language != "typescript" && of.facts.language != "tsx") {
        return false;
    }
    if (of.facts.is_script() || of.text.find(kGlobal) == std::string_view::npos) {
        return of.facts.is_script();
    }
    const auto* language = snap.languages().find(of.facts.language);
    if (language == nullptr) {
        return true;
    }
    const auto tree = parse::parse({language->ts_language(), of.text, nullptr, {}}, scan.stop);
    if (!tree) {
        return true;
    }
    const auto name = of.facts.defs.name_range[of.def].bytes;
    auto node = ts_node_descendant_for_byte_range(ts_tree_root_node(tree.value().get()), name.begin,
                                                  name.end);
    while (!ts_node_is_null(node) && (parse::type_of(node) != "ambient_declaration" ||
                                      !parse::node_text(node, of.text).starts_with(kGlobal))) {
        node = parse::parent_of(node);
    }
    return !ts_node_is_null(node);
}

/// A definition, and what of it every file is asked for.
struct Subject {
    Subject(const MutationDefinition& of, bool is_global)
        : from(&of), name(of.facts.str(of.facts.defs.name[of.def])),
          parent(of.facts.defs.parent[of.def]),
          owner(parent == kNone ? std::string_view{}
                                : of.facts.str(of.facts.defs.qualified_name[parent])),
          module(of.facts.language == "python" ? module_name(of.path) : std::string()),
          wrapped(swift_wrapped(of.facts, of.def, of.text)), global(is_global) {}

    const MutationDefinition* from;
    std::string_view name;
    std::uint32_t parent;
    std::string_view owner;
    std::string module; // of Python
    std::vector<ElixirAlias> aliases;
    bool wrapped; // `@State var isOpen`
    bool global;
};

/// Whether a `##` of `text` has something before it that `name` begins with.
bool pastes(std::string_view text, std::string_view name) {
    for (auto at = text.find("##"); at != std::string_view::npos; at = text.find("##", at + 2)) {
        auto left = trim(text.substr(0, at));
        auto begin = left.size();
        while (begin > 0 && name_byte(left[begin - 1])) {
            --begin;
        }
        left.remove_prefix(begin);
        if (!left.empty() && name.starts_with(left)) {
            return true;
        }
    }
    return false;
}

/// Whether the text of a file may hold what mutation_node_hazard() knows of `subject`. It is not
/// parsed otherwise: a project of C has a `#` in every file, and most names are in many.
bool may_hold_one(const Subject& subject, std::string_view path, std::string_view text) {
    const auto& facts = subject.from->facts;
    const auto& defs = facts.defs;
    const auto def = subject.from->def;
    const auto has = [&](std::string_view part) {
        return text.find(part) != std::string_view::npos;
    };
    const auto quoted = [&](char quote) { return has(quote + std::string(subject.name) + quote); };
    const bool own = path == subject.from->path;
    if (facts.language == "c" || facts.language == "cpp") {
        const auto file = subject.from->path.substr(subject.from->path.rfind('/') + 1);
        const bool shut = file.ends_with(".c") && (defs.modifiers[def] & modifier::static_) != 0;
        const bool member = own && subject.parent != kNone &&
                            names_type(defs.kind[subject.parent]) && holds_value(defs.kind[def]);
        return (shut && !own && has("include") && has(file)) || (member && has("#define")) ||
               pastes(text, subject.name);
    }
    if (facts.language == "python") {
        return (own && names_type(defs.kind[def]) && (quoted('"') || quoted('\''))) ||
               (subject.parent == kNone && has(subject.module + "." + std::string(subject.name)));
    }
    if (facts.language == "objc") {
        return subject.parent != kNone && has(subject.name) &&
               has(facts.str(defs.name[subject.parent]));
    }
    if (facts.language == "csharp") {
        const auto end = subject.name.size() - (subject.name.ends_with("Attribute") ? 9 : 0);
        const auto brief = subject.name.substr(0, end);
        return has("[") && ((!subject.owner.empty() && behind_a_dot(text, subject.owner, brief)) ||
                            (own && takes_types(text, brief)));
    }
    return subject.global && has(kGlobal) && has(subject.name) &&
           (subject.parent == kNone || has(facts.str(defs.name[subject.parent])));
}

/// Whether a file by its language, and one of another by its path, is read for `subject`.
bool relevant(const Subject& subject, std::optional<std::string_view> destination,
              std::string_view lang, std::string_view path) {
    const auto& from = *subject.from;
    const auto l = from.facts.language;
    if (l == "cpp" || l == "c") {
        return lang == "c" || lang == "cpp";
    }
    if (l == "python") {
        return lang == "python" || path == "pyproject.toml";
    }
    if (l == "swift") {
        return lang == l &&
               (subject.wrapped || subject.name == kDescription || destination == kDescription ||
                (destination && destination->starts_with('_')));
    }
    if (l == "typescript" || l == "tsx") {
        return subject.global && (lang == "typescript" || lang == "tsx");
    }
    if (l == "csharp") {
        return lang == l && names_type(from.facts.defs.kind[from.def]);
    }
    if (l == "objc") {
        return lang == l && !destination; // a rename asks about each `[Till open]`
    }
    return (l == "gdscript" || l == "elixir") && lang == l;
}

std::optional<MutationBlocker> stopped(const NameScan& scan, const std::string& path) {
    if (scan.stop.stop_requested() || (scan.expired && scan.expired())) {
        return MutationBlocker{"mutation evidence scan stopped", path, 1};
    }
    return std::nullopt;
}

/// What the stub `rec` of a Python module says of `subject`, or the module of a stub.
std::optional<MutationBlocker> other_half(const Subject& subject, const FileRecord& rec,
                                          FactsNow& now, std::string_view text) {
    const auto& from = *subject.from;
    if (rec.path == from.path || rec.language() != "python" ||
        module_name(rec.path) != subject.module) {
        return std::nullopt;
    }
    const auto* read = now.of(text);
    if (read == nullptr) {
        return MutationBlocker{"matching Python stub or implementation changed", rec.path, 1};
    }
    const auto& facts = *read;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.qualified_name[d]) ==
            from.facts.str(from.facts.defs.qualified_name[from.def])) {
            return MutationBlocker{"Python stub and implementation are not edited together",
                                   rec.path, facts.defs.name_range[d].start_line + 1};
        }
    }
    return std::nullopt;
}

/// The method of a script that extends that of `subject` by its path: `extends "res://base.gd"`.
std::optional<MutationBlocker> godot_override(const Subject& subject, const FileRecord& rec,
                                              FactsNow& now, std::string_view text) {
    const auto& from = *subject.from;
    if (rec.path == from.path ||
        text.find("extends \"res://" + std::string(from.path) + '"') == std::string_view::npos) {
        return std::nullopt;
    }
    const auto* read = now.of(text);
    if (read == nullptr) {
        return MutationBlocker{"potential GDScript override changed", rec.path, 1};
    }
    const auto& facts = *read;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (callable(facts.defs.kind[d]) && facts.str(facts.defs.name[d]) == subject.name) {
            return MutationBlocker{"GDScript override may need a joint edit", rec.path,
                                   facts.defs.name_range[d].start_line + 1};
        }
    }
    return std::nullopt;
}

/// The names that a property wrapper makes, `$isOpen` and `_isOpen`, and whether an extension
/// makes `description` what prints the type.
std::optional<MutationBlocker> swift_use(const Subject& subject, const FileRecord& rec,
                                         FactsNow& now, std::string_view text,
                                         std::optional<std::string_view> destination) {
    const auto& defs = subject.from->facts.defs;
    const auto def = subject.from->def;
    const std::string name(subject.name);
    if (subject.wrapped && (has_word(text, "$" + name) || has_word(text, "_" + name))) {
        return MutationBlocker{"wrapped property may have generated backing or projection names",
                               rec.path, 1};
    }
    if (destination && holds_value(defs.kind[def]) && !subject.owner.empty()) {
        if (auto twin = swift_twin(rec, now, text, *subject.from, subject.owner, *destination,
                                   subject.wrapped)) {
            return twin;
        }
    }
    if ((subject.name != kDescription && destination != kDescription) ||
        !holds_value(defs.kind[def]) || subject.owner.empty() ||
        (defs.modifiers[def] & modifier::static_) != 0) {
        return std::nullopt;
    }
    const auto* read = now.of(text);
    if (read == nullptr) {
        return MutationBlocker{"Swift runtime hook conformance could not be checked", rec.path, 1};
    }
    const auto& facts = *read;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.context[r] != RefContext::inherit) {
            continue;
        }
        // Any supertype can require description in turn, one from outside the workspace too. An
        // extension of a type of another file may have no row for it here.
        const auto owner = facts.refs.enclosing[r];
        if (owner == kNone || facts.str(facts.defs.qualified_name[owner]) == subject.owner) {
            return MutationBlocker{"runtime hook conformance may be declared here", rec.path,
                                   facts.refs.range[r].start_line + 1};
        }
    }
    return std::nullopt;
}

/// The first hazard in the tree of a file for one of `subjects`.
std::optional<MutationBlocker> hazard_in(const FileRecord& rec, std::string_view text,
                                         const SyntaxText::Tree& tree,
                                         std::span<const Subject* const> subjects,
                                         const NameScan& scan) {
    std::vector<TSNode> pending{ts_tree_root_node(tree.tree.get())};
    while (!pending.empty()) {
        if (auto reason = stopped(scan, rec.path)) {
            return reason;
        }
        const auto current = pending.back();
        pending.pop_back();
        for (const auto* subject : subjects) {
            if (auto reason =
                    mutation_node_hazard(*subject->from, rec.path, text, rec.language(), current);
                !reason.empty()) {
                return MutationBlocker{std::string(reason), rec.path,
                                       ts_node_start_point(current).row + 1};
            }
        }
        const auto first_child = std::ssize(pending);
        for (const auto child : analysis::parse::named_children(current)) {
            pending.push_back(child);
        }
        std::reverse(pending.begin() + first_child, pending.end());
    }
    return std::nullopt;
}

} // namespace

std::optional<MutationBlocker> mutation_uses(const IndexSnapshot& snap,
                                             std::span<const MutationDefinition> definitions,
                                             const NameScan& scan,
                                             std::optional<std::string_view> destination) {
    std::vector<Subject> subjects;
    subjects.reserve(definitions.size());
    for (const MutationDefinition& each : definitions) {
        subjects.emplace_back(each, is_global(snap, each, scan));
    }
    auto budget = scan.most_parsed;

    std::vector<std::uint32_t> files;
    std::map<std::uint32_t, FileText> held; // of Elixir: a macro may stand in a later file
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& rec = *snap.files()[file];
        if ((scan.only && !std::ranges::binary_search(*scan.only, file)) ||
            std::ranges::none_of(subjects, [&](const Subject& each) {
                return relevant(each, destination, rec.language(), rec.path);
            })) {
            continue;
        }
        files.push_back(file);
        if (rec.language() == "elixir") {
            if (auto reason = stopped(scan, rec.path)) {
                return reason;
            }
            const auto& text = held.try_emplace(file, scan, rec.path).first->second;
            for (Subject& subject : subjects) {
                elixir_aliases(text.view(), subject.owner, subject.aliases);
            }
        }
    }
    const ClearedFiles cleared(snap, scan, definitions, destination);
    for (const auto file : files) {
        const auto& rec = *snap.files()[file];
        if (auto reason = stopped(scan, rec.path)) {
            return reason;
        }
        const auto known = held.find(file);
        const std::optional<FileText> own =
            known == held.end() ? std::optional<FileText>(std::in_place, scan, rec.path)
                                : std::nullopt;
        const FileText& text = own ? *own : known->second;
        if (!text.present()) {
            return MutationBlocker{"mutation evidence could not be read", rec.path, 1};
        }
        const auto bytes = text.view();
        FactsNow now(snap, scan, file);
        std::vector<const Subject*> candidates;
        for (const Subject& subject : subjects) {
            const auto& from = *subject.from;
            if (!relevant(subject, destination, rec.language(), rec.path)) {
                continue;
            }
            std::optional<MutationBlocker> reason;
            if (rec.path == "pyproject.toml") {
                reason = script_entry(from, subject.name, rec.path, bytes);
            } else if (from.facts.language == "python") {
                reason = other_half(subject, rec, now, bytes);
            } else if (from.facts.language == "gdscript") {
                reason = godot_override(subject, rec, now, bytes);
            } else if (from.facts.language == "swift") {
                reason = swift_use(subject, rec, now, bytes, destination);
            } else if (from.facts.language == "elixir" && !subject.owner.empty() &&
                       bytes.find(subject.name) != std::string_view::npos) {
                reason = elixir_use(from, rec.path, bytes, subject.aliases, scan);
            }
            if (reason) {
                return reason;
            }
            if (rec.path != "pyproject.toml" && may_hold_one(subject, rec.path, bytes)) {
                candidates.push_back(&subject);
            }
        }
        const auto* language = snap.languages().find(rec.language());
        if (candidates.empty() || language == nullptr || cleared.has(file, bytes)) {
            continue;
        }
        if (bytes.size() > budget) {
            return MutationBlocker{"mutation evidence exceeds the scan budget", rec.path, 1};
        }
        budget -= bytes.size();
        const SyntaxText syntax(*language, snap.languages(), bytes, scan.stop);
        const auto* tree = syntax.covering(0, scan.stop);
        if (tree == nullptr) {
            return MutationBlocker{"mutation evidence could not be parsed", rec.path, 1};
        }
        if (auto reason = hazard_in(rec, bytes, *tree, candidates, scan)) {
            return reason;
        }
        cleared.add(file, bytes);
    }
    return std::nullopt;
}

} // namespace ulsp::indexer
