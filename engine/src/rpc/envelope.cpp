#include "rpc/envelope.hpp"

#include <utility>

namespace ulsp::rpc {
namespace detail {

std::optional<RequestId> parse_request_id(const JsonValue& value) {
    if (yyjson_is_sint(value.raw())) {
        return RequestId{yyjson_get_sint(value.raw())};
    }
    if (yyjson_is_uint(value.raw())) {
        const std::uint64_t number = yyjson_get_uint(value.raw());
        if (number > static_cast<std::uint64_t>(INT64_MAX)) {
            return std::nullopt;
        }
        return RequestId{static_cast<std::int64_t>(number)};
    }
    if (value.is_string()) {
        return RequestId{std::string(value.as_string())};
    }
    return std::nullopt;
}

MutVal to_json(MutDoc& doc, const RequestId& id) {
    if (const auto* number = std::get_if<std::int64_t>(&id)) {
        return doc.integer(*number);
    }
    return doc.string(std::get<std::string>(id));
}

std::string result_response(MutDoc& doc, const RequestId& id, MutVal result) {
    MutVal envelope = doc.object();
    doc.set(envelope, "jsonrpc", doc.string("2.0"));
    doc.set(envelope, "id", to_json(doc, id));
    doc.set(envelope, "result", result);
    return doc.write(envelope);
}

void Batch::deliver(std::optional<std::string> response) {
    std::string array;
    {
        const std::scoped_lock lock(mutex_);
        if (response) {
            responses_.push_back(std::move(*response));
        }
        if (--remaining_ != 0 || responses_.empty()) {
            return;
        }
        array = "[";
        for (std::size_t i = 0; i < responses_.size(); ++i) {
            array += (i == 0 ? "" : ",") + responses_[i];
        }
        array += "]";
    }
    sink_(std::move(array));
}

Reply::Reply(std::shared_ptr<Batch> batch) : batch_(std::move(batch)) {}

void Reply::send(std::string body) const {
    if (batch_) {
        batch_->deliver(std::move(body));
    } else {
        (*sink_)(std::move(body));
    }
}

void Reply::skip() const {
    if (batch_) {
        batch_->deliver(std::nullopt);
    }
}

} // namespace detail

std::string error_response(const std::optional<RequestId>& id, ErrorCode code,
                           std::string_view message) {
    MutDoc doc;
    MutVal error = doc.object();
    doc.set(error, "code", doc.integer(static_cast<std::int32_t>(code)));
    doc.set(error, "message", doc.string(message));
    MutVal envelope = doc.object();
    doc.set(envelope, "jsonrpc", doc.string("2.0"));
    doc.set(envelope, "id", id ? detail::to_json(doc, *id) : doc.null());
    doc.set(envelope, "error", error);
    return doc.write(envelope);
}

} // namespace ulsp::rpc
