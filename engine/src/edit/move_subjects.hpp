// What moves, by the names that a text may have for it.
#ifndef ULSP_ENGINE_SRC_EDIT_MOVE_SUBJECTS_HPP
#define ULSP_ENGINE_SRC_EDIT_MOVE_SUBJECTS_HPP

#include "engine/edit/move_plan.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

/// One thing that moves, by the names it has.
struct Subject {
    enum class Module : std::uint8_t { none, python, lua };

    bool file = true; // else a directory
    std::string path; // where it is now
    std::string bare; // without its ending; `src/till` of `src/till/index.ts` too
    std::string word; // what every mention of it has
    Module of = Module::none;
    /// `app.till`; one word for a directory alone: "till" is any word, and "app.till" of app/ is
    /// not. Of a file in the root it is one too, which is a module to who loads one by it.
    std::string module = {};
    /// `src/till` for src/till/index.ts by the name of the file, `./index.ts`: only what is below
    /// that directory says it so, and is not to be asked for an alias of it. Empty: any may.
    std::string only_below = {};
};

/// `app.till` for `app/till`.
std::string dotted(std::string_view path);

/// `path` below the directory that its language reads a module's name from, as far as its own
/// says: `app/till` for `src/app/till`, and in Lua for `lua/app/till` and `kit.nvim/lua/app/till`.
std::string_view module_below(std::string_view path, bool lua);

/// A file has another one for each name it is said by. The first has the shortest word of all that
/// any file may say.
std::vector<Subject> subjects_of(const indexer::IndexSnapshot& snap,
                                 const std::vector<PathMove>& moves);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_MOVE_SUBJECTS_HPP
