// A read-only, whole-file image: a memory mapping where the file cannot change
// under it, a private copy where it could. RAII: the image lives exactly as
// long as the object, and a loaded graph keeps its MappedFile alive through
// the base segment's storage handle.
//
// The loader validates these bytes once and then indexes them directly, so
// they must not change afterwards. Zero-copy is used only where that holds:
//   - POSIX: the file is the caller's own and writable by nobody else (owner
//     is the effective user, no group or other write bit). Anyone else could
//     rewrite the bytes after validation, so such a file is read into a
//     private anonymous mapping instead. The caller's own file is bound by the
//     documented contract (persist.h): never modified in place while loaded.
//   - Windows: the handle stays open and denies write sharing, so no process
//     can open the file for writing while the image lives.
// graph_lite_save replaces by rename, so a mapped snapshot keeps its inode and
// its bytes.
#ifndef GRAPH_LITE_MAPPED_FILE_HPP
#define GRAPH_LITE_MAPPED_FILE_HPP

#include <cstddef>
#include <cstdint>
#include <span>

namespace graph_lite::internal {

class MappedFile {
public:
    enum class Advice : uint8_t {
        Sequential, // one front-to-back pass: read ahead aggressively
        Normal,     // random access from here on
        DontNeed,   // never read again: drop the pages from this process
    };

    MappedFile() noexcept = default;
    ~MappedFile();
    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    // Opens a regular file into an image. False on any failure (missing file,
    // not a regular file, mapping or copy refused); a FIFO is refused without
    // blocking. An empty file is an empty span. Once the file is known to be
    // regular, its first prefix.size() bytes are read into `prefix` through
    // the same handle and *prefix_read says how many arrived — also when the
    // image itself then fails, so a caller can still tell what the file is.
    [[nodiscard]] static bool open(const char* path, MappedFile* out,
                                   std::span<unsigned char> prefix, size_t* prefix_read) noexcept;

    [[nodiscard]] std::span<const unsigned char> bytes() const noexcept {
        return {data_, static_cast<size_t>(size_)};
    }

    // Best-effort page advice for [offset, offset + length); rounds inward to
    // whole pages and ignores failure — advice never changes a result.
    void advise(uint64_t offset, uint64_t length, Advice advice) const noexcept;

private:
    void release() noexcept;

    const unsigned char* data_ = nullptr;
    uint64_t size_ = 0;
#ifdef _WIN32
    void* mapping_ = nullptr; // HANDLE of the file mapping object
    void* file_ = nullptr;    // HANDLE held open, denying writers, while mapped
#endif
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_MAPPED_FILE_HPP
