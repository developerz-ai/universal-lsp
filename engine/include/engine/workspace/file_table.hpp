// Every indexed file, column-wise (SoA): path, stat triple, XXH3-128 content
// hash, language override, flags. `FileId` is the row; ids are never reused —
// a removed file leaves a tombstone — and a rename keeps its id.
//
// Change detection is git's: a stat fast path (size, mtime, inode equal ⇒
// unchanged) guarded by the racy-clean rule, then the content hash. mtime is
// never trusted on its own — a touch that changes nothing is not a change,
// and a same-size rewrite inside one timestamp tick is.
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
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::workspace {

enum FileFlag : std::uint8_t {
    file_deleted = 1U << 0,       // a tombstone
    file_node_only = 1U << 1,     // too large to parse, or minified
    file_deprioritized = 1U << 2, // config `deprioritize`: background even when changed
};

struct Content {
    core::Hash128 hash;
    bool minified = false; // workspace/defaults.hpp `looks_minified`
    /// `looks_binary`: not hashed (`hash` is zero) and never entered in a table.
    bool binary = false;
};

/// One read of a file, or why it failed (it vanished, or is unreadable).
struct ContentRead {
    std::optional<Content> content;
    std::string problem;
};

/// Reads and hashes `paths` (workspace-relative, under `root`) in parallel on
/// `pool`; the result is index-aligned with `paths`. Blocks the caller. Once
/// `stop` fires the rest is left unread (no content, no problem): the caller
/// checks `stop` before it believes the result.
std::vector<ContentRead> read_contents(const std::filesystem::path& root,
                                       std::span<const std::string> paths,
                                       std::span<const std::uint64_t> size_hints,
                                       core::BackgroundPool& pool,
                                       const std::stop_token& stop = {});

/// A file as just observed on disk.
struct ObservedFile {
    std::string path;
    FileStat stat;
    Content content;
    std::uint8_t flags = 0;    // file_node_only / file_deprioritized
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

class FileTable {
public:
    /// Files modified this close to their verification are "racily clean": the
    /// stat triple cannot prove them unchanged, so the next check rehashes.
    /// Covers coarse kernel timestamps and 1–2 s filesystem granularity.
    static constexpr std::int64_t racy_window_ns = 2'000'000'000;

    /// A table holding exactly `rows`, ids in row order. A duplicate path or a
    /// tombstone row is an `InvariantError`: the cache wrote something it
    /// never could have read from a table.
    static FileTable restore(std::vector<StoredFile> rows);

    std::optional<core::FileId> find(std::string_view path) const;

    /// The stat fast path: true only when `stat` equals the recorded triple AND
    /// the entry was verified comfortably after its mtime.
    bool unchanged(core::FileId file, const FileStat& stat) const;

    /// What signature_of() a later stat has to equal for `unchanged` to hold of it; 0 when no
    /// stat can show that. For who has a snapshot and not this table.
    std::uint64_t signature(core::FileId file) const;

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
    std::uint16_t language_index(std::string_view language);

    std::vector<std::string> paths_;
    std::vector<FileStat> stats_;
    std::vector<core::Hash128> hashes_;
    std::vector<std::int64_t> verified_ns_;
    std::vector<std::uint16_t> language_;
    std::vector<std::uint8_t> flags_;
    std::vector<std::string> languages_{""}; // index 0: no override
    std::unordered_map<std::string, core::FileId, PathHash, std::equal_to<>> index_;
};

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_FILE_TABLE_HPP
