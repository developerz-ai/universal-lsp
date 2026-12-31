// Which files a question is about when its caller names them by path: the operands of
// `ulsp sg` and `ulsp map`, `structural_search {paths}`, `search {path}`, `map {focus}` and
// the `paths` of a lint rule. One reading of a path for them all.
#ifndef ULSP_ENGINE_INDEX_PATH_SCOPE_HPP
#define ULSP_ENGINE_INDEX_PATH_SCOPE_HPP

#include "engine/core/error.hpp"
#include "engine/index/index_snapshot.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// A path the caller gave that lies outside the workspace, or where nothing is indexed.
class PathScopeError final : public core::Error {
public:
    PathScopeError(std::string problem, std::string fix)
        : core::Error(core::ErrorCode::config, "path scope", std::move(problem), std::move(fix)) {}
};

/// `given`, relative to `root` or absolute, as the index spells paths: `./src/` is `src`,
/// and `.` is "", the root. Nullopt: it lies outside `root`, or no file is asked for so.
std::optional<std::string> path_below(const std::filesystem::path& root, std::string_view given);

/// Why path_below() has nothing for `given`, to go behind it in an answer: it "lies outside the
/// workspace"; it has a control character, and behind a zero byte the disk reads no further, so
/// what is done would be done to another file than the answer says; or, on Windows, a sign or an
/// end that makes it one more name of another file: `a.ts:b`, `a.ts.`.
std::string_view why_not_below(std::string_view given);

/// Whether `path` is `scope` or lies in that directory: `src/a.py` is in `src`, not in `sr`.
bool is_within(std::string_view path, std::string_view scope);

/// Whether `snap` has a file there.
bool has_files(const IndexSnapshot& snap, std::string_view scope);

/// The files and directories a caller named.
class PathScope {
public:
    /// None named: every file. Throws PathScopeError for one outside `root`.
    PathScope(const std::filesystem::path& root, const std::vector<std::string>& paths);

    bool covers(std::string_view path) const;

    /// Throws PathScopeError when `snap` has no file at one of them: "0 matches" there
    /// would read as "the code has none".
    void require_files(const IndexSnapshot& snap) const;

    /// As `path_below` spells them.
    const std::vector<std::string>& paths() const noexcept { return paths_; }

private:
    std::vector<std::string> paths_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_PATH_SCOPE_HPP
