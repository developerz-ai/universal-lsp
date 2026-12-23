// History and profile facts the user pipes in (plan 101 slice 21, F13/F14;
// ADR 0017): the engine runs no git and no profiler, it reads their text.
//
//   co-change  `git log --format=tformat:%x00%H --name-only`: files changed together
//   blame      `git blame --line-porcelain` output: who last changed each
//              definition, and when
//   profile    folded stacks (`a;b;c 42`, Brendan Gregg's format, what
//              `perf script | stackcollapse`, py-spy `--format raw`, pprof's
//              `-raw` collapse and most profilers export): samples per definition
//
// Each lands in `<cache dir>/history/` as a small TSV, replaced whole by the
// next ingest, keyed by workspace path or symbol handle (ADR 0009: handles
// survive line shifts). Parsing is pure; `History` reads and writes the files.
#ifndef ULSP_ENGINE_INDEX_HISTORY_HPP
#define ULSP_ENGINE_INDEX_HISTORY_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// Commits touching more files than this are skipped: a reformat or a vendor
/// bump says nothing about which files belong together.
inline constexpr std::size_t max_commit_files = 64;

struct CoChangeLog {
    std::size_t commits = 0;
    std::size_t skipped_commits = 0;
    /// (a, b) with a < b, both indexed paths -> commits that changed both.
    std::map<std::pair<std::string, std::string>, std::uint32_t> pairs;
};

/// Commits start at a NUL-prefixed full hash, followed by paths relative
/// to the repository root (git's default). `repo_prefix` is the workspace root
/// relative to it ('/'-terminated, "" when they coincide). Paths outside the
/// workspace, or not indexed, are dropped.
CoChangeLog parse_cochange(std::string_view git_log, const IndexSnapshot& snap,
                           std::string_view repo_prefix);

struct Blame {
    std::string handle;
    std::string path;
    std::string name;
    std::string author;
    std::int64_t time = 0; // seconds since the epoch, the newest line's
    std::string commit;
};

/// The newest line of each definition of indexed `file`, from `git blame
/// --line-porcelain` of that file (SHA-1 or SHA-256 object ids). Lines are
/// placed by their final line number; porcelain's `filename` is ignored — it
/// names where a line came from, which differs after a rename. Each reported
/// line must match the indexed source before any history is attributed.
std::vector<Blame> parse_blame(std::string_view porcelain, const IndexSnapshot& snap,
                               std::uint32_t file, std::string_view source);

struct Samples {
    std::string handle;
    std::string path;
    std::string name;
    std::uint64_t self = 0;  // samples with it on top of the stack
    std::uint64_t total = 0; // samples with it anywhere on the stack
};

struct ProfileLog {
    std::uint64_t samples = 0;
    std::uint64_t unmapped = 0; // samples whose top frame named no indexed definition
    std::vector<Samples> rows;  // sorted by total, then self, descending
};

/// Frames name a definition by `name`, `Qualified.name`, `A::b(args)`, or
/// carry `path:line` (in parentheses or after a space); ambiguous names count
/// nowhere.
ProfileLog parse_folded(std::string_view folded, const IndexSnapshot& snap);

/// What a workspace's cache directory holds of the three.
class History {
public:
    enum class Part : std::uint8_t { cochange = 1, blame = 2, samples = 4, all = 7 };

    /// Reads `parts` only (a ranking needs the samples, not every co-change
    /// pair). Missing files are empty history, not an error; a corrupt one
    /// throws ConfigError naming it and the ingest that rewrites it.
    static History load(const std::filesystem::path& cache_dir, Part parts = Part::all);

    /// Loads history for a symbol answer, reading blame only for matching files.
    static History for_symbols(const std::filesystem::path& cache_dir, const IndexSnapshot& snap,
                               std::span<const analysis::index::Row> rows);

    static void save(const std::filesystem::path& cache_dir, const CoChangeLog& log);
    /// Replaces `path`'s blame and keeps every other file's.
    static void save(const std::filesystem::path& cache_dir, const std::vector<Blame>& blame,
                     std::string_view path);
    static void save(const std::filesystem::path& cache_dir, const ProfileLog& profile);

    /// For a cache with no history: copies the newest one that another engine
    /// version keeps for the tree at `root`. Every version has a cache directory
    /// of its own, and piped-in text cannot be read again from the source.
    /// True when it copied one. Throws IoError.
    static bool carry_over(const std::filesystem::path& cache_dir,
                           const std::filesystem::path& root);

    bool empty() const noexcept { return cochange_.empty() && blame_.empty() && samples_.empty(); }

    /// Files that changed together with `path`, most often first.
    std::vector<std::pair<std::string, std::uint32_t>> cochanges(std::string_view path,
                                                                 std::size_t limit) const;

    /// What was ingested for the symbol `handle` names. A handle is as long as its index
    /// needs, so the one stored then may be shorter or longer than the one asked for now.
    const Blame* blame(std::string_view handle) const;
    const Samples* samples(std::string_view handle) const;

    /// Handles by total samples, hottest first.
    std::vector<std::string> hottest(std::size_t limit) const;

    /// What a symbol answer adds for one definition, `prefix` before each
    /// line: `last changed 2026-12-01 by Ann (1a2b3c4)`, `profile: 42
    /// samples (7 self)`, `changes with: a.ts (5), b.ts (3)` (its file's).
    /// "" when nothing was ingested for it.
    std::string describe(std::string_view handle, std::string_view path,
                         std::string_view prefix) const;

private:
    static History load_files(const std::filesystem::path& cache_dir, Part parts,
                              std::optional<std::span<const std::string_view>> blame_paths);

    std::map<std::string, std::vector<std::pair<std::string, std::uint32_t>>, std::less<>>
        cochange_;
    std::map<std::string, Blame, std::less<>> blame_;
    std::map<std::string, Samples, std::less<>> samples_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_HISTORY_HPP
