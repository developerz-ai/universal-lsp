#ifndef ULSP_ENGINE_SRC_TRANSPORT_WINDOWS_STREAM_IO_HPP
#define ULSP_ENGINE_SRC_TRANSPORT_WINDOWS_STREAM_IO_HPP

#if defined(_WIN32)
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <semaphore>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace ulsp::transport {

/// Blocking transfers on a borrowed Windows stdio handle. An overlapped disk
/// handle needs explicit offsets. Synchronous files use the shared file pointer.
class WindowsStreamIo {
public:
    using Handle = core::Handle<void, ::CloseHandle>;

    explicit WindowsStreamIo(HANDLE handle) : handle_(handle) {
        const DWORD type = ::GetFileType(handle_);
        positioned_ = type == FILE_TYPE_DISK && disk_uses_overlapped();
        if (type == FILE_TYPE_PIPE || positioned_) {
            event_ = Handle(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (event_.get() == nullptr) {
                throw core::IoError("Windows stdio",
                                    "CreateEventW: " + std::system_category().message(
                                                           static_cast<int>(::GetLastError())),
                                    "check available Windows handles");
            }
        }
        if (positioned_) {
            LARGE_INTEGER position{};
            if (::SetFilePointerEx(handle_, {}, &position, FILE_CURRENT) != 0) {
                offset_ = static_cast<std::uint64_t>(position.QuadPart);
            }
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
    bool disk_uses_overlapped() const {
        // FileModeInformation returns one ULONG of native file-open options.
        // The user-mode SDK does not expose this layout on every toolchain.
        using QueryFile = NTSTATUS(NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
        static const auto query_file = std::bit_cast<QueryFile>(
            ::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationFile"));
        constexpr ULONG file_mode_information = 16;
        constexpr ULONG synchronous_io = 0x10U | 0x20U;
        IO_STATUS_BLOCK status{};
        ULONG mode = 0;
        if (query_file == nullptr ||
            query_file(handle_, &status, &mode, sizeof(mode), file_mode_information) < 0) {
            throw core::IoError("Windows stdio", "cannot query the disk handle's I/O mode",
                                "check the standard input and output handles");
        }
        return (mode & synchronous_io) == 0;
    }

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

/// Bound a forwarding caller's wait even when a synchronous stdout pipe
/// blocks inside WriteFile. The worker borrows each buffer until completion
/// or cancellation and join.
class WindowsOutputWriter {
public:
    WindowsOutputWriter(HANDLE handle, std::chrono::milliseconds timeout)
        : stream_(handle), timeout_(timeout), worker_([this](std::stop_token stop) { run(stop); }) {
    }

    ~WindowsOutputWriter() { stop(); }

    bool write(std::string_view bytes) {
        if (!worker_.joinable()) {
            return false;
        }
        bytes_ = bytes;
        ready_.release();
        if (done_.try_acquire_for(timeout_)) {
            return written_;
        }
        stop();
        return false;
    }

private:
    void run(const std::stop_token& token) {
        for (;;) {
            ready_.acquire();
            if (token.stop_requested()) {
                return;
            }
            auto pending = bytes_;
            while (!pending.empty()) {
                const auto put = stream_.write(pending, token);
                if (put == 0) {
                    break;
                }
                pending.remove_prefix(put);
            }
            written_ = pending.empty();
            done_.release();
        }
    }

    void stop() {
        if (worker_.joinable()) {
            worker_.request_stop();
            // A timed-out request may still be queued when we wake the worker.
            ready_.release();
            stop_io_worker(worker_);
        }
    }

    WindowsStreamIo stream_;
    std::chrono::milliseconds timeout_;
    std::counting_semaphore<2> ready_{0};
    std::binary_semaphore done_{0};
    std::string_view bytes_;
    bool written_ = false;
    std::jthread worker_;
};

} // namespace ulsp::transport
#endif // _WIN32
#endif // ULSP_ENGINE_SRC_TRANSPORT_WINDOWS_STREAM_IO_HPP
