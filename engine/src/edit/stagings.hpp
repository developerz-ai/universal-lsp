// The directories that files are staged in, as a later call finds them when a process was killed.
// What one is for is in its name (staging_record.hpp). Nothing in one is removed but by that
// record, which has to say that it is ours, and by what is on the disk, which has to say that
// nobody needs it: ADR 0036 has the states.
#ifndef ULSP_ENGINE_SRC_EDIT_STAGINGS_HPP
#define ULSP_ENGINE_SRC_EDIT_STAGINGS_HPP

#include "edit/staging_record.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <span>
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

/// The records of calls that were stopped and had put the new file `file` in its place, made of an
/// old one that held `before`; `file` holds `after`. None: whoever put it there, no call of ours
/// did.
std::vector<fs::path> records_of_new(const fs::path& file, std::string_view before,
                                     std::string_view after);

/// Of the file `file`, which a call that was stopped had put in its place, by whatever record:
/// whether it still holds what was put there. nullopt: no such call says that it did.
std::optional<bool> is_as_it_was_put(const fs::path& file);

/// Removes `staging` if whoever made it is gone and nobody needs what is in it: the file that it is
/// of is there, with one of the two texts of the record, and what is held is one of them too, or
/// the beginning of the new one, or nothing at all. Where the file is not there yet, a text that is
/// written `again` now, by the same record, stands for it. The record of a new file stays while
/// that is there: it is the proof that the old one may go.
bool clear_staging(const fs::path& staging, std::span<const std::string_view> again = {});

/// The same for all in these directories below `root`, with the texts that are written into each
/// now. Never an old file that was out of its place: that is finish_move's.
void clear_staged(const fs::path& root,
                  const std::map<fs::path, std::vector<std::string_view>>& written);

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_STAGINGS_HPP
