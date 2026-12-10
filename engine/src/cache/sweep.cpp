#include "engine/cache/sweep.hpp"

#include "engine/cache/checkpoint.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/error.hpp"
#include "engine/session/cache_writer.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <limits>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#include "win_file_time.hpp"

#include <windows.h>

#include <memory>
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

bool cache_shaped(const std::string& name) {
    return name.size() == 16 && std::all_of(name.begin(), name.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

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

/// The workspace root, last use and verdict of one cache directory of ours.
CacheEntry inspect(const fs::path& dir, const SweepPolicy& policy) {
    CacheEntry e;
    e.dir = dir;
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
                return e;
            }
            if (recorded && *recorded != *now_there) {
                e.state = CacheState::replaced;
                e.reason = "another tree now sits at " + e.root;
                return e;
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
    return e;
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
    const auto reject = [&] {
        return core::ConfigError(
            "cache TTL", std::string(what) + "='" + std::string(text) + "' is not a duration",
            "write a whole number and a unit (s, m, h, d, w), e.g. 7d, or 0 for never");
    };
    if (text == "0") {
        return seconds{0};
    }
    if (text.size() < 2) {
        throw reject();
    }
    std::int64_t unit = 0;
    switch (text.back()) {
    case 's':
        unit = 1;
        break;
    case 'm':
        unit = 60;
        break;
    case 'h':
        unit = 3600;
        break;
    case 'd':
        unit = 86'400;
        break;
    case 'w':
        unit = 604'800;
        break;
    default:
        throw reject();
    }
    std::uint64_t n = 0;
    const std::string_view digits = text.substr(0, text.size() - 1);
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), n);
    const auto most = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max() / unit);
    if (ec != std::errc{} || end != digits.data() + digits.size() || n == 0 || n > most) {
        throw reject();
    }
    return seconds{static_cast<std::int64_t>(n) * unit};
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
        if (!cache_shaped(it->path().filename().string())) {
            continue; // daemon.log, the sweep stamp, anything not a cache
        }
        CacheEntry e;
        if (std::string why = unsafe(it->path(), policy.owner); !why.empty()) {
            e.dir = it->path();
            e.state = CacheState::skipped;
            e.reason = why;
            report.warnings.push_back(std::move(why));
        } else {
            e = inspect(it->path(), policy);
            if (e.state != CacheState::fresh) {
                collect(e, report, policy);
            }
        }
        report.entries.push_back(std::move(e));
    }
    if (ec) {
        report.warnings.push_back("cannot list '" + base.string() + "': " + ec.message() +
                                  " (check its permissions)");
    }
    std::sort(report.entries.begin(), report.entries.end(),
              [](const CacheEntry& a, const CacheEntry& b) { return a.dir < b.dir; });
    return report;
}

#if defined(_WIN32)

std::optional<SweepGate> SweepGate::claim(const fs::path& base, WallTime now, seconds interval) {
    const fs::path path = base / sweep_stamp_file;
    const HANDLE handle = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD error = ::GetLastError();
        throw core::IoError("cache::SweepGate",
                            "cannot open '" + path.string() +
                                "': " + std::system_category().message(static_cast<int>(error)),
                            "check that the stamp is a regular file you can write");
    }
    std::unique_ptr<void, decltype(&::CloseHandle)> file(handle, ::CloseHandle);
    OVERLAPPED region{};
    if (::LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0,
                     &region) == 0) {
        return std::nullopt;
    }
    SweepGate gate(file.release());
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileInformationByHandle(handle, &info) == 0 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        return std::nullopt;
    }
    if (info.nFileSizeHigh != 0 || info.nFileSizeLow != 0) {
        const WallTime last{detail::since_unix_epoch<WallTime::duration>(info.ftLastWriteTime)};
        if (last > now - interval) {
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

SweepGate::~SweepGate() {
    if (handle_ != nullptr) {
        OVERLAPPED region{};
        ::UnlockFileEx(handle_, 0, 1, 0, &region);
        ::CloseHandle(handle_);
    }
}

SweepGate::SweepGate(SweepGate&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

#else

std::optional<SweepGate> SweepGate::claim(const fs::path& base, WallTime now, seconds interval) {
    const fs::path path = base / sweep_stamp_file;
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        throw core::IoError("cache::SweepGate",
                            "cannot open '" + path.string() +
                                "': " + std::system_category().message(errno),
                            "remove it if it is not a regular file of yours");
    }
    SweepGate gate(fd);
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
        if (last && now - *last < interval) {
            return std::nullopt;
        }
    } else if (::write(fd, "swept\n", 6) != 6) {
        return std::nullopt;
    }
    set_modified_time(path, now);
    return gate;
}

SweepGate::~SweepGate() {
    if (fd_ >= 0) {
        ::close(fd_); // drops the lock with the descriptor
    }
}

SweepGate::SweepGate(SweepGate&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

#endif

std::optional<SweepReport> sweep_if_due(const fs::path& base, const SweepPolicy& policy) {
    std::error_code ec;
    if (policy.ttl == seconds{0} || !fs::is_directory(fs::symlink_status(base, ec))) {
        return std::nullopt;
    }
    const auto gate = SweepGate::claim(base, policy.now);
    if (!gate) {
        return std::nullopt;
    }
    return sweep(base, policy);
}

} // namespace ulsp::cache
