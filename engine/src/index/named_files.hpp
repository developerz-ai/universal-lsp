// Which files the import statements of a file name. Its edges say which files it imports, and not
// by which of its statements: `import * as a from './a/mod'` beside `import { f } from './b/mod'`
// has one to each, and both end in `mod`.
#ifndef ULSP_ENGINE_SRC_INDEX_NAMED_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_NAMED_FILES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// What the resolver reads as an ECMAScript module.
bool is_script(std::string_view language) noexcept;

/// `./load`, `pkg.load`, `a::load` names the file `load` or `load/index`.
bool spec_names(std::string_view spec, std::string_view path);

/// spec_names() of many files at once: a file may import thousands, and which of them each of its
/// statements names is asked of every one.
class CalledFiles {
public:
    void add(std::string_view path);

    /// Whether `spec` names one of them.
    bool named_by(std::string_view spec) const;

    bool empty() const noexcept { return files_ == 0; }

private:
    std::set<std::string, std::less<>> names_; // the last words of what an import calls them
    std::size_t files_ = 0;
};

/// Borrows the snapshot and `root`, the workspace's.
class NamedFiles {
public:
    NamedFiles(const IndexSnapshot& snap, std::uint32_t importer, const std::filesystem::path& root)
        : snap_(snap), importer_(importer), root_(root) {}

    /// Those that a statement names whose module is `spec`; `members`: what it takes of it, each of
    /// which may be a file as well (`from app import io`). Where the language has no rule here, of
    /// the files imported the ones called so, and of several those whose folders it says too: more
    /// than one of them it does not tell apart. None that another statement says more of, nor one
    /// in another folder than `crate::gen::till` says: that file is not indexed.
    std::vector<std::uint32_t> of(std::string_view spec,
                                  std::span<const std::string_view> members = {});

    /// The same by a rule of the language alone, had the index a file at `gone` as well, which is
    /// kNoIndex then: what the statement named before that went. nullopt: there is no rule here.
    std::optional<std::vector<std::uint32_t>>
    before(std::string_view spec, std::span<const std::string_view> members, std::string_view gone);

    /// What of() says where the language has no rule here, of a file of any: for who has no root to
    /// ask the paths of a project of.
    std::vector<std::uint32_t> called_like(std::string_view spec);

    /// Go: the directories that `spec` may say, of those that the file is proven to import. None
    /// where another statement says as much of one: nobody tells which of the two is not here.
    std::set<std::string_view> packages(std::string_view spec);

    /// All that the file imports.
    const std::vector<std::uint32_t>& all();

private:
    std::optional<std::uint32_t> source(std::string_view path) const;
    /// Those of all() that are called what `spec` says, each with how many words of its path that
    /// says.
    std::vector<std::pair<std::uint32_t, std::size_t>> called(std::string_view spec) const;
    void add_called(std::string_view spec, std::vector<std::uint32_t>& out);

    const IndexSnapshot& snap_;
    std::uint32_t importer_;
    const std::filesystem::path& root_;
    std::optional<std::vector<std::uint32_t>> all_;
    /// all(), by the last word of what an import may call each.
    std::map<std::string_view, std::vector<std::uint32_t>> by_word_;
    /// The most words of its path that any statement of the file says, by file; read with that.
    std::optional<std::map<std::uint32_t, std::size_t>> said_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAMED_FILES_HPP
