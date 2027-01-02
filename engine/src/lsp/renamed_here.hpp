// What the folder of a renamed symbol has, for the files of another one: where an import of theirs
// leads, and what a module here has by a name.
#ifndef ULSP_ENGINE_SRC_LSP_RENAMED_HERE_HPP
#define ULSP_ENGINE_SRC_LSP_RENAMED_HERE_HPP

#include "analysis/resolve/project_config.hpp"
#include "lsp/navigation.hpp"
#include "lsp/service.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// Whether a module is of a folder.
enum class Leads : std::uint8_t { away, perhaps, there };

/// What a module of it has by a name: `ours`, and `exported` where it says so at the declaration,
/// so that it is called otherwise there once that is.
enum class Has : std::uint8_t { untold, nothing, another, ours, exported };

/// A file of another folder, or an open document of it.
struct Importer {
    const Folder& folder;
    const indexer::IndexSnapshot& snap;
    std::string_view path;
    std::optional<std::uint32_t> file; // in `snap`
    const FileFacts& facts;
    std::function<ViewPtr()> view;
    std::function<bool(std::uint32_t ref)> open; // whether nothing explains it
};

/// The folder that has the symbols.
class Here {
public:
    Here(Service& service, const std::vector<Symbol>& symbols, const indexer::SnapshotPtr& own,
         std::stop_token stop);

    /// Whether a file with the words `words` may take all that a module here has, and hand it on
    /// without a word of what that is: `export * from '../shop/total'`. It writes the module's
    /// name.
    bool may_hand_on(std::string_view language, std::string_view words) const;

    /// Of module `spec`, as the file `importer` of `folder` writes it.
    Leads leads(const Folder& folder, std::string_view importer, std::string_view spec) const;

    /// Whether what `facts` are of is in the package of a symbol, or writes the folder's name for a
    /// crate: `shop::total()`. It needs no import.
    bool sees_it(const FileFacts& facts) const;

    /// What the module `spec`, which leads here, has by `name`.
    Has has(const Importer& from, std::string_view spec, std::string_view name) const;

private:
    /// The package of the file, and the namespaces that `def` stands in, or is: C# says those in
    /// the code, and a file may have several.
    static std::vector<std::string> packages_around(const FileFacts& facts, std::uint32_t def);

    Has script_has(const Folder& folder, std::string_view importer, std::string_view spec,
                   std::string_view name) const;

    /// Of Python's `shop.desk`: where it is a file of this folder at all it is one whose path ends
    /// so, or that the path from a root outside of it ends in.
    Has python_has(std::string_view spec, std::string_view name) const;

    /// Whether `name` is a definition of the file itself, and no import binds it, a star neither.
    static bool declares_alone(const FileFacts& facts, std::string_view name);

    static bool is_relative(std::string_view spec);

    static std::filesystem::path place_of(const Folder& folder, std::string_view importer,
                                          std::string_view spec);

    Service& service_;
    const Folders& folders_;
    const std::vector<Symbol>& symbols_;
    indexer::SnapshotPtr snap_;
    std::stop_token stop_;
    FolderPtr folder_;
    analysis::resolve::ProjectConfig packages_;
    std::set<std::string> names_;  // of the folder, of their files and of what is around those
    std::set<std::string> shared_; // the packages that they are of, of which others may be too
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAMED_HERE_HPP
