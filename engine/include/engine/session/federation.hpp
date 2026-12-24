// Multi-repo federation (ADR 0015): workspaces stay separate graphs; a query
// may cross them by package name. A workspace publishes the package its root
// manifest names; another workspace's import whose spec is that package (or a
// path under it) is a moniker `<package>#<name>` pointing into it. A
// federated walk joins per-workspace answers on monikers — there is no merged
// graph.
#ifndef ULSP_ENGINE_SESSION_FEDERATION_HPP
#define ULSP_ENGINE_SESSION_FEDERATION_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/session/workspace_registry.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::session {

/// The package `root` publishes, from the first manifest found: package.json
/// `name`, go.mod `module`, Cargo.toml `[package] name`, pyproject.toml
/// `[project] name`. Nullopt when none names one.
std::optional<std::string> package_name(const std::filesystem::path& root);

/// `<package>#<name>`: how one workspace names another's symbol.
std::string moniker(std::string_view package, std::string_view name);

/// Whether import `spec` refers to `package`: the package itself or a path
/// under it (`pkg/sub`, `pkg.sub`, `pkg::sub`; Cargo's `-` read as `_`).
bool imports_package(std::string_view spec, std::string_view package);

/// One use, in an importing workspace, of a symbol another workspace exports.
struct FederatedUse {
    std::string path;
    std::uint32_t line = 0; // 1-based
    std::string spec;       // the import that brought it in
};

/// Lines of files in `importer` that import `package` and bind or reference
/// `name` (its last segment), sorted by path then line. `limit` caps the result.
std::vector<FederatedUse> uses_of(const indexer::IndexSnapshot& importer, std::string_view package,
                                  std::string_view name, std::size_t limit);

/// `symbol {federated: true}`: the uses of `name` (defined in `own`) in every
/// other loaded workspace of `registry` that imports `own`'s package.
struct FederatedAnswer {
    std::string text;
    /// False: a workspace did not answer in time, and `text` says so.
    bool complete = true;
};

/// `left`: how long the answer may still take, asked before each workspace, for they
/// share one deadline however many there are.
FederatedAnswer federated_uses(const WorkspaceRegistry& registry, const WorkspaceHost& own,
                               const std::string& name, const std::stop_token& stop,
                               const std::function<std::chrono::milliseconds()>& left);

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_FEDERATION_HPP
