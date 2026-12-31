// Moving files on the disk together with the edits that follow them, so that whatever stops it
// leaves a workspace that works.
//
// The new files come first, then each file that names them is written, and the old files go last:
// in between both are there, and every import finds one of them. When a file cannot be written,
// those before it go back and the new files with them. Where one of them cannot, or the process is
// killed half way, both stay, and the same call again goes on from there. Nothing is ever
// overwritten.
//
// A file whose text stays is not copied: it gets its new name beside the old one, by a hard link.
// So a process that has it open goes on writing to it, and its other names, times, owner and
// attributes are what they were. Where a file can have no second name (FAT, a file of somebody
// else's), it is renamed when the old files go. On another file system it is a copy, as it is for
// `mv`, and MoveOutcome::copied says so. One whose text changes is a new file, as with every edit.
//
// An old name goes in one place (move_entries.cpp, take_away) and by one proof: with it out of its
// directory, the new one is still there, and is the same file, or another one that holds the text
// that was planned. Paths prove nothing: two of them may be one entry by a link, a mount or another
// spelling.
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
    /// What the move was planned on; nullopt: nothing in it, and it may be written to meanwhile.
    std::optional<std::string> before;
    std::optional<std::string> after; // what the new file is to hold; nullopt: the same

    const std::optional<std::string>& text() const noexcept { return after ? after : before; }

    bool changes() const { return after && after != before; }
};

/// A directory that goes with what is in it, if that is nothing too.
struct DirectoryMove {
    std::filesystem::path from;
    std::filesystem::path to;
};

struct MoveProblem {
    std::string problem;
    std::string fix;
};

/// What is where `move` goes, or on the way there, and keeps it from being made. Not the new file
/// of an earlier call that was stopped, nor the old one itself on a disk where the two paths are
/// spellings of one.
std::optional<MoveProblem> in_the_way(const std::filesystem::path& root, const FileMove& move);

struct MoveOutcome {
    /// What cannot be done, found before anything was: everything is as it was, but for what `left`
    /// names. `file` is an index into the moves, and past them into the edits.
    std::vector<ReplaceOutcome::Problem> blocked;
    /// The new files are there.
    bool moved = false;
    /// How many edits are done.
    std::size_t written = 0;
    /// The edit that failed where not every other could go back (ReplaceOutcome::failed, `left`):
    /// `stuck` hold their new text and need the new files, everybody else the old ones, and both
    /// are there.
    std::optional<ReplaceOutcome::Problem> failed;
    std::vector<ReplaceOutcome::Problem> stuck;

    struct Left {
        std::filesystem::path path;
        std::string why;
    };

    /// What was to go and stays: an old file that somebody saved since, or whose new one is not
    /// proven to be there. Beside its old path is one that a newer file came in the place of. Of a
    /// move that was not made, the new files. On Windows either stays while somebody has the file
    /// open who does not share its removal.
    std::vector<Left> left;
    /// The moves whose new file was there before, as it was to be: of a call that was stopped, or
    /// somebody's.
    std::vector<std::size_t> there;
    /// The moves to another file system: who has such a file open writes to the old one.
    std::vector<std::size_t> copied;
};

/// Moves files below `root`, with their access rules, and makes `edits`. Directories that are not
/// there are made; `directories`, the deepest first, with the mode they have, and the old ones are
/// removed where nothing is left in them. `fault` as in replace_files, before each new file is put
/// in place, and with each old one out of its place. What an earlier call that was killed had
/// staged of the same texts is removed.
MoveOutcome move_files(const std::filesystem::path& root, std::span<const FileMove> moves,
                       std::span<const Replacement> edits,
                       std::span<const DirectoryMove> directories = {},
                       const ReplaceFault& fault = {});

/// What a call that was killed with old files out of their places has left.
struct Resumed {
    std::size_t finished = 0;                // the new file is proven: the old one is gone
    std::vector<std::filesystem::path> back; // it is not, or not any more: back in its place
};

/// Looks for such files of `from`, a file or a directory that was to go to `to`.
Resumed finish_move(const std::filesystem::path& root, const std::filesystem::path& from,
                    const std::filesystem::path& to);

/// Whether `name` is that of a directory in which an edit is staged: no part of the workspace.
bool is_staging(const std::filesystem::path& name);

/// Removes those of `stagings`, such directories below `root`, that a process which is dead now had
/// made, and in which nothing is but what it had replaced or was to write. The others are returned,
/// but for those of a process at work: what is in one may be the only copy of a save.
std::vector<std::filesystem::path> clear_stopped(const std::filesystem::path& root,
                                                 std::span<const std::filesystem::path> stagings);

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_MOVE_FILES_HPP
