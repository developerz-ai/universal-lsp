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
#include <functional>
#include <optional>
#include <span>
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
/// The same of a text parsed already.
std::size_t syntax_error_count(const TSTree* tree);

/// Writes `text` to `path` through a temporary file in the same directory
/// and a rename, keeping the file's owner, group, mode and ACL. A file whose
/// access rules cannot be kept is left untouched. A symlink is replaced, not
/// written through. Throws IoError naming the file.
void atomic_write(const std::filesystem::path& path, std::string_view text);

/// One file of a multi-file edit.
struct Replacement {
    std::filesystem::path path;
    std::string before; // what the edit was planned on
    std::string after;
};

struct ReplaceOutcome {
    struct Problem {
        std::size_t file = 0; // index into the files given
        std::string problem;
        std::string fix;
        /// The file no longer holds `before`.
        bool drifted = false;
    };

    /// Every file that cannot be replaced, found before the first write: when
    /// there is one, nothing was written.
    std::vector<Problem> blocked;
    /// The first `written` files hold their new text.
    std::size_t written = 0;
    /// The replacement that failed all the same, or whose file was saved by
    /// someone else since (`drifted`: that save is in place, and when it is the
    /// first file's it is `blocked` instead). Nothing after it was tried, and
    /// nothing before it is rolled back.
    std::optional<Problem> failed;
};

/// Test seam: called with each file's path after its last check, right before
/// its replacement, and again before each time a newer save is put back; an
/// IoError it throws is that step failing. Empty in production.
using ReplaceFault = std::function<void(const std::filesystem::path&)>;

/// Stages and checks every file (content, access rules, writability), then
/// replaces them in order, each atomically and only over the text `before`: a
/// save made meanwhile stays (staged_write.hpp says what cannot be seen).
ReplaceOutcome replace_files(std::span<const Replacement> files, const ReplaceFault& fault = {});

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_TEXT_EDIT_HPP
