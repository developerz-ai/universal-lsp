// `ulix`: the engine cache's container file. The same principles as
// graph-lite's on-disk format — a fixed header, a section table, every
// section 8-byte aligned and XXH3-checksummed, verified eagerly before any
// byte is trusted — but separate code: graph-lite knows nothing of this
// consumer, and this file knows nothing of graph-lite's layout.
//
//   header   64 B   magic "ULIX\0\r\n\x1a", u32 format, u32 sections,
//                   u64 file size, u64 table xxh3, u64 header xxh3 (of bytes 0..32)
//   table    32 B per section: u32 id, u32 0, u64 offset, u64 length, u64 xxh3
//   payloads 8-byte aligned, in table order
//
// Not a contract (ADR 0014): a format change bumps `ulix_format` and old
// caches are rebuilt, never migrated.
#ifndef ULSP_ENGINE_CACHE_ULIX_HPP
#define ULSP_ENGINE_CACHE_ULIX_HPP

#include "engine/core/mapped_file.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::cache {

inline constexpr std::uint32_t ulix_format = 2;

/// Called before each step of an atomic write with the step's name; a test
/// throws from it to simulate a crash at that point.
using FaultHook = std::function<void(std::string_view step)>;

class UlixWriter {
public:
    void add(std::uint32_t id, std::string payload);

    /// The whole file, in memory.
    std::string bytes() const;

private:
    std::vector<std::pair<std::uint32_t, std::string>> sections_;
};

class UlixFile {
public:
    /// Maps and verifies the whole file. Throws `CacheRejected` for anything
    /// wrong: magic, format, size, any checksum, an overlapping section.
    static UlixFile open(const std::filesystem::path& path);

    /// The payload of section `id`; nullopt when absent.
    std::optional<std::string_view> section(std::uint32_t id) const;

    /// A required section; `CacheRejected` when absent.
    std::string_view require(std::uint32_t id, std::string_view name) const;

    std::size_t size() const noexcept { return file_.view().size(); }

private:
    explicit UlixFile(core::MappedFile file) : file_(std::move(file)) {}

    core::MappedFile file_;

    struct Entry {
        std::uint32_t id = 0;
        std::size_t offset = 0;
        std::size_t length = 0;
    };

    std::vector<Entry> sections_;
};

/// Writes `bytes` to `path` atomically: a sibling temp file, fsync, rename,
/// fsync of the directory. A crash at any step leaves the old `path` intact.
/// Throws `IoError` naming the path and the failing call.
void write_atomic(const std::filesystem::path& path, std::string_view bytes,
                  const FaultHook& fault = {});

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_ULIX_HPP
