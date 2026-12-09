#if defined(_WIN32)
#include "runner/windows_stdio.hpp"

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <windows.h>
// The security helpers need Windows types.
#include <sddl.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <system_error>
#include <utility>

namespace ulsp::runner {
namespace {

using Handle = core::Handle<void, ::CloseHandle>;

[[noreturn]] void failed(const char* operation, DWORD error = ::GetLastError()) {
    throw core::IoError("runner::WindowsStdio",
                        std::string(operation) + ": " +
                            std::system_category().message(static_cast<int>(error)),
                        "use open standard input and output handles");
}

struct Bridge {
    Handle asynchronous;
    Handle synchronous;
};

Bridge bridge(bool input) {
    static std::atomic<unsigned> next{0};
    const std::wstring name = L"\\\\.\\pipe\\ulsp-stdio-" +
                              std::to_wstring(::GetCurrentProcessId()) + L"-" +
                              std::to_wstring(next.fetch_add(1));

    PSECURITY_DESCRIPTOR security = nullptr;
    if (::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)", SDDL_REVISION_1,
                                                               &security, nullptr) == 0) {
        failed("create the local pipe's owner ACL");
    }
    const core::Handle<void, ::LocalFree> owner(security);
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), security, FALSE};
    const DWORD direction = input ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND;
    const HANDLE server = ::CreateNamedPipeW(
        name.c_str(), direction | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, static_cast<DWORD>(transport::read_chunk),
        static_cast<DWORD>(transport::read_chunk), 0, &attributes);
    if (server == INVALID_HANDLE_VALUE) {
        failed("CreateNamedPipeW");
    }
    Handle asynchronous(server);
    const HANDLE client = ::CreateFileW(name.c_str(), input ? GENERIC_WRITE : GENERIC_READ, 0,
                                        nullptr, OPEN_EXISTING, 0, nullptr);
    if (client == INVALID_HANDLE_VALUE) {
        failed("open the local pipe endpoint");
    }
    Handle synchronous(client);
    OVERLAPPED accept{};
    if (::ConnectNamedPipe(asynchronous.get(), &accept) == 0 &&
        ::GetLastError() != ERROR_PIPE_CONNECTED) {
        failed("ConnectNamedPipe");
    }
    return {.asynchronous = std::move(asynchronous), .synchronous = std::move(synchronous)};
}

HANDLE std_handle(DWORD id) {
    const HANDLE stream = ::GetStdHandle(id);
    if (stream == nullptr || stream == INVALID_HANDLE_VALUE) {
        failed("GetStdHandle", ERROR_INVALID_HANDLE);
    }
    return stream;
}

void pump(const std::stop_token& stop, HANDLE source, HANDLE target) {
    std::array<char, transport::read_chunk> bytes{};
    while (!stop.stop_requested()) {
        DWORD got = 0;
        if (::ReadFile(source, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) ==
                0 ||
            got == 0) {
            return;
        }
        for (DWORD at = 0; at < got;) {
            DWORD put = 0;
            if (stop.stop_requested() ||
                ::WriteFile(target, bytes.data() + at, got - at, &put, nullptr) == 0 || put == 0) {
                return;
            }
            at += put;
        }
    }
}

void stop_input(std::jthread& thread) {
    thread.request_stop();
    const HANDLE native = thread.native_handle();
    while (::WaitForSingleObject(native, 0) == WAIT_TIMEOUT) {
        // A synchronous read can begin after a cancellation attempt.
        ::CancelSynchronousIo(native);
        (void)::WaitForSingleObject(native, 10);
    }
    thread.join();
}

} // namespace

WindowsStdio::WindowsStdio(asio::io_context& io) : input(io), output(io) {
    const HANDLE stdin_handle = std_handle(STD_INPUT_HANDLE);
    const HANDLE stdout_handle = std_handle(STD_OUTPUT_HANDLE);
    auto incoming = bridge(true);
    auto outgoing = bridge(false);
    input.assign(incoming.asynchronous.get());
    (void)incoming.asynchronous.release();
    output.assign(outgoing.asynchronous.get());
    (void)outgoing.asynchronous.release();

    // Start the output worker first. If creating the input worker fails,
    // closing the output endpoint before joining releases the output worker.
    to_stdout_ = std::jthread([pipe = std::move(outgoing.synchronous), stdout_handle](
                                  std::stop_token stop) { pump(stop, pipe.get(), stdout_handle); });
    try {
        from_stdin_ =
            std::jthread([pipe = std::move(incoming.synchronous), stdin_handle](
                             std::stop_token stop) { pump(stop, stdin_handle, pipe.get()); });
    } catch (...) {
        std::error_code ignored;
        output.close(ignored);
        to_stdout_.join();
        throw;
    }
}

WindowsStdio::~WindowsStdio() {
    std::error_code ignored;
    input.close(ignored);
    output.close(ignored);
    stop_input(from_stdin_);
    to_stdout_.join(); // drain buffered output until the bridge delivers EOF
}

} // namespace ulsp::runner
#endif // _WIN32
