// What moving a file or a directory does to the imports of a workspace, and the edits that keep
// each of them on the file it is on now: the plan behind the MCP tool `rename` of a path and the
// editor's `workspace/willRenameFiles`.
//
// Every import of every file is resolved twice by the resolver's own rules, among the files as
// they are and among them as they would be (analysis/resolve/import_files.hpp). One that would
// lead elsewhere is written anew, in the spelling it had, and each new spelling counts only if it
// leads to the moved file. The whole of an edited text is then read again as the index will read
// it: a plan has no edit that does not resolve. An import that no spelling keeps is told, not
// guessed at.
#ifndef ULSP_ENGINE_EDIT_MOVE_PLAN_HPP
#define ULSP_ENGINE_EDIT_MOVE_PLAN_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit {

/// A file or a directory and where it goes, workspace-relative as the index spells paths.
struct PathMove {
    std::string from;
    std::string to;
};

/// Where `path` is after `moves`.
std::string path_after(const std::vector<PathMove>& moves, std::string_view path);

/// What a type checker reads in place of `path` where it is there: `src/till.d.ts` for
/// `src/till.js`, `app/till.pyi` for `app/till.py`; empty: there is no such file for it. None for
/// `src/till.ts`: TypeScript takes that before a till.d.ts beside it, which is of something else.
std::string declarations_of(std::string_view path);

/// Whether an import of `language` names a file, so that a move of one is planned here.
bool imports_files(std::string_view language) noexcept;

/// Whether the place of a file of `language` says what it declares, a package or a module: a move
/// of one is refused, for no edit of an import follows it.
bool declares_by_place(std::string_view language) noexcept;

/// What the plan reads. An editor has texts that no disk holds yet.
struct MoveSources {
    /// The facts of an indexed file, which outlive the plan.
    std::function<const analysis::extract::FileFacts&(std::uint32_t file)> facts;
    /// The text those are of; nullopt when it is not to be had: it changed since.
    std::function<std::optional<std::string>(std::uint32_t file)> text;
    /// The time is up; or what is left of it is not for mentions. Both may be empty.
    std::function<bool()> expired;
    std::function<bool()> enough_told;
    /// Open text, if any, for a workspace-owned path without source facts.
    std::function<std::optional<std::string>(std::string_view)> open_text = {};
};

/// A text that an editor has open, of a file that the index has not: one that was never saved, or
/// that is ignored.
struct Draft {
    std::string path; // where it is, or would be
    const analysis::extract::FileFacts* facts = nullptr;
    std::string text;
};

struct MoveRequest {
    std::vector<PathMove> moves;
    /// The files that move and are not indexed, by where they are now: an import can name them.
    std::vector<std::string> beside;
    /// Whose imports follow too. In the plan each has the number behind the files of the snapshot.
    std::vector<Draft> drafts;
    /// How many mentions to look for; none for 0.
    std::size_t mentions = 0;
};

/// An indexed file whose imports change.
struct ImportEdits {
    std::uint32_t file = 0; // of the snapshot, or a draft
    std::string text;       // the one the edits are of
    std::vector<TextEdit> edits;
};

/// An import that the move breaks, and no edit mends for certain; `why` not.
struct OpenImport {
    std::uint32_t file = 0; // as of ImportEdits
    std::uint32_t line = 0; // 1-based
    std::string code;
    std::string why;
};

/// A place that writes the path of what moves and is no import: `jest.mock("./till")`, a build
/// file's list, a page. Nothing is edited there, for what it is only its reader knows.
struct PathMention {
    std::string path;
    std::uint32_t line = 0; // 1-based; 0: the path is a symbolic link, and `code` says where to
    std::string code;
};

/// Why a file cannot be moved by its imports alone, whatever they say.
struct MoveRefusal {
    std::string problem;
    std::string fix;
};

struct MovePlan {
    struct PathEdits {
        std::string path;            // workspace-relative, even if not indexed
        std::string text;            // exact preimage used by the planner
        std::vector<TextEdit> edits; // disjoint byte spans into text
    };

    std::vector<PathEdits> path_edits;
    std::vector<ImportEdits> files; // by file, and no two edits of one meet
    std::vector<OpenImport> open;   // by file, then line
    /// Imports that name nothing now and what moves then: they were written ahead of it. `why` is
    /// empty, and nothing is to be done.
    std::vector<OpenImport> ahead;
    /// Imports of one word that nothing here can place, and that what moves is called: a package's
    /// as often as not. `why` is empty.
    std::vector<OpenImport> may_be;
    /// The strings of the files that move which name something from the old place, and not from the
    /// new one.
    std::vector<PathMention> own;
    /// What becomes of the moved files by their new names, whatever imports them: a sentence each.
    std::vector<std::string> changes;
    std::vector<PathMention> mentions;
    std::size_t more_mentions = 0;
    /// What each of them has in it, but for a link and a path that is made at run time.
    std::string mention_word;
    /// Files that no index reads and that have its name in them, with the reason as `code`.
    std::vector<PathMention> not_read;
    /// Files not searched for them: the time was up, or their text was not to be had.
    std::size_t unsearched = 0;
    /// Not every directory was looked at for symbolic links to what moves, and for these: the
    /// directories that a write was staged in, of a call at work or of one that was stopped.
    bool links_unread = false;
    std::vector<std::string> stagings;
    /// Set: nothing else here means anything.
    std::optional<MoveRefusal> refusal;
    /// A file whose text was not to be had; the same.
    std::optional<std::uint32_t> drifted;
    /// Files not looked at when the time was up.
    std::size_t unread = 0;
};

MovePlan plan_move(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
                   const MoveRequest& request, const MoveSources& sources);

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_MOVE_PLAN_HPP
