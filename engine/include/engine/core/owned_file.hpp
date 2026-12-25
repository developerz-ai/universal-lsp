// Files ulsp writes and reads in places somebody else can reach first: a report
// beside the user's files, the crash directory. Each call decides what is there
// in the same system call that opens it, so nothing can change between a check
// and its use, and none follows a link or waits on a FIFO.
#ifndef ULSP_ENGINE_CORE_OWNED_FILE_HPP
#define ULSP_ENGINE_CORE_OWNED_FILE_HPP

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

    /// Waits until the disk has it: before a rename over a file that must not turn empty when
    /// the power goes. Throws IoError.
    void sync();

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

/// Which bytes `read_regular_file` reads when the file holds more than asked for.
enum class Part : std::uint8_t { head, tail };

/// At most `max_bytes` of `path` (its first, or with Part::tail its last) when it
/// is a regular file itself; nullopt when nothing is there, or a link, a
/// directory, a FIFO or a device is. Never blocks: a FIFO is opened non-blocking
/// and refused once the handle says what it is.
std::optional<std::string> read_regular_file(const std::filesystem::path& path,
                                             std::size_t max_bytes, Part part = Part::head);

/// A directory of this user's own that nobody else can write, held open. Every
/// entry is listed, read, replaced and removed relative to the handle (openat,
/// unlinkat, renameat; on Windows NtCreateFile with the handle as RootDirectory),
/// never through a path, so a name on the way to it being swapped for a link
/// afterwards moves nothing. A name with a separator, "." or ".." is refused.
class OwnedDir {
public:
    /// nullopt unless `path` is such a directory itself, not a link to one: owned
    /// by this user, writable by nobody else (POSIX mode bits, which on Linux
    /// carry an ACL's mask; on macOS no extended ACL entry allows anything,
    /// as only deny entries are trusted; on Windows owned by this user, writable by nobody but it,
    /// SYSTEM and Administrators).
    static std::optional<OwnedDir> open(const std::filesystem::path& path);

    /// The names `wanted` accepts that are regular files in it, sorted: no link,
    /// no FIFO, no directory. `wanted` sees each name first, so what it refuses
    /// costs no system call.
    std::vector<std::string>
    regular_files(const std::function<bool(std::string_view)>& wanted) const;

#if defined(_WIN32)
    /// The handle, for a writer that cannot call this class (a crash handler).
    void* native() const noexcept { return handle_.get(); }
#else
    int native() const noexcept { return handle_.get(); }
#endif

    /// At most `max_bytes` of a regular file in it; nullopt for anything else.
    std::optional<std::string> read(std::string_view name, std::size_t max_bytes) const;

    /// Removes a file in it (a link, not what it names). Never throws.
    void remove(std::string_view name) const noexcept;

    /// Makes `name` a regular file holding `text`: written owner-only under a new
    /// name, then renamed over `name`, replacing a link there, never writing
    /// through one. Throws IoError; a staged file never stays behind.
    void replace(std::string_view name, std::string_view text) const;

private:
    explicit OwnedDir(std::filesystem::path path) : path_(std::move(path)) {}

    std::filesystem::path path_;
#if defined(_WIN32)
    WinHandle handle_;
#else
    UniqueFd handle_;
#endif
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_OWNED_FILE_HPP
