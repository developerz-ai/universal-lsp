// The directories that files are staged in, as a later call finds them when a process was killed.
// The name of each says what it holds, so that nothing has to be written down beside:
//   .ulsp-tmp-<old>-<new>-<random>           an old file out of its place, and the text of the
//                                            new one that it goes for
//   .ulsp-tmp-w<old>-<new>-p<pid>-<random>   the text a file gets, and after the swap the one it
//   had .ulsp-tmp-<random>                       an edit of one file, or of a version before 1.7
#ifndef ULSP_ENGINE_SRC_EDIT_STAGINGS_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGINGS_HPP

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

namespace fs = std::filesystem;

/// Of a link the link itself.
fs::file_type kind_of(const fs::path& path);
/// The entries of `dir`, listed before any of them goes.
std::vector<fs::path> entries_of(const fs::path& dir);
/// Those that files are staged in.
std::vector<fs::path> stagings_in(const fs::path& dir);

/// The tag of an old file out of its place, and that of `staging`; empty: it is of none.
std::string aside_tag(std::string_view old, std::string_view kept);
std::string aside_tag_in(const fs::path& staging);
/// The tag of a file that this process writes anew, or for the first time: `before` is `after`.
std::string written_tag(std::string_view before, std::string_view after);

/// Removes `staging`, where the process that made it is dead, and each file in it has one of the
/// two texts of its name: the one was replaced by the call that knew it, the other was to be
/// written.
bool clear_written(const fs::path& staging);

/// Removes what a call that was killed had staged in these directories below `root`, where it is
/// one of the texts given for that directory, which are to be written now, or the beginning of one,
/// or nothing. Never an old file that was out of its place: that is finish_move's.
void clear_staged(const fs::path& root,
                  const std::map<fs::path, std::vector<std::string_view>>& known);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_STAGINGS_HPP
