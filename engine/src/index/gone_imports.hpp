// What the import statements of any file bring of a definition that is gone (index/gone_uses.hpp),
// by itself or through files that hand it on. The index has no edge to it any more.
#ifndef ULSP_ENGINE_SRC_INDEX_GONE_IMPORTS_HPP
#define ULSP_ENGINE_SRC_INDEX_GONE_IMPORTS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/index/index_snapshot.hpp"
#include "index/gone_uses.hpp"
#include "index/named_files.hpp"
#include "index/workspace_words.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string_view>

namespace ulsp::indexer {

/// Over all the files asked about. Borrows the snapshot and `root`, the workspace's.
class Brought {
public:
    Brought(const IndexSnapshot& snap, const std::filesystem::path& root)
        : snap_(snap), root_(root) {}

    /// Whether nothing of this workspace is called `spec` in a file of `language`.
    bool outside(std::string_view language, std::string_view spec);

    /// Whether statement `import` of `file` may bring `name`, or the module that had it.
    bool by(std::uint32_t file, std::uint32_t import, const GoneName& name);

private:
    bool names_file(std::uint32_t file, const analysis::extract::FileFacts& facts,
                    std::uint32_t import, const GoneName& name);
    bool hands_on(std::uint32_t file, const GoneName& name);
    bool defines(std::uint32_t file, std::string_view name) const;

    NamedFiles& named(std::uint32_t file) {
        return named_.try_emplace(file, snap_, file, root_).first->second;
    }

    const IndexSnapshot& snap_;
    const std::filesystem::path& root_;
    std::map<std::uint32_t, NamedFiles> named_;
    std::map<std::string_view, std::unique_ptr<WorkspaceWords>> words_; // by speech
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_GONE_IMPORTS_HPP
