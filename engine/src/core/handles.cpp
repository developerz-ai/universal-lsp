#include "engine/core/handles.hpp"

namespace ulsp::core {

void free_yyjson_doc(yyjson_doc* doc) noexcept {
    yyjson_doc_free(doc);
}

void free_yyjson_mut_doc(yyjson_mut_doc* doc) noexcept {
    yyjson_mut_doc_free(doc);
}

} // namespace ulsp::core

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ulsp::core {

void close_win_handle(void* handle) noexcept {
    ::CloseHandle(handle);
}

void close_win_search(void* handle) noexcept {
    if (handle != INVALID_HANDLE_VALUE) {
        ::FindClose(handle);
    }
}

void free_win_local(void* memory) noexcept {
    ::LocalFree(memory);
}

WinHandle own_handle(void* raw) noexcept {
    return WinHandle(raw == INVALID_HANDLE_VALUE ? nullptr : raw);
}

} // namespace ulsp::core
#else
#include <unistd.h>

namespace ulsp::core {

UniqueFd::~UniqueFd() {
    if (fd_ >= 0) {
        // close() failing on a read-only descriptor has nothing to roll back;
        // the descriptor is released either way (POSIX.1-2024).
        (void)::close(fd_);
    }
}

bool UniqueFd::close() noexcept {
    return ::close(release()) == 0;
}

} // namespace ulsp::core
#endif
