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

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <csignal>
#include <cstring>
#include <cwchar>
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

constinit std::array<std::array<wchar_t, 1024>, 3> directories{};
std::atomic<DWORD> crashing{0};
LPTOP_LEVEL_EXCEPTION_FILTER runtime_filter = nullptr;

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
    static std::array<wchar_t, 1152> path;
    for (const auto& directory : directories) {
        ::CreateDirectoryW(directory.data(), nullptr);
    }
    (void)std::swprintf(path.data(), path.size(), L"%ls\\crash-%lld-%lu.txt",
                        directories.back().data(), static_cast<long long>(event.unix_seconds),
                        ::GetCurrentProcessId());
    // %LOCALAPPDATA% grants its user alone, and the file inherits that.
    core::WinHandle file =
        core::own_handle(::CreateFileW(path.data(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                       CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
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
    static detail::FixedText<256> message;
    message << "ulsp: crashed" << (file ? "" : "; no details could be written")
            << ". Run `ulsp report` to file a bug\n";
    (void)detail::say(message.view());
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

/// The first crash only: the process ends with it.
bool claim() noexcept {
    DWORD nobody = 0;
    return crashing.compare_exchange_strong(nobody, ::GetCurrentThreadId());
}

LONG WINAPI on_exception(EXCEPTION_POINTERS* pointers) {
    constexpr DWORD cpp_exception = 0xE06D7363;
    const auto& thrown = *pointers->ExceptionRecord;
    if (thrown.ExceptionCode == cpp_exception) {
        // The C++ runtime's filter calls std::terminate: on_terminate, on_abort.
        return runtime_filter != nullptr ? runtime_filter(pointers) : EXCEPTION_CONTINUE_SEARCH;
    }
    if (claim()) {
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
    if (!claim()) {
        return;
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
        // Made now, owner-only: the handler's own CreateDirectoryW, at crash time,
        // is the fallback for one removed meanwhile.
        (void)core::create_private_directories(dir);
        const auto state_dir = dir.parent_path();
        const std::array paths{state_dir.parent_path().wstring(), state_dir.wstring(),
                               dir.wstring()};
        for (std::size_t i = 0; i < paths.size(); ++i) {
            if (paths.at(i).size() >= directories.at(i).size()) {
                return;
            }
            std::ranges::copy(paths.at(i), directories.at(i).begin());
        }
    } catch (const std::exception&) {
        return; // no memory for a path: the process has other problems, and will say so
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
