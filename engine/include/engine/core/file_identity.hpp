// Which file a path names, as far as a stat can tell: enough to see that another one took its
// place, without reading either.
#ifndef ULSP_ENGINE_CORE_FILE_IDENTITY_HPP
#define ULSP_ENGINE_CORE_FILE_IDENTITY_HPP

#include <cstdint>
#include <filesystem>
#include <optional>

namespace ulsp::core {

struct FileIdentity {
    /// 0 on Windows, where size and time tell: two files as long, written within one tick of its
    /// clock (up to 16 ms), are the same there.
    std::uint64_t inode = 0;
    std::uint64_t size = 0;
    std::int64_t mtime_ns = 0;

    friend bool operator==(const FileIdentity&, const FileIdentity&) = default;
};

/// The identity of `file`; nullopt when it does not exist.
std::optional<FileIdentity> identify(const std::filesystem::path& file);

/// Whether `file` exists and is the one `known` was taken of; false where that is not known.
bool still_is(const std::filesystem::path& file, const std::optional<FileIdentity>& known);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_FILE_IDENTITY_HPP
