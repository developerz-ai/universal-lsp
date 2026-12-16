// Move-only ownership of one operating-system resource, released exactly once:
// when the owner dies, is reset, or is assigned over. `Traits` says what the
// resource is:
//
//   using Handle = ...;                                the raw handle type
//   static Handle none() noexcept;                     the value that owns nothing
//   static void release(Handle handle) noexcept;       never called with none()
//
// A destructor cannot report, so a release whose failure matters — closing a
// file that was written — is done by the caller on release()'s result; what the
// destructor does is clean up after a path that already has an error to return.
#ifndef GRAPH_LITE_OWNED_HPP
#define GRAPH_LITE_OWNED_HPP

#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#ifdef __APPLE__
#include <fcntl.h>
#include <sys/acl.h>
#endif
#endif

namespace graph_lite::internal {

template <typename Traits>
class Owned {
public:
    using Handle = typename Traits::Handle;

    Owned() noexcept = default;

    explicit Owned(Handle handle) noexcept : handle_(handle) {}

    ~Owned() { reset(); }

    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;

    Owned(Owned&& other) noexcept : handle_(other.release()) {}

    Owned& operator=(Owned&& other) noexcept {
        if (this != &other)
            reset(other.release());
        return *this;
    }

    [[nodiscard]] Handle get() const noexcept { return handle_; }

    [[nodiscard]] explicit operator bool() const noexcept { return handle_ != Traits::none(); }

    // Gives the handle up without releasing it.
    [[nodiscard]] Handle release() noexcept { return std::exchange(handle_, Traits::none()); }

    void reset(Handle next = Traits::none()) noexcept {
        const Handle old = std::exchange(handle_, next);
        if (old != Traits::none())
            Traits::release(old);
    }

private:
    Handle handle_ = Traits::none();
};

#ifdef _WIN32

// A handle from CreateFile or NtCreateFile. One left open keeps the snapshot
// locked, and the next save then fails for no visible reason.
struct FileHandleTraits {
    using Handle = HANDLE;

    static Handle none() noexcept { return INVALID_HANDLE_VALUE; }

    static void release(Handle handle) noexcept { CloseHandle(handle); }
};

// A handle from an API that reports failure as null: mappings and tokens.
struct ObjectHandleTraits {
    using Handle = HANDLE;

    static Handle none() noexcept { return nullptr; }

    static void release(Handle handle) noexcept { CloseHandle(handle); }
};

// A block the system allocated with LocalAlloc.
struct LocalBlockTraits {
    using Handle = HLOCAL;

    static Handle none() noexcept { return nullptr; }

    static void release(Handle block) noexcept { LocalFree(block); }
};

using FileHandle = Owned<FileHandleTraits>;
using ObjectHandle = Owned<ObjectHandleTraits>;
using LocalBlock = Owned<LocalBlockTraits>;

#else

struct FdTraits {
    using Handle = int;

    static Handle none() noexcept { return -1; }

    static void release(Handle fd) noexcept { ::close(fd); }
};

using Fd = Owned<FdTraits>;

#ifdef __APPLE__

struct AclTraits {
    using Handle = acl_t;

    static Handle none() noexcept { return nullptr; }

    static void release(Handle acl) noexcept { ::acl_free(acl); }
};

using Acl = Owned<AclTraits>;

// What lstatx_np fills in beside the stat: the entry's ACL, among others.
struct FilesecTraits {
    using Handle = filesec_t;

    static Handle none() noexcept { return nullptr; }

    static void release(Handle security) noexcept { ::filesec_free(security); }
};

using Filesec = Owned<FilesecTraits>;

#endif
#endif

} // namespace graph_lite::internal

#endif // GRAPH_LITE_OWNED_HPP
