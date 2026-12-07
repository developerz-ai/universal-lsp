#include "mapped_file.hpp"

#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#ifdef __APPLE__
#include <sys/acl.h>
#endif
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace graph_lite::internal {

MappedFile::~MappedFile() {
    release();
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {
#ifdef _WIN32
    mapping_ = std::exchange(other.mapping_, nullptr);
    file_ = std::exchange(other.file_, nullptr);
#endif
}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this != &other) {
        release();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
#ifdef _WIN32
        mapping_ = std::exchange(other.mapping_, nullptr);
        file_ = std::exchange(other.file_, nullptr);
#endif
    }
    return *this;
}

#ifdef _WIN32

void MappedFile::release() noexcept {
    if (data_)
        UnmapViewOfFile(data_);
    if (mapping_)
        CloseHandle(mapping_);
    if (file_)
        CloseHandle(file_);
    data_ = nullptr;
    mapping_ = nullptr;
    file_ = nullptr;
    size_ = 0;
}

bool MappedFile::open(const char* path, MappedFile* out, Probe* probe, Admit admit) noexcept {
    // No FILE_SHARE_WRITE: while this handle is open nobody may open the file
    // for writing, and the open fails if somebody already has. Delete sharing
    // stays: a rename over the name leaves the mapped file intact.
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool regular = GetFileType(file) == FILE_TYPE_DISK &&
                         GetFileInformationByHandle(file, &info) &&
                         (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
                         GetFileSizeEx(file, &size) && size.QuadPart >= 0;
    if (!regular) {
        CloseHandle(file);
        return false;
    }
    DWORD read = 0;
    if (ReadFile(file, probe->prefix.data(), static_cast<DWORD>(probe->prefix.size()), &read,
                 nullptr))
        probe->read = read;
    probe->regular = true;
    probe->size = static_cast<uint64_t>(size.QuadPart);
    if (!admit(probe->prefix.first(probe->read), probe->size) ||
        static_cast<unsigned long long>(size.QuadPart) > SIZE_MAX) {
        CloseHandle(file);
        return false;
    }
    MappedFile mapped;
    mapped.file_ = file; // released with the image: it is what keeps writers out
    if (size.QuadPart > 0) {
        mapped.mapping_ = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!mapped.mapping_)
            return false;
        mapped.data_ = static_cast<const unsigned char*>(
            MapViewOfFile(mapped.mapping_, FILE_MAP_READ, 0, 0, 0));
        if (!mapped.data_)
            return false;
        mapped.size_ = static_cast<uint64_t>(size.QuadPart);
    }
    *out = std::move(mapped);
    return true;
}

void MappedFile::advise(uint64_t, uint64_t, Advice) const noexcept {
    // A read-only view has no portable discard; the cache manager decides.
}

#else

void MappedFile::release() noexcept {
    if (data_)
        ::munmap(const_cast<unsigned char*>(data_), static_cast<size_t>(size_));
    data_ = nullptr;
    size_ = 0;
}

namespace {

// All of [0, size) through pread into `into`; false on any error or early end.
bool read_all(int fd, unsigned char* into, size_t size) noexcept {
    size_t done = 0;
    while (done < size) {
        const ssize_t n = ::pread(fd, into + done, size - done, static_cast<off_t>(done));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

// A private, read-only copy of the file in an anonymous mapping: bytes nobody
// else can change, released by the same munmap as a file mapping.
const unsigned char* private_copy(int fd, size_t size) noexcept {
    void* address =
        ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (address == MAP_FAILED)
        return nullptr;
    if (!read_all(fd, static_cast<unsigned char*>(address), size) ||
        ::mprotect(address, size, PROT_READ) != 0) {
        ::munmap(address, size);
        return nullptr;
    }
    return static_cast<const unsigned char*>(address);
}

// Zero-copy only for the caller's own file that nobody else may write;
// anything else could change after validation, so it is copied.
bool writable_only_by_caller(int fd, const struct stat& info) noexcept {
    if (info.st_uid != ::geteuid() || (info.st_mode & 0022) != 0)
        return false;
#ifdef __APPLE__
    acl_t acl = ::acl_get_fd_np(fd, ACL_TYPE_EXTENDED); // may grant writes the mode hides
    if (acl != nullptr) {
        ::acl_free(acl);
        return false;
    }
#else
    (void)fd;
#endif
    return true;
}

} // namespace

bool MappedFile::open(const char* path, MappedFile* out, Probe* probe, Admit admit) noexcept {
    // O_NONBLOCK: opening a FIFO must not wait for a writer.
    const int fd = ::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat info {};

    const bool regular = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size >= 0;
    bool admitted = false;
    if (regular) {
        const ssize_t n = ::pread(fd, probe->prefix.data(), probe->prefix.size(), 0);
        probe->read = n > 0 ? static_cast<size_t>(n) : 0;
        probe->regular = true;
        probe->size = static_cast<uint64_t>(info.st_size);
        admitted = admit(probe->prefix.first(probe->read), probe->size);
    }
    const bool trusted = writable_only_by_caller(fd, info);
    MappedFile mapped;
    const bool fits = static_cast<unsigned long long>(info.st_size) <= SIZE_MAX;
    if (admitted && fits && info.st_size > 0) {
        const auto size = static_cast<size_t>(info.st_size);
        if (trusted) {
            void* address = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
            mapped.data_ =
                address == MAP_FAILED ? nullptr : static_cast<const unsigned char*>(address);
        } else {
            mapped.data_ = private_copy(fd, size);
        }
        if (mapped.data_)
            mapped.size_ = static_cast<uint64_t>(info.st_size);
    }
    ::close(fd); // a file mapping keeps its own reference
    if (!admitted || !fits || (info.st_size > 0 && !mapped.data_))
        return false;
    *out = std::move(mapped);
    return true;
}

void MappedFile::advise(uint64_t offset, uint64_t length, Advice advice) const noexcept {
    const auto page = static_cast<uint64_t>(::sysconf(_SC_PAGESIZE));
    if (offset > size_ || length > size_ - offset)
        return;
    const uint64_t begin = (offset + page - 1) / page * page;
    const uint64_t end = (offset + length) / page * page;
    if (begin >= end)
        return;
    ::madvise(const_cast<unsigned char*>(data_) + begin, static_cast<size_t>(end - begin),
              advice == Advice::Sequential ? MADV_SEQUENTIAL
              : advice == Advice::Normal   ? MADV_NORMAL
                                           : MADV_DONTNEED);
}

#endif

} // namespace graph_lite::internal
