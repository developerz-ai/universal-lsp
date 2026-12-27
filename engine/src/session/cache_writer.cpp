#include "engine/session/cache_writer.hpp"

#include "engine/cache/location.hpp"
#include "engine/core/error.hpp"

#include <array>
#include <system_error>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif
#if defined(__linux__)
#include <sys/inotify.h>
#include <unistd.h>
#endif

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

} // namespace

CacheWriterLock::CacheWriterLock(const fs::path& cache_dir) : file_(cache_dir / writer_lock_file) {}

bool CacheWriterLock::try_acquire() {
    if (lost()) {
        // First: where Windows deletes a file only once nobody has it open (FAT, a share), this
        // handle is what keeps the name from being used again.
        lock_.reset();
        lost_ = true;
    }
    if (!lock_) {
        try {
            lock_ = core::FileLock::try_lock(file_);
            lost_ = false;
        } catch (const core::IoError& e) {
            throw core::IoError("session::CacheWriterLock", e.problem(),
                                "check the cache directory's permissions, or set XDG_CACHE_HOME "
                                "to a directory on a local disk");
        }
    }
    return held();
}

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
    watch_directory();
#endif
}

#if defined(__linux__)
void CheckpointWatch::watch_directory() {
    if (inotify_.valid() &&
        ::inotify_add_watch(inotify_.get(), file_.parent_path().c_str(),
                            IN_MOVED_TO | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE) < 0) {
        inotify_ = core::UniqueFd(); // the stat path still answers
    }
}
#endif

bool CheckpointWatch::changed() {
#if defined(__linux__)
    if (inotify_.valid()) {
        std::array<char, 4096> events{};
        bool any = false;
        while (::read(inotify_.get(), events.data(), events.size()) > 0) {
            any = true;
        }
        if (!any) {
            return false; // nothing moved in the directory: no stat needed
        }
        watch_directory(); // it may have been deleted, and made anew: the same path, another watch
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
