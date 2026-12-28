#include "engine/core/mapped_file.hpp"

#include "engine/core/beneath.hpp"
#include "engine/core/handles.hpp"

#include <algorithm>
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

struct Observation {
    std::uint64_t size;
    SourceStamp stamp;
    bool operator==(const Observation&) const = default;
};

} // namespace

#if defined(_WIN32)

namespace {

std::string last_error() {
    return std::system_category().message(static_cast<int>(GetLastError()));
}

} // namespace

Result<MappedFile> MappedFile::open(const std::filesystem::path& path,
                                    std::pmr::memory_resource* small_buffer) {
    const WinHandle file = own_handle(CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) {
        return io_failure(path, "open", last_error());
    }
    LARGE_INTEGER size{};
    if (GetFileType(file.get()) != FILE_TYPE_DISK || !GetFileSizeEx(file.get(), &size)) {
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
        if (!ReadFile(file.get(), data, static_cast<DWORD>(bytes), &got, nullptr)) {
            return io_failure(path, "read", last_error());
        }
        result.buffer_size_ = got;
        return result;
    }
    const WinHandle mapping =
        own_handle(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY, 0, 0, nullptr));
    if (!mapping) {
        return io_failure(path, "map", last_error());
    }
    // Exactly the validated length: the mapping is sized from the file as it is
    // now, and a file that shrank since GetFileSizeEx fails here instead of
    // yielding a view shorter than `mapped_size_`.
    void* view = MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, static_cast<SIZE_T>(bytes));
    if (view == nullptr) {
        return io_failure(path, "map", last_error());
    }
    result.mapping_ = static_cast<char*>(view);
    result.mapped_size_ = static_cast<std::size_t>(bytes);
    return result;
}

namespace {

WinHandle source_handle(const std::filesystem::path& path, const std::filesystem::path& root,
                        const std::filesystem::path& relative, bool confined) {
    std::error_code ec;
    if (confined &&
        (!stays_beneath(root, relative) ||
         std::filesystem::symlink_status(path, ec).type() != std::filesystem::file_type::regular)) {
        return {};
    }
    return own_handle(CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, confined ? FILE_FLAG_OPEN_REPARSE_POINT : FILE_ATTRIBUTE_NORMAL, nullptr));
}

std::int64_t source_time(std::int64_t ticks) {
    constexpr std::int64_t epoch = 116'444'736'000'000'000;
    using Limits = std::numeric_limits<std::int64_t>;
    return ticks == 0
               ? 0
               : (std::clamp(ticks, Limits::min() / 100 + epoch, Limits::max() / 100 + epoch) -
                  epoch) *
                     100;
}

Result<Observation> observe(const WinHandle& file, const std::filesystem::path& path) {
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    if (GetFileType(file.get()) != FILE_TYPE_DISK ||
        !GetFileInformationByHandleEx(file.get(), FileBasicInfo, &basic, sizeof(basic)) ||
        !GetFileInformationByHandleEx(file.get(), FileStandardInfo, &standard, sizeof(standard))) {
        return io_failure(path, "stat", last_error());
    }
    if (standard.Directory || (basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return io_failure(path, "stat", "not a regular file");
    }
    return Observation{
        static_cast<std::uint64_t>(standard.EndOfFile.QuadPart),
        {source_time(basic.LastWriteTime.QuadPart), 0, source_time(basic.ChangeTime.QuadPart)}};
}

Result<std::size_t> read_chunk(const WinHandle& file, const std::filesystem::path& path, char* data,
                               std::size_t size) {
    DWORD got = 0;
    if (!ReadFile(file.get(), data, static_cast<DWORD>(size), &got, nullptr)) {
        if (GetLastError() == ERROR_HANDLE_EOF) {
            return std::size_t{0};
        }
        return io_failure(path, "read", last_error());
    }
    return static_cast<std::size_t>(got);
}

bool opened(const WinHandle& file) {
    return static_cast<bool>(file);
}

} // namespace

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
    return read(fd.get(), path, small_buffer);
}

namespace {

UniqueFd source_handle(const std::filesystem::path& path, const std::filesystem::path& root,
                       const std::filesystem::path& relative, bool confined) {
    if (!confined) {
        return UniqueFd(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    }
    const UniqueFd dir(::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (relative.is_absolute()) {
        return {};
    }
    return dir.valid() ? core::open_beneath(dir.get(), relative, O_RDONLY | O_NONBLOCK)
                       : UniqueFd();
}

std::int64_t source_time(const timespec& time) {
    constexpr auto last = (std::numeric_limits<std::int64_t>::max() / 1'000'000'000) - 1;
    return std::clamp<std::int64_t>(time.tv_sec, -last, last) * 1'000'000'000 + time.tv_nsec;
}

Result<Observation> observe(const UniqueFd& file, const std::filesystem::path& path) {
    struct stat info {};

    if (::fstat(file.get(), &info) != 0) {
        return io_failure(path, "stat", std::generic_category().message(errno));
    }
    if (!S_ISREG(info.st_mode)) {
        return io_failure(path, "stat", "not a regular file");
    }
#if defined(__APPLE__)
    const auto modified = info.st_mtimespec;
    const auto changed = info.st_ctimespec;
#else
    const auto modified = info.st_mtim;
    const auto changed = info.st_ctim;
#endif
    return Observation{
        static_cast<std::uint64_t>(info.st_size),
        {source_time(modified), static_cast<std::uint64_t>(info.st_ino), source_time(changed)}};
}

Result<std::size_t> read_chunk(const UniqueFd& file, const std::filesystem::path& path, char* data,
                               std::size_t size) {
    const auto got = ::read(file.get(), data, size);
    if (got < 0) {
        if (errno == EINTR) {
            return fail(Cancelled("core::read_source", "read interrupted", "retry the read"));
        }
        return io_failure(path, "read", std::generic_category().message(errno));
    }
    return static_cast<std::size_t>(got);
}

bool opened(const UniqueFd& file) {
    return file.valid();
}

} // namespace

Result<MappedFile> MappedFile::read(int file, const std::filesystem::path& path,
                                    std::pmr::memory_resource* small_buffer) {
    struct stat info {};

    if (::fstat(file, &info) != 0) {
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
            const ssize_t n = ::read(file, data + got, size - got);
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
    void* view = ::mmap(nullptr, static_cast<std::size_t>(bytes), PROT_READ, MAP_PRIVATE, file, 0);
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

Result<MappedFile> MappedFile::read_source(const std::filesystem::path& path,
                                           const SourceRead& options) {
    return read_source_at({}, path, false, options);
}

Result<MappedFile> MappedFile::read_source_beneath(const std::filesystem::path& root,
                                                   const std::filesystem::path& relative,
                                                   const SourceRead& options) {
    return read_source_at(root, relative, true, options);
}

Result<MappedFile> MappedFile::read_source_at(const std::filesystem::path& root,
                                              const std::filesystem::path& relative, bool confined,
                                              const SourceRead& options) {
    const auto path = confined ? root / relative : relative;
    constexpr unsigned attempts = 2;
    constexpr std::size_t chunk = std::size_t{256} * 1024;
    const auto stopped = [] {
        return fail(Cancelled("core::read_source", "source read stopped", "retry if still needed"));
    };
    const auto changed = [&] {
        return fail(SourceChanged("core::read_source", "'" + path.string() + "' changed while read",
                                  "retry after the save finishes"));
    };
    bool short_read = false;
    for (unsigned attempt = 0; attempt < attempts; ++attempt) {
        if (options.stop.stop_requested()) {
            return stopped();
        }
        const auto file = source_handle(path, root, relative, confined);
        if (!opened(file)) {
            if (attempt != 0) {
                return changed(); // the previous handle already showed a write
            }
            return io_failure(path, "open", "not reachable as a regular file");
        }
        const auto before = observe(file, path);
        if (!before) {
            if (attempt != 0) {
                return changed();
            }
            return fail(before.error());
        }
        const auto size = before.value().size;
        const auto limit = std::min(max_size, options.max_bytes);
        if (size > limit) {
            return fail(IoError("core::read_source",
                                "'" + path.string() + "' is " + std::to_string(size) +
                                    " bytes, over the limit of " + std::to_string(limit),
                                "read a smaller file"));
        }
        MappedFile result(options.memory);
        auto* data = size == 0 ? nullptr : result.allocate_buffer(static_cast<std::size_t>(size));
        while (result.buffer_size_ < size) {
            if (options.stop.stop_requested()) {
                return stopped();
            }
            const auto got =
                read_chunk(file, path, data + result.buffer_size_,
                           std::min(chunk, static_cast<std::size_t>(size) - result.buffer_size_));
            if (!got) {
                if (got.error().code() == ErrorCode::cancelled) {
                    continue; // interrupted system call; check the stop token again
                }
                if (attempt != 0) {
                    return changed();
                }
                return fail(got.error());
            }
            if (got.value() == 0) {
                break;
            }
            result.buffer_size_ += got.value();
        }
        if (options.stop.stop_requested()) {
            return stopped();
        }
        if (result.buffer_size_ != size) {
            short_read = true;
            continue; // EOF before the observed size is itself evidence of a write
        }
        const auto after = observe(file, path);
        if (!after) {
            if (attempt != 0) {
                return changed();
            }
            return fail(after.error());
        }
        if (before.value() == after.value()) {
            if (short_read && size == 0) {
                return changed(); // the writer may still be paused after truncating
            }
            result.stamp_ = after.value().stamp;
            return result;
        }
    }
    return changed();
}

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
      mapped_size_(std::exchange(other.mapped_size_, 0)), stamp_(other.stamp_) {}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this != &other) {
        unmap();
        buffer_ = std::move(other.buffer_);
        buffer_size_ = std::exchange(other.buffer_size_, 0);
        mapping_ = std::exchange(other.mapping_, nullptr);
        mapped_size_ = std::exchange(other.mapped_size_, 0);
        stamp_ = other.stamp_;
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
