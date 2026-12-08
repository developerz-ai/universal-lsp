#include "engine/core/error.hpp"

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
    }
    return "unknown";
}

Error::Error(ErrorCode code, std::string seam, std::string problem, std::string fix)
    : code_(code), seam_(std::move(seam)), problem_(std::move(problem)), fix_(std::move(fix)) {
    message_.append(to_string(code_))
        .append(" error at ")
        .append(seam_)
        .append(": ")
        .append(problem_)
        .append(" (fix: ")
        .append(fix_)
        .append(")");
}

} // namespace ulsp::core
