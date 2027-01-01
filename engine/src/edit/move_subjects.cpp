#include "edit/move_subjects.hpp"

#include "edit/move_spelling.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <utility>

namespace ulsp::edit::detail {
namespace {

std::string_view without_ending(std::string_view path) {
    const auto name = name_of(path);
    const auto dot = name.rfind('.');
    return dot == std::string_view::npos || dot == 0
               ? path
               : path.substr(0, path.size() - name.size() + dot);
}

Subject subject_of(const std::string& path, bool file, Subject::Module of) {
    Subject out{.file = file,
                .path = path,
                .bare = std::string(file ? without_ending(path) : path),
                .word = {},
                .of = of};
    const auto stem = name_of(out.bare);
    if (file &&
        (stem == "index" || stem == "__init__" || (stem == "init" && of == Subject::Module::lua))) {
        out.bare = out.bare.substr(0, out.bare.rfind('/')); // of the root: as it is
    }
    out.word = name_of(out.bare);
    if (of != Subject::Module::none) {
        out.module = dotted(module_below(out.bare, of == Subject::Module::lua));
    }
    return out;
}

/// What a name with dots in it, of the file or directory at `path`, is.
Subject::Module module_of(const indexer::IndexSnapshot& snap, std::string_view path, bool file) {
    const auto by_ending = [](std::string_view each) {
        return each.ends_with(".py")    ? Subject::Module::python
               : each.ends_with(".lua") ? Subject::Module::lua
                                        : Subject::Module::none;
    };
    if (file) {
        return by_ending(path);
    }
    const auto in_it = std::string(path) + "/";
    for (const auto& each : snap.files()) {
        if (each->path.starts_with(in_it)) {
            if (const auto of = by_ending(each->path); of != Subject::Module::none) {
                return of;
            }
        }
    }
    return Subject::Module::none;
}

} // namespace

std::string dotted(std::string_view path) {
    std::string out(path);
    std::ranges::replace(out, '/', '.');
    return out;
}

std::string_view module_below(std::string_view path, bool lua) {
    if (lua) {
        const auto at = ("/" + std::string(path)).rfind("/lua/");
        if (at != std::string::npos) {
            return path.substr(at + 4);
        }
    }
    return path.starts_with("src/") ? path.substr(4) : path;
}

std::vector<Subject> subjects_of(const indexer::IndexSnapshot& snap,
                                 const std::vector<PathMove>& moves) {
    std::vector<Subject> out;
    std::vector<Subject> entries; // `./index.ts`
    for (const auto& move : moves) {
        const bool file = snap.file_index(move.from).has_value();
        out.push_back(subject_of(move.from, file, module_of(snap, move.from, file)));
        const auto own = without_ending(move.from);
        if (file && own != out.back().bare) {
            entries.push_back({.path = move.from,
                               .bare = std::string(own),
                               .word = std::string(name_of(own)),
                               .only_below = out.back().bare});
        }
        if (file && move.from.ends_with(".scss") && name_of(move.from).starts_with('_')) {
            auto partial = out.back(); // which is said without its `_`
            partial.word.erase(0, 1);
            partial.bare.erase(partial.bare.size() - name_of(partial.bare).size(), 1);
            out.push_back(std::move(partial));
        }
    }
    std::ranges::stable_sort(out, {}, [](const Subject& each) { return each.word.size(); });
    std::ranges::move(entries, std::back_inserter(out));
    return out;
}

} // namespace ulsp::edit::detail
