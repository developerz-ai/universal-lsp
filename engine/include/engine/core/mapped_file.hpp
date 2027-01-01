// Read-only file contents.
//
// `open` and `open_beneath` read the file into memory, whatever its size. An editor or a formatter
// saves in place: it cuts the file to nothing and writes it again. Read from a mapping, that is a
// SIGBUS, and one process serves every session. Read into memory it is a file that was written
// meanwhile, which is noticed and read again.
//
// `map` is for what nobody writes in place: the files of ulsp's own cache, each written once under
// a name of its own (docs/engine/cache.md). Guard: scripts/lint/mapped-files.ts.
//
// `view()` is valid while the `MappedFile` lives; when the buffer of a small file (below 64 KiB)
// came from an arena, the job's on the hot path, also only while that `ArenaScope` is open.
#ifndef ULSP_ENGINE_CORE_MAPPED_FILE_HPP
#define ULSP_ENGINE_CORE_MAPPED_FILE_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>

namespace ulsp::core {

class MappedFile {
public:
    static constexpr std::size_t mmap_threshold = std::size_t{64} << 10;
    /// Every engine offset is 32-bit (core/strong_id).
    static constexpr std::uint64_t max_size = std::numeric_limits<std::uint32_t>::max();

    /// Fails with `IoError` for a missing, unreadable or non-regular file, or one over `most`
    /// bytes. What it is and how large is asked of the file that was opened, before it is read.
    static Result<MappedFile>
    open(const std::filesystem::path& path,
         std::pmr::memory_resource* small_buffer = std::pmr::new_delete_resource(),
         std::uint64_t most = max_size);

    /// `open` of a path the index names: `relative` below `root`, refused when it
    /// or a directory on the way is a link by now (core/beneath.hpp). On Windows that is
    /// looked at before the file is opened, and after it whether what was opened is below `root`.
    static Result<MappedFile>
    open_beneath(const std::filesystem::path& root, const std::filesystem::path& relative,
                 std::pmr::memory_resource* small_buffer = std::pmr::new_delete_resource(),
                 std::uint64_t most = max_size);

    /// Read at most `limit` bytes, or less for a short file. No mapping or whole-file allocation.
    /// Like open_beneath, checks confinement and regular file type, even with a zero limit.
    /// A file changed during the read is an I/O error.
    static Result<std::string> prefix_beneath(const std::filesystem::path& root,
                                              const std::filesystem::path& relative,
                                              std::size_t limit);

    /// A file that is written once and only ever removed: from 64 KiB on an mmap, for the pages
    /// that are asked for and no others. A page that the disk does not give back, or that is past
    /// the end of a file cut short since, ends the process that reads it: ask `readable` first.
    static Result<MappedFile> map(const std::filesystem::path& path);

    ~MappedFile();
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;

    std::string_view view() const noexcept;

    bool is_mapped() const noexcept { return mapping_ != nullptr; }

    /// Whether the system has `length` bytes from `offset` on to give, and brings them into memory.
    /// False only when it said no; true where it has no such question (before Linux 5.14, macOS,
    /// Windows). A yes is about now: it may drop a page again, and fail to read it back.
    bool readable(std::size_t offset, std::size_t length) const noexcept;

    bool readable() const noexcept { return readable(0, mapped_size_); }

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

#if defined(_WIN32)
    using NativeFile = void*;
#else
    using NativeFile = int;
#endif
    static Result<MappedFile> copy(NativeFile file, const std::filesystem::path& path,
                                   std::pmr::memory_resource* small_buffer, std::uint64_t most);
    char* allocate_buffer(std::size_t size);

    void unmap() noexcept;

    std::unique_ptr<char[], BufferRelease> buffer_;
    std::size_t buffer_size_ = 0;
    char* mapping_ = nullptr;
    std::size_t mapped_size_ = 0;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_MAPPED_FILE_HPP
