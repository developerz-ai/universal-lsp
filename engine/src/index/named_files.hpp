// Which files the import statements of a file name. Its edges say which files it imports, and not
// by which of its statements: `import * as a from './a/mod'` beside `import { f } from './b/mod'`
// has one to each, and both end in `mod`.
#ifndef ULSP_ENGINE_SRC_INDEX_NAMED_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_NAMED_FILES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// `./load`, `pkg.load`, `a::load` names the file `load` or `load/index`.
bool spec_names(std::string_view spec, std::string_view path);

/// Borrows the snapshot and `root`, the workspace's.
class NamedFiles {
public:
    NamedFiles(const IndexSnapshot& snap, std::uint32_t importer, const std::filesystem::path& root)
        : snap_(snap), importer_(importer), root_(root) {}

    /// Those that a statement names whose module is `spec`; `members`: what it takes of it, each of
    /// which may be a file as well (`from app import io`). Where the language has no rule here, of
    /// the files imported the ones called so, and of several those whose folders it says too: more
    /// than one of them it does not tell apart.
    std::vector<std::uint32_t> of(std::string_view spec,
                                  std::span<const std::string_view> members = {});

    /// Whether the index is known to have nothing of module `spec`, no file and no `declare
    /// module`: what it hands on is not told, `./gen/till` that git ignores as little as a library.
    bool unseen(std::string_view spec);

    /// All that the file imports.
    const std::vector<std::uint32_t>& all();

private:
    std::optional<std::uint32_t> source(std::string_view path) const;
    void add_called(std::string_view spec, std::vector<std::uint32_t>& out);

    const IndexSnapshot& snap_;
    std::uint32_t importer_;
    const std::filesystem::path& root_;
    std::optional<std::vector<std::uint32_t>> all_;
    /// all(), by the last word of what an import may call each.
    std::optional<std::map<std::string_view, std::vector<std::uint32_t>>> called_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAMED_FILES_HPP
