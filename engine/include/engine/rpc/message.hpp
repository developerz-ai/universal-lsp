// JSON-RPC 2.0 vocabulary shared by the LSP and MCP front-ends: request ids,
// the wire error codes, and the error a handler throws to choose one.
#ifndef ULSP_ENGINE_RPC_MESSAGE_HPP
#define ULSP_ENGINE_RPC_MESSAGE_HPP

#include "engine/core/error.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace ulsp::rpc {

/// JSON-RPC 2.0 (§5.1) plus the LSP 3.17 additions. Negative and wider than
/// 16 bits, hence the 32-bit base.
enum class ErrorCode : std::int32_t {
    parse_error = -32700,
    invalid_request = -32600,
    method_not_found = -32601,
    invalid_params = -32602,
    internal_error = -32603,
    server_not_initialized = -32002,
    request_failed = -32803,
    request_cancelled = -32800,
    content_modified = -32801,
};

std::string_view to_string(ErrorCode code) noexcept;

/// A request id is an integer or a string (JSON-RPC 2.0 §4); the two never
/// compare equal, so `1` and `"1"` are different requests.
using RequestId = std::variant<std::int64_t, std::string>;

/// `7` or `"seven"` — the id as JSON, for logs and error messages.
std::string to_string(const RequestId& id);

/// Thrown by a handler to answer with a specific JSON-RPC code. Any other
/// `ProtocolError` from a handler becomes `invalid_params`; any other `Error`
/// becomes `internal_error` (rpc/dispatcher is the one catch seam).
class RpcError : public core::ProtocolError {
public:
    RpcError(ErrorCode code, std::string seam, std::string problem, std::string fix)
        : core::ProtocolError(std::move(seam), std::move(problem), std::move(fix)),
          rpc_code_(code) {}

    ErrorCode rpc_code() const noexcept { return rpc_code_; }

private:
    ErrorCode rpc_code_;
};

} // namespace ulsp::rpc

#endif // ULSP_ENGINE_RPC_MESSAGE_HPP
