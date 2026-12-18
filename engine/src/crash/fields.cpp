#include "crash/fields.hpp"

#include "engine/core/allowlist.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace ulsp::crash::detail {
namespace {

bool digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

bool lower(char c) noexcept {
    return c >= 'a' && c <= 'z';
}

bool upper(char c) noexcept {
    return c >= 'A' && c <= 'Z';
}

bool hex(char c) noexcept {
    return digit(c) || (c >= 'a' && c <= 'f');
}

/// 1 to `most` characters, each one `allowed` accepts.
template <class Allowed>
bool all(std::string_view text, std::size_t most, Allowed allowed) noexcept {
    return !text.empty() && text.size() <= most && std::ranges::all_of(text, allowed);
}

bool number(std::string_view text, std::size_t most) noexcept {
    return all(text, most, digit);
}

bool one_of(std::string_view value, std::initializer_list<std::string_view> known) noexcept {
    return std::ranges::find(known, value) != known.end();
}

/// "0.5.0", "1.2.3-rc.1".
bool version(std::string_view v) noexcept {
    std::size_t dots = 0;
    std::size_t at = 0;
    for (; at < v.size() && (digit(v[at]) || v[at] == '.'); ++at) {
        dots += v[at] == '.' ? 1U : 0U;
    }
    const std::string_view tail = v.substr(at);
    return dots == 2 && at > 0 && digit(v.front()) && digit(v[at - 1]) &&
           (tail.empty() ||
            ((tail.front() == '-' || tail.front() == '+') &&
             all(tail.substr(1), 16, [](char c) { return lower(c) || digit(c) || c == '.'; })));
}

/// "2026-12-16T21:30:00Z".
bool utc_time(std::string_view t) noexcept {
    constexpr std::string_view shape = "dddd-dd-ddTdd:dd:ddZ";
    if (t.size() != shape.size()) {
        return false;
    }
    for (std::size_t i = 0; i < shape.size(); ++i) {
        if (shape[i] == 'd' ? !digit(t[i]) : t[i] != shape[i]) {
            return false;
        }
    }
    return true;
}

/// "SIGSEGV (11)", "ACCESS_VIOLATION (3221225477)".
bool signal(std::string_view s) noexcept {
    const auto space = s.find(" (");
    return space != std::string_view::npos && s.ends_with(')') &&
           all(s.substr(0, space), 32, [](char c) { return upper(c) || c == '_'; }) &&
           number(s.substr(space + 2, s.size() - space - 3), 10);
}

/// A C++ type of ours or of the standard library, and an engine error's code:
/// "ulsp::core::IoError (io)", "class std::bad_alloc" (MSVC's spelling).
bool exception(std::string_view e) noexcept {
    if (one_of(e, {"not a std::exception", "none (std::terminate called)"})) {
        return true;
    }
    if (e.ends_with(')')) {
        const auto open = e.rfind(" (");
        if (open == std::string_view::npos || !all(e.substr(open + 2, e.size() - open - 3), 24,
                                                   [](char c) { return lower(c) || c == '_'; })) {
            return false;
        }
        e = e.substr(0, open);
    }
    for (const std::string_view tag : {"class ", "struct "}) {
        if (e.starts_with(tag)) {
            e.remove_prefix(tag.size());
        }
    }
    const bool ours = e.starts_with("std::") || e.starts_with("ulsp::") ||
                      e.starts_with("asio::") || e.starts_with("__gnu_cxx::");
    return ours && all(e, 200, [](char c) {
               // An enum template argument demangles as a cast:
               // "ulsp::core::CodedError<(ulsp::core::ErrorCode)3>".
               return lower(c) || upper(c) || digit(c) || c == '_' || c == ':' || c == '<' ||
                      c == '>' || c == ',' || c == '*' || c == '&' || c == ' ' || c == '(' ||
                      c == ')';
           });
}

/// "main", "background worker": a ThreadScope role, lowercase words.
bool role(std::string_view r) noexcept {
    return all(r, 32, [](char c) { return lower(c) || c == ' '; }) && !r.starts_with(' ') &&
           !r.ends_with(' ') && r.find("  ") == std::string_view::npos;
}

} // namespace

bool well_formed(std::string_view key, std::string_view value) noexcept {
    if (key == "version") {
        return version(value);
    }
    if (key == "commit") {
        return value == "unknown" || (value.size() >= 7 && all(value, 40, hex));
    }
    if (key == "build") {
        return value == "unknown" || (value.size() >= 8 && all(value, 64, hex));
    }
    if (key == "platform") {
        return one_of(value, {"linux-x64", "linux-arm64", "darwin-x64", "darwin-arm64",
                              "windows-x64", "unknown"});
    }
    if (key == "time") {
        return utc_time(value);
    }
    if (key == "uptime_ms") {
        return number(value, 20);
    }
    if (key == "signal") {
        return signal(value);
    }
    if (key == "fault") {
        return value == "high" || (value.starts_with("0x") && all(value.substr(2), 16, hex));
    }
    if (key == "exception") {
        return exception(value);
    }
    if (key == "thrown_at") {
        return core::is_source_place(value);
    }
    if (key == "process") {
        return one_of(value, {"cli", "daemon", "runner", "shim"});
    }
    if (key == "verb") {
        return all(value, 32, [](char c) { return lower(c) || c == '-'; });
    }
    if (key == "thread") {
        return role(value);
    }
    if (key == "request") { // an LSP or MCP method, or an MCP tool, that ulsp registers
        return core::allowlist::request(value);
    }
    if (key == "language") {
        return all(value, 24, [](char c) { return lower(c) || digit(c) || c == '_'; });
    }
    return false; // `message` included: free text, kept in the file and never read back
}

bool is_crash_file_name(std::string_view name) noexcept {
    // A decimal number as FixedText writes it: no sign, no leading zero.
    const auto number = [](std::string_view& rest, std::size_t max_digits) {
        std::size_t n = 0;
        while (n < rest.size() && n <= max_digits && rest[n] >= '0' && rest[n] <= '9') {
            ++n;
        }
        const bool ok = n >= 1 && n <= max_digits && (n == 1 || rest.front() != '0');
        rest.remove_prefix(n);
        return ok;
    };
    std::string_view rest = name;
    if (!rest.starts_with("crash-")) {
        return false;
    }
    rest.remove_prefix(6);
    if (!number(rest, 20) || !rest.starts_with('-')) {
        return false;
    }
    rest.remove_prefix(1);
    return number(rest, 20) && rest == ".txt";
}

} // namespace ulsp::crash::detail
