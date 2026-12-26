// Whether an import or a receiver can name anything in this workspace. The
// resolver calls an import external when it found no file for it; that is no
// proof (a source root it does not know, a crate of the same repository). A
// spec is outside for certain when nothing in the workspace is called what it
// starts with: no file, directory, package, module path or symbol.
#ifndef ULSP_ENGINE_SRC_INDEX_WORKSPACE_WORDS_HPP
#define ULSP_ENGINE_SRC_INDEX_WORKSPACE_WORDS_HPP

#include "engine/core/once.hpp"
#include "engine/index/index_snapshot.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace ulsp::indexer {

/// The languages whose files can spell each other's names, by the name of the
/// group: wider than Language::family, which is what the resolver binds across.
/// A Vue template or an ERB view uses what it cannot resolve.
std::string_view speech(std::string_view language) noexcept;

class WorkspaceWords {
public:
    /// The words of the files `language` shares names with.
    WorkspaceWords(const IndexSnapshot& snap, std::filesystem::path root, std::string_view language)
        : snap_(snap), root_(std::move(root)), speech_(speech(language)) {}

    /// `spec` as a file of `language` writes it: `os.path`, `@scope/pkg/x`,
    /// `std::fmt`, `App\Models\User`. False when it may be the workspace's. From any thread.
    bool outside(std::string_view spec, std::string_view language);

    const std::filesystem::path& root() const noexcept { return root_; }

private:
    /// Reads the paths and the config documents, once.
    void read();
    void read_config(const FileRecord& record);
    /// A package, module or type of the workspace is called `word` (normalized).
    bool scope_named(std::string_view word) const;
    /// Something in the workspace may be called `parts` (normalized).
    bool inside(const std::vector<std::string>& parts) const;

    const IndexSnapshot& snap_;
    std::filesystem::path root_;
    std::string_view speech_;
    core::Once read_;
    std::unordered_set<std::string> stems_;
    std::unordered_set<std::string> dirs_;
    std::unordered_set<std::string> pairs_; // `a/b`: b directly in the directory a
    /// Names config documents give: npm packages, tsconfig aliases, crates.
    std::unordered_set<std::string> declared_;
    std::vector<std::string> go_modules_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_WORKSPACE_WORDS_HPP
