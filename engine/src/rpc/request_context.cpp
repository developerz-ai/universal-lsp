#include "engine/rpc/dispatcher.hpp"
#include "rpc/envelope.hpp"

#include <utility>

namespace ulsp::rpc {
namespace {

std::optional<RequestId> progress_token(Protocol protocol, const JsonValue& params) {
    if (!params.is_object()) {
        return std::nullopt;
    }
    switch (protocol) {
    case Protocol::lsp:
        return detail::parse_request_id(params.field("workDoneToken"));
    case Protocol::mcp: {
        const JsonValue meta = params.field("_meta");
        return meta.is_object() ? detail::parse_request_id(meta.field("progressToken"))
                                : std::nullopt;
    }
    }
    return std::nullopt;
}

} // namespace

RequestContext::RequestContext(Protocol protocol, RequestId id, JsonValue params,
                               std::stop_token stop, const Sink& sink)
    : protocol_(protocol), id_(std::move(id)), params_(std::move(params)), stop_(std::move(stop)),
      sink_(sink), progress_token_(progress_token(protocol_, params_)) {}

void RequestContext::throw_if_cancelled() const {
    if (stop_.stop_requested()) {
        throw core::Cancelled("rpc::RequestContext", "request " + to_string(id_) + " cancelled",
                              "expected after the client cancels; nothing to fix");
    }
}

void RequestContext::notify(std::string_view method, MutDoc& doc, MutVal params) const {
    MutVal message = doc.object();
    doc.set(message, "jsonrpc", doc.string("2.0"));
    doc.set(message, "method", doc.string(method));
    doc.set(message, "params", params);
    sink_(doc.write(message));
}

void RequestContext::progress(std::uint32_t done, std::optional<std::uint32_t> total,
                              std::string_view message) {
    if (!progress_token_ || stop_.stop_requested()) {
        return;
    }
    MutDoc doc;
    MutVal params = doc.object();
    switch (protocol_) {
    case Protocol::lsp: {
        doc.set(params, "token", detail::to_json(doc, *progress_token_));
        MutVal value = doc.object();
        doc.set(value, "kind", doc.string(progress_begun_ ? "report" : "begin"));
        doc.set(value, progress_begun_ ? "message" : "title", doc.string(message));
        if (total && *total > 0) {
            const std::uint64_t percent = std::uint64_t{done} * 100U / *total;
            doc.set(value, "percentage", doc.integer(static_cast<std::int64_t>(percent)));
        }
        doc.set(params, "value", value);
        progress_begun_ = true;
        notify("$/progress", doc, params);
        return;
    }
    case Protocol::mcp: {
        if (progress_begun_ && done <= last_done_) {
            throw core::InvariantError("rpc::RequestContext::progress",
                                       "MCP progress went from " + std::to_string(last_done_) +
                                           " to " + std::to_string(done),
                                       "MCP requires progress to increase with every report");
        }
        doc.set(params, "progressToken", detail::to_json(doc, *progress_token_));
        doc.set(params, "progress", doc.integer(done));
        if (total) {
            doc.set(params, "total", doc.integer(*total));
        }
        doc.set(params, "message", doc.string(message));
        progress_begun_ = true;
        last_done_ = done;
        notify("notifications/progress", doc, params);
        return;
    }
    }
}

void RequestContext::finish_progress() {
    if (protocol_ != Protocol::lsp || !progress_begun_ || !progress_token_) {
        return;
    }
    MutDoc doc;
    MutVal value = doc.object();
    doc.set(value, "kind", doc.string("end"));
    MutVal params = doc.object();
    doc.set(params, "token", detail::to_json(doc, *progress_token_));
    doc.set(params, "value", value);
    progress_begun_ = false;
    notify("$/progress", doc, params);
}

} // namespace ulsp::rpc
