// Cross-file resolution (Tier 4, slice 10): FileFacts of every workspace file
// in, per-file edge lists out. File-incremental: upsert/remove mark exactly the
// files a change can affect dirty — the file itself, files that consulted a
// name whose definitions changed (reverse_names), files whose imports mention
// the stem of a file that came or went — and resolve() re-resolves only those.
//
// Not thread-safe: owned by the workspace Strand like every shared index.
#ifndef ULSP_ANALYSIS_RESOLVE_RESOLVER_HPP
#define ULSP_ANALYSIS_RESOLVE_RESOLVER_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "engine/core/error.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {

struct Workspace;

class Resolver {
public:
    /// `root`: the workspace's absolute path (compile_commands.json is full
    /// of absolute paths); may be empty when no such file is used.
    explicit Resolver(std::string root = {});
    ~Resolver();
    Resolver(const Resolver&) = delete;
    Resolver& operator=(const Resolver&) = delete;
    Resolver(Resolver&&) = delete;
    Resolver& operator=(Resolver&&) = delete;

    /// tsconfig.json, package.json, go.mod, compile_commands.json, read as
    /// data. Every file re-resolves on the next resolve(). A document that
    /// does not parse fails with ConfigError and is dropped.
    core::Result<bool> set_config(std::string_view path, std::string_view content);
    void remove_config(std::string_view path);
    static bool is_config(std::string_view path) noexcept;

    /// Adds or replaces a file's facts. `path` is workspace-relative.
    FileId upsert(std::string_view path, extract::FileFacts facts);
    /// Throws InvariantError for a path never upserted.
    void remove(std::string_view path);
    /// Forces `file` to re-resolve (its edges were cut by a removal elsewhere).
    void mark_dirty(FileId file);

    using EdgeSink = std::function<void(FileId, std::span<const ResolvedEdge>)>;
    /// Re-resolves every dirty file, in FileId order, handing each its full
    /// edge list. Edges point at (file, def) of the current facts.
    void resolve(const EdgeSink& sink);

    /// Cumulative counters plus the current unresolved totals.
    ResolveStats stats() const;

    std::optional<FileId> find(std::string_view path) const;
    std::string_view path(FileId file) const;
    bool live(FileId file) const noexcept;
    /// One past the largest FileId issued.
    FileId file_end() const noexcept;
    /// Throws InvariantError for a dead file.
    const extract::FileFacts& facts(FileId file) const;
    std::span<const ResolvedEdge> edges(FileId file) const;

private:
    void resolve_file(FileId file);

    std::unique_ptr<Workspace> ws_;
    std::uint64_t files_resolved_ = 0;
    bool all_dirty_ = false;
    std::vector<FileId> dirty_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_RESOLVER_HPP
