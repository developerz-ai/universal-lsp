// Windows: an unhandled structured exception (an access violation, a stack
// overflow) reaches the process's last filter; std::terminate and abort() reach
// SIGABRT. Both write the file and let Windows end the process as it would have.
// Compiled only on _WIN32 (engine/CMakeLists.txt); the guard leaves an empty
// unit for CI's clang-tidy, which lists every tracked source on Linux.
#if defined(_WIN32)
#include "crash/record.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/crash/build.hpp"
#include "engine/crash/crash.hpp"
#include "engine/crash/files.hpp"
#include "engine/version.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <csignal>
#include <cstring>
#include <exception>
#include <iterator>
#include <string>

namespace ulsp::crash {
namespace detail {
namespace {

const char* image() noexcept {
    return reinterpret_cast<const char*>(::GetModuleHandleW(nullptr));
}

const IMAGE_NT_HEADERS64& headers() noexcept {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image());
    return *reinterpret_cast<const IMAGE_NT_HEADERS64*>(image() + dos->e_lfanew);
}

/// Unwinds from `context` with the tables every x64 function has.
void walk(CONTEXT context, bool exact, Frames& out) noexcept {
    while ((exact || context.Rip != 0) && out.count < max_frames) { // a call through null is exact
        out.add(static_cast<std::uintptr_t>(exact ? context.Rip : context.Rip - 1));
        exact = false;
        DWORD64 base = 0;
        auto* entry = ::RtlLookupFunctionEntry(context.Rip, &base, nullptr);
        if (entry == nullptr) {
            // A leaf, or a call through null: the return address is on top of the stack.
            SIZE_T got = 0;
            DWORD64 caller = 0;
            if (::ReadProcessMemory(::GetCurrentProcess(), std::bit_cast<void*>(context.Rsp),
                                    &caller, sizeof(caller), &got) == 0) {
                return;
            }
            context.Rip = caller;
            context.Rsp += sizeof(caller);
            continue;
        }
        void* handler_data = nullptr;
        DWORD64 frame = 0;
        ::RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, entry, &context, &handler_data,
                           &frame, nullptr);
    }
}

} // namespace

/// Addresses come out as RVAs: `llvm-symbolizer --relative-address` reads them.
Module find_module() noexcept {
    const auto& nt = headers();
    const auto begin = reinterpret_cast<std::uintptr_t>(image());
    return {begin, begin + nt.OptionalHeader.BaseOfCode,
            begin + nt.OptionalHeader.BaseOfCode + nt.OptionalHeader.SizeOfCode};
}

/// The PDB's GUID and age, from the CodeView record the linker left in the image.
std::string_view find_build_id() noexcept {
    static FixedText<48> id;
    const auto& directory = headers().OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    const auto* entry =
        reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(image() + directory.VirtualAddress);
    for (DWORD i = 0; i < directory.Size / sizeof(*entry) && id.view().empty(); ++i) {
        const char* const record = image() + entry[i].AddressOfRawData;
        if (entry[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW || std::memcmp(record, "RSDS", 4) != 0) {
            continue;
        }
        for (int at = 4; at < 4 + 16 + 4; ++at) { // "RSDS", GUID, age
            const auto byte = static_cast<unsigned char>(record[at]);
            id << std::string_view(&"0123456789abcdef"[byte >> 4U], 1)
               << std::string_view(&"0123456789abcdef"[byte & 0xFU], 1);
        }
    }
    return id.view();
}

/// Only to a console or a file: a write to a pipe blocks while it is full, and
/// Windows has no way to ask first.
bool say(std::string_view text) noexcept {
    HANDLE const err = ::GetStdHandle(STD_ERROR_HANDLE);
    const DWORD type =
        err == nullptr || err == INVALID_HANDLE_VALUE ? FILE_TYPE_UNKNOWN : ::GetFileType(err);
    if (type != FILE_TYPE_CHAR && type != FILE_TYPE_DISK) {
        return false;
    }
    DWORD put = 0;
    return ::WriteFile(err, text.data(), static_cast<DWORD>(text.size()), &put, nullptr) != 0 &&
           put == text.size();
}

void capture_here(Frames& out) noexcept {
    CONTEXT context;
    ::RtlCaptureContext(&context);
    walk(context, false, out);
}

} // namespace detail

namespace {

using detail::state;

#if defined(ULSP_SANITIZED)
constexpr bool sanitized = true; // its handlers say more than ours: install nothing
#else
constexpr bool sanitized = false;
#endif

std::atomic<DWORD> crashing{0};
LPTOP_LEVEL_EXCEPTION_FILTER runtime_filter = nullptr;
/// The crash directory, checked at install (owned by this user, writable by
/// nobody else) and held open from then on: the filter creates its file relative
/// to it, never through a path. Never closed: a crash during exit is recorded too.
/// Shared for deletion, so the directory can still be removed; then nothing is.
constinit HANDLE crash_directory = nullptr;
/// Owner-only, made by `install`: the handler creates nothing others may read.
/// Empty (install could not build it): the handler writes nothing at all.
core::WinLocal file_security;

std::string_view name_of(DWORD code) noexcept {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
        return "ACCESS_VIOLATION";
    case EXCEPTION_STACK_OVERFLOW:
        return "STACK_OVERFLOW";
    case EXCEPTION_ILLEGAL_INSTRUCTION:
        return "ILLEGAL_INSTRUCTION";
    case EXCEPTION_IN_PAGE_ERROR:
        return "IN_PAGE_ERROR";
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
        return "INT_DIVIDE_BY_ZERO";
    default:
        return "EXCEPTION";
    }
}

/// The crash file, created with its first part written: before the stack is
/// walked, which can fault again on a smashed stack. Empty when it cannot be made.
core::WinHandle begin_record(const detail::Event& event) noexcept {
    static detail::RecordText text;
    static detail::FixedText<64> name;
    static std::array<wchar_t, 64> wide;
    if (crash_directory == nullptr || !file_security) {
        return {};
    }
    name.clear();
    detail::crash_file_name(name, static_cast<std::uint64_t>(event.unix_seconds),
                            ::GetCurrentProcessId());
    const std::string_view ascii = name.view();
    std::ranges::copy(ascii, wide.begin()); // digits and letters: ASCII
    const auto bytes = static_cast<USHORT>(ascii.size() * sizeof(wchar_t));
    UNICODE_STRING relative{bytes, bytes, wide.data()};
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &relative, OBJ_CASE_INSENSITIVE, crash_directory,
                               file_security.get());
    IO_STATUS_BLOCK status{};
    HANDLE raw = nullptr;
    const NTSTATUS created = ::NtCreateFile(&raw, FILE_GENERIC_WRITE, &attributes, &status, nullptr,
                                            FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_CREATE,
                                            FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT |
                                                FILE_SYNCHRONOUS_IO_NONALERT,
                                            nullptr, 0);
    core::WinHandle file = created < 0 ? core::WinHandle{} : core::own_handle(raw);
    text.clear();
    detail::write_head(text, state(), event, activity);
    DWORD put = 0;
    if (file) {
        ::WriteFile(file.get(), text.view().data(), static_cast<DWORD>(text.view().size()), &put,
                    nullptr);
    }
    return file;
}

/// The frames after the head, and the note on stderr.
void finish_record(const core::WinHandle& file, const detail::Frames& frames) noexcept {
    static detail::RecordText text;
    text.clear();
    detail::write_frames(text, state().module, frames);
    DWORD put = 0;
    if (file) {
        ::WriteFile(file.get(), text.view().data(), static_cast<DWORD>(text.view().size()), &put,
                    nullptr);
    }
    // Nothing on stderr: the crash file, and the next `ulsp status`, are the record.
}

detail::Event event_now() noexcept {
    detail::Event event;
    FILETIME now{};
    ::GetSystemTimeAsFileTime(&now);
    const std::uint64_t ticks = (std::uint64_t{now.dwHighDateTime} << 32U) | now.dwLowDateTime;
    constexpr std::uint64_t ticks_per_second = 10'000'000;
    constexpr std::int64_t epoch_difference = 11'644'473'600; // 1601 to 1970
    event.unix_seconds = static_cast<std::int64_t>(ticks / ticks_per_second) - epoch_difference;
    event.uptime_ms = ::GetTickCount64() - state().started_ms;
    return event;
}

enum class Claim : std::uint8_t { first, again, other };

/// The first crash records; the process ends with it. `again`: the recording
/// thread itself faulted, and ends it now. `other`: another thread records.
Claim claim() noexcept {
    const DWORD me = ::GetCurrentThreadId();
    DWORD owner = 0;
    if (crashing.compare_exchange_strong(owner, me)) {
        return Claim::first;
    }
    return owner == me ? Claim::again : Claim::other;
}

/// A thread that crashed while another records: returning would let Windows end
/// the process before the record is written, so it waits for the end instead.
[[noreturn]] void wait_for_the_recorder() noexcept {
    for (;;) {
        ::Sleep(INFINITE);
    }
}

LONG WINAPI on_exception(EXCEPTION_POINTERS* pointers) {
    constexpr DWORD cpp_exception = 0xE06D7363;
    const auto& thrown = *pointers->ExceptionRecord;
    if (thrown.ExceptionCode == cpp_exception) {
        // The C++ runtime's filter calls std::terminate: on_terminate, on_abort.
        return runtime_filter != nullptr ? runtime_filter(pointers) : EXCEPTION_CONTINUE_SEARCH;
    }
    const Claim claimed = claim();
    if (claimed == Claim::other) {
        wait_for_the_recorder();
    }
    if (claimed == Claim::first) {
        detail::Event event = event_now();
        event.name = name_of(thrown.ExceptionCode);
        event.number = thrown.ExceptionCode;
        const auto fault = thrown.NumberParameters > 1
                               ? static_cast<std::uintptr_t>(thrown.ExceptionInformation[1])
                               : 0;
        if (thrown.ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
            event.fault = &fault;
        }
        const core::WinHandle file = begin_record(event);
        static detail::Frames frames;
        detail::walk(*pointers->ContextRecord, true, frames);
        finish_record(file, frames);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void on_abort(int /*signal*/) {
    const Claim claimed = claim();
    if (claimed == Claim::other) {
        wait_for_the_recorder();
    }
    if (claimed == Claim::again) {
        return; // the recorder's own abort: the process ends now
    }
    detail::Event event = event_now();
    event.name = "SIGABRT";
    event.number = SIGABRT;
    const core::WinHandle file = begin_record(event);
    if (state().terminating.load() != detail::this_thread_id()) {
        detail::capture_here(state().terminate_frames);
    }
    finish_record(file, state().terminate_frames);
}

} // namespace

void install(const std::filesystem::path& dir) noexcept {
    if constexpr (sanitized) {
        return;
    }
    try {
        // Not made, or not this user's alone: the filter then records nothing.
        if (!core::create_private_directories(dir)) {
            file_security = core::owner_only_descriptor(false);
            core::WinHandle held = core::own_handle(::CreateFileW(
                dir.c_str(),
                FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_ADD_FILE | READ_CONTROL |
                    FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (held && core::owner_controls_recovery(held.get(), true)) {
                crash_directory = held.release(); // for the life of the process
            }
        }
    } catch (const std::exception&) {
        return; // no memory for a descriptor: the process has other problems
    }
    auto& s = state();
    s.started_ms = ::GetTickCount64();
    s.module = detail::find_module();
    s.identity << "version: " << version_string() << "\ncommit: " << build_commit()
               << "\nbuild: " << (build_id().empty() ? "unknown" : build_id())
               << "\nplatform: " << build_platform() << "\n";
    const ThreadScope main("main");
    runtime_filter = ::SetUnhandledExceptionFilter(on_exception);
    std::signal(SIGABRT, on_abort);
    std::set_terminate(detail::on_terminate);
    prune_crash_files(dir);
}

void set_process(std::string_view kind, std::string_view verb) noexcept {
    state().process = kind;
    state().verb = verb;
}

ThreadScope::ThreadScope(std::string_view role) noexcept {
    activity.thread = role;
    ULONG reserve = ULONG{32} << 10; // what the filter needs after a stack overflow
    ::SetThreadStackGuarantee(&reserve);
}

ThreadScope::~ThreadScope() = default;

} // namespace ulsp::crash

#endif // defined(_WIN32)
