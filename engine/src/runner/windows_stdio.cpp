#if defined(_WIN32)
#include "runner/windows_stdio.hpp"

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "transport/windows_stream_io.hpp"

#include <asio/post.hpp>
#include <windows.h>
// The security helpers need Windows types.
#include <bcrypt.h>
#include <sddl.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <system_error>
#include <utility>

namespace ulsp::runner {
namespace {

using Handle = core::Handle<void, ::CloseHandle>;
using transport::WindowsStreamIo;

constexpr auto drain_timeout = std::chrono::seconds{1};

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

std::wstring bridge_name() {
    std::array<unsigned char, 16> random{};
    const auto status = ::BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()),
                                          BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status < 0) {
        throw core::IoError("runner::WindowsStdio",
                            "BCryptGenRandom failed: " + std::to_string(status),
                            "check the Windows system random provider");
    }
    std::wstring name = L"\\\\.\\pipe\\ulsp-stdio-";
    constexpr std::wstring_view hex = L"0123456789abcdef";
    for (const auto byte : random) {
        name += hex[byte >> 4U];
        name += hex[byte & 0x0FU];
    }
    return name;
}

Bridge bridge(bool input) {
    PSECURITY_DESCRIPTOR security = nullptr;
    if (::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)", SDDL_REVISION_1,
                                                               &security, nullptr) == 0) {
        failed("create the local pipe's owner ACL");
    }
    const core::Handle<void, ::LocalFree> owner(security);
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), security, FALSE};
    const DWORD direction = input ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND;
    std::wstring name;
    HANDLE server = INVALID_HANDLE_VALUE;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        name = bridge_name();
        server = ::CreateNamedPipeW(
            name.c_str(), direction | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1,
            static_cast<DWORD>(transport::read_chunk), static_cast<DWORD>(transport::read_chunk), 0,
            &attributes);
        if (server != INVALID_HANDLE_VALUE) {
            break;
        }
        const DWORD error = ::GetLastError();
        // First-instance collisions report access denied.
        if (error != ERROR_ACCESS_DENIED) {
            failed("CreateNamedPipeW", error);
        }
    }
    if (server == INVALID_HANDLE_VALUE) {
        failed("CreateNamedPipeW could not claim a private name", ERROR_ACCESS_DENIED);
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

void pump(const std::stop_token& stop, WindowsStreamIo& source, WindowsStreamIo& target) {
    std::array<char, transport::read_chunk> bytes{};
    while (const auto got = source.read(bytes, stop)) {
        auto rest = std::string_view(bytes.data(), got);
        while (!rest.empty()) {
            const auto put = target.write(rest, stop);
            if (put == 0) {
                return;
            }
            rest.remove_prefix(put);
        }
    }
}

} // namespace

WindowsStdio::WindowsStdio(asio::io_context& io) : input(io), output(io), output_deadline_(io) {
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
    to_stdout_ = std::jthread([source = WindowsStreamIo(std::move(outgoing.synchronous)),
                               target = WindowsStreamIo(stdout_handle)](
                                  std::stop_token stop) mutable { pump(stop, source, target); });
    try {
        from_stdin_ =
            std::jthread([source = WindowsStreamIo(stdin_handle),
                          target = WindowsStreamIo(std::move(incoming.synchronous))](
                             std::stop_token stop) mutable { pump(stop, source, target); });
    } catch (...) {
        std::error_code ignored;
        output.close(ignored);
        to_stdout_.join();
        throw;
    }
}

void WindowsStdio::begin_drain() {
    asio::post(output_deadline_.get_executor(), [this] {
        if (closed_ || draining_) {
            return;
        }
        draining_ = true;
        output_deadline_.expires_after(drain_timeout);
        output_deadline_.async_wait([this](const std::error_code& error) {
            if (!error && !closed_) {
                // Closing the bridge reader releases writes still queued by Asio.
                transport::stop_io_worker(to_stdout_);
            }
        });
    });
}

void WindowsStdio::end_drain() {
    closed_ = true;
    output_deadline_.cancel();
}

WindowsStdio::~WindowsStdio() {
    std::error_code ignored;
    input.close(ignored);
    output.close(ignored);
    transport::stop_io_worker(from_stdin_);
    if (to_stdout_.joinable()) {
        // Asio may have written its last reply into the bridge while the caller's
        // stdout remains full. Give buffered output a bounded chance to drain.
        const auto timeout = std::chrono::duration_cast<std::chrono::milliseconds>(drain_timeout);
        if (::WaitForSingleObject(to_stdout_.native_handle(),
                                  static_cast<DWORD>(timeout.count())) == WAIT_OBJECT_0) {
            to_stdout_.join();
        } else {
            transport::stop_io_worker(to_stdout_);
        }
    }
}

} // namespace ulsp::runner
#endif // _WIN32
