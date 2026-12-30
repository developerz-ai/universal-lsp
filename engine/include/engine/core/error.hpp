// The engine's error vocabulary. Two channels, chosen by who is at fault:
//   - a thrown `Error` subclass for bugs and broken invariants (fail fast, loudly);
//   - `Result<T>` for failures the world causes on purpose or by accident —
//     I/O, parse, a client sending a bad position, a budget running out.
// Every message names the value, the seam, and the fix (docs/standards/code-style.md).
#ifndef ULSP_ENGINE_CORE_ERROR_HPP
#define ULSP_ENGINE_CORE_ERROR_HPP

#include <cstdint>
#include <exception>
#include <source_location>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace ulsp::core {

enum class ErrorCode : std::uint8_t {
    invariant,
    config,
    protocol,
    io,
    plugin,
    budget_exceeded,
    cancelled,
    /// Bytes that fail an authenticity or integrity check: a bad checksum or signature.
    integrity,
};

std::string_view to_string(ErrorCode code) noexcept;

/// Base of every engine error. `what()` is the composed one-line message.
class Error : public std::exception {
public:
    Error(ErrorCode code, std::string seam, std::string problem, std::string fix,
          std::source_location where = std::source_location::current());

    const char* what() const noexcept override { return message_.c_str(); }

    ErrorCode code() const noexcept { return code_; }

    const std::string& seam() const noexcept { return seam_; }

    const std::string& problem() const noexcept { return problem_; }

    const std::string& fix() const noexcept { return fix_; }

    /// Where in this codebase it was made (a subclass with a constructor of its
    /// own: that constructor). What a crash file and a bug report may say of an
    /// error: its message can name the user's files.
    const std::source_location& where() const noexcept { return where_; }

private:
    ErrorCode code_;
    std::source_location where_;
    std::string seam_;
    std::string problem_;
    std::string fix_;
    std::string message_;
};

/// One distinct, catchable type per code; the code is the type.
template <ErrorCode Code>
class CodedError : public Error {
public:
    CodedError(std::string seam, std::string problem, std::string fix,
               std::source_location where = std::source_location::current())
        : Error(Code, std::move(seam), std::move(problem), std::move(fix), where) {}
};

/// A bug in this codebase: a precondition the caller was obliged to meet.
using InvariantError = CodedError<ErrorCode::invariant>;
using ConfigError = CodedError<ErrorCode::config>;
using ProtocolError = CodedError<ErrorCode::protocol>;
using IoError = CodedError<ErrorCode::io>;
using PluginError = CodedError<ErrorCode::plugin>;
using BudgetExceeded = CodedError<ErrorCode::budget_exceeded>;
using Cancelled = CodedError<ErrorCode::cancelled>;
using IntegrityError = CodedError<ErrorCode::integrity>;

/// `error.where()`, or `otherwise` for an exception that is not an `Error`.
std::source_location
where_made(const std::exception& error,
           std::source_location otherwise = std::source_location::current()) noexcept;

/// The words an answer adds when `error` is a bug of ours — a broken invariant, or an
/// exception nobody here throws on purpose — and not of the world or the caller: how
/// to report it. "" otherwise.
std::string_view how_to_report(const std::exception& error) noexcept;

/// `where.file_name()` relative to the repository, with `/` on every platform:
/// "engine/src/core/log.cpp". A Windows build spells it with `\`, which a log line
/// would write into JSON as an escape and a report would not know as ours.
std::string source_file(const std::source_location& where);

/// `file` relative to the repository, separators as `/`: without the leading "./"
/// and "../" a build gives it (-ffile-prefix-map leaves "./engine/…"; ccache's
/// CCACHE_BASEDIR hands the compiler paths relative to the build tree,
/// "../../engine/…", and on Windows "..\..\engine\…"). "unknown" for any path
/// that is not one of this build's own files (core/allowlist.hpp), so a build
/// without the prefix map never hands its builder's home directory, and a test
/// never its file, to a log line or a crash file.
std::string repo_relative(std::string_view file);

/// "engine/src/core/log.cpp:12": a file of this build (core/allowlist.hpp), and a line.
bool is_source_place(std::string_view text) noexcept;

/// The failure arm of a `Result`, so `return fail(IoError{...});` reads as intent.
template <class E>
struct Failure {
    E error;
};

template <class E>
Failure<std::decay_t<E>> fail(E&& error) {
    return {std::forward<E>(error)};
}

/// Shaped like C++23 `std::expected<T, Error>`; the project is C++20 (swap only
/// by ADR). The error is held by value as the `Error` base: the subclass is a
/// construction-time convenience, `code()` is what callers branch on.
template <class T>
class [[nodiscard]] Result {
public:
    Result(T value) : state_(std::in_place_index<0>, std::move(value)) {}

    template <class E>
        requires std::is_base_of_v<Error, E>
    Result(Failure<E> failure) : state_(std::in_place_index<1>, std::move(failure.error)) {}

    bool has_value() const noexcept { return state_.index() == 0; }

    explicit operator bool() const noexcept { return has_value(); }

    /// Throws the held error: reaching for a value that is not there is a bug
    /// at the call site, and the error it carries says why it is not there. It is
    /// thrown as the `Error` it is held as: no `catch` of a subclass sees it.
    T& value() & {
        throw_if_error();
        return std::get<0>(state_);
    }

    const T& value() const& {
        throw_if_error();
        return std::get<0>(state_);
    }

    T&& value() && {
        throw_if_error();
        return std::get<0>(std::move(state_));
    }

    const Error& error() const {
        if (has_value()) {
            throw InvariantError("Result::error", "error() called on a Result holding a value",
                                 "check has_value() before reading error()");
        }
        return std::get<1>(state_);
    }

private:
    void throw_if_error() const {
        if (!has_value()) {
            throw std::get<1>(state_);
        }
    }

    std::variant<T, Error> state_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_ERROR_HPP
