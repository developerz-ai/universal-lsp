// Files ulsp writes and reads in places somebody else can reach first: a report
// beside the user's files, the crash directory. Each call decides what is there
// in the same system call that opens it, so nothing can change between a check
// and its use, and none follows a link or waits on a FIFO.
#ifndef ULSP_ENGINE_CORE_OWNED_FILE_HPP
#define ULSP_ENGINE_CORE_OWNED_FILE_HPP

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::core {

/// Something is already at the path a `NewFile` was to create: a file, a
/// directory, a link (a dangling one too).
class FileExists final : public IoError {
public:
    using IoError::IoError;
};

/// A file this process created, written by it alone; closed on scope exit.
class NewFile {
public:
    /// Creates `path` (mode 0600 on POSIX) when nothing is there: O_EXCL |
    /// O_NOFOLLOW, CREATE_NEW on Windows. Throws FileExists, or IoError when it
    /// cannot be created at all.
    explicit NewFile(const std::filesystem::path& path);
    ~NewFile() = default;
    NewFile(const NewFile&) = delete;
    NewFile& operator=(const NewFile&) = delete;
    NewFile(NewFile&&) = delete;
    NewFile& operator=(NewFile&&) = delete;

    /// All of `text`; throws IoError naming the file when it cannot.
    void write(std::string_view text);

    /// Closes it now, so a lost write (a full quota) is an IoError and not silence.
    void close();

private:
    std::filesystem::path path_;
#if defined(_WIN32)
    WinHandle file_;
#else
    UniqueFd file_;
#endif
};

/// At most `max_bytes` of `path` when it is a regular file itself; nullopt when
/// nothing is there, or a link, a directory, a FIFO or a device is. Never blocks.
std::optional<std::string> read_regular_file(const std::filesystem::path& path,
                                             std::size_t max_bytes);

/// Makes `dir`/`name` a regular file holding `text`, atomically: written under a
/// new name of its own, then renamed over `name`, which replaces a link there and
/// never writes through it. Throws IoError; a staged file never stays behind.
void replace_file(const std::filesystem::path& dir, std::string_view name, std::string_view text);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_OWNED_FILE_HPP
