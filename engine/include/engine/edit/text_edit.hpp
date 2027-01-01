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

/// ERROR and MISSING nodes in `text` parsed as `language`, and what its parser takes though the
/// language does not: a Python `def` or `if` with nothing in it.
std::size_t syntax_error_count(const analysis::parse::Language& language, std::string_view text);
/// The same of a text parsed already.
std::size_t syntax_error_count(const analysis::parse::Language& language, const TSTree* tree);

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

    /// Every file that cannot be replaced (`drifted`: someone else has saved it
    /// since, and that save is in place). When there is one, nothing is written:
    /// what was, before the one that stopped it, has gone back. Where not all of
    /// it could, this is empty and `failed` is set.
    std::vector<Problem> blocked;
    /// How many files hold their new text: all of them, or none, or `left`.
    std::size_t written = 0;
    /// What stopped it, when not everything could go back. Nothing after it was tried.
    std::optional<Problem> failed;
    /// The files that hold their new text then, or are gone since they had it, and
    /// why, with the path where the old file is kept; `drifted`: someone has saved
    /// that text since, with changes of his own.
    std::vector<Problem> left;
};

/// Test seam: called with each file's path after its last check, right before
/// its replacement, and again before each time that it, or a newer save, is put
/// back; an IoError it throws is that step failing. Empty in production.
using ReplaceFault = std::function<void(const std::filesystem::path&)>;

/// Stages and checks every file (content, access rules, writability), then
/// replaces them in order, each atomically and only over the text `before`: a
/// save made meanwhile stays (staged_write.hpp says what cannot be seen). When one
/// cannot be replaced, those before it are put back if that can be done: a disk
/// that is full, or a save of the new text, may keep one from it. So nothing was
/// written only where `written` is 0; otherwise `failed` is set, `left` names each
/// file that holds its new text, one that may be made from it, or none, and every other
/// one is as it was. On a disk that cannot swap two files in one step nothing has the name for a
/// moment, and a call that is killed then leaves the old file to put_back_stopped()
/// (move_files.hpp); one that gives no second names either is not written to. A process that is
/// killed half way takes nothing back: a file whose old text says what is still to be done belongs
/// last. Below `root`, if it is given, a file is reached by directories alone, also when a link
/// takes the place of one meanwhile, and one of version control's own is blocked
/// (closed_places.hpp).
ReplaceOutcome replace_files(std::span<const Replacement> files, const ReplaceFault& fault = {},
                             const std::filesystem::path& root = {});

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_TEXT_EDIT_HPP
