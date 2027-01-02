// A file of the repository, a block of it at a time: below its root, and through no link, as
// core::MappedFile::open_beneath reads one whole.
#ifndef ULSP_ENGINE_SRC_INDEX_FILE_BLOCKS_HPP
#define ULSP_ENGINE_SRC_INDEX_FILE_BLOCKS_HPP

#include "engine/core/beneath.hpp"
#include "engine/core/handles.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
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

namespace ulsp::indexer {

class FileBlocks {
public:
    /// What a save changes, one of them at the least.
    struct Stamp {
        std::uint64_t size = 0;
        std::int64_t seconds = 0; // on Windows all of the time
        std::int64_t nanoseconds = 0;

        friend bool operator==(const Stamp&, const Stamp&) = default;
    };

#if defined(_WIN32)
    FileBlocks(const std::filesystem::path& root, const std::filesystem::path& relative) {
        const auto path = root / relative;
        std::error_code failed;
        if (!core::stays_beneath(root, relative) ||
            std::filesystem::symlink_status(path, failed).type() !=
                std::filesystem::file_type::regular) {
            return;
        }
        file_ = core::own_handle(::CreateFileW(
            path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (file_ && !core::opened_beneath(root, file_.get())) {
            file_.reset();
        }
    }

    /// Nothing where it was not opened, or is no regular file.
    std::optional<Stamp> stamp() const {
        FILE_STANDARD_INFO size{};
        FILE_BASIC_INFO times{};
        if (!file_ || ::GetFileType(file_.get()) != FILE_TYPE_DISK ||
            !::GetFileInformationByHandleEx(file_.get(), FileStandardInfo, &size, sizeof(size)) ||
            !::GetFileInformationByHandleEx(file_.get(), FileBasicInfo, &times, sizeof(times))) {
            return std::nullopt;
        }
        return Stamp{static_cast<std::uint64_t>(size.EndOfFile.QuadPart),
                     times.LastWriteTime.QuadPart, 0};
    }

    /// How many of its next bytes came to `into`, 0 at the end; nothing: it cannot be read.
    std::optional<std::size_t> next(std::span<char> into) {
        DWORD got = 0;
        return ::ReadFile(file_.get(), into.data(), static_cast<DWORD>(into.size()), &got, nullptr)
                   ? std::optional(static_cast<std::size_t>(got))
                   : std::nullopt;
    }

private:
    core::WinHandle file_;
#else
    FileBlocks(const std::filesystem::path& root, const std::filesystem::path& relative) {
        const core::UniqueFd dir(::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        if (dir.valid()) { // O_NONBLOCK: a pipe without a writer is told by what it is
            file_ = core::open_beneath(dir.get(), relative, O_RDONLY | O_NONBLOCK);
        }
    }

    /// Nothing where it was not opened, or is no regular file.
    std::optional<Stamp> stamp() const {
        struct stat info {};

        if (!file_.valid() || ::fstat(file_.get(), &info) != 0 || !S_ISREG(info.st_mode)) {
            return std::nullopt;
        }
#if defined(__APPLE__)
        const timespec& written = info.st_mtimespec;
#else
        const timespec& written = info.st_mtim;
#endif
        return Stamp{static_cast<std::uint64_t>(info.st_size),
                     static_cast<std::int64_t>(written.tv_sec),
                     static_cast<std::int64_t>(written.tv_nsec)};
    }

    /// How many of its next bytes came to `into`, 0 at the end; nothing: it cannot be read.
    std::optional<std::size_t> next(std::span<char> into) {
        for (;;) {
            const auto got = ::read(file_.get(), into.data(), into.size());
            if (got >= 0) {
                return static_cast<std::size_t>(got);
            }
            if (errno != EINTR) {
                return std::nullopt;
            }
        }
    }

private:
    core::UniqueFd file_;
#endif
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILE_BLOCKS_HPP
