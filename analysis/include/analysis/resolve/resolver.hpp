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
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/time_limit.hpp"
#include "analysis/resolve/facts_source.hpp"
#include "analysis/resolve/saved.hpp"
#include "analysis/resolve/types.hpp"
#include "engine/core/error.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;

class Resolver {
public:
    /// `languages`: the workspace's, whose plugins' rules and import resolvers
    /// a file of their language is resolved with; it outlives the resolver.
    /// `root`: the workspace's absolute path (compile_commands.json is full
    /// of absolute paths); may be empty when no such file is used.
    explicit Resolver(const parse::LanguageRegistry& languages, std::string root = {});
    ~Resolver();
    Resolver(const Resolver&) = delete;
    Resolver& operator=(const Resolver&) = delete;
    Resolver(Resolver&&) = delete;
    Resolver& operator=(Resolver&&) = delete;

    /// tsconfig.json, package.json, go.mod, go.work, compile_commands.json, composer.json,
    /// Rust's Cargo.toml, and C#'s .csproj, Directory.Build.props and .targets, read as data.
    /// Every file re-resolves on the next resolve(), unless nothing changed that is read of the
    /// document (false; C#'s always count as changed). A document that does not parse fails with
    /// ConfigError and is dropped, but for C#'s and Rust's: one is kept as a document of unknown
    /// content, whose projects compile any file perhaps and whose packages name no crate
    /// for certain, since dropping it would answer as if it did not exist.
    core::Result<bool> set_config(std::string_view path, std::string_view content);
    void remove_config(std::string_view path);
    static bool is_config(std::string_view path) noexcept;

    /// Adds or replaces a file's facts. `path` is workspace-relative. The
    /// facts are shared, not copied: the caller's record stays their one owner.
    /// Only their surface is held; the full facts are read while the file resolves.
    FileId upsert(std::string_view path, std::shared_ptr<const FactsSource> facts);

    /// Warm start: has every file of `saved` under the id it has there, with nothing to
    /// resolve: it answers as the workspace did that was saved. Before anything else but
    /// restore_config(). A file is read when a change comes by it.
    void attach(std::shared_ptr<const Saved> saved);
    /// set_config without re-resolving every file (warm start).
    core::Result<bool> restore_config(std::string_view path, std::string_view content);
    /// What a cache saves of the file. Throws InvariantError for a dead file.
    FileResolution resolution(FileId file) const;
    /// resolution() is still what Saved::resolution has of `file`.
    bool as_saved(FileId file) const;
    /// Throws InvariantError for a path never upserted.
    void remove(std::string_view path);
    /// What the readers stored names `file`'s definitions by row: the next resolve() gives
    /// them the new rows. No answer changes, so nothing resolves again for it.
    void move_rows(FileId file, MovedRows moved);
    /// Forces `file` to re-resolve (its edges were cut by a removal elsewhere).
    void mark_dirty(FileId file);

    using EdgeSink = std::function<void(FileId, std::span<const ResolvedEdge>)>;
    /// Re-resolves every dirty file, in FileId order, handing each its full
    /// edge list. Edges point at (file, def) of the current facts. A file's imports may take
    /// `per_file` of processor time, and then its references: thousands of definitions of
    /// one name, each used thousands of times, are millions of pairs, and the files after it
    /// wait. Through imports not all read by then, none of its references is looked up.
    void resolve(const EdgeSink& sink, std::chrono::milliseconds per_file = parse::kMaxFileTime);

    /// The files the last resolve() stopped at that limit. The references it did not reach
    /// have no edge and count as over the cap (ResolveStats::over_cap).
    std::span<const FileId> cut_short() const noexcept { return cut_short_; }

    /// Files (re-)resolved so far: the incremental-cost counter, O(1).
    std::uint64_t files_resolved() const noexcept { return files_resolved_; }

    /// Cumulative counters plus the current unresolved totals (O(files)).
    ResolveStats stats() const;

    std::optional<FileId> find(std::string_view path) const;
    std::string_view path(FileId file) const;
    bool live(FileId file) const noexcept;
    /// One past the largest FileId issued.
    FileId file_end() const noexcept;
    /// The file's surface (FactsSource): `refs` and `literals` may be empty.
    /// Throws InvariantError for a dead file.
    const extract::FileFacts& surface(FileId file) const;
    std::vector<ResolvedEdge> edges(FileId file) const;
    std::span<const KeywordTarget> keyword_targets(FileId file) const;
    /// By reference: every one of a name in a scope where they do not all mean the same. Of any
    /// other the edges of the scope say it.
    std::span<const ProvenRef> proven_refs(FileId file) const;
    /// The references of Python that are certain as a type checker is: another file writes the
    /// attribute they go through, on an object that nobody tells the class of. An answer goes by
    /// their edges; who writes a name anew asks.
    std::span<const std::uint32_t> trusted_refs(FileId file) const;

private:
    /// Else a file that comes is no news to any: of a first index all resolve as it is.
    bool anybody_asked() const noexcept;
    /// A file's imports, resolved and indexed; returns their spec stems. Past `limit` the
    /// file is one of cut_short_.
    std::vector<std::string> resolve_imports(FileId file, std::chrono::milliseconds limit);
    void resolve_file(FileId file, std::vector<std::string> stems, std::chrono::milliseconds limit);

    /// Takes in what `file` sets for the autoloader (null: it is gone), and marks dirty what
    /// finds another constant by that.
    void read_autoload_settings(FileId file, const extract::FileFacts* facts);
    /// `path` is new or gone.
    void check_autoload_marker(std::string_view path);
    void mark_autoloading_dirty();
    /// Gives whoever uses a definition that moved its new row, once for all of moved_: but for
    /// the `dirty`, sorted, whose edges are told anew.
    void follow_moves(std::span<const FileId> dirty);

    std::unique_ptr<Workspace> ws_;
    std::uint64_t files_resolved_ = 0;
    bool all_dirty_ = false;
    bool autoload_moved_ = false; // every file of the language that has it resolves again
    std::vector<FileId> dirty_;
    /// Since the last resolve(), in their order.
    std::vector<std::pair<FileId, MovedRows>> moved_;
    /// The paths of the files that are new or gone since the last resolve().
    std::vector<std::string> came_or_went_;
    std::vector<FileId> cut_short_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_RESOLVER_HPP
