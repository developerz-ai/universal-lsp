#include "engine/core/owned_file.hpp"

#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <random>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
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
    file_ =
        own_handle(::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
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

std::optional<std::string> read_regular_file(const fs::path& path, std::size_t max_bytes) {
    std::string out(max_bytes, '\0');
    std::size_t got = 0;
#if defined(_WIN32)
    const WinHandle file = own_handle(::CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || ::GetFileType(file.get()) != FILE_TYPE_DISK ||
        ::GetFileInformationByHandle(file.get(), &info) == 0 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
        return std::nullopt;
    }
    while (got < out.size()) {
        DWORD read = 0;
        const auto want = static_cast<DWORD>(std::min<std::size_t>(out.size() - got, 1U << 30U));
        if (::ReadFile(file.get(), out.data() + got, want, &read, nullptr) == 0 || read == 0) {
            break;
        }
        got += read;
    }
#else
    // O_NONBLOCK: opening a FIFO with no writer returns at once; fstat then refuses it.
    const UniqueFd file(::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));

    struct stat st {};

    if (!file.valid() || ::fstat(file.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
        return std::nullopt;
    }
    while (got < out.size()) {
        const ssize_t read = ::read(file.get(), out.data() + got, out.size() - got);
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

void replace_file(const fs::path& dir, std::string_view name, std::string_view text) {
    std::random_device random;
    const fs::path staged =
        dir / (std::string(name) + ".new-" + std::to_string(random()) + std::to_string(random()));
    NewFile file(staged); // nothing staged yet when this throws
    std::error_code ec;
    try {
        file.write(text);
        file.close();
    } catch (const IoError&) {
        fs::remove(staged, ec); // the error that got us here is the one to report
        throw;
    }
    fs::rename(staged, dir / name, ec); // replaces the name itself, a link included
    if (ec) {
        const std::string problem = ec.message();
        fs::remove(staged, ec);
        throw IoError("core::replace_file",
                      "cannot replace '" + text_of(dir / name) + "': " + problem,
                      "make its directory writable");
    }
}

} // namespace ulsp::core
