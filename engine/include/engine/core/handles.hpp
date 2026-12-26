// One owner type per C resource. `Handle<T, free_fn>` is a move-only
// `unique_ptr` whose deleter calls the library's free function, so the call to
// `ts_tree_delete`, `lua_close` or `graph_lite_close` appears exactly once —
// in the alias — and nowhere else. Concrete aliases are added by the slice that
// introduces the library, next to its include.
//
// File descriptors are ints, not pointers: `UniqueFd` is their owner. A Win32
// kernel object is a `WinHandle`, taken from the API that made it by `own_handle`.
#ifndef ULSP_ENGINE_CORE_HANDLES_HPP
#define ULSP_ENGINE_CORE_HANDLES_HPP

#include <yyjson.h>

#include <memory>
#include <utility>

namespace ulsp::core {

template <auto FreeFn>
struct HandleDeleter {
    template <class T>
    void operator()(T* handle) const noexcept {
        if (handle != nullptr) {
            FreeFn(handle);
        }
    }
};

template <class T, auto FreeFn>
using Handle = std::unique_ptr<T, HandleDeleter<FreeFn>>;

// yyjson's free functions are `static inline`: an alias naming one directly
// would be a different type in every translation unit. These out-of-line
// forwarders are the one place `yyjson_*_free` is called.
void free_yyjson_doc(yyjson_doc* doc) noexcept;
void free_yyjson_mut_doc(yyjson_mut_doc* doc) noexcept;

using YyjsonDoc = Handle<yyjson_doc, free_yyjson_doc>;
using YyjsonMutDoc = Handle<yyjson_mut_doc, free_yyjson_mut_doc>;

#if defined(_WIN32)
// Spelled without <windows.h>: a HANDLE is a void*, and headers hold these.
void close_win_handle(void* handle) noexcept;
void free_win_local(void* memory) noexcept;

/// Closes a kernel HANDLE with CloseHandle, including the handles used by stat_path and listing.
using WinHandle = Handle<void, close_win_handle>;
void close_win_search(void* handle) noexcept;
/// Closes FindFirstFileExW search handles (used for exact spelling checks) with FindClose.
using WinSearchHandle = Handle<void, close_win_search>;
/// Owns what a Win32 call allocated with LocalAlloc (SID strings, descriptors).
using WinLocal = Handle<void, free_win_local>;

/// Takes ownership of `raw`. CreateFile and its kin report failure as
/// INVALID_HANDLE_VALUE, others as null: both are an empty WinHandle. It makes
/// no Win32 call, so GetLastError() still explains an empty one.
WinHandle own_handle(void* raw) noexcept;
#else
/// Owns a POSIX file descriptor; closes it exactly once.
class UniqueFd {
public:
    UniqueFd() noexcept = default;

    explicit UniqueFd(int fd) noexcept : fd_(fd) {}

    ~UniqueFd();
    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

    UniqueFd& operator=(UniqueFd&& other) noexcept {
        UniqueFd(std::move(other)).swap(*this);
        return *this;
    }

    int get() const noexcept { return fd_; }

    bool valid() const noexcept { return fd_ >= 0; }

    /// Closes it now; false, with errno set, when that fails. For a file that was
    /// written: a network filesystem reports a lost write (a full quota) only
    /// here, and the destructor has nobody to tell. Empty afterwards either way.
    [[nodiscard]] bool close() noexcept;

    /// Gives the descriptor to an owner that closes it itself (fdopendir).
    [[nodiscard]] int release() noexcept { return std::exchange(fd_, -1); }

    void swap(UniqueFd& other) noexcept { std::swap(fd_, other.fd_); }

private:
    int fd_ = -1;
};
#endif

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_HANDLES_HPP
