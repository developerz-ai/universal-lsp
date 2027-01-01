#include "engine/core/mapped_file.hpp"

#include "core/meddle_with_read.hpp"
#include "engine/core/beneath.hpp"
#include "engine/core/file_time.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace ulsp::core {
namespace {

Failure<IoError> io_failure(const std::filesystem::path& path, std::string_view step,
                            const std::string& detail) {
    return fail(IoError("core::MappedFile::open",
                        std::string(step) + " '" + path_to_utf8(path) + "' failed: " + detail,
                        "check the path exists, is a regular file and is readable"));
}

Failure<IoError> too_large(const std::filesystem::path& path, std::uint64_t size,
                           std::uint64_t most) {
    return fail(IoError("core::MappedFile::open",
                        "'" + path_to_utf8(path) + "' is " + std::to_string(size) +
                            " bytes, over the limit of " + std::to_string(most),
                        "make it smaller: nobody writes a source or a configuration file as large "
                        "by hand"));
}

/// Read at once. Between two of them somebody may save the file.
constexpr std::size_t chunk = std::size_t{1} << 20;

/// How often a file is read that was written meanwhile, before the last bytes are taken as they
/// are.
constexpr int most_reads = 3;

/// What a save changes, one of them at the least.
struct Stamp {
    std::uint64_t size = 0;
    std::int64_t written = 0;
    std::int64_t changed = 0; // a tool may set `written` back

    friend bool operator==(const Stamp&, const Stamp&) = default;
};

#if defined(_WIN32)

using Native = HANDLE;

std::string last_error() {
    return std::system_category().message(static_cast<int>(GetLastError()));
}

Result<Stamp> stamp_of(Native file, const std::filesystem::path& path) {
    FILE_STANDARD_INFO size{};
    FILE_BASIC_INFO times{};
    if (GetFileType(file) != FILE_TYPE_DISK) {
        return io_failure(path, "stat", "not a regular file");
    }
    if (!GetFileInformationByHandleEx(file, FileStandardInfo, &size, sizeof(size)) ||
        !GetFileInformationByHandleEx(file, FileBasicInfo, &times, sizeof(times))) {
        return io_failure(path, "stat", last_error());
    }
    return Stamp{static_cast<std::uint64_t>(size.EndOfFile.QuadPart), times.LastWriteTime.QuadPart,
                 times.ChangeTime.QuadPart};
}

/// How many bytes from `offset` on came to `into`, 0 at the end; -1: it cannot be read.
std::int64_t read_at(Native file, char* into, std::size_t most, std::uint64_t offset) {
    OVERLAPPED at{};
    at.Offset = static_cast<DWORD>(offset);
    at.OffsetHigh = static_cast<DWORD>(offset >> 32);
    DWORD got = 0;
    if (ReadFile(file, into, static_cast<DWORD>(most), &got, &at)) {
        return got;
    }
    return GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
}

#else

using Native = int;

std::string last_error() {
    return std::generic_category().message(errno);
}

Result<Stamp> stamp_of(Native file, const std::filesystem::path& path) {
    struct stat info {};

    if (::fstat(file, &info) != 0) {
        return io_failure(path, "stat", last_error());
    }
    if (!S_ISREG(info.st_mode)) {
        return io_failure(path, "stat", "not a regular file");
    }
#if defined(__APPLE__)
    const timespec& written = info.st_mtimespec;
    const timespec& changed = info.st_ctimespec;
#else
    const timespec& written = info.st_mtim;
    const timespec& changed = info.st_ctim;
#endif
    return Stamp{static_cast<std::uint64_t>(info.st_size), file_time_ns(written),
                 file_time_ns(changed)};
}

/// How many bytes from `offset` on came to `into`, 0 at the end; -1: it cannot be read.
std::int64_t read_at(Native file, char* into, std::size_t most, std::uint64_t offset) {
    for (;;) {
        const ssize_t got = ::pread(file, into, most, static_cast<off_t>(offset));
        if (got >= 0 || errno != EINTR) {
            return got;
        }
    }
}

#endif

Result<std::string> prefix(Native file, const std::filesystem::path& path, std::size_t limit) {
    const auto before = stamp_of(file, path);
    if (!before) {
        return fail(before.error());
    }
    std::string text(static_cast<std::size_t>(std::min<std::uint64_t>(limit, before.value().size)),
                     '\0');
    for (std::size_t offset = 0; offset < text.size();) {
        const auto got =
            read_at(file, text.data() + offset, std::min(chunk, text.size() - offset), offset);
        if (got <= 0) {
            return io_failure(path, "read prefix", got == 0 ? "file shrank" : last_error());
        }
        offset += static_cast<std::size_t>(got);
    }
    const auto after = stamp_of(file, path);
    if (!after || after.value() != before.value()) {
        return io_failure(path, "read prefix", "file changed during the read");
    }
    return text;
}

} // namespace

std::atomic<void (*)()> meddle_with_read{nullptr};

Result<MappedFile> MappedFile::copy(NativeFile file, const std::filesystem::path& path,
                                    std::pmr::memory_resource* small_buffer, std::uint64_t most) {
    for (int reads = 1;; ++reads) {
        const auto before = stamp_of(file, path);
        if (!before) {
            return fail(before.error());
        }
        if (before.value().size > most) {
            return too_large(path, before.value().size, most);
        }
        const auto size = static_cast<std::size_t>(before.value().size);
        MappedFile result(size < mmap_threshold ? small_buffer : std::pmr::new_delete_resource());
        if (size != 0) {
            auto* data = result.allocate_buffer(size);
            while (result.buffer_size_ < size) {
                if (auto* meddle = meddle_with_read.load(std::memory_order_relaxed)) {
                    meddle();
                }
                const auto got =
                    read_at(file, data + result.buffer_size_,
                            std::min(chunk, size - result.buffer_size_), result.buffer_size_);
                if (got < 0) {
                    return io_failure(path, "read", last_error());
                }
                if (got == 0) {
                    break; // it was cut short
                }
                result.buffer_size_ += static_cast<std::size_t>(got);
            }
        }
        const auto after = stamp_of(file, path);
        if (!after) {
            return fail(after.error());
        }
        // Written meanwhile, the bytes may be of two versions. One that is written without a pause
        // is taken as it is: the write that goes on is seen like any other, and it is read again.
        if (after.value() == before.value() || reads == most_reads) {
            return result;
        }
    }
}

#if defined(_WIN32)

namespace {

WinHandle open_file(const std::filesystem::path& path) {
    return own_handle(CreateFileW(path.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
}

} // namespace

Result<MappedFile> MappedFile::open(const std::filesystem::path& path,
                                    std::pmr::memory_resource* small_buffer, std::uint64_t most) {
    const WinHandle file = open_file(path);
    if (!file) {
        return io_failure(path, "open", last_error());
    }
    return copy(file.get(), path, small_buffer, most);
}

Result<MappedFile> MappedFile::open_beneath(const std::filesystem::path& root,
                                            const std::filesystem::path& relative,
                                            std::pmr::memory_resource* small_buffer,
                                            std::uint64_t most) {
    const std::filesystem::path path = root / relative;
    std::error_code ec;
    if (!stays_beneath(root, relative) ||
        std::filesystem::symlink_status(path, ec).type() != std::filesystem::file_type::regular) {
        return io_failure(path, "open", "it, or a directory on the way, is a link or is gone");
    }
    const WinHandle file = open_file(path);
    if (!file) {
        return io_failure(path, "open", last_error());
    }
    if (!opened_beneath(root, file.get())) {
        return io_failure(path, "open", "it, or a directory on the way, has become a link");
    }
    return copy(file.get(), path, small_buffer, most);
}

Result<std::string> MappedFile::prefix_beneath(const std::filesystem::path& root,
                                               const std::filesystem::path& relative,
                                               std::size_t limit) {
    const auto path = root / relative;
    std::error_code ec;
    if (!stays_beneath(root, relative) ||
        std::filesystem::symlink_status(path, ec).type() != std::filesystem::file_type::regular) {
        return io_failure(path, "read prefix", "not a regular file beneath the root");
    }
    const auto file = open_file(path);
    if (!file || !opened_beneath(root, file.get())) {
        return io_failure(path, "read prefix", "file could not be opened beneath the root");
    }
    return prefix(file.get(), path, limit);
}

Result<MappedFile> MappedFile::map(const std::filesystem::path& path) {
    const WinHandle file = open_file(path);
    if (!file) {
        return io_failure(path, "open", last_error());
    }
    const auto stamp = stamp_of(file.get(), path);
    if (!stamp) {
        return fail(stamp.error());
    }
    const std::uint64_t bytes = stamp.value().size;
    if (bytes < mmap_threshold || bytes > max_size) {
        return copy(file.get(), path, std::pmr::new_delete_resource(), max_size);
    }
    const WinHandle mapping =
        own_handle(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY, 0, 0, nullptr));
    if (!mapping) {
        return io_failure(path, "map", last_error());
    }
    // Exactly the validated length: the mapping is sized from the file as it is
    // now, and a file that shrank since it was looked at fails here instead of
    // yielding a view shorter than `mapped_size_`.
    void* view = MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, static_cast<SIZE_T>(bytes));
    if (view == nullptr) {
        return io_failure(path, "map", last_error());
    }
    MappedFile result(std::pmr::new_delete_resource());
    result.mapping_ = static_cast<char*>(view);
    result.mapped_size_ = static_cast<std::size_t>(bytes);
    return result;
}

void MappedFile::unmap() noexcept {
    if (mapping_ != nullptr) {
        UnmapViewOfFile(mapping_);
    }
}

#else

namespace {

UniqueFd open_file(const std::filesystem::path& path) {
    // O_NONBLOCK: opening a FIFO with no writer would block before fstat can
    // reject it. It changes nothing for the regular files that get past fstat.
    return UniqueFd(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
}

} // namespace

Result<MappedFile> MappedFile::open(const std::filesystem::path& path,
                                    std::pmr::memory_resource* small_buffer, std::uint64_t most) {
    const UniqueFd fd = open_file(path);
    if (!fd.valid()) {
        return io_failure(path, "open", last_error());
    }
    return copy(fd.get(), path, small_buffer, most);
}

Result<MappedFile> MappedFile::open_beneath(const std::filesystem::path& root,
                                            const std::filesystem::path& relative,
                                            std::pmr::memory_resource* small_buffer,
                                            std::uint64_t most) {
    const UniqueFd dir(::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    const UniqueFd fd =
        dir.valid() ? core::open_beneath(dir.get(), relative, O_RDONLY | O_NONBLOCK) : UniqueFd();
    if (!fd.valid()) {
        return io_failure(root / relative, "open", last_error());
    }
    return copy(fd.get(), root / relative, small_buffer, most);
}

Result<std::string> MappedFile::prefix_beneath(const std::filesystem::path& root,
                                               const std::filesystem::path& relative,
                                               std::size_t limit) {
    const UniqueFd dir(::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    const UniqueFd fd =
        dir.valid() ? core::open_beneath(dir.get(), relative, O_RDONLY | O_NONBLOCK) : UniqueFd();
    if (!fd.valid()) {
        return io_failure(root / relative, "open", last_error());
    }
    return prefix(fd.get(), root / relative, limit);
}

Result<MappedFile> MappedFile::map(const std::filesystem::path& path) {
    const UniqueFd fd = open_file(path);
    if (!fd.valid()) {
        return io_failure(path, "open", last_error());
    }
    const auto stamp = stamp_of(fd.get(), path);
    if (!stamp) {
        return fail(stamp.error());
    }
    const std::uint64_t bytes = stamp.value().size;
    if (bytes < mmap_threshold || bytes > max_size) {
        return copy(fd.get(), path, std::pmr::new_delete_resource(), max_size);
    }
    void* view =
        ::mmap(nullptr, static_cast<std::size_t>(bytes), PROT_READ, MAP_PRIVATE, fd.get(), 0);
    if (view == MAP_FAILED) {
        return io_failure(path, "mmap", last_error());
    }
    MappedFile result(std::pmr::new_delete_resource());
    result.mapping_ = static_cast<char*>(view);
    result.mapped_size_ = static_cast<std::size_t>(bytes);
    if (auto* meddle = meddle_with_read.load(std::memory_order_relaxed)) {
        meddle();
    }
    return result;
}

void MappedFile::unmap() noexcept {
    if (mapping_ != nullptr) {
        // munmap only fails for an address range we did not map: a bug, and
        // there is nothing a destructor could do about it.
        (void)::munmap(mapping_, mapped_size_);
    }
}

#endif

char* MappedFile::allocate_buffer(std::size_t size) {
    auto* resource = buffer_.get_deleter().resource;
    auto* data = static_cast<char*>(resource->allocate(size, alignof(char)));
    buffer_ = decltype(buffer_)(data, BufferRelease{resource, size});
    return data;
}

MappedFile::~MappedFile() {
    unmap();
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : buffer_(std::move(other.buffer_)), buffer_size_(std::exchange(other.buffer_size_, 0)),
      mapping_(std::exchange(other.mapping_, nullptr)),
      mapped_size_(std::exchange(other.mapped_size_, 0)) {}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this != &other) {
        unmap();
        buffer_ = std::move(other.buffer_);
        buffer_size_ = std::exchange(other.buffer_size_, 0);
        mapping_ = std::exchange(other.mapping_, nullptr);
        mapped_size_ = std::exchange(other.mapped_size_, 0);
    }
    return *this;
}

bool MappedFile::readable(std::size_t offset, std::size_t length) const noexcept {
#if defined(__linux__)
    if (length == 0 || offset > mapped_size_ || length > mapped_size_ - offset) {
        return true; // nothing of a mapping: a copy is all here, and bounds are the caller's
    }
    constexpr int populate_read = 22; // MADV_POPULATE_READ, which older C libraries do not name
    const auto page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    const std::size_t begin = offset / page * page;
    while (::madvise(mapping_ + begin, offset + length - begin, populate_read) != 0) {
        if (errno != EINTR) {
            // Its two ways to say that reading a page would raise a signal. Any other (EINVAL: a
            // kernel without the call) says nothing of the file.
            return errno != EFAULT && errno != EHWPOISON;
        }
    }
#else
    static_cast<void>(offset);
    static_cast<void>(length);
#endif
    return true;
}

std::string_view MappedFile::view() const noexcept {
    if (mapping_ != nullptr) {
        return {mapping_, mapped_size_};
    }
    return buffer_ ? std::string_view(buffer_.get(), buffer_size_) : std::string_view{};
}

} // namespace ulsp::core
