#include "engine/core/owned_file.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/core/private_dir.hpp"

#include <algorithm>
#include <cstdint>
#include <random>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace ulsp::core {
namespace {

namespace fs = std::filesystem;

std::string text_of(const fs::path& path) {
    return path_to_utf8(path);
}

} // namespace

NewFile::NewFile(const fs::path& path) : path_(path) {
#if defined(_WIN32)
    // CREATE_NEW fails on any name that exists; FILE_FLAG_OPEN_REPARSE_POINT
    // keeps a reparse point from being created through.
    // Owner-only from creation, whatever the directory would have it inherit.
    const WinLocal descriptor = owner_only_descriptor(false);
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor.get(), FALSE};
    file_ =
        own_handle(::CreateFileW(path.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file_) {
        const DWORD error = ::GetLastError();
        if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) {
            throw FileExists("core::NewFile", "'" + text_of(path) + "' exists",
                             "pass a name nothing has yet");
        }
        throw IoError("core::NewFile",
                      "cannot create '" + text_of(path) + "' (Windows error " +
                          std::to_string(error) + ")",
                      "pass a file in a writable directory");
    }
#else
    // O_EXCL with O_CREAT refuses a symlink too, a dangling one included.
    file_ =
        UniqueFd(::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (!file_.valid()) {
        const int error = errno;
        if (error == EEXIST) {
            throw FileExists("core::NewFile", "'" + text_of(path) + "' exists",
                             "pass a name nothing has yet");
        }
        throw IoError("core::NewFile",
                      "cannot create '" + text_of(path) +
                          "': " + std::system_category().message(error),
                      "pass a file in a writable directory");
    }
#endif
}

void NewFile::write(std::string_view text) {
    while (!text.empty()) {
#if defined(_WIN32)
        DWORD put = 0;
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(text.size(), 1U << 30U));
        const bool ok = file_ && ::WriteFile(file_.get(), text.data(), chunk, &put, nullptr) != 0;
        if (!ok || put == 0) {
#else
        const ssize_t put = file_.valid() ? ::write(file_.get(), text.data(), text.size()) : -1;
        if (put < 0 && errno == EINTR) {
            continue;
        }
        if (put <= 0) {
#endif
            throw IoError("core::NewFile", "cannot write '" + text_of(path_) + "'",
                          "free space on its disk, or pass a file elsewhere");
        }
        text.remove_prefix(static_cast<std::size_t>(put));
    }
}

void NewFile::close() {
#if defined(_WIN32)
    const bool ok = !file_ || ::FlushFileBuffers(file_.get()) != 0;
    file_.reset();
#else
    const bool ok = !file_.valid() || file_.close();
#endif
    if (!ok) {
        throw IoError("core::NewFile", "cannot finish writing '" + text_of(path_) + "'",
                      "free space on its disk, or pass a file elsewhere");
    }
}

namespace {

#if defined(_WIN32)
using Native = HANDLE;

/// Whether `file` is a regular file on disk, not a directory or a reparse point.
bool regular(Native file) {
    BY_HANDLE_FILE_INFORMATION info{};
    return ::GetFileType(file) == FILE_TYPE_DISK &&
           ::GetFileInformationByHandle(file, &info) != 0 &&
           (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0;
}

WinHandle open_existing(const fs::path& path) {
    return own_handle(::CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
}
#else
using Native = int;

bool regular(Native file) {
    struct stat st {};

    return ::fstat(file, &st) == 0 && S_ISREG(st.st_mode);
}
#endif

/// At most `max_bytes` of the regular file `file` is open on, from where `part` says.
std::optional<std::string> read_open(Native file, std::size_t max_bytes, Part part) {
    if (!regular(file)) {
        return std::nullopt;
    }
    std::string out(max_bytes, '\0');
    std::size_t got = 0;
#if defined(_WIN32)
    LARGE_INTEGER size{};
    if (part == Part::tail && ::GetFileSizeEx(file, &size) != 0 &&
        static_cast<std::uint64_t>(size.QuadPart) > max_bytes) {
        LARGE_INTEGER at{};
        at.QuadPart = size.QuadPart - static_cast<LONGLONG>(max_bytes);
        ::SetFilePointerEx(file, at, nullptr, FILE_BEGIN);
    }
    while (got < out.size()) {
        DWORD read = 0;
        const auto want = static_cast<DWORD>(std::min<std::size_t>(out.size() - got, 1U << 30U));
        if (::ReadFile(file, out.data() + got, want, &read, nullptr) == 0 || read == 0) {
            break;
        }
        got += read;
    }
#else
    struct stat st {};

    if (part == Part::tail && ::fstat(file, &st) == 0 &&
        static_cast<std::uint64_t>(st.st_size) > max_bytes) {
        ::lseek(file, st.st_size - static_cast<off_t>(max_bytes), SEEK_SET);
    }
    while (got < out.size()) {
        const ssize_t read = ::read(file, out.data() + got, out.size() - got);
        if (read < 0 && errno == EINTR) {
            continue;
        }
        if (read <= 0) {
            break;
        }
        got += static_cast<std::size_t>(read);
    }
#endif
    out.resize(got);
    return out;
}

std::string staged_name(std::string_view name) {
    std::random_device random;
    return std::string(name) + ".new-" + std::to_string(random()) + std::to_string(random());
}

} // namespace

std::optional<std::string> read_regular_file(const fs::path& path, std::size_t max_bytes,
                                             Part part) {
#if defined(_WIN32)
    const WinHandle file = open_existing(path);
    return file ? read_open(file.get(), max_bytes, part) : std::nullopt;
#else
    // O_NONBLOCK: opening a FIFO with no writer returns at once; read_open refuses it.
    const UniqueFd file(::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    return file.valid() ? read_open(file.get(), max_bytes, part) : std::nullopt;
#endif
}

std::optional<OwnedDir> OwnedDir::open(const fs::path& path) {
    OwnedDir dir(path);
#if defined(_WIN32)
    // No FILE_SHARE_DELETE: while this is open the directory is neither renamed
    // nor removed, so its path keeps naming it.
    dir.handle_ = own_handle(
        ::CreateFileW(path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!dir.handle_ || !owner_controls_recovery(dir.handle_.get(), true)) {
        return std::nullopt;
    }
#else
    dir.handle_ = UniqueFd(::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));

    struct stat st {};

    if (!dir.handle_.valid() || ::fstat(dir.handle_.get(), &st) != 0 || !S_ISDIR(st.st_mode) ||
        st.st_uid != ::geteuid() || (st.st_mode & 0022U) != 0) {
        return std::nullopt;
    }
#endif
    return dir;
}

std::vector<std::string> OwnedDir::regular_files() const {
    std::vector<std::string> names;
#if defined(_WIN32)
    std::error_code ec;
    for (fs::directory_iterator it(path_, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->symlink_status(ec).type() == fs::file_type::regular) {
            names.push_back(path_to_utf8(it->path().filename()));
        }
    }
#else
    // A listing of its own: closedir closes the descriptor it is given.
    UniqueFd listing(::openat(handle_.get(), ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    DIR* const raw = listing.valid() ? ::fdopendir(listing.get()) : nullptr;
    if (raw == nullptr) {
        return names;
    }
    (void)listing.release();
    const Handle<DIR, ::closedir> entries(raw);
    while (const dirent* entry = ::readdir(entries.get())) {
        struct stat st {};

        if (::fstatat(handle_.get(), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISREG(st.st_mode)) {
            names.emplace_back(entry->d_name);
        }
    }
#endif
    std::ranges::sort(names);
    return names;
}

std::optional<std::string> OwnedDir::read(std::string_view name, std::size_t max_bytes) const {
#if defined(_WIN32)
    const WinHandle file = open_existing(path_ / path_from_utf8(name));
    return file ? read_open(file.get(), max_bytes, Part::head) : std::nullopt;
#else
    const UniqueFd file(::openat(handle_.get(), std::string(name).c_str(),
                                 O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    return file.valid() ? read_open(file.get(), max_bytes, Part::head) : std::nullopt;
#endif
}

void OwnedDir::remove(std::string_view name) const noexcept {
#if defined(_WIN32)
    std::error_code ignored; // another process may have removed it
    fs::remove(path_ / path_from_utf8(name), ignored);
#else
    (void)::unlinkat(handle_.get(), std::string(name).c_str(), 0);
#endif
}

void OwnedDir::replace(std::string_view name, std::string_view text) const {
    const std::string staged = staged_name(name);
    bool done = false;
#if defined(_WIN32)
    const fs::path staged_path = path_ / path_from_utf8(staged);
    const fs::path target = path_ / path_from_utf8(name);
    try {
        NewFile file(staged_path);
        file.write(text);
        file.close();
        done = ::MoveFileExW(staged_path.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    } catch (const IoError&) {
        done = false; // reported below, as one failure
    }
#else
    UniqueFd file(::openat(handle_.get(), staged.c_str(),
                           O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    done = file.valid();
    for (std::string_view rest = text; done && !rest.empty();) {
        const ssize_t put = ::write(file.get(), rest.data(), rest.size());
        if (put < 0 && errno == EINTR) {
            continue;
        }
        done = put > 0;
        rest.remove_prefix(done ? static_cast<std::size_t>(put) : 0U);
    }
    done = done && file.close() &&
           ::renameat(handle_.get(), staged.c_str(), handle_.get(), std::string(name).c_str()) == 0;
#endif
    if (!done) {
        remove(staged);
        throw IoError("core::OwnedDir",
                      "cannot replace '" + text_of(path_ / path_from_utf8(name)) + "'",
                      "make its directory writable, and free space on its disk");
    }
}

} // namespace ulsp::core
