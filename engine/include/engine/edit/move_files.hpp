// Moving files on the disk together with the edits that follow them, so that whatever stops it
// leaves a workspace that works.
//
// The new files come first, then each file that names them is written, and the old files go last:
// in between both are there, and every import finds one of them. A process that is killed half way
// leaves that state, and the same call again goes on from it, for a new file that already holds
// the text it is to hold is taken as done. Nothing is ever overwritten.
#ifndef ULSP_ENGINE_EDIT_MOVE_FILES_HPP
#define ULSP_ENGINE_EDIT_MOVE_FILES_HPP

#include "engine/edit/text_edit.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ulsp::edit {

struct FileMove {
    std::filesystem::path from;
    std::filesystem::path to;
    std::string before;               // what the move was planned on
    std::optional<std::string> after; // what the new file is to hold; nullopt: the same

    const std::string& text() const noexcept { return after ? *after : before; }
};

/// Whether something else than the new file is where it is to be. Not the old one itself, on a disk
/// where the two differ in case alone and are one.
bool is_taken(const FileMove& move);

struct MoveOutcome {
    /// What cannot be done, found before anything was: everything is as it was. `file` is an index
    /// into the moves, and past them into the edits.
    std::vector<ReplaceOutcome::Problem> blocked;
    /// The new files are there.
    bool moved = false;
    /// The first `written` edits are done.
    std::size_t written = 0;
    /// The edit that failed after others were written (ReplaceOutcome::failed). The old files are
    /// still there, for who was not written needs them.
    std::optional<ReplaceOutcome::Problem> failed;
    /// Old files that stay: somebody saved them since, or they cannot be removed. Beside its old
    /// path is one that a newer file came in the place of.
    std::vector<std::filesystem::path> left;
};

/// Moves files below `root`, with their access rules, and makes `edits`. Directories that are not
/// there are made, and `emptied`, the deepest first, removed where nothing is left in them. A
/// directory on the way that is a link is refused: it leads elsewhere. `fault` as in
/// replace_files, before each new file is put in place, and with each old one out of its place.
MoveOutcome move_files(const std::filesystem::path& root, std::span<const FileMove> moves,
                       std::span<const Replacement> edits,
                       std::span<const std::filesystem::path> emptied = {},
                       const ReplaceFault& fault = {});

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_MOVE_FILES_HPP
