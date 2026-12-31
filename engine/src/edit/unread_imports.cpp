#include "edit/unread_imports.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>

namespace ulsp::edit::detail {
namespace {

bool in_a_word(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || c == '_' ||
           c == '-' || u >= 0x80U;
}

std::string_view first_word(std::string_view text) {
    return text.substr(
        0, static_cast<std::size_t>(std::ranges::find_if_not(text, in_a_word) - text.begin()));
}

/// What an include, or the path of a page, calls the file at `path`: `index` for `src/index.h`.
std::string_view name_alone(std::string_view path) {
    const auto name = name_of(path);
    return name.substr(0, name.rfind('.'));
}

/// What a module's name calls the file at `path`: `till` for `src/till.ts`, `src/till/index.ts` and
/// Sass's `src/_till.scss`.
std::string_view called(std::string_view path) {
    auto name = name_alone(path);
    if (name == "index" || name == "__init__" || name == "_index") {
        const auto directory = name_of(directory_of(path));
        return directory.empty() ? name : directory;
    }
    name.remove_prefix(name.starts_with('_') ? 1 : 0);
    return name;
}

/// How many bytes of `text` are the blank that it begins with, one of those that JavaScript takes
/// between two words; 0: it begins with none.
std::size_t blank_at(std::string_view text) {
    if (std::string_view(" \t\r\n\v\f").find(text.front()) != std::string_view::npos) {
        return 1;
    }
    constexpr std::array<std::string_view, 8> wide{"\xC2\xA0",     "\xE1\x9A\x80", "\xE2\x80\xA8",
                                                   "\xE2\x80\xA9", "\xE2\x80\xAF", "\xE2\x81\x9F",
                                                   "\xE3\x80\x80", "\xEF\xBB\xBF"};
    for (const auto blank : wide) {
        if (text.starts_with(blank)) {
            return blank.size();
        }
    }
    const bool space = text.size() > 2 && text.starts_with("\xE2\x80") && // U+2000 to U+200A
                       static_cast<unsigned char>(text[2]) <= 0x8AU;
    return space ? 3 : 0;
}

/// The string that stands behind `import`, `from` or `require` at the start of `text`, with a
/// bracket and comments before it: `/* webpackChunkName: "till" */ "./till"`. Empty: there is none.
/// nullopt: the comments are too long to read past, and what is behind them is not known.
std::optional<std::string_view> module_behind(std::string_view text) {
    constexpr std::size_t longest = 1024; // of either: a bundle is one line
    const auto whole = text.size();
    while (!text.empty()) {
        if (whole - text.size() > longest) {
            return std::nullopt;
        }
        const bool block = text.starts_with("/*");
        if (block || text.starts_with("//")) {
            const std::string_view close = block ? "*/" : "\n";
            const auto end = text.substr(0, longest).find(close, 2);
            if (end == std::string_view::npos) {
                return text.size() > longest ? std::nullopt : std::optional(std::string_view{});
            }
            text.remove_prefix(end + close.size());
        } else if (const auto blank = text.front() == '(' ? 1 : blank_at(text); blank != 0) {
            text.remove_prefix(blank);
        } else {
            break;
        }
    }
    if (text.empty() || std::string_view("\"'`").find(text.front()) == std::string_view::npos) {
        return std::string_view{};
    }
    const auto end = text.substr(0, longest).find(text.front(), 1);
    return end == std::string_view::npos ? std::string_view{} : text.substr(1, end - 1);
}

} // namespace

UnreadImports::UnreadImports(const indexer::IndexSnapshot& snap, const Layouts& layouts)
    : layouts_(layouts) {
    names_.reserve(layouts.moves.size());
    for (const auto& move : layouts.moves) {
        const bool file = snap.file_index(move.from).has_value();
        directory_ = directory_ || !file;
        names_.emplace_back(file ? called(move.from) : name_of(move.from));
        new_names_.emplace_back(file ? called(move.to) : name_of(move.to));
    }
    for (const auto& file : snap.files()) {
        if (file->is_config() || path_after(layouts.moves, file->path) == file->path) {
            continue;
        }
        if (const auto word = first_word(name_alone(file->path)); !word.empty()) {
            paths_.emplace(word);
        }
        if (directory_) {
            words_.emplace(first_word(called(file->path)));
        }
    }
}

bool UnreadImports::leads_there(const analysis::extract::FileFacts& facts, std::string_view path,
                                std::string_view spec) const {
    if (words_.contains(first_word(called(spec)))) {
        return true; // it may be, behind an alias that nothing here knows
    }
    const auto files_in = [&](const analysis::resolve::ImportFiles& layout) {
        return Leads::lead(layout,
                           {.language = "typescript",
                            .importer = path,
                            .spec = spec,
                            .taken = {},
                            .facts = &facts},
                           ImportStyle::script, false)
            .files;
    };
    const auto files = files_in(layouts_.before);
    // `./desk` for desk/index.ts is another file once a desk.ts comes beside that directory.
    return files != files_in(layouts_.after) || std::ranges::any_of(files, [&](const auto& file) {
               return path_after(layouts_.moves, file) != file;
           });
}

bool UnreadImports::may_be_in(std::string_view language, const analysis::extract::FileFacts& facts,
                              std::string_view path, std::string_view text) const {
    const auto has_one_of = [&](const std::vector<std::string>& names) {
        return std::ranges::any_of(names, [&](const std::string& name) {
            return text.find(name) != std::string_view::npos;
        });
    };
    if (has_one_of(names_)) {
        return true;
    }
    if (import_style(language) == ImportStyle::script) {
        for (const std::string_view word : {"from", "import", "require"}) {
            for (auto at = text.find(word); at != std::string_view::npos;
                 at = text.find(word, at + word.size())) {
                const auto spec = module_behind(text.substr(at + word.size()));
                if (!spec || (!spec->empty() && leads_there(facts, path, *spec))) {
                    return true;
                }
            }
        }
        return false;
    }
    if (has_one_of(new_names_)) { // it may lead to what comes there, and led elsewhere
        return true;
    }
    for (auto rest = text; !rest.empty();) {
        const auto word = first_word(rest);
        if (words_.contains(word) || paths_.contains(word)) {
            return true;
        }
        rest.remove_prefix(word.size() + 1 > rest.size() ? rest.size() : word.size() + 1);
    }
    return false;
}

} // namespace ulsp::edit::detail
