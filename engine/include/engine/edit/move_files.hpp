// Moving files on the disk together with the edits that follow them, so that whatever stops it
// leaves a workspace that works.
//
// The new files come first, then each file that names them is written, and the old files go last:
// in between both are there, and every import finds one of them. When a file cannot be written,
// those before it go back and the new files with them. Where one of them cannot, or the process is
// killed half way, both stay, and the same call again goes on from there. Nothing is ever
// overwritten. ADR 0036 has what is on the disk at each step, and what the next call makes of it.
//
// A file whose text stays is not copied: it gets its new name beside the old one, by a hard link.
// So a process that has it open goes on writing to it, and its other names, times, owner and
// attributes are what they were. On another file system it is a copy, as it is for `mv`, and so it
// is where the file can have no second name (FAT, a file of somebody else's): MoveOutcome::copied
// says so. There one that nothing was planned on is renamed instead, if nothing that is written or
// moves names it. One whose text changes is a new file, as with every edit.
//
// An old name goes in one place (move_entries.cpp, take_away) and by one proof: with it out of its
// directory, the new one is still there, and is the same file, or another one that this move has
// put there, with the text that was planned. Paths prove nothing: two of them may be one entry by a
// link, a mount or another spelling. Nor does a text: two files that say the same are two files.
//
// A disk that neither renames without replacing nor gives a second name is refused, and nothing is
// changed there. What is done to a directory is done to the one that was reached from the root by
// directories alone, also when a link has taken its place since.
#ifndef ULSP_ENGINE_EDIT_MOVE_FILES_HPP
#define ULSP_ENGINE_EDIT_MOVE_FILES_HPP

#include "engine/edit/text_edit.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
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

/// What is where `move` goes, or on the way there, and keeps it from being made; or that this
/// account may take nothing out of the directory of the old file, as far as the system says so. Not
/// the new file that a call which was stopped has a record of, nor the old one itself on a disk
/// where the two paths are spellings of one.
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

    /// Old files that were gone before their turn came: another process moved or removed them
    /// meanwhile, so the new file may not be the only one there is of it.
    struct Gone {
        std::size_t move = 0;
        /// Where that one has put it. Empty: it is nowhere below the root, or it has another text
        /// by now, or had one more name before, and which of them is new nobody knows.
        std::filesystem::path now;
        bool new_too = false; // neither is there
    };

    std::vector<Gone> gone;
    /// The moves whose new file was there before, as it was to be: that of a call that was stopped,
    /// or one more name of the old one.
    std::vector<std::size_t> there;
    /// The moves to another file system, or of a file that can have no second name: who has such a
    /// file open writes to the old one.
    std::vector<std::size_t> copied;
};

/// Moves files below `root`, with their access rules, and makes `edits`. Directories that are not
/// there are made; `directories`, the deepest first, with the mode they have, and the old ones are
/// removed where nothing is left in them. `fault` as in replace_files, before each new file is put
/// in place, and with each old one out of its place. What a call that was killed had staged there
/// is removed where its record says that nobody needs it (clear_stopped).
MoveOutcome move_files(const std::filesystem::path& root, std::span<const FileMove> moves,
                       std::span<const Replacement> edits,
                       std::span<const DirectoryMove> directories = {},
                       const ReplaceFault& fault = {});

/// What a call that was killed with files out of their places has left.
struct Resumed {
    std::size_t finished = 0;                   // the new file is proven: the old one is gone
    std::vector<std::filesystem::path> back;    // it is not, or not any more: back in its place
    std::vector<std::filesystem::path> pending; // matching cleanup is not yet proven complete
};

/// Looks for such files of `from`, a file or a directory that was to go to `to`, and for those of
/// `to` that a call which gave up was taking back: they go too, and the move is still to be made.
/// Those of a process at work are its own, and one that is empty is that of the call it was made
/// for: made again, that one learns from it that it was done.
Resumed finish_move(const std::filesystem::path& root, const std::filesystem::path& from,
                    const std::filesystem::path& to);

/// What calls that were killed in the middle of a write have left.
struct StoppedWrites {
    std::vector<std::filesystem::path> back; // files that are in their places again
    /// The directories of those that are not: it was made elsewhere (is_made_elsewhere), or the
    /// file cannot go back.
    std::vector<std::filesystem::path> stuck;
};

/// On a disk that cannot swap two files a file is written in steps, and between two of them nothing
/// has its name (replace_files). Looks in every directory of the index below `root` for what a kill
/// left so and puts it back, over nothing. What else a write has left stays: that is
/// clear_stopped()'s. For a call that writes, before it is planned: the index has no such file, so
/// a plan would miss what is in it. It is not looked to the end where `expired` says so.
StoppedWrites put_back_stopped(const std::filesystem::path& root,
                               const std::function<bool()>& expired = {});

/// Whether `name` is that of a directory in which an edit is staged: no part of the workspace.
bool is_staging(const std::filesystem::path& name);

/// Those of `stagings`, such directories below `root`, that a call which is not at work any more
/// had made and that clear_stopped() would leave with something in them: it may be the only copy of
/// a save. Nothing is removed.
std::vector<std::filesystem::path> left_by_stopped(const std::filesystem::path& root,
                                                   std::span<const std::filesystem::path> stagings);

/// Where the file belongs that such a call has out of its place in `staging`: finish_move() puts it
/// there again, or removes it for the new one, and put_back_stopped() what was to be written, but
/// neither where is_made_elsewhere(). nullopt: that is not what `staging` is for.
std::optional<std::filesystem::path> out_of_its_place(const std::filesystem::path& staging);

/// Whether it was made in another PID namespace, as in another container or before this one was
/// started again. Nobody here can see whether that process is at work, so no call touches it.
bool is_made_elsewhere(const std::filesystem::path& staging);

/// Removes those of `stagings`, such directories below `root`, that a call which is not at work any
/// more had made, and in which nothing is but what it had replaced or was to write: by the record
/// that is in the name of each, and only while the file it is of is there with one of the two
/// texts, but for a text that it had not written to its end or had put nowhere yet. The others are
/// returned, but for those of a process at work: what is in one may be the only copy of a save. So
/// are those that are made elsewhere, if there is something in them.
std::vector<std::filesystem::path> clear_stopped(const std::filesystem::path& root,
                                                 std::span<const std::filesystem::path> stagings);

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_MOVE_FILES_HPP
