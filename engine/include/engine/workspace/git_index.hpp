// What git tracks, read from `.git/index` — no `git` process (ADR 0003, 0031).
//
// A directory's name is a guess about what it holds; this list is a fact, and it
// decides what is left out of the index (workspace/config.hpp, `Config::verdict`).
//
// Read: index formats 2, 3 and 4, SHA-1 and SHA-256 repositories, a split index
// (`core.splitIndex`: a small index over a shared one), a sparse index, and a linked
// worktree's own index. Refused by name: any other format, and an extension git marks
// as required that is none of those.
//
// The file comes from the repository being indexed. Every offset and count in it is
// checked before use, what does not fit is an error, and no path in it is ever opened:
// paths are only compared with the ones the walk found.
#ifndef ULSP_ENGINE_WORKSPACE_GIT_INDEX_HPP
#define ULSP_ENGINE_WORKSPACE_GIT_INDEX_HPP

#include "engine/workspace/worktree.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::workspace {

/// The tracked paths, git-root-relative ("src/a.c"), in git's order (bytewise).
/// Files only: a submodule is one entry of its own kind, another repository's root.
/// What a sparse checkout left off the disk is not in it.
class TrackedFiles {
public:
    /// Positions of paths, for `path`.
    struct Range {
        std::size_t begin = 0;
        std::size_t end = 0;

        std::size_t size() const noexcept { return end - begin; }

        bool empty() const noexcept { return begin == end; }
    };

    std::size_t size() const noexcept { return files_.size(); }

    std::string_view path(std::size_t at) const { return files_.at(at); }

    bool contains(std::string_view path) const { return files_.contains(path); }

    /// The files in the directory `dir` ("src/deps", no trailing '/') and below it.
    Range under(std::string_view dir) const;

    /// `path` is a submodule's root: a dependency by git's own account.
    bool submodule(std::string_view path) const { return submodules_.contains(path); }

    bool same_submodules(const TrackedFiles& other) const {
        return submodules_ == other.submodules_;
    }

private:
    friend class GitIndexBuilder;

    /// Sorted paths in one block of text: a repository has tens of thousands.
    class Paths {
    public:
        std::size_t size() const noexcept { return ends_.size(); }

        std::string_view at(std::size_t i) const {
            const std::size_t begin = i == 0 ? 0 : ends_.at(i - 1);
            return std::string_view(text_).substr(begin, ends_.at(i) - begin);
        }

        /// The first position whose path is not below `path`.
        std::size_t lower_bound(std::string_view path) const;

        bool contains(std::string_view path) const {
            const std::size_t i = lower_bound(path);
            return i < size() && at(i) == path;
        }

        void add(std::string_view path);

        void shrink_to_fit() {
            text_.shrink_to_fit();
            ends_.shrink_to_fit();
        }

        friend bool operator==(const Paths&, const Paths&) = default;

    private:
        std::string text_;
        std::vector<std::uint32_t> ends_;
    };

    Paths files_;
    Paths submodules_;
};

/// `extensions.objectFormat`: how long an object id is in the index.
enum class ObjectFormat : std::uint8_t { sha1 = 20, sha256 = 32 };

/// The bytes of the shared index file a split index names by its id (hex).
using SharedIndex = std::function<std::string_view(const std::string& id)>;

/// The paths of one index file. Throws `IntegrityError` saying what is wrong with it.
/// `shared` is asked at most once, for a split index; without one that is an error.
TrackedFiles parse_git_index(std::string_view index, ObjectFormat format,
                             const SharedIndex& shared = {});

/// The index file of a work tree: its own, for a linked worktree.
std::filesystem::path git_index_path(const GitLayout& layout);

/// Reads that file. A repository without one, where nothing was ever added, tracks
/// nothing. Throws a `core::Error` for one that cannot be read or made sense of.
TrackedFiles read_git_index(const GitLayout& layout);

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_GIT_INDEX_HPP
