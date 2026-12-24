// Read-only file contents, the cheapest way for their size (ripgrep's
// heuristic): below 64 KiB a plain read() into memory from the caller's
// resource — the job arena on the hot path — above it an mmap.
//
// `view()` is valid while the `MappedFile` lives; when the small-file buffer
// came from an arena, also only while that `ArenaScope` is open.
//
// A mapped file truncated by another process while mapped raises SIGBUS on
// read. Accepted, as ripgrep accepts it: indexing reads each file once,
// briefly, and the alternative is copying every large file.
#ifndef ULSP_ENGINE_CORE_MAPPED_FILE_HPP
#define ULSP_ENGINE_CORE_MAPPED_FILE_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>

namespace ulsp::core {

class MappedFile {
public:
    static constexpr std::size_t mmap_threshold = std::size_t{64} << 10;

    /// Fails with `IoError` for a missing, unreadable or non-regular file, or
    /// one over 4 GiB (every engine offset is 32-bit: core/strong_id).
    static Result<MappedFile>
    open(const std::filesystem::path& path,
         std::pmr::memory_resource* small_buffer = std::pmr::new_delete_resource());

    /// `open` of a path the index names: `relative` below `root`, refused when it
    /// or a directory on the way is a link by now (core/beneath.hpp).
    static Result<MappedFile>
    open_beneath(const std::filesystem::path& root, const std::filesystem::path& relative,
                 std::pmr::memory_resource* small_buffer = std::pmr::new_delete_resource());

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

    void unmap() noexcept;

    std::unique_ptr<char[], BufferRelease> buffer_;
    std::size_t buffer_size_ = 0;
    char* mapping_ = nullptr;
    std::size_t mapped_size_ = 0;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_MAPPED_FILE_HPP
