#include "edit/move_respell.hpp"

#include "edit/move_path_users.hpp"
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
        const auto quote = statement[at - 1];
        if (std::string_view("\"'`<").find(quote) != std::string_view::npos &&
            end < statement.size() && statement[end] == (quote == '<' ? '>' : quote)) {
            return Span{range.begin + static_cast<std::uint32_t>(at),
                        range.begin + static_cast<std::uint32_t>(end)};
        }
    }
    return std::nullopt;
}

/// What Sass calls a module that `url` names and nobody gives a name: `index` for `theme/index` and
/// `theme` for `theme`, though both are theme/_index.scss.
std::string_view sass_name(std::string_view url) {
    auto name = name_of(url);
    name.remove_prefix(name.starts_with('_') ? 1 : 0);
    return name.substr(0, name.find('.'));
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

/// Whether `spelling`, which an import like `was` may get, begins with PHP's `__DIR__`.
bool is_php_here(const ImportText& was, std::string_view spelling) {
    return was.language == "php" && spelling.starts_with(kHere);
}

/// Whether what follows the module of a `@use` gives it a name: `"colors" /* ours */ as c`.
bool is_named(std::string_view behind) {
    behind = from_token(behind);
    return behind.starts_with("as") && (behind.size() == 2 || !word_char(behind[2]));
}

} // namespace

/// The include directory that finds an import of C and moves itself: the build says it.
std::string Respelling::moved_include_directory(const StaleImport& import) const {
    const auto now = [&](std::string_view path) { return path_after(layouts_.moves, path); };
    const auto& dirs = layouts_.project.include_dirs_for(import.was.importer, import.was.angled);
    const auto dir = std::ranges::find_if(dirs, [&](const std::string& each) {
        return !analysis::resolve::ProjectConfig::is_outside(each) &&
               joined(each, import.was.spec) == import.target;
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
    const auto& after = layouts_.project_after;
    return include_way(spelling, angled, import.importer, import.now, after) <=
               std::max(was, IncludeWay::directory) &&
           outside_header(spelling, angled, import.importer, import.now, after).empty();
}

std::vector<std::string> Respelling::spellings(const StaleImport& import, ImportStyle style,
                                               bool known) const {
    if (known) {
        return style == ImportStyle::script    ? script_spellings(import, layouts_)
               : style == ImportStyle::include ? include_spellings(import, layouts_)
                                               : path_spellings(import, layouts_);
    }
    const auto& was = import.was;
    auto rest = relative_to(directory_of(import.importer), import.now);
    if (was.language == "php") {
        rest = php_path(was, rest);
    } else if (rest.empty()) {
        rest = ".";
    } else if (style != ImportStyle::script) {
        rest = dotted_like(was.spec, rest);
    } else if (was.spec.starts_with('.') && !rest.starts_with("..")) {
        rest.insert(0, "./"); // `gen` is a package's name
    }
    return {std::move(rest)};
}

std::optional<std::string> Respelling::chosen(const StaleImport& import, const Stale& stale,
                                              ImportStyle style, char quote,
                                              std::string& escaped) const {
    const bool known = stale.was.files.size() == 1;
    for (const auto& spelling : spellings(import, style, known)) {
        const auto sign = to_escape(spelling, import.was.spec, import.was.facts->language, quote);
        if (!sign.empty()) {
            escaped = sign;
            continue;
        }
        ImportText then = import.was;
        then.importer = import.importer;
        then.spec = spelling;
        if (is_php_here(import.was, spelling)) {
            then.taken = std::span(&kHere, 1);
        }
        if (leads_.same(Leads::lead(layouts_.after, then, style, !known), stale.expected, then,
                        style) &&
            (style != ImportStyle::script || !known ||
             !script_names(import.was.spec, import.target) || script_names(spelling, import.now)) &&
            (style != ImportStyle::include || !known || is_included(import, spelling))) {
            return spelling;
        }
    }
    return std::nullopt;
}

std::string Respelling::respell_guards(const StaleImport& import, const Stale& stale,
                                       std::string_view text, IncludeGuards& guards,
                                       std::vector<TextEdit>& edits) const {
    for (const auto& guard : guards.to(import.target)) {
        auto asked = import;
        asked.was.spec = guard.spec;
        asked.was.angled = guard.angled;
        std::string escaped;
        auto to = chosen(asked, stale, ImportStyle::include, guard.angled ? '<' : '"', escaped);
        if (!to) {
            const auto line = std::ranges::count(text.substr(0, guard.begin), '\n') + 1;
            return "line " + std::to_string(line) +
                   " asks for it by `__has_include`, and no path "
                   "that leads to " +
                   import.now + " from there is certain";
        }
        edits.push_back({guard.begin, guard.begin + static_cast<std::uint32_t>(guard.spec.size()),
                         *std::move(to)});
    }
    return {};
}

std::string Respelling::respell(const FileFacts& facts, const Stale& stale, std::string_view text,
                                std::string_view importer, ImportStyle style, IncludeGuards& guards,
                                std::vector<TextEdit>& edits) const {
    const auto taken = analysis::resolve::taken_names(facts, stale.row);
    const auto was = Leads::text_of(facts, stale.row, importer, taken);
    const auto path = path_in(was.spec, style);
    const std::string there = path_after(layouts_.moves, importer);
    const bool known = stale.was.files.size() == 1;
    if (!known && !stale.was.files.empty()) {
        return stale.was.perhaps ? "it may be of " + stale.was.files.front() + " or of " +
                                       stale.was.files.back() + ", and nothing says which"
                                 : "it names several files, which would be in two places";
    }
    StaleImport import{was, there, known ? stale.was.files[0] : stale.was.at,
                       known ? stale.expected.files[0] : stale.expected.at};
    const auto cooked = style == ImportStyle::script && facts.language == "javascript"
                            ? cooked_script_path(was.spec)
                            : std::nullopt;
    if (cooked && (!known || stale.was.perhaps)) {
        return "the escaped import does not identify one local file";
    }
    import.was.spec = cooked ? std::string_view(*cooked) : path;
    if (style == ImportStyle::include && known) {
        if (const auto dir = moved_include_directory(import); !dir.empty()) {
            return "it is found in the include directory " + dir +
                   ", which moves: once the build says the new one, it is right as it is";
        }
    }
    const bool from_here = is_from_here(was);
    const auto skip = from_here ? kHere.size() : 0; // no part of PHP's string
    const auto at = written(facts, stale.row, text, was.spec.substr(skip));
    if (!at) {
        return "its text is not one string";
    }
    std::string escaped;
    if (const auto spelling = chosen(import, stale, style, text[at->begin - 1], escaped)) {
        const bool here = is_php_here(was, *spelling);
        const auto end =
            cooked ? at->end : at->begin + static_cast<std::uint32_t>(path.size() - skip);
        TextEdit edit{at->begin, end, spelling->substr(here ? kHere.size() : 0)};
        if (here && !from_here) { // before the quote: `"dep.php"` is `__DIR__ . "/../dep.php"`
            --edit.begin;
            edit.text.insert(0, std::string(kHere) + " . " + text[edit.begin]);
        }
        if (style == ImportStyle::include) {
            if (auto why = respell_guards(import, stale, text, guards, edits); !why.empty()) {
                return why;
            }
        }
        edits.push_back(std::move(edit));
        const auto range = facts.imports.range[stale.row].bytes;
        const auto statement = text.substr(range.begin, range.end - range.begin);
        if (facts.language == "scss" && statement.starts_with("@use") &&
            !is_named(text.substr(at->end + 1)) && sass_name(path) != sass_name(*spelling)) {
            edits.push_back({at->end + 1, at->end + 1, " as " + std::string(sass_name(path))});
        }
        return {};
    }
    return escaped.empty() ? "no path that leads to " + import.now + " from here is certain"
                           : "its new path has `" + escaped +
                                 "`, which an import has to escape: write it by hand";
}

} // namespace ulsp::edit::detail
