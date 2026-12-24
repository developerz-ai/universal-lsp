// What the index leaves out by ulsp's own judgement: directories by their name, files by
// a line of `.gitattributes`. Every front end shows it (`ulsp init`, `status`, `doctor`,
// MCP `status`), because "nothing calls this" is only true of what is indexed.
//
// Not here: what git ignores and does not track, and what `ulsp.toml` excludes. Those are
// the user's own words.
#ifndef ULSP_ENGINE_WORKSPACE_LEFT_OUT_HPP
#define ULSP_ENGINE_WORKSPACE_LEFT_OUT_HPP

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::workspace {

struct LeftOut {
    /// The directory ("web/vendor/", workspace-relative), or the `.gitattributes`
    /// pattern as it is written there ("*.pb.go").
    std::string path;
    /// Left out by `.gitattributes`; otherwise by its name.
    bool declared = false;
    /// Files git tracks in it. 0: a submodule, a directory git knows nothing of yet, or
    /// no repository.
    std::size_t tracked = 0;
    /// Of those, the ones in a language whose calls ulsp records.
    std::size_t source = 0;
    /// The `index.exclude` entry that brings it back.
    std::string bring_back;

    friend bool operator==(const LeftOut&, const LeftOut&) = default;
};

struct LeftOutReport {
    /// Most source files first, then by path.
    std::vector<LeftOut> rows;
    /// Why `.git/index` could not be read, so that names alone decided; "" when it was.
    std::string git_problem;

    std::size_t source() const noexcept;

    bool empty() const noexcept { return rows.empty() && git_problem.empty(); }

    friend bool operator==(const LeftOutReport&, const LeftOutReport&) = default;
};

/// Whether ulsp records calls in files of this name.
using IsSource = std::function<bool(std::string_view path)>;

/// "vendor/ (39 tracked files, 23 source)", "*.pb.go (.gitattributes; 4 tracked files, 4
/// source)", "extern/ (no file in it is tracked)".
std::string describe(const LeftOut& row);

/// The line under `[index]` in ulsp.toml that indexes it: `exclude = ["!/vendor/"]`.
std::string toml_line(const LeftOut& row);

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_LEFT_OUT_HPP
