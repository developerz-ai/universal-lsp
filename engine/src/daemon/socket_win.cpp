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
#include "daemon/pipe_patience_win.hpp"
#include "daemon/socket.hpp"
#include "daemon/socket_identity_win.hpp"
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/daemon/protocol.hpp"
#include "transport/windows_stream_io.hpp"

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
#include <memory>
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
constexpr auto stdout_write_timeout = 5s;

std::string os_error(DWORD code) {
    return std::system_category().message(static_cast<int>(code));
}

/// Closes a HANDLE; the one call site of CloseHandle in this file.
void close_native(NativeHandle handle) {
    if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
        patience().forget(handle);
        ::CloseHandle(handle);
    }
}

/// The supplied process's user SID, as a string (`S-1-5-21-…`).
std::string process_user_sid(HANDLE process) {
    HANDLE token = nullptr;
    if (::OpenProcessToken(process, TOKEN_QUERY, &token) == 0) {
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
    const core::WinLocal owned_text(text);
    return text;
}

std::wstring pipe_path(const fs::path& path, std::string_view sid) {
    const std::string name = pipe_name(path, sid);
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
    if (::WaitForSingleObject(event, patience().of(handle)) == WAIT_TIMEOUT) {
        // A peer that accepted and never answers: cancel, and wait for the
        // cancellation itself, or the kernel would write into `overlapped` and
        // `data` after they are gone.
        ::CancelIoEx(handle, &overlapped);
        DWORD drained = 0;
        (void)::GetOverlappedResult(handle, &overlapped, &drained, TRUE);
        error = ERROR_TIMEOUT;
        return std::nullopt;
    }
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

core::WinLocal owner_dacl(const std::string& sid) {
    const std::string sddl = "O:" + sid + "D:P(A;;GA;;;" + sid + ")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (::ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl.c_str(), SDDL_REVISION_1,
                                                               &descriptor, nullptr) == 0) {
        throw core::IoError("daemon socket",
                            "cannot build the owner-only DACL: " + os_error(::GetLastError()),
                            "report the Windows version");
    }
    return core::WinLocal(descriptor);
}

OwnedHandle create_instance(const std::wstring& name, const std::string& sid) {
    const auto dacl = owner_dacl(sid);
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), dacl.get(), FALSE};
    // DUPLEX provides generic read and write, including descriptor read access.
    const HANDLE pipe = ::CreateNamedPipeW(
        name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        PIPE_UNLIMITED_INSTANCES, pipe_buffer, pipe_buffer, 0, &attributes);
    if (pipe == INVALID_HANDLE_VALUE) {
        throw core::IoError("daemon::Listener",
                            "cannot create the pipe " + fs::path(name).string() + ": " +
                                os_error(::GetLastError()),
                            "check who holds the pipe name; or run with --no-daemon");
    }
    OwnedHandle owned(pipe);
    // Later instances can inherit the first instance's existing descriptor.
    if (!detail::owner_only_pipe(owned.get(), sid)) {
        throw core::IoError("daemon::Listener",
                            "the named pipe is not owned exclusively by this user",
                            "check who holds the pipe name; or run with --no-daemon");
    }
    return owned;
}

bool client_is_ours(NativeHandle pipe, std::string_view sid) {
    ULONG pid = 0;
    if (::GetNamedPipeClientProcessId(pipe, &pid) == 0) {
        return false;
    }
    const OwnedHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    try {
        return process.get() != nullptr && process_user_sid(process.get()) == sid;
    } catch (const core::IoError&) {
        return false; // exited or inaccessible before its identity could be read
    }
}

/// Authenticate the pipe before sending requests. A vanished process is a
/// retryable disconnect, while another user holding the name is an error.
bool server_is_ours(NativeHandle pipe, std::string_view expected_sid) {
    ULONG pid = 0;
    if (::GetNamedPipeServerProcessId(pipe, &pid) == 0) {
        const auto code = ::GetLastError();
        if (code == ERROR_BROKEN_PIPE || code == ERROR_PIPE_NOT_CONNECTED ||
            code == ERROR_NO_DATA) {
            return false;
        }
        throw core::IoError("daemon::connect_local",
                            "cannot identify the pipe server: " + os_error(code),
                            "report the Windows version; or run with --no-daemon");
    }
    const OwnedHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (process.get() == nullptr) {
        const auto code = ::GetLastError();
        if (code == ERROR_INVALID_PARAMETER) {
            return false; // the process exited between the two calls
        }
        throw core::IoError("daemon::connect_local",
                            "cannot verify the pipe server (pid " + std::to_string(pid) +
                                "): " + os_error(code),
                            "run the shim and daemon as the same user");
    }
    if (process_user_sid(process.get()) != expected_sid) {
        throw core::IoError("daemon::connect_local",
                            "the pipe is served by another user (pid " + std::to_string(pid) + ")",
                            "stop that process, or run with --no-daemon");
    }
    return true;
}

} // namespace

OwnedHandle::~OwnedHandle() {
    close_native(handle_);
}

namespace {

OwnedHandle open_lock_file(const fs::path& file) {
    const auto dacl = owner_dacl(process_user_sid(::GetCurrentProcess()));
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), dacl.get(), FALSE};
    const HANDLE handle = ::CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        &attributes, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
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

struct Listener::Impl : std::enable_shared_from_this<Impl> {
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
        auto owned = create_instance(name, sid);
        waiting.emplace(io, owned.get());
        (void)owned.release();
    }

    void accept_next() {
        asio::windows::overlapped_ptr pending(
            io, [owner = weak_from_this()](const std::error_code& error, std::size_t) {
                auto self = owner.lock();
                if (!self || self->closed) {
                    return;
                }
                transport::NativeStream connected = std::move(*self->waiting);
                self->waiting.reset();
                // ERROR_NO_DATA: the client left before we saw it; drop the instance.
                const bool ok = !error || error.value() == ERROR_PIPE_CONNECTED;
                self->listen(); // the next instance first: a racing client finds it
                self->accept_next();
                if (ok && client_is_ours(connected.native_handle(), self->sid)) {
                    self->on_accept(std::move(connected));
                }
            });
        const BOOL done = ::ConnectNamedPipe(waiting->native_handle(), pending.get());
        const DWORD code = done != 0 ? ERROR_SUCCESS : ::GetLastError();
        if (code == ERROR_SUCCESS || code == ERROR_IO_PENDING) {
            pending.release(); // IOCP owns both immediate success and pending I/O.
            return;
        }
        // Connected before the call (ERROR_PIPE_CONNECTED) or failed at once.
        pending.complete(std::error_code(static_cast<int>(code), std::system_category()), 0);
    }
};

Listener::Listener(asio::io_context& io, const fs::path& path, std::optional<int> inherited)
    : impl_(std::make_shared<Impl>(io)) {
    if (inherited) {
        throw core::ConfigError("daemon::Listener", "socket activation is POSIX-only",
                                "start the daemon without a service manager's socket");
    }
    impl_->sid = process_user_sid(::GetCurrentProcess());
    impl_->name = pipe_path(path, impl_->sid);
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
    const auto sid = process_user_sid(::GetCurrentProcess());
    const std::wstring name = pipe_path(path, sid);
    const auto until = std::chrono::steady_clock::now() + busy_wait;
    for (;;) {
        HANDLE pipe = ::CreateFileW(
            name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) {
            OwnedHandle owned(pipe);
            if (!server_is_ours(owned.get(), sid)) {
                return std::nullopt;
            }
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

void limit_waits(NativeHandle stream, std::chrono::milliseconds limit) {
    // Below INFINITE: a limit that long is no limit, and must not mean "forever" by accident.
    const auto ms = std::clamp<std::chrono::milliseconds::rep>(limit.count(), 0, INFINITE - 1);
    patience().set(stream, static_cast<DWORD>(ms));
}

void close_write(NativeHandle stream) {
    // A zero-length message: the daemon's read completes with 0 bytes.
    DWORD error = 0;
    char none = 0;
    (void)blocking_io(stream, true, &none, 0, error);
}

std::optional<int> forward_stdio(NativeHandle stream) {
    transport::WindowsStreamIo in(::GetStdHandle(STD_INPUT_HANDLE));
    transport::WindowsOutputWriter out(::GetStdHandle(STD_OUTPUT_HANDLE), stdout_write_timeout);
    // A separate reader also supports a synchronous console or pipe.
    std::jthread pump([&in, stream](std::stop_token stop) {
        std::array<char, transport::read_chunk> buffer{};
        while (!stop.stop_requested()) {
            const auto got = in.read(buffer, stop);
            if (got == 0) {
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
    std::optional<int> code;
    SessionEnd end;
    std::array<char, transport::read_chunk> buffer{};
    for (;;) {
        const std::size_t got = read_some(stream, buffer);
        if (got == 0) {
            code = end.exit_code();
            break;
        }
        const std::string_view text = end.take(std::string_view(buffer.data(), got));
        if (!text.empty() && !out.write(text)) {
            code = 1; // stdout closed or stopped making progress
            break;
        }
    }
    transport::stop_io_worker(pump, stream);
    return code;
}

} // namespace ulsp::daemon
#endif
