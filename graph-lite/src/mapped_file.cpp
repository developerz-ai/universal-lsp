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

#include <cerrno>
#include <optional>
#endif

namespace graph_lite::internal {

MappedFile::~MappedFile() {
    release();
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {
#ifdef _WIN32
    mapping_ = std::move(other.mapping_);
    file_ = std::move(other.file_);
#endif
}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this != &other) {
        release();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
#ifdef _WIN32
        mapping_ = std::move(other.mapping_);
        file_ = std::move(other.file_);
#endif
    }
    return *this;
}

#ifdef _WIN32

void MappedFile::release() noexcept {
    if (data_)
        UnmapViewOfFile(data_);
    data_ = nullptr;
    size_ = 0;
    mapping_.reset(); // the view first, then the mapping, then the file
    file_.reset();
}

bool MappedFile::open(const char* path, MappedFile* out, Probe* probe, Admit admit) noexcept {
    // No FILE_SHARE_WRITE: while this handle is open nobody may open the file
    // for writing, and the open fails if somebody already has. Delete sharing
    // stays: a rename over the name leaves the mapped file intact.
    FileHandle file(CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
        return false;
    LARGE_INTEGER size{};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool regular = GetFileType(file.get()) == FILE_TYPE_DISK &&
                         GetFileInformationByHandle(file.get(), &info) &&
                         (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
                         GetFileSizeEx(file.get(), &size) && size.QuadPart >= 0;
    if (!regular)
        return false;
    DWORD read = 0;
    if (!ReadFile(file.get(), probe->prefix.data(), static_cast<DWORD>(probe->prefix.size()), &read,
                  nullptr))
        return false; // unread, not short: nothing is known of what the file holds
    probe->read = read;
    probe->regular = true;
    probe->size = static_cast<uint64_t>(size.QuadPart);
    if (!admit(probe->prefix.first(probe->read), probe->size) ||
        static_cast<unsigned long long>(size.QuadPart) > SIZE_MAX)
        return false;
    MappedFile mapped;
    mapped.file_ = std::move(file); // released with the image: it is what keeps writers out
    if (size.QuadPart > 0) {
        mapped.mapping_.reset(
            CreateFileMappingW(mapped.file_.get(), nullptr, PAGE_READONLY, 0, 0, nullptr));
        if (!mapped.mapping_)
            return false;
        mapped.data_ = static_cast<const unsigned char*>(
            MapViewOfFile(mapped.mapping_.get(), FILE_MAP_READ, 0, 0, 0));
        if (!mapped.data_)
            return false;
        mapped.size_ = static_cast<uint64_t>(size.QuadPart);
    }
    *out = std::move(mapped);
    return true;
}

bool MappedFile::Probe::cut_short() const noexcept {
    return false;
}

bool MappedFile::readable(uint64_t, uint64_t) const noexcept {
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

// The file's first `size` bytes, or as many as it has, through pread into
// `into`. How many arrived; nullopt when a read fails.
std::optional<size_t> read_first(int fd, unsigned char* into, size_t size) noexcept {
    size_t done = 0;
    while (done < size) {
        const ssize_t n = ::pread(fd, into + done, size - done, static_cast<off_t>(done));
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return std::nullopt;
        if (n == 0)
            break;
        done += static_cast<size_t>(n);
    }
    return done;
}

// Turns an anonymous mapping into a private, read-only copy of the file: bytes
// nobody else can change, released by the same munmap as a file mapping.
bool copy_privately(int fd, void* into, size_t size) noexcept {
    return read_first(fd, static_cast<unsigned char*>(into), size) == size &&
           ::mprotect(into, size, PROT_READ) == 0;
}

// Zero-copy only for the caller's own file that nobody else may write;
// anything else could change after validation, so it is copied.
bool writable_only_by_caller(int fd, const struct stat& info) noexcept {
    if (info.st_uid != ::geteuid() || (info.st_mode & 0022) != 0)
        return false;
#ifdef __APPLE__
    if (Acl(::acl_get_fd_np(fd, ACL_TYPE_EXTENDED))) // may grant writes the mode hides
        return false;
#else
    (void)fd;
#endif
    return true;
}

} // namespace

bool MappedFile::open(const char* path, MappedFile* out, Probe* probe, Admit admit) noexcept {
    // O_NONBLOCK: opening a FIFO must not wait for a writer.
    // The descriptor closes with the probe: a mapping keeps its own reference.
    Fd& fd = probe->file;
    fd.reset(::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    if (!fd)
        return false;

    struct stat info {};

    if (::fstat(fd.get(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0)
        return false;
    const std::optional<size_t> read =
        read_first(fd.get(), probe->prefix.data(), probe->prefix.size());
    if (!read) // not a short file: nothing is known of what it holds
        return false;
    probe->read = *read;
    probe->regular = true;
    probe->size = static_cast<uint64_t>(info.st_size);
    if (!admit(probe->prefix.first(probe->read), probe->size) ||
        static_cast<unsigned long long>(info.st_size) > SIZE_MAX)
        return false;
    MappedFile mapped;
    if (info.st_size > 0) {
        const auto size = static_cast<size_t>(info.st_size);
        const bool in_place = writable_only_by_caller(fd.get(), info);
        void* address = in_place ? ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd.get(), 0)
                                 : ::mmap(nullptr, size, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (address == MAP_FAILED)
            return false;
        mapped.data_ = static_cast<const unsigned char*>(address); // owned from here on
        mapped.size_ = size;
        if (!in_place) {
            if (!copy_privately(fd.get(), address, size))
                return false;
            fd.reset(); // whatever becomes of the file now, these are its bytes
        }
    }
    *out = std::move(mapped);
    return true;
}

bool MappedFile::Probe::cut_short() const noexcept {
    struct stat now {};

    return file && (::fstat(file.get(), &now) != 0 || static_cast<uint64_t>(now.st_size) < size);
}

bool MappedFile::readable(uint64_t offset, uint64_t length) const noexcept {
#ifdef __linux__
    if (length == 0 || offset > size_ || length > size_ - offset)
        return true;                  // nothing of the mapping: the caller's bounds are its own
    constexpr int kPopulateRead = 22; // MADV_POPULATE_READ, which older C libraries do not name
    const auto page = static_cast<uint64_t>(::sysconf(_SC_PAGESIZE));
    const uint64_t begin = offset / page * page; // outward: every page that is read
    const uint64_t end = offset + length;
    while (::madvise(const_cast<unsigned char*>(data_) + begin, static_cast<size_t>(end - begin),
                     kPopulateRead) != 0) {
        if (errno == EINTR)
            continue;
        // The two ways it says that reading a page would raise a signal. Any
        // other error (EINVAL: a kernel without the call) says nothing.
        return errno != EFAULT && errno != EHWPOISON;
    }
#else
    (void)offset;
    (void)length;
#endif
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
