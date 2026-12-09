// Child-process transport for the same scripted test clients used on POSIX.
// An overlapped pipe lets a response use an event and a deadline, without polling.
#ifndef ULSP_TESTS_ENGINE_DAEMON_PROCESS_WIN_HPP
#define ULSP_TESTS_ENGINE_DAEMON_PROCESS_WIN_HPP
#if defined(_WIN32)

#include "daemon/socket.hpp"
#include "engine/core/error.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <gtest/gtest.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <type_traits>
#include <vector>

namespace ulsp::test {

enum class ChildStdio { synchronous, overlapped_messages };

namespace process_detail {

using daemon::OwnedHandle;

[[noreturn]] inline void fail(const char* api) {
    throw core::IoError("test::Process",
                        std::string(api) + ": " +
                            std::system_category().message(static_cast<int>(::GetLastError())),
                        "check the test process and its handles");
}

inline std::string quote(std::string_view arg) {
    std::string out = "\"";
    std::size_t slashes = 0;
    for (const char c : arg) {
        if (c == '\\') {
            ++slashes;
            continue;
        }
        out.append(c == '"' ? 2 * slashes + 1 : slashes, '\\');
        out += c;
        slashes = 0;
    }
    out.append(2 * slashes, '\\');
    return out + '"';
}

struct EnvLess {
    bool operator()(const std::string& a, const std::string& b) const {
        return ::_stricmp(a.c_str(), b.c_str()) < 0;
    }
};

inline std::string environment(const std::map<std::string, std::string>& overrides) {
    std::map<std::string, std::string, EnvLess> vars;
    const std::unique_ptr<char, decltype(&::FreeEnvironmentStringsA)> block(
        ::GetEnvironmentStringsA(), ::FreeEnvironmentStringsA);
    if (!block) {
        fail("GetEnvironmentStringsA");
    }
    for (const char* e = block.get(); *e != '\0'; e += std::strlen(e) + 1) {
        const std::string row(e);
        const auto eq = row.find('=', 1); // a drive's cwd is a pseudo-variable called '=C:'
        vars.emplace(row.substr(0, eq), row.substr(eq + 1));
    }
    for (const auto& [name, value] : overrides) {
        if (value.empty()) {
            vars.erase(name);
        } else {
            vars.insert_or_assign(name, value);
        }
    }
    std::string flat;
    for (const auto& [name, value] : vars) {
        flat.append(name).append("=").append(value).push_back('\0');
    }
    flat.push_back('\0');
    return flat;
}

inline std::wstring pipe_name() {
    static std::atomic<unsigned> next{0};
    return L"\\\\.\\pipe\\ulsp-test-" + std::to_wstring(::GetCurrentProcessId()) + L"-" +
           std::to_wstring(next.fetch_add(1));
}

inline void accept_open_pipe(HANDLE pipe) {
    OVERLAPPED accept{};
    if (::ConnectNamedPipe(pipe, &accept) == 0 && ::GetLastError() != ERROR_PIPE_CONNECTED) {
        fail("ConnectNamedPipe");
    }
}

inline std::pair<OwnedHandle, OwnedHandle> input_pipe(SECURITY_ATTRIBUTES& inherit,
                                                      ChildStdio mode) {
    if (mode == ChildStdio::overlapped_messages) {
        const auto name = pipe_name();
        const HANDLE reader = ::CreateNamedPipeW(
            name.c_str(),
            PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, 0,
            256 * 1024, 0, &inherit);
        if (reader == INVALID_HANDLE_VALUE) {
            fail("CreateNamedPipeW");
        }
        OwnedHandle child_input(reader);
        const HANDLE writer =
            ::CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (writer == INVALID_HANDLE_VALUE) {
            fail("CreateFileW");
        }
        OwnedHandle parent_input(writer);
        accept_open_pipe(reader);
        return {std::move(child_input), std::move(parent_input)};
    }
    HANDLE reader = nullptr;
    HANDLE writer = nullptr;
    if (::CreatePipe(&reader, &writer, &inherit, 0) == 0) {
        fail("CreatePipe");
    }
    OwnedHandle child_input(reader);
    OwnedHandle parent_input(writer);
    if (::SetHandleInformation(writer, HANDLE_FLAG_INHERIT, 0) == 0) {
        fail("SetHandleInformation");
    }
    return {std::move(child_input), std::move(parent_input)};
}

/// Child stdout: only the writing handle is inheritable, and the parent read
/// is overlapped. Usually the child uses a synchronous writing handle.
inline std::pair<OwnedHandle, OwnedHandle> output_pipe(SECURITY_ATTRIBUTES& inherit,
                                                       ChildStdio mode) {
    const auto name = pipe_name();
    constexpr DWORD output_capacity = 64 * 1024;
    HANDLE input = ::CreateNamedPipeW(
        name.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, output_capacity, 0, nullptr);
    if (input == INVALID_HANDLE_VALUE) {
        fail("CreateNamedPipeW");
    }
    OwnedHandle reader(input);
    const DWORD flags = mode == ChildStdio::overlapped_messages ? FILE_FLAG_OVERLAPPED : 0;
    HANDLE output =
        ::CreateFileW(name.c_str(), GENERIC_WRITE, 0, &inherit, OPEN_EXISTING, flags, nullptr);
    if (output == INVALID_HANDLE_VALUE) {
        fail("CreateFileW");
    }
    OwnedHandle writer(output);
    accept_open_pipe(reader.get());
    return {std::move(reader), std::move(writer)};
}

/// Concurrent shims must never inherit and keep each other's pipes open.
inline PROCESS_INFORMATION launch(const std::vector<std::string>& args,
                                  const std::filesystem::path& cwd,
                                  const std::map<std::string, std::string>& env,
                                  std::array<HANDLE, 3> handles) {
    SIZE_T bytes = 0;
    (void)::InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<std::byte> storage(bytes);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (::InitializeProcThreadAttributeList(attrs, 1, 0, &bytes) == 0) {
        fail("InitializeProcThreadAttributeList");
    }
    const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                          decltype(&::DeleteProcThreadAttributeList)>
        guard(attrs, ::DeleteProcThreadAttributeList);
    if (::UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(),
                                    sizeof(handles), nullptr, nullptr) == 0) {
        fail("UpdateProcThreadAttribute");
    }
    STARTUPINFOEXA startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = handles[0];
    startup.StartupInfo.hStdOutput = handles[1];
    startup.StartupInfo.hStdError = handles[2];
    startup.lpAttributeList = attrs;
    std::string command;
    for (const auto& arg : args) {
        if (!command.empty()) {
            command += ' ';
        }
        command += quote(arg);
    }
    auto flat = environment(env);
    PROCESS_INFORMATION process{};
    const auto dir = cwd.string();
    if (::CreateProcessA(args[0].c_str(), command.data(), nullptr, nullptr, TRUE,
                         CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, flat.data(), dir.c_str(),
                         &startup.StartupInfo, &process) == 0) {
        fail("CreateProcessA");
    }
    return process;
}

} // namespace process_detail

class ProcessTransport {
public:
    ProcessTransport(const std::vector<std::string>& args, const std::filesystem::path& cwd,
                     const std::map<std::string, std::string>& env,
                     ChildStdio mode = ChildStdio::synchronous) {
        using process_detail::fail;
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        auto [from_parent, parent_input] = process_detail::input_pipe(inherit, mode);
        in_ = std::move(parent_input);
        auto [reader, writer] = process_detail::output_pipe(inherit, mode);
        out_ = std::move(reader);

        HANDLE stderr_copy = nullptr;
        const HANDLE self = ::GetCurrentProcess();
        if (::DuplicateHandle(self, ::GetStdHandle(STD_ERROR_HANDLE), self, &stderr_copy, 0, TRUE,
                              DUPLICATE_SAME_ACCESS) == 0) {
            fail("DuplicateHandle");
        }
        const daemon::OwnedHandle child_error(stderr_copy);
        const auto child =
            process_detail::launch(args, cwd, env, {from_parent.get(), writer.get(), stderr_copy});
        process_ = daemon::OwnedHandle(child.hProcess);
        const daemon::OwnedHandle thread(child.hThread);
        pid_ = child.dwProcessId;
    }

    ~ProcessTransport() {
        close_input();
        if (running()) {
            ::TerminateProcess(process_.get(), 1);
            ::WaitForSingleObject(process_.get(), INFINITE);
        }
    }

    ProcessTransport(const ProcessTransport&) = delete;
    ProcessTransport& operator=(const ProcessTransport&) = delete;
    ProcessTransport(ProcessTransport&&) = delete;
    ProcessTransport& operator=(ProcessTransport&&) = delete;

    DWORD pid() const noexcept { return pid_; }

    void write(const std::string& bytes) {
        std::string_view rest = bytes;
        while (!rest.empty()) {
            DWORD put = 0;
            const auto cap = static_cast<DWORD>(std::min<std::size_t>(rest.size(), MAXDWORD));
            ASSERT_NE(::WriteFile(in_.get(), rest.data(), cap, &put, nullptr), 0);
            ASSERT_GT(put, 0U) << "child stdin closed";
            rest.remove_prefix(put);
        }
    }

    void close_input() { in_ = {}; }

    bool running() const { return ::WaitForSingleObject(process_.get(), 0) == WAIT_TIMEOUT; }

    int wait(std::chrono::milliseconds timeout = std::chrono::seconds{60}) const {
        if (::WaitForSingleObject(process_.get(), static_cast<DWORD>(timeout.count())) !=
            WAIT_OBJECT_0) {
            return -1;
        }
        DWORD code = 0;
        return ::GetExitCodeProcess(process_.get(), &code) != 0 ? static_cast<int>(code) : -1;
    }

    std::size_t read(std::span<char> bytes, std::chrono::steady_clock::time_point until) {
        const auto left =
            std::chrono::ceil<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            return 0;
        }
        const daemon::OwnedHandle event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (event.get() == nullptr) {
            process_detail::fail("CreateEventW");
        }
        OVERLAPPED read{};
        read.hEvent = event.get();
        const auto cap = static_cast<DWORD>(bytes.size());
        DWORD got = 0;
        if (::ReadFile(out_.get(), bytes.data(), cap, &got, &read) != 0) {
            return got;
        }
        if (::GetLastError() != ERROR_IO_PENDING) {
            return 0;
        }
        if (::WaitForSingleObject(event.get(), static_cast<DWORD>(left.count())) != WAIT_OBJECT_0) {
            ::CancelIoEx(out_.get(), &read);
            (void)::GetOverlappedResult(out_.get(), &read, &got, TRUE);
            return 0;
        }
        return ::GetOverlappedResult(out_.get(), &read, &got, FALSE) != 0 ? got : 0;
    }

private:
    daemon::OwnedHandle process_;
    daemon::OwnedHandle in_;
    daemon::OwnedHandle out_;
    DWORD pid_ = 0;
};

} // namespace ulsp::test
#endif
#endif // ULSP_TESTS_ENGINE_DAEMON_PROCESS_WIN_HPP
