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
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace graph_lite::internal {

MappedFile::~MappedFile() {
    release();
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {
#ifdef _WIN32
    mapping_ = std::exchange(other.mapping_, nullptr);
#endif
}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this != &other) {
        release();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
#ifdef _WIN32
        mapping_ = std::exchange(other.mapping_, nullptr);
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
    data_ = nullptr;
    mapping_ = nullptr;
    size_ = 0;
}

bool MappedFile::open(const char* path, MappedFile* out) noexcept {
    HANDLE file =
        CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool regular = GetFileType(file) == FILE_TYPE_DISK &&
                         GetFileInformationByHandle(file, &info) &&
                         (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
                         GetFileSizeEx(file, &size) && size.QuadPart >= 0;
    if (!regular || static_cast<unsigned long long>(size.QuadPart) > SIZE_MAX) {
        CloseHandle(file);
        return false;
    }
    MappedFile mapped;
    if (size.QuadPart > 0) {
        // The mapping object holds its own reference to the file.
        mapped.mapping_ = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        CloseHandle(file);
        if (!mapped.mapping_)
            return false;
        mapped.data_ = static_cast<const unsigned char*>(
            MapViewOfFile(mapped.mapping_, FILE_MAP_READ, 0, 0, 0));
        if (!mapped.data_)
            return false;
        mapped.size_ = static_cast<uint64_t>(size.QuadPart);
    } else {
        CloseHandle(file);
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

bool MappedFile::open(const char* path, MappedFile* out) noexcept {
    // O_NONBLOCK: opening a FIFO must not wait for a writer.
    const int fd = ::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat info {};

    const bool regular = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size >= 0 &&
                         static_cast<unsigned long long>(info.st_size) <= SIZE_MAX;
    MappedFile mapped;
    if (regular && info.st_size > 0) {
        void* address =
            ::mmap(nullptr, static_cast<size_t>(info.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
        if (address != MAP_FAILED) {
            mapped.data_ = static_cast<const unsigned char*>(address);
            mapped.size_ = static_cast<uint64_t>(info.st_size);
        }
    }
    ::close(fd); // the mapping keeps its own reference
    if (!regular || (info.st_size > 0 && !mapped.data_))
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
