// Every indexed file, column-wise (SoA): path, stat, XXH3-128 content
// hash, language override, flags. `FileId` is the row; ids are never reused —
// a removed file leaves a tombstone — and a rename keeps its id.
//
// Change detection is git's: a stat fast path (size, mtime, change time, inode
// equal ⇒ unchanged) guarded by the racy-clean rule, then the content hash. A
// stat is never trusted on its own — a touch that changes nothing is not a
// change, and a same-size rewrite inside one timestamp tick is.
//
// Owned by one thread (the workspace's driver); not synchronised.
#ifndef ULSP_ENGINE_WORKSPACE_FILE_TABLE_HPP
#define ULSP_ENGINE_WORKSPACE_FILE_TABLE_HPP

#include "engine/core/hash.hpp"
#include "engine/core/strong_id.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/workspace/walker.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::workspace {

enum FileFlag : std::uint8_t {
    file_deleted = 1U << 0,   // a tombstone
    file_node_only = 1U << 1, // too large to parse, or minified
    // 1U << 2 is reserved: caches of 0.x store it for a setting that is gone.
};

struct Content {
    core::Hash128 hash;
    bool minified = false; // workspace/defaults.hpp `looks_minified`
    /// `looks_binary`: not hashed (`hash` is zero) and never entered in a table.
    bool binary = false;
};

/// Accepted bytes and their revision, or a refusal. Only a collision is unstable.
struct ContentRead {
    std::optional<Content> content;
    std::string problem;
    bool unstable = false;
    std::optional<FileStat> revision{};
};

/// Reads and hashes `paths` (workspace-relative, under `root`) in parallel on
/// `pool`; the result is index-aligned with `paths`. Blocks the caller. Once
/// `stop` fires the rest is left unread (no content, no problem): the caller
/// checks `stop` before it believes the result. `limit_to_hints` uses the listed
/// sizes as actual-handle caps; a caller using it must recheck a failed read's stat.
std::vector<ContentRead> read_contents(const std::filesystem::path& root,
                                       std::span<const std::string> paths,
                                       std::span<const std::uint64_t> size_hints,
                                       core::BackgroundPool& pool, const std::stop_token& stop = {},
                                       bool limit_to_hints = false);

/// A file as just observed on disk.
struct ObservedFile {
    std::string path;
    FileStat stat;
    Content content;
    std::uint8_t flags = 0;    // file_node_only
    std::string_view language; // config override, "" for none
};

/// One live row as the engine cache persists it (engine/cache): enough to
/// restore the stat fast path, so a warm start rehashes only what moved.
struct StoredFile {
    std::string path;
    FileStat stat;
    core::Hash128 hash;
    std::int64_t verified_ns = 0;
    std::uint8_t flags = 0; // never file_deleted
    std::string language;   // config override, "" for none
};

struct Renamed {
    core::FileId file;
    std::string from;
};

/// What one `apply` changed. Touched files (stat moved, bytes did not) are
/// counted, never reported: they need no reindex.
struct TableDelta {
    std::vector<core::FileId> added;
    std::vector<core::FileId> modified;
    std::vector<core::FileId> removed;
    std::vector<Renamed> renamed;
    std::size_t touched = 0;

    bool empty() const noexcept {
        return added.empty() && modified.empty() && removed.empty() && renamed.empty();
    }
};

/// A stat as one number, never 0: equal for equal stats.
std::uint64_t signature_of(const FileStat& stat);

/// `verified_ns` of a file no stat proves anything about.
inline constexpr std::int64_t never_verified = std::numeric_limits<std::int64_t>::min();

/// Whether a file with `stat` is what it was when that stat was first taken, after
/// `verified_ns` by the wall clock: every write since has got another time. False for one
/// touched less than 2 s before ("racily clean"), which is what coarse kernel timestamps and
/// file systems that count in steps of 1 or 2 s need.
bool proves(const FileStat& stat, std::int64_t verified_ns);

class FileTable {
public:
    /// A table holding exactly `rows`, ids in row order. A duplicate path or a
    /// tombstone row is an `InvariantError`: the cache wrote something it
    /// never could have read from a table.
    static FileTable restore(std::vector<StoredFile> rows);

    std::optional<core::FileId> find(std::string_view path) const;

    /// The stat fast path: true only when `stat` equals the recorded one AND the
    /// entry was verified comfortably after it (`proves`).
    bool unchanged(core::FileId file, const FileStat& stat) const;

    /// What signature_of() a later stat has to equal for `unchanged` to hold of it; 0 when no
    /// stat can show that. For who has a snapshot and not this table.
    std::uint64_t signature(core::FileId file) const;

    /// The files whose stat proves nothing because they were read within moments of being
    /// saved, and those moments are over at `now_ns`: longest ago first, at most `files`, no
    /// more once they hold `bytes`. Each is handed out once: for whoever reads it again, and
    /// calls `confirm` when it is what was recorded.
    std::vector<core::FileId> take_due(std::int64_t now_ns, std::size_t files, std::uint64_t bytes);

    /// `file` had its recorded stat, and then its recorded bytes, after `now_ns`.
    void confirm(core::FileId file, std::int64_t now_ns);

    /// The wall clock was set back, to `to_ns` or later: a write since then can have got the
    /// very time a file has that was touched after it, by the clock before. No stat proves
    /// anything of those until they are read again. Whether there are any.
    bool doubt(std::int64_t to_ns);

    /// The latest `verified_ns`; `never_verified` of an empty table.
    std::int64_t last_verified() const;

    /// Commits one batch. `present`: files seen with their content; `gone`:
    /// paths seen missing. A gone path and a new path with equal content in the
    /// same batch are a rename: the id moves to the new path. `verified_ns` is
    /// wall time taken BEFORE the batch's stats (core::Clock::wall_now).
    TableDelta apply(std::vector<ObservedFile> present, std::span<const std::string> gone,
                     std::int64_t verified_ns);

    /// A later read of `file` found `content`: what the next `apply` compares
    /// with. Its stat belongs to neither read, so `unchanged` is false until then.
    void read_as(core::FileId file, core::Hash128 content);

    /// Live files under one of `dirs` (workspace-relative, trailing '/'; "" = all): sorted,
    /// none below another.
    std::vector<core::FileId> live_under(std::span<const std::string> dirs) const;

    std::size_t live_count() const noexcept { return index_.size(); }

    std::size_t rows() const noexcept { return paths_.size(); }

    const std::string& path(core::FileId f) const { return paths_.at(f.value()); }

    const FileStat& stat(core::FileId f) const { return stats_.at(f.value()); }

    core::Hash128 hash(core::FileId f) const { return hashes_.at(f.value()); }

    std::uint8_t flags(core::FileId f) const { return flags_.at(f.value()); }

    std::string_view language(core::FileId f) const {
        return languages_.at(language_.at(f.value()));
    }

    bool live(core::FileId f) const { return (flags(f) & file_deleted) == 0; }

    std::int64_t verified_ns(core::FileId f) const { return verified_ns_.at(f.value()); }

    /// Every live row, in path order: what the engine cache persists.
    std::vector<StoredFile> stored() const;

private:
    struct PathHash {
        using is_transparent = void;

        std::size_t operator()(std::string_view s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    void store(core::FileId f, ObservedFile&& file, std::int64_t verified_ns);
    /// Of a live row: when it was verified, and with it whether it waits for a second look.
    void set_verified(core::FileId f, std::int64_t verified_ns);
    std::uint16_t language_index(std::string_view language);

    std::vector<std::string> paths_;
    std::vector<FileStat> stats_;
    std::vector<core::Hash128> hashes_;
    std::vector<std::int64_t> verified_ns_;
    std::set<std::pair<std::int64_t, core::FileId>> waiting_; // `take_due`: by when touched
    std::vector<std::uint16_t> language_;
    std::vector<std::uint8_t> flags_;
    std::vector<std::string> languages_{""}; // index 0: no override
    std::unordered_map<std::string, core::FileId, PathHash, std::equal_to<>> index_;
};

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_FILE_TABLE_HPP
