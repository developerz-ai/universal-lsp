#include "engine/core/error.hpp"

#include "engine/core/allowlist.hpp"
#include "engine/core/one_line.hpp"

#include <algorithm>

namespace ulsp::core {

std::string_view to_string(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::invariant:
        return "invariant";
    case ErrorCode::config:
        return "config";
    case ErrorCode::protocol:
        return "protocol";
    case ErrorCode::io:
        return "io";
    case ErrorCode::plugin:
        return "plugin";
    case ErrorCode::budget_exceeded:
        return "budget_exceeded";
    case ErrorCode::cancelled:
        return "cancelled";
    case ErrorCode::integrity:
        return "integrity";
    case ErrorCode::source_changed:
        return "source_changed";
    }
    return "unknown";
}

Error::Error(ErrorCode code, std::string seam, std::string problem, std::string fix,
             std::source_location where)
    : code_(code), where_(where), seam_(std::move(seam)), problem_(one_line(std::move(problem))),
      fix_(one_line(std::move(fix))) {
    message_.append(to_string(code_))
        .append(" error at ")
        .append(seam_)
        .append(": ")
        .append(problem_)
        .append(" (fix: ")
        .append(fix_)
        .append(")");
}

std::source_location where_made(const std::exception& error,
                                std::source_location otherwise) noexcept {
    const auto* ours = dynamic_cast<const Error*>(&error);
    return ours != nullptr ? ours->where() : otherwise;
}

std::string_view how_to_report(const std::exception& error) noexcept {
    const auto* ours = dynamic_cast<const Error*>(&error);
    return ours != nullptr && ours->code() != ErrorCode::invariant
               ? std::string_view{}
               : "This is a bug in ulsp: `ulsp report` in a shell packs the details for an issue.";
}

std::string source_file(const std::source_location& where) {
    return repo_relative(where.file_name());
}

std::string repo_relative(std::string_view file) {
    std::string out(file);
    std::ranges::replace(out, '\\', '/');
    std::string_view rest = out;
    for (;;) { // cmake/BuildSpeed.cmake: the prefix map, and ccache's base directory
        if (rest.starts_with("./")) {
            rest.remove_prefix(2);
        } else if (rest.starts_with("../")) {
            rest.remove_prefix(3);
        } else {
            return allowlist::source_file(rest) ? std::string(rest) : std::string("unknown");
        }
    }
}

bool is_source_place(std::string_view text) noexcept {
    const auto colon = text.rfind(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    const std::string_view line = text.substr(colon + 1);
    return allowlist::source_file(text.substr(0, colon)) && !line.empty() && line.size() <= 10 &&
           std::ranges::all_of(line, [](char c) { return c >= '0' && c <= '9'; });
}

} // namespace ulsp::core
