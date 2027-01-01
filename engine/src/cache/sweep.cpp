#include "engine/cache/sweep.hpp"

#include "engine/cache/checkpoint.hpp"
#include "engine/core/error.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/core/units.hpp"
#include "engine/session/cache_writer.hpp"

#include <algorithm>
#include <cerrno>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#include "win_file_time.hpp"

#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;
using std::chrono::seconds;

std::uint64_t dir_bytes(const fs::path& dir) {
    std::uint64_t total = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code status;
        if (fs::is_regular_file(it->symlink_status(status))) {
            total += it->file_size(status);
        }
    }
    return total;
}

/// Why `path` is not safe to sweep (with the fix), or "" when it is a
/// directory of ours. Never follows a symlink.
std::string unsafe(const fs::path& path, std::optional<std::uint32_t> owner) {
#if defined(_WIN32)
    (void)owner;
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (fs::is_symlink(status)) {
        return "'" + path.string() + "' is a symlink; the cache sweep never follows one " +
               "(remove the link if nothing needs it)";
    }
    if (!fs::is_directory(status)) {
        return "'" + path.string() + "' is not a directory (remove it if nothing needs it)";
    }
    return {};
#else
    struct stat st {};

    if (::lstat(path.c_str(), &st) != 0) {
        return "'" + path.string() +
               "' cannot be inspected: " + std::system_category().message(errno) +
               " (check its permissions)";
    }
    if (S_ISLNK(st.st_mode)) {
        return "'" + path.string() + "' is a symlink; the cache sweep never follows one " +
               "(remove the link if nothing needs it)";
    }
    if (!S_ISDIR(st.st_mode)) {
        return "'" + path.string() + "' is not a directory (remove it if nothing needs it)";
    }
    const std::uint32_t mine = owner ? *owner : static_cast<std::uint32_t>(::geteuid());
    if (st.st_uid != mine) {
        return "'" + path.string() + "' is owned by uid " + std::to_string(st.st_uid) +
               ", not by you (uid " + std::to_string(mine) +
               "); the sweep leaves it (remove it as its owner)";
    }
    return {};
#endif
}

/// Fills in the workspace root, last use and verdict of `e.dir`, a cache of ours.
void inspect(CacheEntry& e, const SweepPolicy& policy) {
    const fs::path& dir = e.dir;
    e.bytes = dir_bytes(dir);
    const UsageRead read = read_usage(dir);
    std::optional<RootIdentity> recorded;
    if (read.usage) {
        e.root = read.usage->root;
        recorded = read.usage->identity;
        e.last_used = read.usage->last_used;
    } else {
        // Made before stamps existed (or the stamp is torn): the index names
        // its root, and the newest of these is the last time anything wrote.
        try {
            e.root = read_meta(dir).root;
        } catch (const std::exception&) {
            e.root.clear(); // no usable index: age alone decides
        }
        for (const fs::path& p : {dir, dir / index_file, dir / log_file}) {
            const auto t = modified_time(p);
            if (t && (!e.last_used || *t > *e.last_used)) {
                e.last_used = t;
            }
        }
    }
    std::string root_problem;
    if (!e.root.empty()) {
        try {
            const auto now_there = root_identity(e.root);
            if (!now_there) {
                e.state = CacheState::orphaned;
                e.reason = "its workspace root " + e.root + " is gone";
                return;
            }
            if (recorded && !same_tree(*recorded, *now_there)) {
                e.state = CacheState::replaced;
                e.reason = "another tree now sits at " + e.root;
                return;
            }
        } catch (const core::IoError& unknown) {
            // Cannot tell whether the root is there: never read as gone, so age decides.
            root_problem = unknown.problem();
        }
    }
    const seconds age =
        e.last_used ? std::chrono::duration_cast<seconds>(policy.now - *e.last_used) : seconds{0};
    if (policy.ttl != seconds{0} && age > policy.ttl) {
        e.state = CacheState::stale;
        e.reason = "last used " + short_duration(age) + " ago, past the " +
                   short_duration(policy.ttl) + " TTL";
    } else {
        e.reason = !root_problem.empty()  ? root_problem
                   : read.problem.empty() ? "in use within the TTL"
                                          : read.problem;
    }
}

/// A stamp may be this much later than the time that a sweep began at: one that is used meanwhile,
/// a disk with a clock of its own.
constexpr std::chrono::minutes just_now{10};

/// Caches last used in the future, by a clock that was wrong: when that was, nobody knows. Such a
/// one is as old as this sweep, or as the last use that is known of its workspace, so that of two
/// versions' caches neither makes the other look left behind.
void put_back(std::vector<CacheEntry>& entries, const SweepPolicy& policy, SweepReport& report) {
    const auto ahead = [&](const CacheEntry& e) {
        return e.last_used && *e.last_used - policy.now > just_now;
    };
    for (CacheEntry& e : entries) {
        if (!ahead(e)) {
            continue;
        }
        std::optional<WallTime> known;
        for (const CacheEntry& other : entries) {
            if (other.name.root == e.name.root && other.state == CacheState::fresh &&
                other.last_used && !ahead(other)) {
                known = std::max(known, other.last_used); // nullopt is less than any time
            }
        }
        const fs::path stamp = e.dir / last_used_file;
        const auto written = modified_time(stamp);
        if (written && *written - policy.now <= just_now) {
            e.last_used = written; // used since this sweep read it
            continue;
        }
        const WallTime last = known.value_or(policy.now);
        e.last_used = last;
        if (policy.dry_run || !written) {
            continue;
        }
        try {
            set_modified_time(stamp, last);
        } catch (const core::IoError& error) {
            report.warnings.push_back(error.problem());
        }
    }
}

/// Marks what an upgrade or a downgrade left behind: a cache within the TTL that
/// nothing used for `superseded_after`, while another version's cache of the same
/// workspace was used later. A disk would otherwise hold every version of a TTL.
void mark_superseded(std::vector<CacheEntry>& entries, const SweepPolicy& policy) {
    if (policy.ttl == seconds{0}) {
        return; // age alone never makes a cache go
    }
    for (CacheEntry& e : entries) {
        if (e.state != CacheState::fresh || !e.last_used ||
            policy.now - *e.last_used <= superseded_after) {
            continue;
        }
        const auto later = std::ranges::find_if(entries, [&](const CacheEntry& other) {
            return other.name.root == e.name.root && other.state == CacheState::fresh &&
                   other.last_used && *other.last_used > *e.last_used;
        });
        if (later != entries.end()) {
            e.state = CacheState::superseded;
            e.reason =
                "unused for " +
                short_duration(std::chrono::duration_cast<seconds>(policy.now - *e.last_used)) +
                "; " + later->dir.filename().string() + " is the workspace's cache now";
        }
    }
}

/// Deletes `dir` while `lock` (its writer.lock) is held: everything else
/// first, the lock file last. "" on success, else why not.
std::string remove_locked(const fs::path& dir) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().filename() != session::writer_lock_file) {
            std::error_code gone;
            fs::remove_all(it->path(), gone);
            if (gone) {
                return "cannot remove '" + it->path().string() + "': " + gone.message();
            }
        }
    }
    if (ec) {
        return "cannot list '" + dir.string() + "': " + ec.message();
    }
    fs::remove(dir / session::writer_lock_file, ec);
    if (!ec) {
        fs::remove(dir, ec); // fails when a writer came back meanwhile: it keeps its cache
    }
    return ec ? "cannot remove '" + dir.string() + "': " + ec.message() : std::string();
}

/// Takes `e.dir`'s writer lock and deletes it, or says why not.
void collect(CacheEntry& e, SweepReport& report, const SweepPolicy& policy) {
    std::error_code ec;
    const fs::path lock_file = e.dir / session::writer_lock_file;
    if (policy.dry_run && !fs::exists(lock_file, ec)) {
        ++report.removed; // no lock file, no writer: it would go
        report.freed += e.bytes;
        return;
    }
    try {
        session::CacheWriterLock lock(e.dir);
        if (!lock.try_acquire()) {
            e.reason = "in use (a writer holds " + lock_file.string() + "); " + e.reason;
            e.state = CacheState::in_use;
            return;
        }
        if (!policy.dry_run) {
            if (const std::string failed = remove_locked(e.dir); !failed.empty()) {
                report.warnings.push_back(failed + " (remove it by hand)");
                return;
            }
            e.removed = true;
        }
        ++report.removed;
        report.freed += e.bytes;
    } catch (const core::Error& error) {
        report.warnings.push_back(std::string(error.what()));
    }
}

} // namespace

seconds parse_ttl(std::string_view text, std::string_view what) {
    return std::chrono::duration_cast<seconds>(
        core::parse_duration(text, what, {.min = seconds{1}, .zero = "never"}));
}

std::string short_duration(seconds span) {
    using namespace std::chrono;
    if (span >= days{1}) {
        return std::to_string(duration_cast<days>(span).count()) + "d";
    }
    if (span >= hours{1}) {
        return std::to_string(duration_cast<hours>(span).count()) + "h";
    }
    if (span >= minutes{1}) {
        return std::to_string(duration_cast<minutes>(span).count()) + "m";
    }
    return std::to_string(std::max<std::int64_t>(span.count(), 0)) + "s";
}

seconds cache_ttl_from_env(const char* value) {
    return value == nullptr ? default_cache_ttl : parse_ttl(value, "ULSP_CACHE_TTL");
}

std::string_view to_string(CacheState state) noexcept {
    switch (state) {
    case CacheState::fresh:
        return "fresh";
    case CacheState::stale:
        return "stale";
    case CacheState::superseded:
        return "superseded";
    case CacheState::orphaned:
        return "orphaned";
    case CacheState::replaced:
        return "replaced";
    case CacheState::in_use:
        return "in-use";
    case CacheState::skipped:
        return "skipped";
    }
    return "skipped";
}

SweepReport sweep(const fs::path& base, const SweepPolicy& policy) {
    SweepReport report;
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(base, ec))) {
        return report;
    }
    if (std::string why = unsafe(base, std::nullopt); !why.empty()) {
        report.warnings.push_back(std::move(why));
        return report;
    }
    for (fs::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
        auto name = parse_cache_name(it->path().filename().string());
        if (!name) {
            continue; // daemon.log, the sweep stamp, anything not a cache
        }
        CacheEntry e;
        e.dir = it->path();
        e.name = std::move(*name);
        if (std::string why = unsafe(e.dir, policy.owner); !why.empty()) {
            e.state = CacheState::skipped;
            e.reason = why;
            report.warnings.push_back(std::move(why));
        } else {
            inspect(e, policy);
        }
        report.entries.push_back(std::move(e));
    }
    if (ec) {
        report.warnings.push_back("cannot list '" + base.string() + "': " + ec.message() +
                                  " (check its permissions)");
    }
    std::sort(report.entries.begin(), report.entries.end(),
              [](const CacheEntry& a, const CacheEntry& b) { return a.dir < b.dir; });
    put_back(report.entries, policy, report);
    mark_superseded(report.entries, policy);
    for (CacheEntry& e : report.entries) {
        if (e.state != CacheState::fresh && e.state != CacheState::skipped) {
            collect(e, report, policy);
        }
    }
    return report;
}

#if defined(_WIN32)

void SweepGate::unlock_and_close(void* handle) noexcept {
    OVERLAPPED region{};
    ::UnlockFileEx(handle, 0, 1, 0, &region);
    ::CloseHandle(handle);
}

std::optional<SweepGate> SweepGate::claim(const fs::path& base, WallTime now, seconds interval) {
    const fs::path path = base / sweep_stamp_file;
    core::WinHandle file = core::own_handle(::CreateFileW(
        path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    const HANDLE handle = file.get();
    if (!file) {
        const DWORD error = ::GetLastError();
        throw core::IoError("cache::SweepGate",
                            "cannot open '" + path.string() +
                                "': " + std::system_category().message(static_cast<int>(error)),
                            "check that the stamp is a regular file you can write");
    }
    OVERLAPPED region{};
    if (::LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0,
                     &region) == 0) {
        return std::nullopt;
    }
    SweepGate gate(File(file.release()));
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileInformationByHandle(handle, &info) == 0 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        return std::nullopt;
    }
    if (info.nFileSizeHigh != 0 || info.nFileSizeLow != 0) {
        const WallTime last{detail::since_unix_epoch<WallTime::duration>(info.ftLastWriteTime)};
        if (!long_ago(last, now, interval)) {
            return std::nullopt;
        }
    } else {
        constexpr char marker[] = "swept\n";
        constexpr DWORD size = sizeof(marker) - 1;
        DWORD written = 0;
        if (::WriteFile(handle, marker, size, &written, nullptr) == 0 || written != size) {
            return std::nullopt;
        }
    }
    const auto time = detail::windows_time(now);
    if (::SetFileTime(handle, nullptr, nullptr, &time) == 0) {
        const DWORD error = ::GetLastError();
        throw core::IoError("cache::SweepGate",
                            "cannot stamp '" + path.string() +
                                "': " + std::system_category().message(static_cast<int>(error)),
                            "check the cache directory's permissions");
    }
    return gate;
}

#else

std::optional<SweepGate> SweepGate::claim(const fs::path& base, WallTime now, seconds interval) {
    const fs::path path = base / sweep_stamp_file;
    core::UniqueFd file(::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600));
    const int fd = file.get();
    if (!file.valid()) {
        throw core::IoError("cache::SweepGate",
                            "cannot open '" + path.string() +
                                "': " + std::system_category().message(errno),
                            "remove it if it is not a regular file of yours");
    }
    SweepGate gate(std::move(file));
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        return std::nullopt; // another process sweeps right now
    }

    struct stat st {};

    if (::fstat(fd, &st) != 0) {
        return std::nullopt;
    }
    // An empty stamp was just made: never swept. Otherwise its mtime says when.
    if (st.st_size != 0) {
        const auto last = modified_time(path);
        if (last && !long_ago(*last, now, interval)) {
            return std::nullopt;
        }
    } else if (::write(fd, "swept\n", 6) != 6) {
        return std::nullopt;
    }
    set_modified_time(path, now);
    return gate;
}

#endif

std::optional<SweepReport> sweep_if_due(const fs::path& base, const SweepPolicy& policy) {
    std::error_code ec;
    if (policy.ttl == seconds{0} || !fs::is_directory(fs::symlink_status(base, ec)) ||
        core::writing_refused(base)) { // a cache home for reading: nothing goes there
        return std::nullopt;
    }
    const auto gate = SweepGate::claim(base, policy.now);
    if (!gate) {
        return std::nullopt;
    }
    return sweep(base, policy);
}

} // namespace ulsp::cache
