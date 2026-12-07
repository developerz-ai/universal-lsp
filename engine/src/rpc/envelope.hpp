// Private to rpc/: the JSON-RPC envelope on both sides of a message, and the
// collector that turns a batch's responses back into one array.
#ifndef ULSP_ENGINE_SRC_RPC_ENVELOPE_HPP
#define ULSP_ENGINE_SRC_RPC_ENVELOPE_HPP

#include "engine/rpc/dispatcher.hpp"
#include "engine/rpc/json.hpp"
#include "engine/rpc/message.hpp"

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::rpc::detail {

/// An `id` (or a progress token): an integer or a string; nullopt for any other
/// JSON type, including the fractional numbers JSON-RPC forbids.
std::optional<RequestId> parse_request_id(const JsonValue& value);

MutVal to_json(MutDoc& doc, const RequestId& id);

/// `{"jsonrpc":"2.0","id":…,"result":…}` serialised from `doc`.
std::string result_response(MutDoc& doc, const RequestId& id, MutVal result);

/// Collects the responses of one batch (JSON-RPC 2.0 §6) and sends them as one
/// array once the last element answered. A batch of notifications sends nothing.
class Batch {
public:
    Batch(const Sink& sink, std::size_t elements) : sink_(sink), remaining_(elements) {}

    void deliver(std::optional<std::string> response);

private:
    const Sink& sink_;
    std::mutex mutex_;
    std::size_t remaining_;
    std::vector<std::string> responses_;
};

} // namespace ulsp::rpc::detail

#endif // ULSP_ENGINE_SRC_RPC_ENVELOPE_HPP
