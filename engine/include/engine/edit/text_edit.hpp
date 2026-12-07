// What the write tools (`edit_symbol`, `rename`) share: byte edits applied
// to a file's text, the unified diff a preview shows (and an apply repeats
// byte for byte), the parse-error count that refuses an edit which breaks
// the syntax, and the atomic write that replaces a file whole or not at all.
#ifndef ULSP_ENGINE_EDIT_TEXT_EDIT_HPP
#define ULSP_ENGINE_EDIT_TEXT_EDIT_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/core/error.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit {

/// Replace bytes [begin, end) with `text`.
struct TextEdit {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::string text;
};

/// `text` with `edits` applied. Edits are sorted here; overlapping edits or
/// one past the end are an InvariantError (the planner produced them).
std::string apply_edits(std::string_view text, std::vector<TextEdit> edits);

/// A unified diff (`--- a/path`, `+++ b/path`, `@@` hunks, 3 lines of
/// context) between `before` and `after`, which differ only where `edits`
/// (applied to `before`) say. Empty when nothing changes.
std::string unified_diff(std::string_view path, std::string_view before,
                         std::vector<TextEdit> edits);

/// ERROR and MISSING nodes in `text` parsed as `language`.
std::size_t syntax_error_count(const analysis::parse::Language& language, std::string_view text);

/// Writes `text` to `path` through a temporary file in the same directory
/// and a rename, keeping the file's permission bits. Throws IoError.
void atomic_write(const std::filesystem::path& path, std::string_view text);

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_TEXT_EDIT_HPP
