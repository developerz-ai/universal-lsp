#include "engine/core/mapped_file.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include "engine/core/handles.hpp"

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
                        std::string(step) + " '" + path.string() + "' failed: " + detail,
                        "check the path exists, is a regular file and is readable"));
}

Failure<IoError> too_large(const std::filesystem::path& path, std::uint64_t size) {
    return fail(IoError("core::MappedFile::open",
                        "'" + path.string() + "' is " + std::to_string(size) +
                            " bytes; engine offsets are 32-bit",
                        "exclude files over 4 GiB from the workspace (they are not source)"));
}

constexpr std::uint64_t max_size = std::numeric_limits<std::uint32_t>::max();

} // namespace

#if defined(_WIN32)

namespace {

struct WinHandle {
    HANDLE handle;

    ~WinHandle() {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
};

std::string last_error() {
    return std::system_category().message(static_cast<int>(GetLastError()));
}

} // namespace

Result<MappedFile> MappedFile::open(const std::filesystem::path& path,
                                    std::pmr::memory_resource* small_buffer) {
    const WinHandle file{CreateFileW(path.c_str(), GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (file.handle == INVALID_HANDLE_VALUE) {
        return io_failure(path, "open", last_error());
    }
    LARGE_INTEGER size{};
    if (GetFileType(file.handle) != FILE_TYPE_DISK || !GetFileSizeEx(file.handle, &size)) {
        return io_failure(path, "stat", "not a regular file");
    }
    const auto bytes = static_cast<std::uint64_t>(size.QuadPart);
    if (bytes > max_size) {
        return too_large(path, bytes);
    }
    MappedFile result(small_buffer);
    if (bytes < mmap_threshold || bytes == 0) {
        if (bytes == 0) {
            return result;
        }
        auto* data = result.allocate_buffer(static_cast<std::size_t>(bytes));
        DWORD got = 0;
        if (!ReadFile(file.handle, data, static_cast<DWORD>(bytes), &got, nullptr)) {
            return io_failure(path, "read", last_error());
        }
        result.buffer_size_ = got;
        return result;
    }
    const WinHandle mapping{CreateFileMappingW(file.handle, nullptr, PAGE_READONLY, 0, 0, nullptr)};
    if (mapping.handle == nullptr) {
        return io_failure(path, "map", last_error());
    }
    // Exactly the validated length: the mapping is sized from the file as it is
    // now, and a file that shrank since GetFileSizeEx fails here instead of
    // yielding a view shorter than `mapped_size_`.
    void* view = MapViewOfFile(mapping.handle, FILE_MAP_READ, 0, 0, static_cast<SIZE_T>(bytes));
    if (view == nullptr) {
        return io_failure(path, "map", last_error());
    }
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

Result<MappedFile> MappedFile::open(const std::filesystem::path& path,
                                    std::pmr::memory_resource* small_buffer) {
    // O_NONBLOCK: opening a FIFO with no writer would block before fstat can
    // reject it. It changes nothing for the regular files that get past fstat.
    const UniqueFd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    if (!fd.valid()) {
        return io_failure(path, "open", std::generic_category().message(errno));
    }

    struct stat info {};

    if (::fstat(fd.get(), &info) != 0) {
        return io_failure(path, "stat", std::generic_category().message(errno));
    }
    if (!S_ISREG(info.st_mode)) {
        return io_failure(path, "stat", "not a regular file");
    }
    const auto bytes = static_cast<std::uint64_t>(info.st_size);
    if (bytes > max_size) {
        return too_large(path, bytes);
    }
    MappedFile result(small_buffer);
    if (bytes < mmap_threshold) {
        // Size is a hint, not a promise: an agent may be rewriting the file
        // right now. Read to EOF or to the stat size, whichever comes first.
        const auto size = static_cast<std::size_t>(bytes);
        if (size == 0) {
            return result;
        }
        auto* data = result.allocate_buffer(size);
        std::size_t got = 0;
        while (got < size) {
            const ssize_t n = ::read(fd.get(), data + got, size - got);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0) {
                return io_failure(path, "read", std::generic_category().message(errno));
            }
            if (n == 0) {
                break;
            }
            got += static_cast<std::size_t>(n);
        }
        result.buffer_size_ = got;
        return result;
    }
    void* view =
        ::mmap(nullptr, static_cast<std::size_t>(bytes), PROT_READ, MAP_PRIVATE, fd.get(), 0);
    if (view == MAP_FAILED) {
        return io_failure(path, "mmap", std::generic_category().message(errno));
    }
    result.mapping_ = static_cast<char*>(view);
    result.mapped_size_ = static_cast<std::size_t>(bytes);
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

std::string_view MappedFile::view() const noexcept {
    if (mapping_ != nullptr) {
        return {mapping_, mapped_size_};
    }
    return buffer_ ? std::string_view(buffer_.get(), buffer_size_) : std::string_view{};
}

} // namespace ulsp::core
