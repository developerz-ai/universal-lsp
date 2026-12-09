// The transport seam on Windows (socket.hpp): a message-mode named pipe whose
// DACL grants the current user alone, LockFileEx locks. Compiled only on
// _WIN32 (engine/CMakeLists.txt); the guard leaves an empty unit for CI's
// clang-tidy, which lists every tracked source on Linux.
//
// Every handle here is opened for overlapped I/O — a synchronous pipe handle
// serializes a read and a write on it, and the shim reads and writes at once.
// The blocking helpers wait on an event of their own whose low bit is set, so
// no completion packet reaches the daemon's I/O context for them.
#if defined(_WIN32)
#include "daemon/socket.hpp"
#include "engine/core/error.hpp"

#include <asio/windows/overlapped_ptr.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <sddl.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::daemon {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

/// How long a client waits for a pipe instance while every one is busy: the
/// gap between a connection and the daemon's next instance is microseconds,
/// so a longer wait means nothing listens (a draining daemon's sessions hold
/// the name) and the shim spawns its own.
constexpr auto busy_wait = 2s;
/// Both directions' kernel buffer.
constexpr DWORD pipe_buffer = 64 * 1024;

std::string os_error(DWORD code) {
    return std::system_category().message(static_cast<int>(code));
}

/// Closes a HANDLE; the one call site of CloseHandle in this file.
void close_native(NativeHandle handle) {
    if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
        ::CloseHandle(handle);
    }
}

/// The current user's SID, as a string (`S-1-5-21-…`).
std::string current_user_sid() {
    HANDLE token = nullptr;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        throw core::IoError("daemon socket",
                            "OpenProcessToken failed: " + os_error(::GetLastError()),
                            "report the Windows version");
    }
    const OwnedHandle owned(token);
    DWORD size = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<std::byte> buffer(size);
    if (::GetTokenInformation(token, TokenUser, buffer.data(), size, &size) == 0) {
        throw core::IoError("daemon socket",
                            "GetTokenInformation failed: " + os_error(::GetLastError()),
                            "report the Windows version");
    }
    const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
    LPSTR text = nullptr;
    if (::ConvertSidToStringSidA(user->User.Sid, &text) == 0) {
        throw core::IoError("daemon socket", "ConvertSidToStringSid failed",
                            "report the Windows version");
    }
    std::string sid(text);
    ::LocalFree(text);
    return sid;
}

std::wstring pipe_path(const fs::path& path) {
    const std::string name = pipe_name(path, current_user_sid());
    return L"\\\\.\\pipe\\" + std::wstring(name.begin(), name.end());
}

/// One overlapped read or write, waited for. Bytes moved; nullopt on an
/// error, with the code in `error`. ERROR_MORE_DATA (a message longer than
/// the buffer, in message read mode) is a partial read, not an error.
std::optional<DWORD> blocking_io(NativeHandle handle, bool write, void* data, DWORD size,
                                 DWORD& error) {
    const HANDLE event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (event == nullptr) {
        error = ::GetLastError();
        return std::nullopt;
    }
    const OwnedHandle owned_event(event);
    OVERLAPPED overlapped{};
    // The low bit keeps the completion off any I/O completion port.
    overlapped.hEvent = reinterpret_cast<HANDLE>(reinterpret_cast<std::uintptr_t>(event) | 1U);
    const BOOL started = write ? ::WriteFile(handle, data, size, nullptr, &overlapped)
                               : ::ReadFile(handle, data, size, nullptr, &overlapped);
    if (started == 0) {
        const DWORD code = ::GetLastError();
        if (code != ERROR_IO_PENDING && code != ERROR_MORE_DATA) {
            error = code;
            return std::nullopt;
        }
    }
    ::WaitForSingleObject(event, INFINITE);
    DWORD moved = 0;
    if (::GetOverlappedResult(handle, &overlapped, &moved, FALSE) == 0) {
        const DWORD code = ::GetLastError();
        if (code != ERROR_MORE_DATA) {
            error = code;
            return std::nullopt;
        }
    }
    return moved;
}

/// A fresh listening instance of the pipe, or INVALID_HANDLE_VALUE.
HANDLE create_instance(const std::wstring& name, const std::string& sid) {
    const std::string sddl = "D:P(A;;GA;;;" + sid + ")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (::ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl.c_str(), SDDL_REVISION_1,
                                                               &descriptor, nullptr) == 0) {
        throw core::IoError("daemon::Listener", "cannot build the owner-only pipe DACL " + sddl,
                            "report the Windows version");
    }
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    HANDLE pipe = ::CreateNamedPipeW(
        name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        PIPE_UNLIMITED_INSTANCES, pipe_buffer, pipe_buffer, 0, &attributes);
    ::LocalFree(descriptor);
    return pipe;
}

/// Refuses a pipe whose server runs as another user: a name squatted before
/// the daemon started would otherwise read this user's requests.
void check_server_is_ours(NativeHandle pipe, const std::wstring& name) {
    ULONG pid = 0;
    bool ours = false;
    if (::GetNamedPipeServerProcessId(pipe, &pid) != 0) {
        const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (process != nullptr) {
            const OwnedHandle owned(process);
            HANDLE token = nullptr;
            if (::OpenProcessToken(process, TOKEN_QUERY, &token) != 0) {
                const OwnedHandle owned_token(token);
                DWORD size = 0;
                ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
                std::vector<std::byte> buffer(size);
                LPSTR text = nullptr;
                if (::GetTokenInformation(token, TokenUser, buffer.data(), size, &size) != 0 &&
                    ::ConvertSidToStringSidA(
                        reinterpret_cast<const TOKEN_USER*>(buffer.data())->User.Sid, &text) != 0) {
                    ours = current_user_sid() == text;
                    ::LocalFree(text);
                }
            }
        }
    }
    if (!ours) {
        throw core::IoError("daemon::connect_local",
                            "the pipe " + fs::path(name).string() +
                                " is served by another user's process (pid " + std::to_string(pid) +
                                ")",
                            "stop that process, or run with --no-daemon");
    }
}

} // namespace

OwnedHandle::~OwnedHandle() {
    close_native(handle_);
}

namespace {

OwnedHandle open_lock_file(const fs::path& file) {
    HANDLE handle = ::CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        throw core::IoError("daemon::FileLock",
                            "cannot open '" + file.string() + "': " + os_error(::GetLastError()),
                            "check the runtime directory's permissions");
    }
    return OwnedHandle(handle);
}

bool lock_file(const OwnedHandle& file, DWORD flags) {
    OVERLAPPED whole{};
    return ::LockFileEx(file.get(), LOCKFILE_EXCLUSIVE_LOCK | flags, 0, MAXDWORD, MAXDWORD,
                        &whole) != 0;
}

} // namespace

std::optional<FileLock> FileLock::try_lock(const fs::path& file) {
    OwnedHandle handle = open_lock_file(file);
    if (!lock_file(handle, LOCKFILE_FAIL_IMMEDIATELY)) {
        const DWORD code = ::GetLastError();
        if (code == ERROR_LOCK_VIOLATION) {
            return std::nullopt;
        }
        throw core::IoError("daemon::FileLock",
                            "cannot lock '" + file.string() + "': " + os_error(code),
                            "check the runtime directory");
    }
    return FileLock(std::move(handle));
}

FileLock FileLock::lock(const fs::path& file) {
    OwnedHandle handle = open_lock_file(file);
    if (!lock_file(handle, 0)) {
        throw core::IoError("daemon::FileLock",
                            "cannot lock '" + file.string() + "': " + os_error(::GetLastError()),
                            "check the runtime directory");
    }
    return FileLock(std::move(handle));
}

struct Listener::Impl {
    asio::io_context& io;
    std::wstring name;
    std::string sid;
    /// The instance a client may connect to next.
    std::optional<transport::NativeStream> waiting;
    std::function<void(transport::NativeStream)> on_accept;
    bool closed = false;

    explicit Impl(asio::io_context& context) : io(context) {}

    /// A listening instance; throws IoError when none can be created.
    void listen() {
        const HANDLE pipe = create_instance(name, sid);
        if (pipe == INVALID_HANDLE_VALUE) {
            throw core::IoError("daemon::Listener",
                                "cannot create the pipe " + fs::path(name).string() + ": " +
                                    os_error(::GetLastError()),
                                "another user may hold the name; run with --no-daemon");
        }
        OwnedHandle owned(pipe);
        waiting.emplace(io, owned.get());
        (void)owned.release();
    }

    void accept_next() {
        asio::windows::overlapped_ptr pending(
            io, [this](const std::error_code& error, std::size_t /*bytes*/) {
                if (closed) {
                    return; // close() withdrew the instance
                }
                transport::NativeStream connected = std::move(*waiting);
                waiting.reset();
                // ERROR_NO_DATA: the client left before we saw it; drop the instance.
                const bool ok = !error || error.value() == ERROR_PIPE_CONNECTED;
                listen(); // the next instance first: a racing client finds it
                accept_next();
                if (ok) {
                    on_accept(std::move(connected));
                }
            });
        const BOOL done = ::ConnectNamedPipe(waiting->native_handle(), pending.get());
        const DWORD code = done != 0 ? ERROR_SUCCESS : ::GetLastError();
        if (code == ERROR_IO_PENDING) {
            pending.release();
            return;
        }
        // Connected before the call (ERROR_PIPE_CONNECTED) or failed at once.
        pending.complete(std::error_code(code == ERROR_SUCCESS ? 0 : static_cast<int>(code),
                                         std::system_category()),
                         0);
    }
};

Listener::Listener(asio::io_context& io, const fs::path& path, std::optional<int> inherited)
    : impl_(new Impl(io)) {
    if (inherited) {
        throw core::ConfigError("daemon::Listener", "socket activation is POSIX-only",
                                "start the daemon without a service manager's socket");
    }
    impl_->sid = current_user_sid();
    impl_->name = pipe_path(path);
    impl_->listen();
}

Listener::~Listener() {
    close();
}

void Listener::start(std::function<void(transport::NativeStream)> on_accept) {
    impl_->on_accept = std::move(on_accept);
    impl_->accept_next();
}

void Listener::close() {
    if (impl_->closed) {
        return;
    }
    impl_->closed = true;
    if (impl_->waiting) {
        std::error_code ignored;
        impl_->waiting->close(ignored); // the last listening instance: the name is withdrawn
        impl_->waiting.reset();
    }
}

std::optional<OwnedHandle> connect_local(const fs::path& path) {
    const std::wstring name = pipe_path(path);
    const auto until = std::chrono::steady_clock::now() + busy_wait;
    for (;;) {
        HANDLE pipe = ::CreateFileW(
            name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) {
            OwnedHandle owned(pipe);
            check_server_is_ours(owned.get(), name);
            return owned;
        }
        const DWORD code = ::GetLastError();
        if (code == ERROR_FILE_NOT_FOUND) {
            return std::nullopt;
        }
        if (code != ERROR_PIPE_BUSY) {
            throw core::IoError("daemon::connect_local",
                                "cannot open " + fs::path(name).string() + ": " + os_error(code),
                                "run with --no-daemon, and report the error");
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            until - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            return std::nullopt;
        }
        ::WaitNamedPipeW(name.c_str(), static_cast<DWORD>(left.count()));
    }
}

std::size_t read_some(NativeHandle stream, std::span<char> buffer) {
    DWORD error = 0;
    const auto got =
        blocking_io(stream, false, buffer.data(),
                    static_cast<DWORD>(std::min<std::size_t>(buffer.size(), MAXDWORD)), error);
    return got ? *got : 0; // ERROR_BROKEN_PIPE: the peer closed
}

std::optional<std::string> read_line(NativeHandle stream, std::size_t max) {
    std::string line;
    char c = 0;
    while (line.size() <= max) {
        if (read_some(stream, std::span<char>(&c, 1)) == 0) {
            return std::nullopt;
        }
        if (c == '\n') {
            return line;
        }
        line += c;
    }
    return std::nullopt;
}

bool write_all(NativeHandle stream, std::string_view bytes) {
    while (!bytes.empty()) {
        const auto size = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), pipe_buffer));
        DWORD error = 0;
        const auto put = blocking_io(stream, true, const_cast<char*>(bytes.data()), size, error);
        if (!put || *put == 0) {
            return false;
        }
        bytes.remove_prefix(*put);
    }
    return true;
}

void close_write(NativeHandle stream) {
    // A zero-length message: the daemon's read completes with 0 bytes.
    DWORD error = 0;
    char none = 0;
    (void)blocking_io(stream, true, &none, 0, error);
}

int forward_stdio(NativeHandle stream) {
    const HANDLE in = ::GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE out = ::GetStdHandle(STD_OUTPUT_HANDLE);
    // A console or anonymous stdin pipe cannot join the overlapped wait:
    // read it on a second thread while this one forwards daemon answers.
    std::jthread pump([&](std::stop_token stop) {
        std::array<char, transport::read_chunk> buffer{};
        while (!stop.stop_requested()) {
            DWORD got = 0;
            if (::ReadFile(in, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) ==
                    0 ||
                got == 0) {
                break; // EOF, or cancelled
            }
            if (stop.stop_requested() || !write_all(stream, std::string_view(buffer.data(), got))) {
                return;
            }
        }
        if (!stop.stop_requested()) {
            close_write(stream); // the peer may still have responses in flight
        }
    });
    int code = 0;
    std::array<char, transport::read_chunk> buffer{};
    for (;;) {
        const std::size_t got = read_some(stream, buffer);
        if (got == 0) {
            break; // the daemon ended the session
        }
        std::string_view rest(buffer.data(), got);
        while (!rest.empty()) {
            DWORD put = 0;
            if (::WriteFile(out, rest.data(), static_cast<DWORD>(rest.size()), &put, nullptr) ==
                    0 ||
                put == 0) {
                code = 1; // the client is gone
                break;
            }
            rest.remove_prefix(put);
        }
        if (code != 0) {
            break;
        }
    }
    pump.request_stop();
    const HANDLE thread = pump.native_handle();
    while (::WaitForSingleObject(thread, 0) == WAIT_TIMEOUT) {
        // The pump may cross from its stdin read into a pipe write as we
        // cancel. Wait for the thread and cancel both kinds of I/O until done.
        ::CancelSynchronousIo(thread);
        ::CancelIoEx(stream, nullptr);
        (void)::WaitForSingleObject(thread, 10);
    }
    pump.join();
    return code;
}

} // namespace ulsp::daemon
#endif
