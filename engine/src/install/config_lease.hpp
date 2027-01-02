// The exclusive lock on one client's install state, or on one staging directory.
// Private to engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_CONFIG_LEASE_HPP
#define ULSP_ENGINE_SRC_INSTALL_CONFIG_LEASE_HPP

#include "engine/core/handles.hpp"
#include "engine/core/private_dir.hpp"

#include <cstdint>
#include <filesystem>

#ifdef _WIN32
// Lean: the full header pulls in COM, whose `interface` macro breaks any later
// header that uses the word (DefinitionKind::interface).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace ulsp::install {

class ConfigLease {
public:
    enum class Mode : std::uint8_t { capture, inspect, client };

    ConfigLease(const std::filesystem::path& lock, Mode mode) {
#ifdef _WIN32
        if (mode == Mode::inspect) {
            parent_ = core::own_handle(
                ::CreateFileW(lock.parent_path().c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (!parent_) {
                busy_ = ::GetLastError() == ERROR_SHARING_VIOLATION;
            }
            if (!parent_ || !core::owner_controls_recovery(parent_.get(), true)) {
                trusted_ = false;
                return;
            }
        }
        const DWORD disposition = mode == Mode::client    ? OPEN_ALWAYS
                                  : mode == Mode::capture ? CREATE_NEW
                                                          : OPEN_EXISTING;
        handle_ = core::own_handle(
            CreateFileW(lock.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, disposition,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        absent_ = !handle_ && ::GetLastError() == ERROR_FILE_NOT_FOUND;
        if (mode == Mode::client && valid()) {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!::GetFileInformationByHandle(handle_.get(), &info) ||
                (info.dwFileAttributes &
                 (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
                info.nNumberOfLinks != 1) {
                handle_.reset();
            }
        }
#else
        const int creation = mode == Mode::client    ? O_CREAT
                             : mode == Mode::capture ? O_CREAT | O_EXCL
                                                     : 0;
        const int flags = O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_RDWR | creation;
        fd_ = core::UniqueFd(::open(lock.c_str(), flags, 0600));
        absent_ = !fd_.valid() && errno == ENOENT;
        if (fd_.valid()) {
            struct stat info {};

            if (::fstat(fd_.get(), &info) != 0 || !S_ISREG(info.st_mode) ||
                info.st_uid != ::geteuid() || info.st_nlink != 1 ||
                ::flock(fd_.get(), LOCK_EX | LOCK_NB) != 0) {
                fd_ = core::UniqueFd();
            }
        }
#endif
    }

    ~ConfigLease() = default;
    ConfigLease(const ConfigLease&) = delete;
    ConfigLease& operator=(const ConfigLease&) = delete;

    bool trusted() const noexcept { return trusted_; }

    bool busy() const noexcept { return busy_; }

    /// Nobody else has it. Where there is none nobody does: an edit makes it before the file that
    /// names the edit, and it goes only with the directory, maybe before that one.
    bool is_free() const noexcept { return valid() || absent_; }

    bool valid() const noexcept {
#ifdef _WIN32
        return handle_ != nullptr;
#else
        return fd_.valid();
#endif
    }

private:
    bool trusted_ = true;
    bool busy_ = false;
    bool absent_ = false;
#ifdef _WIN32
    core::WinHandle parent_;
    core::WinHandle handle_;
#else
    core::UniqueFd fd_;
#endif
};

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_CONFIG_LEASE_HPP
