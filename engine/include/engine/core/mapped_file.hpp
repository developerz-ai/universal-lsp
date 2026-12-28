// Owned file bytes. Only immutable engine cache files may be mapped.
// A buffered view also depends on the lifetime of its memory resource.
#ifndef ULSP_ENGINE_CORE_MAPPED_FILE_HPP
#define ULSP_ENGINE_CORE_MAPPED_FILE_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <memory_resource>
#include <stop_token>
#include <string>
#include <string_view>

namespace ulsp::core {

struct SourceRead {
    std::uint64_t max_bytes = std::numeric_limits<std::uint32_t>::max();
    std::stop_token stop{};
    std::pmr::memory_resource* memory = std::pmr::new_delete_resource();
};

struct SourceStamp {
    std::int64_t mtime_ns = 0;
    std::uint64_t inode = 0;
    std::int64_t change_ns = 0;
    bool operator==(const SourceStamp&) const = default;
};

class MappedFile {
public:
    static constexpr std::size_t mmap_threshold = std::size_t{64} << 10;

    /// Immutable engine cache only. Fails with `IoError` for a missing, unreadable or non-regular
    /// file, or one over 4 GiB (every engine offset is 32-bit: core/strong_id).
    static Result<MappedFile>
    open(const std::filesystem::path& path,
         std::pmr::memory_resource* small_buffer = std::pmr::new_delete_resource());

    /// Mutable regular files: never mapped. A detected write is retried a fixed
    /// number of times, then returned as source_changed, never as partial bytes.
    static Result<MappedFile> read_source(const std::filesystem::path& path,
                                          const SourceRead& options = {});
    static Result<MappedFile> read_source_beneath(const std::filesystem::path& root,
                                                  const std::filesystem::path& relative,
                                                  const SourceRead& options = {});

    SourceStamp source_stamp() const noexcept { return stamp_; }

    ~MappedFile();
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;

    std::string_view view() const noexcept;

    bool is_mapped() const noexcept { return mapping_ != nullptr; }

private:
    struct BufferRelease {
        std::pmr::memory_resource* resource;
        std::size_t capacity = 0;

        void operator()(char* bytes) const noexcept {
            resource->deallocate(bytes, capacity, alignof(char));
        }
    };

    explicit MappedFile(std::pmr::memory_resource* resource)
        : buffer_(nullptr, BufferRelease{resource}) {}

#if !defined(_WIN32)
    static Result<MappedFile> read(int file, const std::filesystem::path& path,
                                   std::pmr::memory_resource* small_buffer);
#endif
    char* allocate_buffer(std::size_t size);
    static Result<MappedFile> read_source_at(const std::filesystem::path& root,
                                             const std::filesystem::path& path, bool confined,
                                             const SourceRead& options);

    void unmap() noexcept;

    std::unique_ptr<char[], BufferRelease> buffer_;
    std::size_t buffer_size_ = 0;
    char* mapping_ = nullptr;
    std::size_t mapped_size_ = 0;
    SourceStamp stamp_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_MAPPED_FILE_HPP
