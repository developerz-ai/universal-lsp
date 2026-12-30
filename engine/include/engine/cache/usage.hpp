// A cache directory's last-use stamp (docs/engine/cache.md, "Hygiene"):
//
//   <cache dir>/last-used     ulsp-last-used 1
//                             device <n>
//                             inode <n>
//                             birth <ns since the epoch, 0 where unknown>
//                             root <realpath of the workspace root>
//
// Its mtime is the last use — never atime, which noatime/relatime mounts do
// not keep. The content says which tree the cache was made of: a root that is
// gone, or a different tree at the same path (deleted and recreated, another
// clone), makes the cache stale on the next sweep and unusable on the next open.
//
// Cheap by construction: an open reads the stamp once and touches it only when
// it is an hour old; a query never writes it.
#ifndef ULSP_ENGINE_CACHE_USAGE_HPP
#define ULSP_ENGINE_CACHE_USAGE_HPP

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace ulsp::cache {

/// Wall time: file times are wall time, so the stamp and the sweep compare it.
using WallTime = std::chrono::system_clock::time_point;

inline constexpr const char* last_used_file = "last-used";

/// The stamp is touched at most this often.
inline constexpr std::chrono::hours stamp_interval{1};

/// Whether `interval` went by since `last`. It did too when `last` is as far ahead: the clock was
/// set back since, and says nothing of it until it comes there again.
bool long_ago(WallTime last, WallTime now, std::chrono::seconds interval) noexcept;

/// Which directory a root path names: inode and (where the platform keeps it) birth time, so
/// a recycled inode number still reads as new. The device is told, and compared by no one but
/// versions before 1.4.
struct RootIdentity {
    std::uint64_t device = 0;
    std::uint64_t inode = 0;
    std::int64_t birth_ns = 0;
};

/// Whether both name one directory, by inode and birth; by inode alone where a birth is unknown.
/// The device says nothing: btrfs, NFS and every mount without a disk of its own are numbered in
/// the order they are mounted, so after a reboot the same directory is on another one, and to a
/// second machine that shares the home as well.
bool same_tree(const RootIdentity& a, const RootIdentity& b) noexcept;

/// The identity of the directory at `root`, following symlinks as the realpath
/// did; nullopt when nothing is there. Throws IoError when it cannot be told
/// (permission denied on a parent, say): "gone" is never a guess.
std::optional<RootIdentity> root_identity(const std::filesystem::path& root);

struct Usage {
    std::string root;
    RootIdentity identity;
    WallTime last_used;
};

struct UsageRead {
    /// Nullopt when there is no stamp, or it is unreadable.
    std::optional<Usage> usage;
    /// Why a stamp that exists could not be read ("" otherwise).
    std::string problem;
};

UsageRead read_usage(const std::filesystem::path& cache_dir);

/// Writes the stamp (atomically: a unique temp file, then rename) with last use `at`.
void write_usage(const std::filesystem::path& cache_dir, const std::filesystem::path& root,
                 const RootIdentity& identity, WallTime at);

/// A file's modification time without following a symlink; nullopt when absent.
std::optional<WallTime> modified_time(const std::filesystem::path& path);

/// Sets `path`'s modification time. Throws IoError naming the path.
void set_modified_time(const std::filesystem::path& path, WallTime at);

/// A use of a cache this process only reads (an overlay base): touches its
/// stamp, if it has one, when that is `stamp_interval` old. Throws IoError.
void touch_usage(const std::filesystem::path& cache_dir, WallTime now);

/// One process's use of one cache directory, from open to close.
class UsageStamp {
public:
    /// Reads the stamp of `cache_dir` for workspace `root` (a realpath). An
    /// absent or unreadable stamp is written now; a stamp of another tree marks
    /// the cache replaced, and stays as it is until `note_written`, so every
    /// open discards the old index until a new one is written. Otherwise the
    /// stamp is touched when it is `stamp_interval` old. Throws IoError when `root` is gone.
    UsageStamp(std::filesystem::path cache_dir, std::filesystem::path root, WallTime now);
    ~UsageStamp() = default;
    UsageStamp(const UsageStamp&) = delete;
    UsageStamp& operator=(const UsageStamp&) = delete;
    UsageStamp(UsageStamp&&) = delete;
    UsageStamp& operator=(UsageStamp&&) = delete;

    /// Why this cache's index must not be used ("" when it may).
    const std::string& replaced() const noexcept { return replaced_; }

    /// Why the stamp could not be written the last time that was due ("" when it was): on a full
    /// disk or a read-only one the index is as good without.
    const std::string& problem() const noexcept { return problem_; }

    /// Another use at `now`: touches the stamp if the last touch is an hour old, or writes it if
    /// it is not there.
    void note_use(WallTime now);

    /// A checkpoint of the root as it is now was written: the stamp names it. One that is not
    /// there, since the disk was full or a cleaner took it, is written.
    void note_written(WallTime now);

private:
    bool there() const;
    /// Names the root as it is, last used at `now`; whether it could.
    bool write(WallTime now);

    std::filesystem::path dir_;
    std::filesystem::path root_;
    RootIdentity identity_;
    std::string replaced_;
    std::string problem_;
    WallTime last_{};
};

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_USAGE_HPP
