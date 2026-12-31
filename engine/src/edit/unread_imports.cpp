#include "edit/unread_imports.hpp"

#include <algorithm>
#include <cstddef>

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

/// What an import calls the file at `path`: `till` for `src/till.ts`, `src/till/index.ts` and
/// Sass's `src/_till.scss`.
std::string_view called(std::string_view path) {
    auto name = name_of(path);
    name = name.substr(0, name.rfind('.'));
    if (name == "index" || name == "__init__" || name == "_index") {
        const auto directory = name_of(directory_of(path));
        return directory.empty() ? name : directory;
    }
    name.remove_prefix(name.starts_with('_') ? 1 : 0);
    return name;
}

/// The string that stands behind `import`, `from` or `require` at the start of `text`, with a
/// bracket and comments before it: `/* webpackChunkName: "till" */ "./till"`. Empty: there is none.
std::string_view module_behind(std::string_view text) {
    constexpr std::size_t longest = 1024; // of both: a bundle is one line
    text = text.substr(0, longest);
    while (!text.empty()) {
        if (text.starts_with("/*")) {
            const auto end = text.find("*/", 2);
            text.remove_prefix(end == std::string_view::npos ? text.size() : end + 2);
        } else if (std::string_view(" \t\r\n(").find(text.front()) != std::string_view::npos) {
            text.remove_prefix(1);
        } else {
            break;
        }
    }
    if (text.empty() || std::string_view("\"'`").find(text.front()) == std::string_view::npos) {
        return {};
    }
    const auto end = text.find(text.front(), 1);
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
    }
    for (const auto& file : snap.files()) {
        if (directory_ && !file->is_config() &&
            path_after(layouts.moves, file->path) != file->path) {
            words_.emplace(first_word(called(file->path)));
        }
    }
}

bool UnreadImports::named_in(std::string_view text) const {
    return std::ranges::any_of(
        names_, [&](const std::string& name) { return text.find(name) != std::string_view::npos; });
}

bool UnreadImports::leads_there(const analysis::extract::FileFacts& facts, std::string_view path,
                                std::string_view spec) const {
    if (words_.contains(first_word(called(spec)))) {
        return true; // it may be, behind an alias that nothing here knows
    }
    const auto files = Leads::lead(layouts_.before,
                                   {.language = "typescript",
                                    .importer = path,
                                    .spec = spec,
                                    .taken = {},
                                    .facts = &facts},
                                   ImportStyle::script, false)
                           .files;
    return std::ranges::any_of(
        files, [&](const std::string& file) { return path_after(layouts_.moves, file) != file; });
}

bool UnreadImports::may_be_in(std::string_view language, const analysis::extract::FileFacts& facts,
                              std::string_view path, std::string_view text) const {
    if (named_in(text)) {
        return true;
    }
    if (import_style(language) == ImportStyle::script) {
        for (const std::string_view word : {"from", "import", "require"}) {
            for (auto at = text.find(word); at != std::string_view::npos;
                 at = text.find(word, at + word.size())) {
                const auto spec = module_behind(text.substr(at + word.size()));
                if (!spec.empty() && leads_there(facts, path, spec)) {
                    return true;
                }
            }
        }
        return false;
    }
    for (auto rest = text; directory_ && !rest.empty();) {
        const auto word = first_word(rest);
        if (words_.contains(word)) {
            return true;
        }
        rest.remove_prefix(word.size() + 1 > rest.size() ? rest.size() : word.size() + 1);
    }
    return false;
}

} // namespace ulsp::edit::detail
