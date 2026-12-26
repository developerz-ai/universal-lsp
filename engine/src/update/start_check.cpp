// `ulsp update` running the ulsp it downloaded, once, as `--version` (ADR 0016): one of the
// product's two places that start a process, pinned by path in
// scripts/lint/no-subprocess-allowlist.ts.
// It never runs another tool.
#include "update/start_check.hpp"

#include "engine/core/handles.hpp"
#include "engine/core/path_encoding.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <format>
#include <memory>
#include <type_traits>
#include <vector>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <thread>
#endif
#if defined(__linux__)
#include <linux/close_range.h>
#include <sys/syscall.h>
#endif

namespace ulsp::update {
namespace {

namespace fs = std::filesystem;

/// How the run ended, and the start of what it wrote.
struct Run {
    /// False: it still ran at the limit, and was killed.
    bool ended = false;
    /// The exit code; of a signal, 128 and its number, as a shell has it.
    std::uint32_t code = 0;
    std::string out;
    std::string err;
};

/// A version is a few bytes. One that fills a pipe with more blocks, and runs into the limit.
constexpr std::size_t max_output = 4096;

/// Said for a program that is none, or none for this system.
constexpr std::string_view not_started = "the system cannot start it";

core::IoError cannot_run(const std::string& problem) {
    return core::IoError("update::start_check", "cannot run the new binary: " + problem,
                         "nothing was replaced; retry, or install the release another way "
                         "(docs/engine/distribution.md)");
}

#if defined(_WIN32)

core::IoError last_error(const char* call) {
    return cannot_run(std::string(call) + ": " +
                      std::system_category().message(static_cast<int>(::GetLastError())));
}

struct Pipe {
    core::WinHandle read;
    core::WinHandle write;
};

/// The writing end is for the child; the reading one stays here.
core::Result<Pipe> make_pipe() {
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE read = nullptr;
    HANDLE write = nullptr;
    if (::CreatePipe(&read, &write, &inheritable, 1U << 16U) == 0) {
        return core::fail(last_error("CreatePipe"));
    }
    Pipe pipe{core::own_handle(read), core::own_handle(write)};
    if (::SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0) == 0) {
        return core::fail(last_error("SetHandleInformation"));
    }
    return pipe;
}

std::string written(HANDLE read) {
    DWORD available = 0;
    if (::PeekNamedPipe(read, nullptr, 0, nullptr, &available, nullptr) == 0 || available == 0) {
        return {};
    }
    std::string text(max_output, '\0');
    DWORD got = 0;
    if (::ReadFile(read, text.data(), static_cast<DWORD>(text.size()), &got, nullptr) == 0) {
        return {};
    }
    text.resize(got);
    return text;
}

core::Result<Run> run_version(const fs::path& binary, std::chrono::milliseconds limit) {
    core::Result<Pipe> out = make_pipe();
    core::Result<Pipe> err = make_pipe();
    if (!out || !err) {
        return core::fail(!out ? out.error() : err.error());
    }
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const core::WinHandle null = core::own_handle(
        ::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (null == nullptr) {
        return core::fail(last_error("CreateFile(NUL)"));
    }
    // These three and no other inheritable handle of this process.
    std::array<HANDLE, 3> handles{null.get(), out.value().write.get(), err.value().write.get()};
    SIZE_T bytes = 0;
    (void)::InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<std::byte> storage(bytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (::InitializeProcThreadAttributeList(attributes, 1, 0, &bytes) == 0) {
        return core::fail(last_error("InitializeProcThreadAttributeList"));
    }
    const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                          decltype(&::DeleteProcThreadAttributeList)>
        owned_attributes(attributes, ::DeleteProcThreadAttributeList);
    if (::UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                    handles.data(), sizeof(handles), nullptr, nullptr) == 0) {
        return core::fail(last_error("UpdateProcThreadAttribute"));
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = handles[0];
    startup.StartupInfo.hStdOutput = handles[1];
    startup.StartupInfo.hStdError = handles[2];
    startup.lpAttributeList = attributes;
    std::wstring command = L"\"" + binary.native() + L"\" --version";
    PROCESS_INFORMATION child{};
    // The child has this process's error mode: with the default one a crash opens a window
    // and waits for somebody to close it.
    const UINT mode = ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const BOOL started = ::CreateProcessW(binary.c_str(), command.data(), nullptr, nullptr, TRUE,
                                          CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                          nullptr, &startup.StartupInfo, &child);
    const DWORD start_error = ::GetLastError();
    ::SetErrorMode(mode);
    if (started == 0) { // as a child that could not become the program says it elsewhere
        std::string why = std::system_category().message(static_cast<int>(start_error));
        if (const auto name = why.find("%1"); name != std::string::npos) { // its own blank
            why.replace(name, 2, core::path_to_utf8(binary.filename()));
        }
        return Run{.ended = true,
                   .code = start_error,
                   .out = {},
                   .err = std::string(not_started) + ": " + why};
    }
    const core::WinHandle thread = core::own_handle(child.hThread);
    const core::WinHandle process = core::own_handle(child.hProcess);
    Run run;
    run.ended =
        ::WaitForSingleObject(process.get(), static_cast<DWORD>(limit.count())) == WAIT_OBJECT_0;
    if (!run.ended) {
        ::TerminateProcess(process.get(), 1);
        ::WaitForSingleObject(process.get(), INFINITE); // its file can be removed only then
    }
    DWORD code = 0;
    if (::GetExitCodeProcess(process.get(), &code) == 0) {
        return core::fail(last_error("GetExitCodeProcess"));
    }
    run.code = code;
    run.out = written(out.value().read.get());
    run.err = written(err.value().read.get());
    return run;
}

std::string spelled(std::uint32_t code) {
    return code > 255 ? std::format("exit 0x{:08X}", code) : "exit " + std::to_string(code);
}

bool illegal_instruction(std::uint32_t code) {
    return code == EXCEPTION_ILLEGAL_INSTRUCTION;
}

#else

struct Pipe {
    core::UniqueFd read;
    core::UniqueFd write;
};

/// Neither end survives an exec, and reading never waits.
core::Result<Pipe> make_pipe() {
    std::array<int, 2> ends{-1, -1};
    if (::pipe(ends.data()) != 0) {
        return core::fail(cannot_run("pipe: " + std::system_category().message(errno)));
    }
    Pipe pipe{core::UniqueFd(ends[0]), core::UniqueFd(ends[1])};
    if (::fcntl(ends[0], F_SETFD, FD_CLOEXEC) != 0 || ::fcntl(ends[1], F_SETFD, FD_CLOEXEC) != 0 ||
        ::fcntl(ends[0], F_SETFL, O_NONBLOCK) != 0) {
        return core::fail(cannot_run("fcntl: " + std::system_category().message(errno)));
    }
    return pipe;
}

std::string written(int fd) {
    std::string text(max_output, '\0');
    ssize_t got = 0;
    do {
        got = ::read(fd, text.data(), text.size());
    } while (got < 0 && errno == EINTR);
    text.resize(got > 0 ? static_cast<std::size_t>(got) : 0);
    return text;
}

/// In the child, after fork: only async-signal-safe calls, everything else is built before.
[[noreturn]] void exec_version(const char* binary, int out, int err) {
    ::setsid(); // no terminal to ask anything on, and a group to kill it with what it starts
    const int null = ::open("/dev/null", O_RDONLY);
    if (null < 0 || ::dup2(null, 0) < 0 || ::dup2(out, 1) < 0 || ::dup2(err, 2) < 0) {
        ::_exit(127);
    }
#if defined(__linux__)
    ::syscall(SYS_close_range, 3U, ~0U, 0U); // nothing else of this process's
#endif
    ::execl(binary, binary, "--version", static_cast<char*>(nullptr));
    (void)!::write(2, not_started.data(), not_started.size());
    ::_exit(127);
}

core::Result<Run> run_version(const fs::path& binary, std::chrono::milliseconds limit) {
    const core::Result<Pipe> out = make_pipe();
    const core::Result<Pipe> err = make_pipe();
    if (!out || !err) {
        return core::fail(!out ? out.error() : err.error());
    }
    const std::string path = binary.string();
    // Whoever started ulsp may have had it ignored, and then there is no child to wait for.
    (void)std::signal(SIGCHLD, SIG_DFL);
    const pid_t child = ::fork();
    if (child < 0) {
        return core::fail(cannot_run("fork: " + std::system_category().message(errno)));
    }
    if (child == 0) {
        exec_version(path.c_str(), out.value().write.get(), err.value().write.get());
    }
    Run run;
    run.ended = true;
    int status = 0;
    // Asked for, not waited for: a process that closes its output may still be running, and
    // one it started may keep the output open after it.
    const auto deadline = std::chrono::steady_clock::now() + limit;
    for (;;) {
        const pid_t done = ::waitpid(child, &status, run.ended ? WNOHANG : 0);
        if (done == child) {
            break;
        }
        if (done < 0 && errno != EINTR) {
            return core::fail(cannot_run("waitpid: " + std::system_category().message(errno)));
        }
        if (run.ended && std::chrono::steady_clock::now() >= deadline) {
            run.ended = false;
            ::kill(-child, SIGKILL);
            ::kill(child, SIGKILL); // it may not have reached setsid
        } else if (run.ended) {
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
    }
    run.code = static_cast<std::uint32_t>(WIFSIGNALED(status) ? 128 + WTERMSIG(status)
                                                              : WEXITSTATUS(status));
    run.out = written(out.value().read.get());
    run.err = written(err.value().read.get());
    return run;
}

std::string spelled(std::uint32_t code) {
    return "exit " + std::to_string(code);
}

bool illegal_instruction(std::uint32_t code) {
    return code == 128U + static_cast<std::uint32_t>(SIGILL);
}

#endif

std::string first_line(std::string_view text) {
    return std::string(text.substr(0, text.find_first_of("\r\n")));
}

/// Why this run is no ulsp whose version `expected` takes; empty when it is.
std::string problem_of(const Run& run, const std::function<bool(const std::string&)>& expected,
                       std::chrono::milliseconds limit) {
    if (!run.ended) {
        return "it did not answer `--version` within " + std::to_string(limit.count()) + " ms";
    }
    if (run.code == 0) {
        const std::string said = first_line(run.out);
        return expected(said) ? "" : "it says it is '" + said + "'";
    }
    std::string why = "`--version` ended with " + spelled(run.code);
    if (illegal_instruction(run.code)) {
        why += ": this CPU lacks x86-64-v2, or another instruction the release needs";
    }
    if (const std::string said = first_line(run.err); !said.empty()) {
        why += ": " + said;
    }
    return why;
}

} // namespace

core::Result<std::monostate> starts_as(const fs::path& binary, const Version& release,
                                       std::chrono::milliseconds limit) {
    const core::Result<Run> run = run_version(binary, limit);
    if (!run) {
        return core::fail(run.error());
    }
    const std::string version = release.to_string();
    const auto expected = [&](const std::string& said) { return said == version; };
    if (const std::string why = problem_of(run.value(), expected, limit); !why.empty()) {
        return core::fail(core::IoError(
            "update::start_check", "ulsp " + version + " does not run on this machine: " + why,
            "nothing was replaced, the ulsp you have is as it was; what each release needs is in "
            "docs/engine/stability.md, and `ulsp update --version X.Y.Z` installs another"));
    }
    return std::monostate{};
}

core::Result<std::monostate> starts(const fs::path& binary, std::chrono::milliseconds limit) {
    const core::Result<Run> run = run_version(binary, limit);
    if (!run) {
        return core::fail(run.error());
    }
    const auto expected = [](const std::string& said) { return parse_version(said).has_value(); };
    if (const std::string why = problem_of(run.value(), expected, limit); !why.empty()) {
        return core::fail(core::IoError(
            "update::start_check", binary.string() + " is no ulsp that runs here: " + why,
            "nothing was replaced, the ulsp you have is as it was; `ulsp update --version X.Y.Z` "
            "installs another"));
    }
    return std::monostate{};
}

} // namespace ulsp::update
