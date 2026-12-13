#include "engine/session/cache_writer.hpp"

#include "engine/cache/location.hpp"
#include "engine/core/error.hpp"

#include <array>
#include <cerrno>
#include <string>
#include <system_error>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include <sys/inotify.h>
#endif

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

} // namespace

#if defined(_WIN32)

CacheWriterLock::CacheWriterLock(const fs::path& cache_dir) {
    const fs::path path = cache_dir / writer_lock_file;
    file_ = core::own_handle(::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file_) {
        throw core::IoError("session::CacheWriterLock", "cannot open '" + path.string() + "'",
                            "check the cache directory's permissions");
    }
}

CacheWriterLock::~CacheWriterLock() {
    release(); // before the handle closes: Windows unlocks only eventually after that
}

bool CacheWriterLock::try_acquire() {
    if (!held_) {
        OVERLAPPED at{};
        held_ = ::LockFileEx(file_.get(), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1,
                             0, &at) != 0;
    }
    return held_;
}

void CacheWriterLock::release() noexcept {
    if (held_) {
        OVERLAPPED at{};
        ::UnlockFileEx(file_.get(), 0, 1, 0, &at);
        held_ = false;
    }
}

#else

CacheWriterLock::CacheWriterLock(const fs::path& cache_dir) {
    const fs::path path = cache_dir / writer_lock_file;
    file_ = core::UniqueFd(::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600));
    if (!file_.valid()) {
        throw core::IoError("session::CacheWriterLock",
                            "cannot open '" + path.string() +
                                "': " + std::system_category().message(errno),
                            "check the cache directory's permissions");
    }
}

CacheWriterLock::~CacheWriterLock() = default;

bool CacheWriterLock::try_acquire() {
    if (!held_) {
        held_ = ::flock(file_.get(), LOCK_EX | LOCK_NB) == 0;
    }
    return held_;
}

void CacheWriterLock::release() noexcept {
    if (held_) {
        ::flock(file_.get(), LOCK_UN);
        held_ = false;
    }
}

#endif

std::optional<FileIdentity> identify(const fs::path& file) {
#if defined(_WIN32)
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    if (ec) {
        return std::nullopt;
    }
    const auto time = fs::last_write_time(file, ec);
    return FileIdentity{0, size, static_cast<std::int64_t>(time.time_since_epoch().count())};
#else
    struct stat st {};

    if (::stat(file.c_str(), &st) != 0) {
        return std::nullopt;
    }
#if defined(__APPLE__)
    const auto& mtime = st.st_mtimespec;
#else
    const auto& mtime = st.st_mtim;
#endif
    return FileIdentity{static_cast<std::uint64_t>(st.st_ino),
                        static_cast<std::uint64_t>(st.st_size),
                        static_cast<std::int64_t>(mtime.tv_sec) * 1'000'000'000 + mtime.tv_nsec};
#endif
}

CheckpointWatch::CheckpointWatch(const fs::path& cache_dir)
    : file_(cache_dir / cache::index_file), seen_(identify(file_)) {
#if defined(__linux__)
    inotify_ = core::UniqueFd(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
    if (inotify_.valid() &&
        ::inotify_add_watch(inotify_.get(), cache_dir.c_str(),
                            IN_MOVED_TO | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE) < 0) {
        inotify_ = core::UniqueFd(); // the stat path still answers
    }
#endif
}

bool CheckpointWatch::changed() {
#if !defined(_WIN32)
    if (inotify_.valid()) {
        std::array<char, 4096> events{};
        bool any = false;
        while (::read(inotify_.get(), events.data(), events.size()) > 0) {
            any = true;
        }
        if (!any) {
            return false; // nothing moved in the directory: no stat needed
        }
    }
#endif
    auto now = identify(file_);
    if (now == seen_) {
        return false;
    }
    seen_ = now;
    return now.has_value();
}

} // namespace ulsp::session
