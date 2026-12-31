// Paths and names of modules that are put together when the code runs, by the part of them that is
// written: "./locales/" of `./locales/${name}.js`, "app." of "app." + name.
#ifndef ULSP_ENGINE_SRC_EDIT_MADE_PATHS_HPP
#define ULSP_ENGINE_SRC_EDIT_MADE_PATHS_HPP

#include <cstddef>
#include <optional>
#include <string_view>

namespace ulsp::edit::detail {

struct MadePath {
    std::size_t begin = 0;
    /// Up to its last `/`, or `.` of a module, and without a slash before it: that is behind a
    /// directory which only the code knows.
    std::string_view directory;
    bool dotted = false; // it is a module's name
    /// What the string has behind what is put in; empty where that is put behind the string.
    std::string_view behind;
};

/// The next one of `text`, a file of `language`, from byte `at`; nullopt: there is none.
std::optional<MadePath> next_made_path(std::string_view text, std::string_view language,
                                       std::size_t at);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_MADE_PATHS_HPP
