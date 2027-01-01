// The directories that files are staged in, as a later call finds them when a process was killed.
// What one is for is in its name (staging_record.hpp). Nothing in one is removed but by that
// record, which has to say that it is ours, and by what is on the disk, which has to say that
// nobody needs it: ADR 0036 has the states.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGINGS_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGINGS_HPP

#include "edit/staging_record.hpp"

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

/// Of a link the link itself.
fs::file_type kind_of(const fs::path& path);
/// The entries of `dir`, listed before any of them goes.
std::vector<fs::path> entries_of(const fs::path& dir);
/// Those that files are staged in.
std::vector<fs::path> stagings_in(const fs::path& dir);

/// The text of a file itself; nullopt: it is something else, or nobody can read it.
std::optional<std::string> known_text(const fs::path& file);

/// The records of calls that were stopped and had put the new file `file` in its place, made of the
/// file `old`, which held `before`; `file` holds `after`. None: whoever put it there, no call of
/// ours did, or it was for another file with that text.
std::vector<fs::path> records_of_new(const fs::path& file, const fs::path& old,
                                     std::string_view before, std::string_view after);

/// Of the file `file`, which a call that was stopped had made of `old` and put in its place, by
/// whatever record: whether it still holds what was put there. nullopt: no such call says that it
/// did.
std::optional<bool> is_as_it_was_put(const fs::path& file, const fs::path& old);

/// Removes `staging` if whoever made it is gone and nobody needs what is in it. That is a text that
/// was not whole yet (unfinished_name), the whole one of a new file, or nothing at all; or one of
/// the two texts of the record, or both, while the file that it is of is there with one of them
/// too. By no other likeness: what has the name of the file may have been swapped out of its place,
/// and may be the only copy. The record of a new file stays while that is there: it is the proof
/// that the old one may go.
bool clear_staging(const fs::path& staging);

/// The file that `staging` has out of its place, by its record `of`: an old one of a move, or one
/// that was to be written in steps (swap_by_link) while nothing has its name. nullopt: none.
std::optional<fs::path> taken_out(const fs::path& staging, const StagingRecord& of);

/// The same as clear_staging() for all in the directories `dirs` below `root`. Never an old file
/// that was out of its place: that is finish_move's.
void clear_staged(const fs::path& root, const std::set<fs::path>& dirs);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_STAGINGS_HPP
