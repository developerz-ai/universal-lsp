// One CLI invocation's shared machinery: where the workspace and its cache
// are, the pool and log, opening the index, and printing an answer as text
// or as the `--json` envelope (engine/cli/answer.hpp).
#ifndef ULSP_ENGINE_CLI_SESSION_HPP
#define ULSP_ENGINE_CLI_SESSION_HPP

#include "cli/progress_line.hpp"
#include "engine/cli/cli.hpp"
#include "engine/index/workspace_index.hpp"
#include "engine/rpc/json.hpp"
#include "engine/session/demand.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::cli {

class Session {
public:
    /// Changed files a question takes in whatever it is about.
    static constexpr std::size_t taken_in_at_once = indexer::WorkspaceIndex::bulk_batch;

    /// The workspace is the operand the command table marks so, `--root`, or the one the
    /// current directory belongs to (cache/workspace_root.hpp).
    Session(const Parsed& parsed, const CliEnv& env);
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
    /// unless `rebuild`, uses `--base` when given. A base that is no index is a
    /// VerbFailure with Exit::usage: without it every file would be parsed.
    indexer::WorkspaceIndex& open_for_update(bool rebuild);

    /// Opens the index for query verbs and reconciles with the disk, after
    /// `build_after_an_update`: it stays as it was saved, and what changed since is pending.
    /// No usable checkpoint is a VerbFailure with Exit::unusable.
    indexer::WorkspaceIndex& open_for_query();

    /// The same for a question about the code as it is: takes in what changed on disk, for this
    /// answer, and writes nothing. Of more than `taken_in_at_once` files only those `asked` is
    /// about (session::select_seed); the others stay pending.
    indexer::WorkspaceIndex& open_for_question(const session::Demand& asked);

    /// What the command's operands ask about: paths, and words of a path or a text.
    session::Demand operands() const;

    /// Builds this version's index where an update left one of another version alone
    /// (cache::index_before_update), and says so on stderr: updates come by themselves, and
    /// must not send anybody to `ulsp init`. The other index stays: the sweep takes it
    /// (docs/engine/cache.md, "Hygiene"). While another process builds, waits for that.
    void build_after_an_update();

    /// `open_for_query` for what is about the index, not the code: it builds none.
    indexer::WorkspaceIndex& open_as_it_is();

    /// `open_as_it_is` without the answers: what the workspace says of itself
    /// (its status, what it leaves out), without decoding the index.
    indexer::WorkspaceIndex& open_for_status();

    /// The last checkpoint's answers without walking the disk: for a caller
    /// with a hard latency budget (the agent hook) that accepts "as of the
    /// last sync". Same failures as `open_for_query`.
    indexer::WorkspaceIndex& open_warm();

    /// The index checkpointed in `dir` (a `ulsp index snapshot`, another
    /// cache directory) for this root, read-only, answers loaded. An unusable
    /// one is a VerbFailure with Exit::usage: the command line named it.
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

    enum class Unseen : std::uint8_t {
        pending,      // files changed since the last sync
        but_left_out, // those, and what could not be read
        all,          // and source left out
    };

    /// What an answer from the snapshot attached last does not know of, a sentence each. None when
    /// the index has everything.
    std::vector<std::string> unseen(Unseen what = Unseen::all) const;

    /// Shows a person who watches how far a search for names is (NameScan::reading). Null when
    /// nobody does.
    std::function<void(std::size_t, std::size_t)> show_reading();

    /// Prints `answer` (text, or the envelope) and returns its exit code.
    Exit emit(const Answer& answer);

private:
    /// Throws VerbFailure for a directory no command indexes (cache::no_project_in).
    void require_project() const;
    indexer::IndexOptions options(bool load_cache);
    /// `options`, showing on a terminal how far the index is.
    indexer::IndexOptions options_to_build(bool load_cache);
    /// Opens the cached checkpoint, answers not decoded yet. No usable one
    /// is a VerbFailure with Exit::unusable.
    void open_checkpoint();
    /// Throws when the cache turned out unusable since it was opened.
    void require_loaded() const;

    const Parsed& parsed_;
    const CliEnv& env_;
    std::filesystem::path root_;
    /// What to say of `root_` when it is not where the command runs.
    std::string root_note_;
    std::filesystem::path cache_dir_;
    rpc::MutDoc doc_;
    rpc::MutVal data_;
    std::unique_ptr<core::BackgroundPool> pool_;
    std::unique_ptr<core::Logger> log_;
    std::shared_ptr<const analysis::parse::LanguageRegistry> languages_;
    /// Null unless a person watches. The index writes to it, so it outlives that.
    std::unique_ptr<ProgressLine> progress_;
    std::unique_ptr<indexer::WorkspaceIndex> index_;
    std::size_t pending_ = 0;
    std::string left_out_;   // render::left_out_note of the snapshot answered from
    std::string unreadable_; // render::unreadable_note of it
};

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_SESSION_HPP
