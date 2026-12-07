#include "engine/rpc/message.hpp"

#include "engine/core/log.hpp"

namespace ulsp::rpc {

std::string_view to_string(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::parse_error:
        return "ParseError";
    case ErrorCode::invalid_request:
        return "InvalidRequest";
    case ErrorCode::method_not_found:
        return "MethodNotFound";
    case ErrorCode::invalid_params:
        return "InvalidParams";
    case ErrorCode::internal_error:
        return "InternalError";
    case ErrorCode::server_not_initialized:
        return "ServerNotInitialized";
    case ErrorCode::request_failed:
        return "RequestFailed";
    case ErrorCode::request_cancelled:
        return "RequestCancelled";
    case ErrorCode::content_modified:
        return "ContentModified";
    }
    return "Unknown";
}

std::string to_string(const RequestId& id) {
    if (const auto* number = std::get_if<std::int64_t>(&id)) {
        return std::to_string(*number);
    }
    std::string out = "\"";
    core::append_json_escaped(out, std::get<std::string>(id));
    return out + "\"";
}

} // namespace ulsp::rpc
