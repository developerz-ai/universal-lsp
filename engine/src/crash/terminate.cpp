// std::terminate: says what was thrown, then aborts as before.
//
// The frames are captured here and not in the SIGABRT handler: abort() and
// raise() are the C library's, and musl's have no unwind tables to walk out of.
#include "crash/record.hpp"
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <array>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>
#include <variant>

#if !defined(_WIN32)
#include <cxxabi.h>
#endif

namespace ulsp::crash::detail {
namespace {

std::string type_name(const std::type_info& type) {
#if defined(_WIN32)
    return type.name(); // MSVC's is readable already
#else
    int failed = 0;
    const core::Handle<char, std::free> name(
        abi::__cxa_demangle(type.name(), nullptr, nullptr, &failed));
    return failed == 0 ? name.get() : type.name();
#endif
}

/// The standard library's own exceptions say what a literal in the library (or in
/// graph-lite) says, with numbers: nothing of the user's. Exactly these types: a
/// filesystem_error names a path. Guard: scripts/lint/std-exception-literals.ts.
bool message_is_literal(const std::type_info& type) noexcept {
    const std::array known{&typeid(std::bad_alloc),
                           &typeid(std::bad_array_new_length),
                           &typeid(std::bad_cast),
                           &typeid(std::bad_function_call),
                           &typeid(std::bad_optional_access),
                           &typeid(std::bad_variant_access),
                           &typeid(std::length_error),
                           &typeid(std::logic_error),
                           &typeid(std::out_of_range)};
    for (const auto* k : known) {
        if (type == *k) {
            return true;
        }
    }
    return false;
}

/// Into the crash file: the type, where an engine error was made, and the message
/// when it cannot name anything of the user's. On stderr: the whole message.
void describe(State& s, const std::exception& e) {
    const std::string type = type_name(typeid(e));
    s.exception << "exception: " << type;
    if (const auto* error = dynamic_cast<const core::Error*>(&e)) {
        s.exception << " (" << core::to_string(error->code())
                    << ")\nthrown_at: " << core::source_file(error->where()) << ":"
                    << std::uint64_t{error->where().line()};
    }
    const bool literal = message_is_literal(typeid(e));
    s.exception << "\nmessage: " << (literal ? e.what() : "withheld (it may name a file)") << "\n";
    (void)say("ulsp: uncaught " + type + ": " + e.what() + "\n"); // never waits on stderr
}

} // namespace

namespace {

[[noreturn]] void wait_for_the_end(State& s) noexcept {
    s.parked.fetch_add(1);
    for (;;) {
        std::this_thread::sleep_for(std::chrono::hours{1});
    }
}

} // namespace

Termination claim_termination() noexcept {
    const std::uint64_t me = this_thread_id();
    std::uint64_t owner = 0;
    if (state().terminating.compare_exchange_strong(owner, me)) {
        return Termination::first;
    }
    return owner == me ? Termination::again : Termination::other;
}

void on_terminate() noexcept {
    State& s = state();
    const Termination claim = claim_termination();
    if (claim == Termination::other) {
        // The first thread's abort ends the process with its record; an abort
        // here could come first and be recorded without that thread's exception.
        wait_for_the_end(s);
    }
    if (claim == Termination::first) {
        capture_here(s.terminate_frames);
        if (const std::exception_ptr thrown = std::current_exception()) {
            try {
                std::rethrow_exception(thrown);
            } catch (const std::exception& e) {
                describe(s, e);
            } catch (...) {
                s.exception << "exception: not a std::exception\n";
            }
        } else {
            s.exception << "exception: none (std::terminate called)\n";
        }
    }
    std::abort();
}

} // namespace ulsp::crash::detail
