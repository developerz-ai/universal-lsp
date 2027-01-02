// What the two paths of a move are on the disk, and the one place where an old file goes.
#ifndef ULSP_ENGINE_SRC_EDIT_MOVE_ENTRIES_HPP
#define ULSP_ENGINE_SRC_EDIT_MOVE_ENTRIES_HPP

#include "engine/edit/move_files.hpp"
#include "staged_swap.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

namespace fs = std::filesystem;

/// Anything, a link that leads nowhere too.
bool is_there(const fs::path& path);

/// The path of `path` from `root`.
fs::path below(const fs::path& path, const fs::path& root);

/// Whether `path` is one more name of the file `old`. With that one out of its place it is no other
/// way to the one entry, by a mount, a link on the way or another spelling: it would lead nowhere.
bool is_same_file(const fs::path& root, const fs::path& path, const fs::path& old);

/// The text of `path`, a file and not `old`, which is out of its place.
std::optional<std::string> another_file(const fs::path& root, const fs::path& path,
                                        const fs::path& old);

/// A name on the way that is written in two ways and is one entry of its directory.
struct RespelledName {
    fs::path from;
    fs::path to;
};

/// Each of them, the outermost first, on a disk that takes `App` for `app` or `É` for `é`. Empty:
/// the two paths are not spellings of one.
std::vector<RespelledName> respellings(const fs::path& root, const fs::path& from,
                                       const fs::path& to);

/// Gives the entry its new spelling, and reads it back from the directory. Why not; empty: done.
std::string respell(const RespelledName& name);

/// What is where a file goes.
struct Target {
    enum class Is : std::uint8_t {
        nothing,
        done,       // the old file by a name of its own, or the new one of a call that was stopped
        respelled,  // the old file itself, by another spelling
        in_the_way, // or the old file cannot leave its place
    };

    Is is = Is::nothing;
    MoveProblem problem;           // in_the_way
    std::vector<fs::path> records; // done: those that say who put it there (records_of_new)
};

Target target_of(const fs::path& root, const FileMove& move);

/// Says in each of `gone` where the file is now, if it is below `root` by another name than its new
/// one: two processes that move one file to two places take each other for done, and it is at both
/// then, as one where neither wrote to it. `alone`: by move, which file the old one was, if it had
/// no other name. Of a workspace with more entries than anybody waits for not all are looked at.
void find_gone(const fs::path& root, std::span<const FileMove> moves,
               std::span<const std::optional<FileId>> alone, std::vector<MoveOutcome::Gone>& gone);

/// A file that is written or moves with `file` and has the name of that in it, but for the
/// ending, before or after; empty: none, so no import that is read leads to it.
std::string who_names(const fs::path& root, std::span<const FileMove> moves,
                      std::span<const Replacement> edits, const fs::path& file);

struct FileText {
    const fs::path& path;
    std::optional<std::string_view> text;    // nullopt: whatever it is
    std::optional<Held> only = std::nullopt; // which file alone may go; nullopt: any with that text
};

struct TakenAway {
    std::optional<MoveOutcome::Left> left; // nullopt: the old name is gone
    bool by_somebody = false;              // and was before its turn
};

/// Removes the name `old` once `kept` is proven to be there without it: reached from `root` by
/// directories alone, and either the same file, by a name that is there while the old one is not,
/// or another one with the text it is to hold, where `old` holds its own still. Then each has to be
/// the file that it is to be, for somebody may have put one of their own there, with that text, and
/// both have to let in the same: that is changed without a save. Else `old` stays or goes back.
/// `proven` is called in between: the record of `old`, out of its place, says all from then on.
/// Windows lets nobody move a file that a process has open, unless that shares its removal: with
/// `wait` it is tried for a second, and `wait` is false once that was in vain, for one process may
/// have all of a directory open.
TakenAway take_away(const fs::path& root, const FileText& old, const FileText& kept, bool& wait,
                    const ReplaceFault& fault = {}, const std::function<void()>& proven = {});

/// The directories that a move makes, and those that it leaves.
class MovedDirectories {
public:
    MovedDirectories(const fs::path& root, std::span<const DirectoryMove> moves)
        : root_(root), moves_(moves) {}

    /// Those that were made go again while they are empty, unless they are kept.
    ~MovedDirectories();
    MovedDirectories(const MovedDirectories&) = delete;
    MovedDirectories& operator=(const MovedDirectories&) = delete;
    MovedDirectories(MovedDirectories&&) = delete;
    MovedDirectories& operator=(MovedDirectories&&) = delete;

    /// Makes what is missing on the way to the entry `to`. Throws IoError for a link on it.
    void make_for(const fs::path& to);
    /// Makes the new ones, open to nobody who could not enter the old one (give_access). Throws
    /// IoError where this account cannot see to that.
    void make();
    /// Gives them the mode of the old ones, now that nothing more is written into them.
    void keep(std::vector<MoveOutcome::Left>& left);
    /// Removes the old ones that nothing is left in; the others are told, unless `left` has a file
    /// of theirs.
    void leave(std::vector<MoveOutcome::Left>& left) const;

private:
    /// `whose`: only for this account, till it is given the rules of the old one.
    void add(const fs::path& path, Made whose);

    struct Mode {
        fs::path path;
        fs::perms mode;
    };

    const fs::path& root_;
    std::span<const DirectoryMove> moves_;
    std::vector<fs::path> made_;
    std::vector<Mode> modes_;
    bool kept_ = false;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_MOVE_ENTRIES_HPP
