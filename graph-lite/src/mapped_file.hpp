// A read-only, whole-file memory mapping. RAII: the mapping lives exactly as
// long as the object, and a loaded graph keeps its MappedFile alive through
// the base segment's storage handle.
//
// The usual mmap caveat applies and is why saves never rewrite a file in
// place: if another process truncates a mapped file, touching the lost pages
// faults. graph_lite_save replaces by rename, so a mapped snapshot keeps its
// inode and its bytes.
#ifndef GRAPH_LITE_MAPPED_FILE_HPP
#define GRAPH_LITE_MAPPED_FILE_HPP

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

    // Opens and maps a regular file. False on any failure (missing file, not a
    // regular file, mapping refused); a FIFO is refused without blocking. An
    // empty file maps to an empty span.
    [[nodiscard]] static bool open(const char* path, MappedFile* out) noexcept;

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
#endif
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_MAPPED_FILE_HPP
