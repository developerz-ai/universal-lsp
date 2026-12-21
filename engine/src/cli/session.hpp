// One CLI invocation's shared machinery: where the workspace and its cache
// are, the pool and log, opening the index, and printing an answer as text
// or as the `--json` envelope {status, summary, data, next}.
#ifndef ULSP_ENGINE_CLI_SESSION_HPP
#define ULSP_ENGINE_CLI_SESSION_HPP

#include "cli/args.hpp"
#include "engine/cli/cli.hpp"
#include "engine/index/workspace_index.hpp"
#include "engine/rpc/json.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::cli {

struct Answer {
    Exit exit = Exit::ok;
    std::string summary;
    /// Printed in text mode (summary is printed when this is empty).
    std::string text;
    /// Print `text` exactly, even when empty (one-path-per-line output for pipes).
    bool raw = false;
    /// Commands worth running next (the envelope's `next`).
    std::vector<std::string> next;
};

/// A verb's way of saying "stop here with this exit code".
class VerbFailure final : public core::Error {
public:
    VerbFailure(Exit exit, std::string problem, std::string fix)
        : core::Error(core::ErrorCode::config, "ulsp", std::move(problem), std::move(fix)),
          exit_(exit) {}

    Exit exit() const noexcept { return exit_; }

private:
    Exit exit_;
};

class Session {
public:
    /// `root_operand`: which positional names the workspace (nullopt: `--root`
    /// or the current directory).
    Session(const Parsed& parsed, const CliEnv& env, std::optional<std::size_t> root_operand);
    ~Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    const Parsed& args() const noexcept { return parsed_; }

    const CliEnv& env() const noexcept { return env_; }

    const std::filesystem::path& root() const noexcept { return root_; }

    std::string workspace_path(std::filesystem::path path) const;

    /// Existing parent resolved through the filesystem, with the filename retained.
    std::optional<std::string> workspace_source_path(std::filesystem::path path) const;

    const std::filesystem::path& cache_dir() const noexcept { return cache_dir_; }

    bool json() const noexcept { return parsed_.has("--json"); }

    rpc::MutDoc& doc() noexcept { return doc_; }

    rpc::MutVal data() const noexcept { return data_; }

    core::BackgroundPool& pool() noexcept { return *pool_; }

    /// The workspace's languages: the official ones and what its ulsp.lock
    /// installs, loaded on first use (session::load_workspace_languages). Throws
    /// when an installed plugin does not load, naming the fix.
    const std::shared_ptr<const analysis::parse::LanguageRegistry>& languages();

    /// Opens the index for writing verbs (init/sync/index): loads the cache
    /// unless `rebuild`, uses `--base` when given.
    indexer::WorkspaceIndex& open_for_update(bool rebuild);

    /// Opens the index for query verbs and reconciles with the disk. No
    /// usable checkpoint is a VerbFailure with Exit::unusable.
    indexer::WorkspaceIndex& open_for_query();

    /// The last checkpoint's answers without walking the disk: for a caller
    /// with a hard latency budget (the agent hook) that accepts "as of the
    /// last sync". Same failures as `open_for_query`.
    indexer::WorkspaceIndex& open_warm();

    /// The index checkpointed in `dir` (a `ulsp index snapshot`, another
    /// cache directory) for this root, read-only, answers loaded. An unusable
    /// one is a VerbFailure with Exit::unusable.
    std::unique_ptr<indexer::WorkspaceIndex> open_baseline(const std::filesystem::path& dir);

    /// A file's bytes (relative to the cwd), or stdin for "-". An unreadable
    /// file is a VerbFailure with Exit::usage.
    std::string read_input(const std::string& path) const;

    /// A gate (a lint verdict, a rewrite of every match) must see every file:
    /// one changed on disk since the last sync would be missed silently, so a
    /// snapshot with pending files throws VerbFailure (Exit::unusable).
    static void require_fresh(const indexer::IndexSnapshot& snap);

    /// `data.index`: epoch, pending files, the cache directory; with
    /// `counts`, the files and symbols the snapshot holds; with `stats`,
    /// also edges and, overall and per language, files, symbols, parse
    /// errors, unparsed and failed files (index_stats.hpp).
    void attach_index(const indexer::IndexSnapshot& snap, bool counts = true, bool stats = false);

    /// Prints `answer` (text, or the envelope) and returns its exit code.
    Exit emit(const Answer& answer);

private:
    indexer::IndexOptions options(bool load_cache);
    /// Opens the cached checkpoint, answers not decoded yet. No usable one
    /// is a VerbFailure with Exit::unusable.
    void open_checkpoint();

    const Parsed& parsed_;
    const CliEnv& env_;
    std::filesystem::path root_;
    std::filesystem::path cache_dir_;
    rpc::MutDoc doc_;
    rpc::MutVal data_;
    std::unique_ptr<core::BackgroundPool> pool_;
    std::unique_ptr<core::Logger> log_;
    std::shared_ptr<const analysis::parse::LanguageRegistry> languages_;
    std::unique_ptr<indexer::WorkspaceIndex> index_;
    std::size_t pending_ = 0;
};

/// Status strings of the envelope, by exit code.
std::string_view status_name(Exit exit) noexcept;

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_SESSION_HPP
