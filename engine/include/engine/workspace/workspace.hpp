// One workspace's file state, kept true to the disk without any protocol
// signal — an agent writing files sends no `didChange`, and that is the
// default case (docs/engine/filesystem-changes.md, path 2):
//
//   watcher ──▶ debounce ──▶ coalesce ──▶ stat / hash diff ──▶ FileTable + epoch
//
// Opening walks and hashes everything (in parallel on the background pool),
// watching each non-ignored directory just before it is listed. `pump` moves events through the
// pipeline; `settle` is the deterministic "my writes are in" barrier.
//
// Driven by ONE owner thread (the daemon loop, a CLI verb, a test) that calls
// `pump`, `settle` and the accessors; the pool does the parallel parts.
// `pump`/`settle`/the constructor block that thread, so it must not be a
// worker of `pool`.
#ifndef ULSP_ENGINE_WORKSPACE_WORKSPACE_HPP
#define ULSP_ENGINE_WORKSPACE_WORKSPACE_HPP

#include "engine/core/cancel.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/watch/debounce.hpp"
#include "engine/watch/watcher.hpp"
#include "engine/workspace/config.hpp"
#include "engine/workspace/file_table.hpp"
#include "engine/workspace/followed_config.hpp"
#include "engine/workspace/git_index.hpp"
#include "engine/workspace/gitignore.hpp"
#include "engine/workspace/left_out.hpp"
#include "engine/workspace/settle.hpp"
#include "engine/workspace/walker.hpp"
#include "engine/workspace/worktree.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::workspace {

/// Why a file that is not ignored is not in the table either.
enum class SkipKind : std::uint8_t {
    too_large, // over `max_index_bytes`
    binary,    // `looks_binary`
};

struct SkippedFile {
    FileStat stat; // as last seen: an unchanged binary is not read again
    SkipKind kind = SkipKind::too_large;
    /// Wall time taken before the stat above, as FileTable keeps it: what that
    /// stat `proves` rests on it.
    std::int64_t verified_ns = 0;
};

/// "5.2 MiB is over the 4 MiB index limit" / "binary (a NUL byte in its first 8000 bytes)".
std::string skip_reason(const SkippedFile& file);

struct WorkspaceStatus {
    enum class Watch : std::uint8_t { ok, degraded };

    /// Events were lost at least once (rescanned; this stays), or some directories have
    /// no watch while the watch limit is hit (rescanned periodically). Never silent.
    Watch watch = Watch::ok;
    std::string degraded_reason;
    std::uint64_t overflows = 0;    // lost-event rescans
    std::uint64_t full_rescans = 0; // including the initial walk
    bool watch_limit_reached = false;
    std::size_t symlinks_skipped = 0;  // in the last full walk
    std::size_t skipped_too_large = 0; // `Workspace::skipped()` by kind
    std::size_t skipped_binary = 0;
    /// Unreadable directories and files, each once and while it is so, most recent last, capped.
    std::vector<WalkProblem> problems;
    /// `ulsp.toml` was edited since and is broken: the settings from before hold.
    std::optional<FollowedConfig::Refusal> config_refused;
};

class Workspace {
public:
    /// How often the directories without a watch are looked at while there are any.
    static constexpr std::chrono::seconds degraded_rescan_interval{30};
    static constexpr std::size_t max_problems = 256;
    /// What to change when the watcher loses events, for this platform's
    /// backend: only inotify has a queue limit to raise.
    static std::string_view lost_events_advice() noexcept;

    /// Throws `ConfigError` for an invalid `ulsp.toml` or a broken `.git`
    /// file, `IoError` when the root cannot be opened.
    ///
    /// `seed`: the table as last persisted (engine cache warm start). The
    /// opening walk then stats against it, rehashes only files whose stat
    /// moved, and epoch 1 lists exactly what changed since the checkpoint.
    ///
    /// `stop`: the owner is closing. From then on this constructor, `pump` and
    /// `settle` throw `Cancelled` instead of finishing a walk or a read, and
    /// the table keeps what it held: a file a stopped walk did not reach is
    /// never recorded as deleted.
    Workspace(const std::filesystem::path& root, core::BackgroundPool& pool,
              const core::Clock& clock, std::unique_ptr<watch::Watcher> watcher, GitEnv git_env,
              FileTable seed = {}, std::stop_token stop = {});

    /// Waits up to `max_wait` (less when a batch falls due sooner) for watcher
    /// events, then commits the batch if its debounce window has closed.
    void pump(std::chrono::milliseconds max_wait);

    /// Takes every event already queued, commits it without waiting out the
    /// debounce, and reports what changed since `since` (default: since the
    /// epoch when this call started). A directory without a watch sends no event:
    /// only after `look_at_unwatched` does this hold what changed there. Settings that
    /// changed on disk hold from here on, for every file.
    SettleResult settle(std::optional<Epoch> since = std::nullopt);

    /// Has the next commit list every directory that has no watch, and nothing else
    /// again; how many there are. A watch it can have by then is taken. With them, uncounted,
    /// what is `unread`: no event says that it can be. For each that is a stat and an open, so who
    /// asks for more than what is published has it done, and no tick of a workspace at rest.
    std::size_t look_at_unwatched();

    /// Has the next commit list every directory and stat every file, whatever the watcher says: on
    /// a mount whose kernel tells of no change it says nothing. A file is read only if its stat
    /// does not prove it (docs/engine/filesystem-changes.md).
    void look_everywhere();

    /// A client opened (`true`) or closed a file: its changes take the
    /// interactive lane, and background work on it is superseded now.
    void set_interactive(const std::string& path, bool interactive);

    /// The index read `path` and found other bytes than the table recorded: the
    /// next event or walk that meets the file compares it with those.
    void read_as(const std::string& path, core::Hash128 content);

    /// Reads some of the files again that were saved too shortly before they were read for a
    /// stat to prove anything of them (FileTable::take_due), a bounded batch; how many. What
    /// it finds unchanged is no change to anyone: no epoch. What it finds changed, and no
    /// event told of, is taken in as if one had.
    std::size_t look_again();

    /// Counts up when the table's signatures say something else with no epoch to show it.
    std::uint64_t proofs() const noexcept { return proofs_; }

    const std::filesystem::path& root() const noexcept { return root_; }

    const std::optional<GitLayout>& git() const noexcept { return git_; }

    const Config& config() const noexcept { return *config_; }

    /// Another pointer once the settings on disk are others.
    const std::shared_ptr<const Config>& shared_config() const noexcept { return config_; }

    const FileTable& files() const noexcept { return table_; }

    const WorkspaceStatus& status() const noexcept { return status_; }

    /// Every file left out for its size or its bytes, by path: never dropped
    /// without this record.
    const std::map<std::string, SkippedFile, std::less<>>& skipped() const noexcept {
        return skipped_;
    }

    /// What is there and could not be looked at, each with why: the directories that could not be
    /// listed, or only in part, with their '/' ("./" for the root), and then the files.
    std::vector<WalkProblem> unread() const;

    /// Config::language of `path`, which is relative to the workspace: indexed, skipped or unread.
    std::string_view language(std::string_view path) const;

    /// How often it looked at the disk: while it is the same, `unread` is.
    std::uint64_t looks() const noexcept { return looks_; }

    /// What ulsp left out by its own judgement, as of the last walk or event. The same
    /// while `left_out_version` is.
    LeftOutReport left_out(const IsSource& is_source) const;

    std::uint64_t left_out_version() const noexcept { return left_out_version_; }

    std::uint64_t over_limit_version() const noexcept { return over_limit_version_; }

    Epoch epoch() const noexcept { return log_.current(); }

    core::FileGenerations& generations() noexcept { return generations_; }

private:
    struct Scan;

    void feed(const watch::WatchEvent& event);
    /// Commits `batch`, if any, under the settings and the tracked files of now.
    void take(std::optional<watch::Batch> batch);
    void commit(const watch::Batch& batch);
    void rebuild_ignores();
    /// True when `ulsp.toml` asks for something else than it did: a walk has to follow.
    bool follow_config();
    /// Reads `.git/index` if it is another file than the one read last. What it tracked
    /// before; nullopt when it was not read, or could not be.
    std::optional<TrackedFiles> refresh_tracked();
    /// Walks again when git tracks other files than it did and that decides differently.
    void follow_git_index();
    bool decides_otherwise(const TrackedFiles& before) const;
    void note_left_out(std::string entry);
    /// Drops what was left out at `path` and below it.
    void forget_left_out(std::string_view path);
    void walk_into(std::vector<WalkStart> starts, Scan& scan);
    void forget_unwatched(std::string_view dir);
    /// With all that was wrong below `dir`: it is walked, which meets again what still is, or gone.
    void forget_unlisted(std::string_view dir);
    /// The one of `unlisted_` that `path` is in, or is; nullptr: none.
    const std::string* unlisted_above(std::string_view path) const;
    /// Whether `path` is indexed and below a `.gitignore` that cannot be read, which may be what
    /// brings it back. By every rule but git's it is to be indexed still.
    bool stays_by_unread_rules(std::string_view path) const;
    /// Whether every rule but git's takes `path` and the directories above it: what is known of a
    /// file where git's rules, or the directory, cannot be read.
    bool known_rules_take(std::string_view path) const;
    /// What stays of the directories that could not be listed, sorted.
    std::vector<core::FileId> kept_unlisted() const;
    /// The watch limit was reached, or is no longer: what `status` says, and the rescans.
    void follow_coverage();
    void check_path(const std::string& path, Scan& scan);
    void skip(const std::string& path, SkippedFile file, Scan& scan);
    /// Drops the skip records at `path` and below `path + "/"`; of those below a
    /// directory, the ones `seen` still lists stay.
    void forget_skipped(std::string_view path, const Scan* seen = nullptr);
    using SkipMap = std::map<std::string, SkippedFile, std::less<>>;
    /// Every erase goes through here, so the status counts never need a recount.
    SkipMap::iterator drop_skip(SkipMap::iterator it);
    void lost_events(std::string what);
    void degrade(std::string reason);
    void report(std::vector<WalkProblem> problems);
    /// A file that is there and cannot be looked at, for now.
    void note_unread(const std::string& path, const std::string& why);
    /// `path` is looked at again: what is still wrong with it is met again.
    void forget_problem(const std::string& path);
    std::int64_t wall_ns() const;
    /// Notices that the wall clock was set back, and what that leaves unproven.
    void follow_clock();

    struct Clocks {
        std::int64_t steady_ns;
        std::int64_t lead_ns; // of the wall clock
    };

    std::filesystem::path root_;
    core::BackgroundPool& pool_;
    const core::Clock& clock_;
    std::stop_token stop_;
    std::unique_ptr<watch::Watcher> watcher_;
    GitEnv git_env_;
    std::optional<GitLayout> git_;
    std::string prefix_; // the root relative to the git root, trailing '/'
    FollowedConfig followed_;
    std::shared_ptr<const Config> config_; // what it gave last
    /// Since the last commit; the table may be from a cache made under others.
    bool settings_moved_ = true;
    std::unique_ptr<IgnoreTree> ignores_;
    const IgnoreLayer* above_root_ = nullptr; // base sources + ancestors' .gitignore
    TrackedFiles tracked_;
    std::optional<FileStat> tracked_stat_; // of the index read last; none: no such file
    bool tracked_read_ = false;
    std::string git_problem_; // why it could not be read
    /// Workspace-relative, a directory with its '/'.
    std::set<std::string, std::less<>> left_out_;
    std::uint64_t left_out_version_ = 0;
    std::uint64_t over_limit_version_ = 0;
    FileTable table_;
    watch::Debouncer debouncer_;
    EpochLog log_;
    core::FileGenerations generations_;
    std::set<std::string, std::less<>> interactive_;
    SkipMap skipped_;
    /// Directories, with their '/', the watch limit left without a watch.
    std::set<std::string, std::less<>> unwatched_;
    /// Directories, with their '/', that are there and could not be listed, or only in part: what
    /// the table has of them stays, and nothing in them has ignore rules. Sorted, none below
    /// another.
    std::vector<std::string> unlisted_;
    std::uint64_t looks_ = 0;
    /// Files that are there and could not be read, each with why.
    std::map<std::string, std::string, std::less<>> unread_;
    WorkspaceStatus status_;
    std::string lost_events_;      // the last loss of events, "" for none
    std::optional<Clocks> clocks_; // as last looked at
    std::uint64_t proofs_ = 0;
    bool proven_ = false; // since `proofs_` counted up
    std::optional<std::chrono::steady_clock::time_point> next_degraded_rescan_;
    std::vector<watch::WatchEvent> events_; // reused poll buffer
};

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_WORKSPACE_HPP
