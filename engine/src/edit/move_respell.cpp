#include "edit/move_respell.hpp"

#include <algorithm>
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

/// Where `text` asks for the header of `include` by the same words, `__has_include("till.h")`: with
/// another answer the include below it is gone.
std::vector<std::uint32_t> asked_for(std::string_view text, const ImportText& include) {
    constexpr std::string_view word = "__has_include";
    const auto spec =
        (include.angled ? "<" : "\"") + std::string(include.spec) + (include.angled ? ">" : "\"");
    std::vector<std::uint32_t> out;
    for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
        auto rest = text.substr(at + word.size());
        for (const std::string_view signs : {" \t", "(", " \t"}) {
            rest.remove_prefix(std::min(rest.find_first_not_of(signs), rest.size()));
        }
        if (rest.starts_with(spec)) {
            out.push_back(static_cast<std::uint32_t>(text.size() - rest.size() + 1));
        }
    }
    return out;
}

} // namespace

/// The include directory that finds an import of C and moves itself: the build says it.
std::string Respelling::moved_include_directory(const StaleImport& import) const {
    const auto now = [&](std::string_view path) { return path_after(layouts_.moves, path); };
    const auto& dirs = layouts_.project.include_dirs_for(import.was.importer);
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
            for (const auto place : asked_for(text, was)) {
                edits.push_back({place, place + (edit.end - edit.begin), edit.text});
            }
        }
        edits.push_back(std::move(edit));
        const auto range = facts.imports.range[stale.row].bytes;
        const auto statement = text.substr(range.begin, range.end - range.begin);
        if (facts.language == "scss" && known && statement.starts_with("@use") &&
            statement.find(" as ") == std::string_view::npos &&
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
