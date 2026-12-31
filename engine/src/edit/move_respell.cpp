#include "edit/move_respell.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "edit/text_places.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace ulsp::edit::detail {
namespace {

using analysis::extract::FileFacts;
using analysis::extract::Span;
using analysis::resolve::ImportText;

/// Where the module of import `row` is written: behind a quote, as the last thing of the
/// statement that is.
std::optional<Span> written(const FileFacts& facts, std::uint32_t row, std::string_view text,
                            std::string_view spec) {
    const auto range = facts.imports.range[row].bytes;
    const auto statement = text.substr(range.begin, range.end - range.begin);
    for (auto at = statement.rfind(spec); at != std::string_view::npos && at != 0;
         at = statement.rfind(spec, at - 1)) {
        const auto end = at + spec.size();
        if (std::string_view("\"'`<").find(statement[at - 1]) != std::string_view::npos &&
            end < statement.size() &&
            std::string_view("\"'`>").find(statement[end]) != std::string_view::npos) {
            return Span{range.begin + static_cast<std::uint32_t>(at),
                        range.begin + static_cast<std::uint32_t>(end)};
        }
    }
    return std::nullopt;
}

/// Sass calls a module what its file is called: the name that code below says stays.
std::string sass_name(std::string_view path) {
    auto name = name_of(path);
    name = name.substr(0, name.rfind('.'));
    name.remove_prefix(name.starts_with('_') ? 1 : 0);
    return std::string(name == "index" ? name_of(directory_of(path)) : name);
}

/// The first sign of `spelling` that means something else in an import than in a path, where the
/// import is of `language` and stands behind `quote`: the end of the string or of its line, the
/// start of code in it, `\\` for that of an escape, and what is a URL has `#`, `%` and `?` of its
/// own. Not one that the import had before, for there it is taken as it is. Empty: there is none.
std::string_view to_escape(std::string_view spelling, std::string_view before,
                           std::string_view language, char quote) {
    const auto means_more = [&](std::size_t i) {
        const char c = spelling[i];
        const auto rest = spelling.substr(i);
        const bool inside = i != 0; // `#till` is a name of a package
        return c == '\\' || (c == '&' && language == "html") ||
               (inside && is_url(language) && (c == '#' || c == '%' || c == '?')) ||
               (quote == '`' && rest.starts_with("${")) ||
               (quote == '"' && language == "php" && c == '$') ||
               (quote == '"' && language == "ruby" &&
                (rest.starts_with("#{") || rest.starts_with("#$") || rest.starts_with("#@")));
    };
    for (std::size_t i = 0; i < spelling.size(); ++i) {
        const char c = spelling[i];
        if (c == '\n' || c == '\r') {
            return c == '\n' ? "\\n" : "\\r";
        }
        if (c == (quote == '<' ? '>' : quote) ||
            (means_more(i) && before.find(c) == std::string_view::npos)) {
            return spelling.substr(i, 1);
        }
    }
    return {};
}

/// `text` from its first word or sign on: without the blanks, the comments and the ends of lines
/// before it, those that a backslash joins to the next too.
std::string_view from_token(std::string_view text) {
    while (!text.empty()) {
        const bool block = text.starts_with("/*");
        if (block || text.starts_with("//")) {
            const std::string_view close = block ? "*/" : "\n";
            const auto end = text.find(close, 2);
            text.remove_prefix(end == std::string_view::npos ? text.size() : end + close.size());
        } else if (std::string_view(" \t\r\n\\").find(text.front()) != std::string_view::npos) {
            text.remove_prefix(1);
        } else {
            break;
        }
    }
    return text;
}

/// Whether what follows the module of a `@use` gives it a name: `"colors" /* ours */ as c`.
bool is_named(std::string_view behind) {
    behind = from_token(behind);
    return behind.starts_with("as") && (behind.size() == 2 || !word_char(behind[2]));
}

/// Whether byte `at` is on a line that begins with a `#`, or on one that such a line goes on in.
bool is_in_directive(std::string_view text, std::size_t at) {
    auto begin = text.rfind('\n', at) + 1; // npos + 1 is 0
    while (text.substr(0, begin).ends_with("\\\n") || text.substr(0, begin).ends_with("\\\r\n")) {
        begin = text.rfind('\n', begin - 2) + 1;
    }
    return text[text.find_first_not_of(" \t", begin)] == '#';
}

/// Whether byte `at` of what `root` is of is code: a line of a raw string may begin with a `#`.
bool is_code(TSNode root, std::uint32_t at) {
    for (auto node = ts_node_descendant_for_byte_range(root, at, at + 1); !ts_node_is_null(node);
         node = ts_node_parent(node)) {
        const std::string_view type = ts_node_type(node);
        if (type == "comment" || type == "raw_string_literal") {
            return false;
        }
    }
    return true;
}

/// Where a directive of `text` asks for the header of `include` by the same words,
/// `#if __has_include("till.h")`: with another answer the include below it is gone. A string or a
/// comment that has them says what it says.
std::vector<std::uint32_t> asked_for(std::string_view text, const ImportText& include,
                                     const analysis::parse::LanguageRegistry& languages) {
    constexpr std::string_view word = "__has_include";
    const auto spec =
        (include.angled ? "<" : "\"") + std::string(include.spec) + (include.angled ? ">" : "\"");
    std::vector<std::pair<std::uint32_t, std::uint32_t>> asked; // the word, and what it asks for
    for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
        auto rest = from_token(text.substr(at + word.size()));
        rest = from_token(rest.substr(rest.starts_with('(') ? 1 : 0));
        if (rest.starts_with(spec) && is_in_directive(text, at)) {
            asked.emplace_back(static_cast<std::uint32_t>(at),
                               static_cast<std::uint32_t>(text.size() - rest.size() + 1));
        }
    }
    const auto* language = asked.empty() ? nullptr : languages.find(include.language);
    if (language == nullptr) { // most files ask for nothing
        return {};
    }
    std::vector<std::uint32_t> out;
    if (const auto tree =
            analysis::parse::parse({language->ts_language(), text, nullptr, {}}, {})) {
        for (const auto& [at, place] : asked) {
            if (is_code(ts_tree_root_node(tree.value().get()), at)) {
                out.push_back(place);
            }
        }
    }
    return out;
}

} // namespace

/// The include directory that finds an import of C and moves itself: the build says it.
std::string Respelling::moved_include_directory(const StaleImport& import) const {
    const auto now = [&](std::string_view path) { return path_after(layouts_.moves, path); };
    const auto& dirs = layouts_.project.include_dirs_for(import.was.importer, import.was.angled);
    const auto dir = std::ranges::find_if(dirs, [&](const std::string& each) {
        return joined(each, import.was.spec) == import.target;
    });
    const bool beside = !import.was.angled &&
                        joined(directory_of(import.was.importer), import.was.spec) == import.target;
    return dir == dirs.end() || beside || now(*dir) == *dir ? std::string{} : *dir;
}

/// Whether a compiler finds the header by `spelling` as well as it did: where it was by a
/// directory it is given, not by a guess of ours.
bool Respelling::is_included(const StaleImport& import, std::string_view spelling) const {
    const bool angled = import.was.angled;
    const auto was =
        include_way(import.was.spec, angled, import.was.importer, import.target, layouts_.project);
    return include_way(spelling, angled, import.importer, import.now, layouts_.project_after) <=
           std::max(was, IncludeWay::directory);
}

std::string Respelling::respell(const FileFacts& facts, const Stale& stale, std::string_view text,
                                std::string_view importer, ImportStyle style,
                                std::vector<TextEdit>& edits) const {
    const auto taken = analysis::resolve::taken_names(facts, stale.row);
    const auto was = Leads::text_of(facts, stale.row, importer, taken);
    const auto path = path_in(was.spec, style);
    const std::string there = path_after(layouts_.moves, importer);
    const bool known = stale.was.files.size() == 1;
    if (!known && !stale.was.files.empty()) {
        return "it names several files, which would be in two places";
    }
    StaleImport import{was, there, known ? stale.was.files[0] : stale.was.at,
                       known ? stale.expected.files[0] : stale.expected.at};
    import.was.spec = path;
    if (style == ImportStyle::include && known) {
        if (const auto dir = moved_include_directory(import); !dir.empty()) {
            return "it is found in the include directory " + dir +
                   ", which moves: once the build says the new one, it is right as it is";
        }
    }
    const bool php = facts.language == "php";
    const bool from_here = is_from_here(was);
    std::vector<std::string> spellings;
    if (!known) { // the same name, from where the file is now
        auto rest = relative_to(directory_of(there), import.now);
        if (php) {
            rest = php_path(was, rest);
        } else if (rest.empty()) {
            rest = ".";
        } else if (style != ImportStyle::script) {
            rest = dotted_like(was.spec, rest);
        } else if (was.spec.starts_with('.') && !rest.starts_with("..")) {
            rest.insert(0, "./"); // `gen` is a package's name
        }
        spellings.push_back(std::move(rest));
    } else {
        spellings = style == ImportStyle::script    ? script_spellings(import, layouts_)
                    : style == ImportStyle::include ? include_spellings(import, layouts_)
                                                    : path_spellings(import, layouts_);
    }
    const auto skip = from_here ? kHere.size() : 0; // no part of PHP's string
    const auto at = written(facts, stale.row, text, was.spec.substr(skip));
    if (!at) {
        return "its text is not one string";
    }
    std::string_view escaped;
    for (const auto& spelling : spellings) {
        const auto sign = to_escape(spelling, was.spec, facts.language, text[at->begin - 1]);
        if (!sign.empty()) {
            escaped = sign;
            continue;
        }
        const bool here = php && spelling.starts_with(kHere);
        ImportText then = was;
        then.importer = there;
        then.spec = spelling;
        if (here) {
            then.taken = std::span(&kHere, 1);
        }
        if (!leads_.same(Leads::lead(layouts_.after, then, style, !known), stale.expected, then,
                         style) ||
            (style == ImportStyle::script && known && script_names(path, import.target) &&
             !script_names(spelling, import.now)) ||
            (style == ImportStyle::include && known && !is_included(import, spelling))) {
            continue;
        }
        TextEdit edit{at->begin, at->begin + static_cast<std::uint32_t>(path.size() - skip),
                      spelling.substr(here ? kHere.size() : 0)};
        if (here && !from_here) { // before the quote: `"dep.php"` is `__DIR__ . "/../dep.php"`
            --edit.begin;
            edit.text.insert(0, std::string(kHere) + " . " + text[edit.begin]);
        }
        if (style == ImportStyle::include) {
            for (const auto place : asked_for(text, was, layouts_.languages)) {
                edits.push_back({place, place + (edit.end - edit.begin), edit.text});
            }
        }
        edits.push_back(std::move(edit));
        const auto range = facts.imports.range[stale.row].bytes;
        const auto statement = text.substr(range.begin, range.end - range.begin);
        if (facts.language == "scss" && known && statement.starts_with("@use") &&
            !is_named(text.substr(at->end + 1)) &&
            sass_name(import.target) != sass_name(import.now)) {
            edits.push_back({at->end + 1, at->end + 1, " as " + sass_name(import.target)});
        }
        return {};
    }
    return escaped.empty() ? "no path that leads to " + import.now + " from here is certain"
                           : "its new path has `" + std::string(escaped) +
                                 "`, which an import has to escape: write it by hand";
}

} // namespace ulsp::edit::detail
