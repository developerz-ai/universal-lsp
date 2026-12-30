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

/// Whether an import of `language` names a file, so that a move of one is planned here.
bool imports_files(std::string_view language) noexcept;

/// What the plan reads. An editor has texts that no disk holds yet.
struct MoveSources {
    /// The facts of an indexed file, which outlive the plan.
    std::function<const analysis::extract::FileFacts&(std::uint32_t file)> facts;
    /// The text those are of; nullopt when it is not to be had: it changed since.
    std::function<std::optional<std::string>(std::uint32_t file)> text;
    /// The time is up; or what is left of it is not for mentions. Both may be empty.
    std::function<bool()> expired;
    std::function<bool()> enough_told;
};

struct MoveRequest {
    std::vector<PathMove> moves;
    /// The files that move and are not indexed, by where they are now: an import can name them.
    std::vector<std::string> beside;
    /// How many mentions to look for; none for 0.
    std::size_t mentions = 0;
};

/// An indexed file whose imports change.
struct ImportEdits {
    std::uint32_t file = 0;
    std::string text; // the one the edits are of
    std::vector<TextEdit> edits;
};

/// An import that the move breaks, and no edit mends for certain; `why` not.
struct OpenImport {
    std::uint32_t file = 0;
    std::uint32_t line = 0; // 1-based
    std::string code;
    std::string why;
};

/// A place that writes the path of what moves and is no import: `jest.mock("./till")`, a build
/// file's list, a page. Nothing is edited there, for what it is only its reader knows.
struct PathMention {
    std::string path;
    std::uint32_t line = 0; // 1-based
    std::string code;
};

/// Why a file cannot be moved by its imports alone, whatever they say.
struct MoveRefusal {
    std::string problem;
    std::string fix;
};

struct MovePlan {
    std::vector<ImportEdits> files; // by file
    std::vector<OpenImport> open;   // by file, then line
    /// Imports that name nothing now and what moves then: they were written ahead of it. `why` is
    /// empty, and nothing is to be done.
    std::vector<OpenImport> ahead;
    std::vector<PathMention> mentions;
    std::size_t more_mentions = 0;
    /// Files not searched for them when the time was up.
    std::size_t unsearched = 0;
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
