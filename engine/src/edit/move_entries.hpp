// What the two paths of a move are on the disk, and the one place where an old file goes.
#ifndef ULSP_ENGINE_SRC_EDIT_MOVE_ENTRIES_HPP
#define ULSP_ENGINE_SRC_EDIT_MOVE_ENTRIES_HPP

#include "engine/edit/move_files.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

namespace fs = std::filesystem;

/// Anything, a link that leads nowhere too.
bool is_there(const fs::path& path);

/// A name on the way that is written in two ways and is one entry of its directory.
struct Respelling {
    fs::path from;
    fs::path to;
};

/// Each of them, the outermost first, on a disk that takes `App` for `app` or `É` for `é`. Empty:
/// the two paths are not spellings of one.
std::vector<Respelling> respellings(const fs::path& root, const fs::path& from, const fs::path& to);

/// Gives the entry its new spelling, and reads it back from the directory. Why not; empty: done.
std::string respell(const Respelling& name);

/// What is where a file goes.
struct Target {
    enum class Is : std::uint8_t {
        nothing,
        done,      // another file, with the text that is to be there
        respelled, // the old file itself, by another spelling
        in_the_way,
    };

    Is is = Is::nothing;
    MoveProblem problem; // in_the_way
};

Target target_of(const fs::path& root, const FileMove& move);

struct FileText {
    const fs::path& path;
    std::optional<std::string_view> text; // nullopt: whatever it is
};

/// Removes `old`, which holds its text, once `kept` is proven to be there without it: a file
/// reached from `root` by directories alone, another one than `old`, with the text it is to hold.
/// Else `old` stays or goes back. nullopt: it is gone.
std::optional<MoveOutcome::Left> take_away(const fs::path& root, const FileText& old,
                                           const FileText& kept, const ReplaceFault& fault = {});

/// Removes what a call that was killed had staged in these directories below `root`, where it is
/// one of the texts given for that directory, which are to be written now, or the beginning of one,
/// or nothing. Never an old file that was out of its place: that is finish_move's.
void clear_staged(const fs::path& root,
                  const std::map<fs::path, std::vector<std::string_view>>& known);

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
    /// Makes the new ones, open to nobody who could not enter the old one.
    void make();
    /// Gives them the mode of the old ones, now that nothing more is written into them.
    void keep(std::vector<MoveOutcome::Left>& left);
    /// Removes the old ones that nothing is left in; the others are told, unless `left` has a file
    /// of theirs.
    void leave(std::vector<MoveOutcome::Left>& left) const;

private:
    void add(const fs::path& path);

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
