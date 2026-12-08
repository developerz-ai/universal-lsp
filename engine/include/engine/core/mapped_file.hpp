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

    ~MappedFile();
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;

    std::string_view view() const noexcept;

    bool is_mapped() const noexcept { return mapping_ != nullptr; }

private:
    explicit MappedFile(std::pmr::memory_resource* small_buffer) : buffer_(small_buffer) {}

    void unmap() noexcept;

    std::pmr::string buffer_;
    char* mapping_ = nullptr;
    std::size_t mapped_size_ = 0;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_MAPPED_FILE_HPP
