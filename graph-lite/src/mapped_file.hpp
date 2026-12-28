// A read-only, whole-file image: a memory mapping where the file cannot change
// under it, a private copy where it could. RAII: the image lives exactly as
// long as the object, and a loaded graph keeps its MappedFile alive through
// the base segment's storage handle.
//
// The loader validates these bytes once and then indexes them directly, so
// they must not change afterwards. Zero-copy is used only where that holds:
//   - POSIX: the file is the caller's own and writable by nobody else (owner
//     is the effective user, no group or other write bit, and on macOS no
//     extended ACL, which can grant writes the mode bits do not show; a Linux
//     POSIX ACL shows in the group bits as its mask). Anyone else could
//     rewrite the bytes after validation, so such a file is read into a
//     private anonymous mapping instead. The caller's own file is bound by the
//     documented contract (persist.h): never modified in place while loaded.
//   - Windows: the handle stays open and denies write sharing, so no process
//     can open the file for writing while the image lives.
// graph_lite_save replaces by rename, so a mapped snapshot keeps its inode and
// its bytes.
#ifndef GRAPH_LITE_MAPPED_FILE_HPP
#define GRAPH_LITE_MAPPED_FILE_HPP

#include "owned.hpp"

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

    // What open() learned about the file before building any image: filled
    // through the same handle, once the file is known to be regular and its
    // prefix was read, and kept when open() then fails, so the caller can still
    // say what the file is. A read the system refuses says nothing of the file:
    // `regular` stays false.
    struct Probe {
        std::span<unsigned char> prefix; // in: where its first bytes go
        size_t read = 0;                 // out: how many arrived
        bool regular = false;            // out: a regular file, size and prefix valid
        uint64_t size = 0;               // out: its size
#ifndef _WIN32
        Fd file; // out: the file itself, unless the image is a copy that has all of it
#endif

        // Whether the file is shorter now than `size`, asked again, or its size
        // cannot be told any more, so that it may be. A verdict on
        // its bytes is void then: a read ends early, and a mapping shows zeros
        // from the cut to the end of that page, which is no signal. Never on
        // Windows, where the open handle keeps writers out.
        [[nodiscard]] bool cut_short() const noexcept;
    };

    // The caller's verdict on the prefix and size: false refuses the file
    // before a byte past the prefix is mapped or copied.
    using Admit = bool (*)(std::span<const unsigned char> prefix, uint64_t size) noexcept;

    // Opens a regular file into an image. False on any failure (missing file,
    // not a regular file, refused by `admit`, mapping or copy refused); a FIFO
    // is refused without blocking. An empty file is an empty span.
    [[nodiscard]] static bool open(const char* path, MappedFile* out, Probe* probe,
                                   Admit admit) noexcept;

    [[nodiscard]] std::span<const unsigned char> bytes() const noexcept {
        return {data_, static_cast<size_t>(size_)};
    }

    // Whether the system will give the bytes of [offset, offset + length), asked
    // before they are read: a page of a mapping it cannot give (the disk refused
    // the read, or the file was cut short meanwhile) is a signal at the read,
    // which would end the embedder's process. False only when it said no; true
    // where it has no such question (before Linux 5.14, macOS, Windows). A yes
    // is about now: the system may drop a page again and fail to read it back.
    [[nodiscard]] bool readable(uint64_t offset, uint64_t length) const noexcept;

    // Best-effort page advice for [offset, offset + length); rounds inward to
    // whole pages and ignores failure — advice never changes a result.
    void advise(uint64_t offset, uint64_t length, Advice advice) const noexcept;

private:
    void release() noexcept;

    const unsigned char* data_ = nullptr;
    uint64_t size_ = 0;
#ifdef _WIN32
    ObjectHandle mapping_;
    FileHandle file_; // held open, denying writers, while mapped
#endif
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_MAPPED_FILE_HPP
