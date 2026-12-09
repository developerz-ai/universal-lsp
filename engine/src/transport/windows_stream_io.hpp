#ifndef ULSP_ENGINE_SRC_TRANSPORT_WINDOWS_STREAM_IO_HPP
#define ULSP_ENGINE_SRC_TRANSPORT_WINDOWS_STREAM_IO_HPP

#if defined(_WIN32)
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace ulsp::transport {

/// Blocking transfers on a borrowed Windows stdio handle. A pipe or file can
/// be used with an explicit OVERLAPPED whether Windows completes synchronously
/// or asynchronously. A console or NUL uses ordinary blocking I/O.
class WindowsStreamIo {
public:
    using Handle = core::Handle<void, ::CloseHandle>;

    explicit WindowsStreamIo(HANDLE handle) : handle_(handle) {
        const DWORD type = ::GetFileType(handle_);
        if (type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK) {
            event_ = Handle(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (event_.get() == nullptr) {
                throw core::IoError("Windows stdio",
                                    "CreateEventW: " + std::system_category().message(
                                                           static_cast<int>(::GetLastError())),
                                    "check available Windows handles");
            }
        }
        if (type == FILE_TYPE_DISK) {
            LARGE_INTEGER position{};
            if (::SetFilePointerEx(handle_, {}, &position, FILE_CURRENT) != 0) {
                offset_ = static_cast<std::uint64_t>(position.QuadPart);
            }
            positioned_ = true;
        }
    }

    explicit WindowsStreamIo(Handle owned) : WindowsStreamIo(owned.get()) {
        owned_ = std::move(owned);
    }

    std::size_t read(std::span<char> bytes, const std::stop_token& stop = {}) {
        return transfer(bytes.data(), bytes.size(), stop, false);
    }

    std::size_t write(std::string_view bytes, const std::stop_token& stop = {}) {
        return transfer(const_cast<char*>(bytes.data()), bytes.size(), stop, true);
    }

private:
    std::size_t transfer(char* data, std::size_t size, const std::stop_token& stop, bool write) {
        if (stop.stop_requested()) {
            return 0;
        }
        OVERLAPPED operation{};
        const bool event_io = event_.get() != nullptr;
        if (event_io) {
            // Borrowed handles may already be associated with a completion port.
            // Tag the event to request no completion packet for this operation.
            operation.hEvent =
                reinterpret_cast<HANDLE>(reinterpret_cast<std::uintptr_t>(event_.get()) | 1U);
            operation.Offset = static_cast<DWORD>(offset_);
            operation.OffsetHigh = static_cast<DWORD>(offset_ >> 32U);
        }
        auto* async = event_io ? &operation : nullptr;
        DWORD bytes = 0;
        const auto request = static_cast<DWORD>(std::min<std::size_t>(size, MAXDWORD));
        const auto started =
            write ? ::WriteFile(handle_, data, request, event_io ? nullptr : &bytes, async)
                  : ::ReadFile(handle_, data, request, event_io ? nullptr : &bytes, async);
        DWORD error = started != 0 ? ERROR_SUCCESS : ::GetLastError();
        if (event_io &&
            (error == ERROR_SUCCESS || error == ERROR_IO_PENDING || error == ERROR_MORE_DATA)) {
            const std::stop_callback cancel(stop, [&] { ::CancelIoEx(handle_, &operation); });
            const auto completed = ::GetOverlappedResult(handle_, &operation, &bytes, TRUE);
            error = completed != 0 ? ERROR_SUCCESS : ::GetLastError();
        }
        if (error != ERROR_SUCCESS && (write || error != ERROR_MORE_DATA)) {
            return 0;
        }
        if (positioned_) {
            offset_ += bytes;
        }
        return bytes; // ERROR_MORE_DATA can return part of a message.
    }

    HANDLE handle_;
    Handle event_;
    Handle owned_;
    std::uint64_t offset_ = 0;
    bool positioned_ = false;
};

/// Wait for a worker that may be between stop_requested() and a blocking
/// call. Async stdio is cancelled by its per-operation callback.
inline void stop_io_worker(std::jthread& worker, HANDLE peer = nullptr) {
    worker.request_stop();
    const HANDLE thread = worker.native_handle();
    while (::WaitForSingleObject(thread, 0) == WAIT_TIMEOUT) {
        ::CancelSynchronousIo(thread);
        if (peer != nullptr) {
            ::CancelIoEx(peer, nullptr);
        }
        (void)::WaitForSingleObject(thread, 10);
    }
    worker.join();
}

} // namespace ulsp::transport
#endif // _WIN32
#endif // ULSP_ENGINE_SRC_TRANSPORT_WINDOWS_STREAM_IO_HPP
