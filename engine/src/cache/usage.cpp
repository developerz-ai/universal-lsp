#include "engine/cache/usage.hpp"

#include "engine/core/error.hpp"
#include "engine/core/file_time.hpp"
#include "engine/core/move_file.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <fstream>
#include <sstream>
#include <string_view>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#include "win_file_time.hpp"

#include <process.h>
#include <windows.h>

#include <memory>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <sys/sysmacros.h>
#endif

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;
using std::chrono::nanoseconds;

constexpr std::string_view stamp_magic = "ulsp-last-used 1";

#if !defined(_WIN32)
std::string os_error(int code) {
    return std::system_category().message(code);
}
#endif

/// "key value" → value, when the line starts with `key `.
std::optional<std::string_view> field(std::string_view line, std::string_view key) {
    if (line.size() <= key.size() || !line.starts_with(key) || line[key.size()] != ' ') {
        return std::nullopt;
    }
    return line.substr(key.size() + 1);
}

template <class Int>
std::optional<Int> number(std::optional<std::string_view> text) {
    Int value{};
    if (!text) {
        return std::nullopt;
    }
    const auto [end, ec] = std::from_chars(text->data(), text->data() + text->size(), value);
    if (ec != std::errc{} || end != text->data() + text->size()) {
        return std::nullopt;
    }
    return value;
}

std::optional<Usage> parse_usage(const std::string& text) {
    std::istringstream in(text);
    std::string magic;
    std::string device;
    std::string inode;
    std::string birth;
    std::string root;
    if (!std::getline(in, magic) || magic != stamp_magic || !std::getline(in, device) ||
        !std::getline(in, inode) || !std::getline(in, birth) || !std::getline(in, root)) {
        return std::nullopt;
    }
    const auto d = number<std::uint64_t>(field(device, "device"));
    const auto i = number<std::uint64_t>(field(inode, "inode"));
    const auto b = number<std::int64_t>(field(birth, "birth"));
    const auto r = field(root, "root");
    if (!d || !i || !b || !r || !fs::path(*r).is_absolute()) {
        return std::nullopt;
    }
    return Usage{std::string(*r), RootIdentity{*d, *i, *b}, {}};
}

std::string describe(const RootIdentity& id) {
    return std::to_string(id.device) + ":" + std::to_string(id.inode) +
           (id.birth_ns != 0 ? " born " + std::to_string(id.birth_ns) : std::string());
}

} // namespace

bool same_tree(const RootIdentity& a, const RootIdentity& b) noexcept {
    return a.inode == b.inode && (a.birth_ns == b.birth_ns || a.birth_ns == 0 || b.birth_ns == 0);
}

std::optional<RootIdentity> root_identity(const fs::path& root) {
#if defined(_WIN32)
    const HANDLE handle = ::CreateFileW(
        root.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD error = ::GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ||
            error == ERROR_DIRECTORY) {
            return std::nullopt;
        }
        throw core::IoError("cache::root_identity",
                            "cannot open '" + root.string() +
                                "': " + std::system_category().message(static_cast<int>(error)),
                            "check the permissions of the path's parents");
    }
    const std::unique_ptr<void, decltype(&::CloseHandle)> dir(handle, ::CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileInformationByHandle(dir.get(), &info) == 0) {
        const DWORD error = ::GetLastError();
        throw core::IoError("cache::root_identity",
                            "cannot read the identity of '" + root.string() +
                                "': " + std::system_category().message(static_cast<int>(error)),
                            "check the path's permissions");
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0U) {
        return std::nullopt;
    }
    return RootIdentity{info.dwVolumeSerialNumber,
                        detail::join_words(info.nFileIndexHigh, info.nFileIndexLow),
                        detail::since_unix_epoch<nanoseconds>(info.ftCreationTime).count()};
#else
    RootIdentity id;
#if defined(__linux__) && defined(STATX_BTIME)
    struct statx stx {};

    if (::statx(AT_FDCWD, root.c_str(), 0, STATX_INO | STATX_BTIME, &stx) != 0) {
        const int error = errno;
        if (error == ENOENT || error == ENOTDIR) {
            return std::nullopt;
        }
        throw core::IoError("cache::root_identity",
                            "cannot stat '" + root.string() + "': " + os_error(error),
                            "check the permissions of the path's parents");
    }
    id.device = static_cast<std::uint64_t>(makedev(stx.stx_dev_major, stx.stx_dev_minor));
    id.inode = stx.stx_ino;
    if ((stx.stx_mask & STATX_BTIME) != 0) {
        id.birth_ns = core::file_time_ns(stx.stx_btime);
    }
#else
    struct stat st {};

    if (::stat(root.c_str(), &st) != 0) {
        const int error = errno;
        if (error == ENOENT || error == ENOTDIR) {
            return std::nullopt;
        }
        throw core::IoError("cache::root_identity",
                            "cannot stat '" + root.string() + "': " + os_error(error),
                            "check the permissions of the path's parents");
    }
    id.device = static_cast<std::uint64_t>(st.st_dev);
    id.inode = static_cast<std::uint64_t>(st.st_ino);
#if defined(__APPLE__)
    id.birth_ns = core::file_time_ns(st.st_birthtimespec);
#endif
#endif
    return id;
#endif
}

std::optional<WallTime> modified_time(const fs::path& path) {
#if defined(_WIN32)
    std::error_code ec;
    const auto time = fs::last_write_time(path, ec);
    if (ec) {
        return std::nullopt;
    }
    return std::chrono::clock_cast<std::chrono::system_clock>(time);
#else
    struct stat st {};

    if (::lstat(path.c_str(), &st) != 0) {
        return std::nullopt;
    }
#if defined(__APPLE__)
    const auto& mtime = st.st_mtimespec;
#else
    const auto& mtime = st.st_mtim;
#endif
    return WallTime{
        std::chrono::duration_cast<WallTime::duration>(nanoseconds{core::file_time_ns(mtime)})};
#endif
}

void set_modified_time(const fs::path& path, WallTime at) {
#if defined(_WIN32)
    std::error_code ec;
    fs::last_write_time(path, std::chrono::clock_cast<std::chrono::file_clock>(at), ec);
    if (ec) {
        throw core::IoError("cache::set_modified_time",
                            "cannot set the time of '" + path.string() + "': " + ec.message(),
                            "check the cache directory's permissions");
    }
#else
    const auto ns = std::chrono::duration_cast<nanoseconds>(at.time_since_epoch()).count();
    const std::array<timespec, 2> times{
        timespec{0, UTIME_OMIT},
        timespec{static_cast<time_t>(ns / 1'000'000'000), static_cast<long>(ns % 1'000'000'000)}};
    if (::utimensat(AT_FDCWD, path.c_str(), times.data(), AT_SYMLINK_NOFOLLOW) != 0) {
        throw core::IoError("cache::set_modified_time",
                            "cannot set the time of '" + path.string() + "': " + os_error(errno),
                            "check the cache directory's permissions");
    }
#endif
}

UsageRead read_usage(const fs::path& cache_dir) {
    const fs::path path = cache_dir / last_used_file;
    const auto mtime = modified_time(path);
    if (!mtime) {
        return {};
    }
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    auto usage = parse_usage(text.str());
    if (!usage) {
        return {std::nullopt, "last-use stamp " + path.string() + " is unreadable"};
    }
    usage->last_used = *mtime;
    return {std::move(usage), {}};
}

void write_usage(const fs::path& cache_dir, const fs::path& root, const RootIdentity& identity,
                 WallTime at) {
    static std::atomic<unsigned> serial{0};
#if defined(_WIN32)
    const auto pid = ::_getpid();
#else
    const auto pid = ::getpid();
#endif
    // Unique per writer: concurrent opens of one cache each rename a whole file.
    const fs::path tmp = cache_dir / (std::string(last_used_file) + "." + std::to_string(pid) +
                                      "." + std::to_string(serial++) + ".tmp");
    try {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << stamp_magic << "\ndevice " << identity.device << "\ninode " << identity.inode
            << "\nbirth " << identity.birth_ns << "\nroot " << root.string() << "\n";
        out.close();
        if (!out) {
            throw core::IoError("cache::write_usage", "cannot write '" + tmp.string() + "'",
                                "check the cache directory's permissions and free space");
        }
        set_modified_time(tmp, at);
        if (const auto ec = core::move_file(tmp, cache_dir / last_used_file)) {
            throw core::IoError("cache::write_usage",
                                "cannot rename '" + tmp.string() + "': " + ec.message(),
                                "check the cache directory's permissions");
        }
    } catch (const core::IoError&) {
        std::error_code ignored;
        fs::remove(tmp, ignored); // the next try has another name
        throw;
    }
}

bool long_ago(WallTime last, WallTime now, std::chrono::seconds interval) noexcept {
    return now - last >= interval || last - now >= interval;
}

void touch_usage(const fs::path& cache_dir, WallTime now) {
    const fs::path path = cache_dir / last_used_file;
    if (const auto last = modified_time(path); last && long_ago(*last, now, stamp_interval)) {
        set_modified_time(path, now);
    }
}

UsageStamp::UsageStamp(fs::path cache_dir, fs::path root, WallTime now)
    : dir_(std::move(cache_dir)), root_(std::move(root)) {
    const auto id = root_identity(root_);
    if (!id) {
        throw core::IoError("cache::UsageStamp", "workspace root '" + root_.string() + "' is gone",
                            "pass an existing directory");
    }
    identity_ = *id;
    const UsageRead read = read_usage(dir_);
    if (!read.usage) {
        write(now);
        return;
    }
    const Usage& seen = *read.usage;
    if (seen.root != root_.string()) {
        replaced_ = "this cache is of '" + seen.root + "', not of '" + root_.string() + "'";
        return;
    }
    if (!same_tree(seen.identity, identity_)) {
        replaced_ = "the workspace root was replaced since this cache was made (" + seen.root +
                    " was " + describe(seen.identity) + ", " + root_.string() + " is " +
                    describe(identity_) + ")";
        return;
    }
    if (seen.identity.device != identity_.device) {
        write(now); // for the sweep of a version that compares it
        return;
    }
    last_ = seen.last_used;
    note_use(now);
}

void UsageStamp::note_use(WallTime now) {
    if (!replaced_.empty() || !long_ago(last_, now, stamp_interval)) {
        return;
    }
    if (!there()) {
        write(now);
        return;
    }
    try {
        set_modified_time(dir_ / last_used_file, now);
        problem_.clear();
    } catch (const core::IoError& e) {
        problem_ = e.problem();
    }
    last_ = now; // either way: once an hour
}

void UsageStamp::note_written(WallTime now) {
    if (replaced_.empty() && there()) {
        note_use(now);
    } else if (write(now)) {
        replaced_.clear();
    }
}

bool UsageStamp::there() const {
    return modified_time(dir_ / last_used_file).has_value();
}

bool UsageStamp::write(WallTime now) {
    last_ = now;
    try {
        write_usage(dir_, root_, identity_, now);
        problem_.clear();
    } catch (const core::IoError& e) {
        problem_ = e.problem();
    }
    return problem_.empty();
}

} // namespace ulsp::cache
