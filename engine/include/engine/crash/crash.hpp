// A crash leaves a file (docs/engine/crash-reports.md).
//
// `install` once, first thing in an executable: from then on a fatal signal, a
// std::terminate and (Windows) an unhandled structured exception write
// `<dir>/crash-<unix time>-<pid>.txt` and one line on stderr, and then let the
// process die of what killed it — same signal, same exit status, same core dump.
//
// Everything the handler needs is resolved by `install`: in the handler there are
// only async-signal-safe calls. The file itself is created in the handler, so a
// process that does not crash writes nothing.
//
// In a sanitizer build `install` does nothing: the sanitizer's own handlers say more.
#ifndef ULSP_ENGINE_CRASH_CRASH_HPP
#define ULSP_ENGINE_CRASH_CRASH_HPP

#include <filesystem>
#include <string_view>

namespace ulsp::crash {

/// Installs the handlers; crash files go to `dir`, which need not exist. Also
/// deletes the oldest files there past `max_crash_files` (files.hpp).
void install(const std::filesystem::path& dir) noexcept;

/// What this process is: "cli", "daemon", "runner" or "shim", and the verb of a
/// CLI run. Both must outlive the process and be names of ours (activity.hpp).
void set_process(std::string_view kind, std::string_view verb = {}) noexcept;

/// First thing in a thread's body: names the thread, and gives it a stack to
/// handle its own stack overflow on (64 KiB of address space, no memory until used).
class ThreadScope {
public:
    explicit ThreadScope(std::string_view role) noexcept;
    ~ThreadScope();
    ThreadScope(const ThreadScope&) = delete;
    ThreadScope& operator=(const ThreadScope&) = delete;
    ThreadScope(ThreadScope&&) = delete;
    ThreadScope& operator=(ThreadScope&&) = delete;

private:
#if !defined(_WIN32)
    void* stack_ = nullptr; // the alternate signal stack; Windows reserves its own
#endif
};

} // namespace ulsp::crash

#endif // ULSP_ENGINE_CRASH_CRASH_HPP
