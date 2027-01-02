// Whether an import or a receiver can name anything in this workspace. The
// resolver calls an import external when it found no file for it; that is no
// proof (a source root it does not know, a crate of the same repository). A
// spec is outside for certain when nothing in the workspace is called what it
// starts with: no file, directory, package, module path or symbol.
#ifndef ULSP_ENGINE_SRC_INDEX_WORKSPACE_WORDS_HPP
#define ULSP_ENGINE_SRC_INDEX_WORKSPACE_WORDS_HPP

#include "engine/core/once.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

struct HandedAlias;
struct PathWords;

/// The languages whose files can spell each other's names, by the name of the
/// group: wider than Language::family, which is what the resolver binds across.
/// A Vue template or an ERB view uses what it cannot resolve.
std::string_view speech(std::string_view language) noexcept;

/// Whether `text` has `name` as a value by itself, outside `statements`: nothing is read of it
/// there, and it is no member (module_values.cpp). `language`: what the text is written in, where
/// that is Python a line ends a statement and a key is a value.
bool has_value(std::string_view text, std::string_view name,
               const std::vector<analysis::extract::Range>& statements,
               std::string_view language = {});

class WorkspaceWords {
public:
    /// The words of the files `language` shares names with.
    WorkspaceWords(const IndexSnapshot& snap, std::filesystem::path root, std::string_view language)
        : snap_(snap), root_(std::move(root)), speech_(speech(language)) {}

    /// `spec` as a file of `language` writes it: `os.path`, `@scope/pkg/x`,
    /// `std::fmt`, `App\Models\User`. False when it may be the workspace's. From any thread.
    bool outside(std::string_view spec, std::string_view language);

    /// The same of `name`, which code of `language` begins with and nothing there imports or
    /// declares: `Vec` is no file vec.rs, for its case is part of a name. An import may be written
    /// in another one than the file has. `starred`: an import there may bring names that it does
    /// not say, by which alone a module of Python has one. From any thread.
    bool outside_name(std::string_view name, std::string_view language, bool starred = true);

    /// Python: whether module `spec`, which the file at `path` imports, whose facts those are, is
    /// one that a package here has not, by which it is none of outside(): it was moved, and who
    /// imports it not yet. From any thread.
    bool lacks(std::string_view path, const analysis::extract::FileFacts& facts,
               std::string_view spec);

    /// Whether a file that imports file `file` as a whole hands that module on as a value,
    /// `{ ...till }` or `run(till)`: what it has is then a member of whatever took it. By the text
    /// of those files, comments too (module_values.cpp). From any thread.
    bool hands_on(std::uint32_t file);
    /// Whether file `importer` is one that does, whose text `text` is with what `facts` say of it:
    /// the one that was indexed, or a later one.
    bool handed_on_by(std::uint32_t importer, const analysis::extract::FileFacts& facts,
                      std::string_view text, std::uint32_t file) const;

    /// handed_aliases() (elixir_files.hpp) of the workspace. From any thread.
    const std::vector<HandedAlias>& aliases_handed();

    /// related_types() (name_subject.hpp), looked up once: of a name that hundreds of types have it
    /// goes through them all, and each of their members asks. From any thread.
    bool related(std::string_view a, std::string_view b);

    const std::filesystem::path& root() const noexcept { return root_; }

private:
    const PathWords& paths();
    /// Whether a file or a folder may give `name` (letters) to who begins with it.
    bool given_by_a_path(std::string_view name, std::string_view language, bool starred);
    /// What the files are called, normalized, of which the index has no definitions.
    const std::set<std::string, std::less<>>& unread();
    /// A package, module or type of the workspace is called `word` (normalized).
    bool scope_named(std::string_view word) const;
    /// Something in the workspace may be called `parts` (normalized).
    bool inside(const std::vector<std::string>& parts) const;

    const IndexSnapshot& snap_;
    std::filesystem::path root_;
    std::string_view speech_;
    core::Once read_;
    const PathWords* paths_ = nullptr; // the snapshot's
    core::Once unread_read_;
    std::set<std::string, std::less<>> unread_;
    std::mutex handed_mutex_;
    std::map<std::uint32_t, bool> handed_on_; // by file
    std::mutex related_mutex_;
    std::map<std::pair<std::string, std::string>, bool> related_;
    core::Once aliases_read_;
    std::shared_ptr<const std::vector<HandedAlias>> aliases_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_WORKSPACE_WORDS_HPP
