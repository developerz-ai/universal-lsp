#include "engine/rpc/dispatcher.hpp"

#include "engine/crash/activity.hpp"
#include "rpc/envelope.hpp"

#include <exception>
#include <string>
#include <utility>

namespace ulsp::rpc {
namespace {

using detail::Reply;

std::string_view cancel_method(Protocol protocol) noexcept {
    switch (protocol) {
    case Protocol::lsp:
        return "$/cancelRequest";
    case Protocol::mcp:
        return "notifications/cancelled";
    }
    return {};
}

std::string_view cancel_id_field(Protocol protocol) noexcept {
    switch (protocol) {
    case Protocol::lsp:
        return "id";
    case Protocol::mcp:
        return "requestId";
    }
    return {};
}

/// Runs the body of a pooled job. Handler errors are answered inside it, so
/// anything escaping is a dispatcher bug — and an escape would vanish into the
/// discarded TaskHandle. Terminate loudly instead (the verbose handler prints it).
template <class Body>
void worker_job(Body&& body) noexcept {
    try {
        std::forward<Body>(body)();
    } catch (...) {
        std::terminate();
    }
}

void deliver(const Reply& reply, std::optional<std::string> response) {
    if (response) {
        reply.send(std::move(*response));
    } else {
        reply.skip();
    }
}

} // namespace

Dispatcher::Dispatcher(Protocol protocol, core::InteractivePool& pool, Sink sink, core::Logger& log)
    : lifecycle_(protocol), pool_(pool), sink_(std::move(sink)), log_(log) {}

Dispatcher::~Dispatcher() {
    drain();
}

void Dispatcher::drain() {
    cancel_all();
    std::unique_lock lock(mutex_);
    idle_cv_.wait(lock, [this] { return pending_ == 0; });
}

void Dispatcher::add(std::string method, Method entry) {
    if (method == cancel_method(protocol())) {
        throw core::InvariantError("rpc::Dispatcher::add", method + " is built into the dispatcher",
                                   "do not register the protocol's cancel method");
    }
    if (methods_.contains(method)) {
        throw core::InvariantError("rpc::Dispatcher::add", method + " registered twice",
                                   "register each method once, before the first receive()");
    }
    const auto added = methods_.emplace(std::move(method), std::move(entry)).first;
    added->second.name = added->first;
}

void Dispatcher::add_request(std::string method, RequestHandler handler, MethodOptions options) {
    add(std::move(method), Method{std::move(handler), {}, std::move(options), {}});
}

void Dispatcher::add_notification(std::string method, NotificationHandler handler,
                                  MethodOptions options) {
    add(std::move(method), Method{{}, std::move(handler), std::move(options), {}});
}

void Dispatcher::receive(std::string_view body) {
    std::shared_ptr<const JsonDoc> doc;
    try {
        doc = std::make_shared<const JsonDoc>(JsonDoc::parse(body));
    } catch (const core::ProtocolError& e) {
        sink_(error_response(std::nullopt, ErrorCode::parse_error, e.what()));
        return;
    }
    const JsonValue root = doc->root();
    if (!root.is_array()) {
        handle(doc, root, Reply{sink_});
        return;
    }
    // JSON-RPC 2.0 batches: MCP 2025-03-26 requires them; LSP never sends one.
    const std::vector<JsonValue> elements = root.elements();
    if (protocol() != Protocol::mcp || elements.empty()) {
        sink_(error_response(std::nullopt, ErrorCode::invalid_request,
                             elements.empty() ? "empty batch" : "LSP does not accept batches"));
        return;
    }
    if (elements.size() > max_batch) {
        sink_(error_response(std::nullopt, ErrorCode::invalid_request,
                             "a batch of " + std::to_string(elements.size()) +
                                 " messages: at most " + std::to_string(max_batch) +
                                 " are taken; none was run, send them in smaller batches"));
        return;
    }
    const auto batch = std::make_shared<detail::Batch>(sink_, elements.size());
    for (const JsonValue& element : elements) {
        handle(doc, element, Reply{batch});
    }
}

void Dispatcher::handle(const std::shared_ptr<const JsonDoc>& doc, const JsonValue& message,
                        const Reply& reply) {
    if (!message.is_object()) {
        reject(reply, std::nullopt, ErrorCode::invalid_request,
               "message is " + std::string(message.type_name()) + ", not a JSON-RPC object");
        return;
    }
    const JsonValue id_field = message.field("id");
    const std::optional<RequestId> id = detail::parse_request_id(id_field);
    const JsonValue version = message.field("jsonrpc");
    if (!version.is_string() || version.as_string() != "2.0") {
        reject(reply, id, ErrorCode::invalid_request, "\"jsonrpc\" must be \"2.0\"");
        return;
    }
    const JsonValue method_field = message.field("method");
    if (!method_field.present()) {
        if (id && (message.field("result").present() || message.field("error").present())) {
            // What the client says to `ask`: nobody waits for it.
            log_.log(core::LogLevel::debug, "ignored a response from the client", to_string(*id));
            reply.skip();
            return;
        }
        reject(reply, id, ErrorCode::invalid_request, "message has no \"method\"");
        return;
    }
    if (!method_field.is_string()) {
        reject(reply, id, ErrorCode::invalid_request, "\"method\" must be a string");
        return;
    }
    if (id_field.present() && !id) {
        reject(reply, std::nullopt, ErrorCode::invalid_request,
               "\"id\" must be an integer or a string");
        return;
    }
    JsonValue params = message.field("params");
    if (params.is_null()) {
        params = JsonValue{}; // some clients write out what they do not send
    }
    if (params.present() && !params.is_object() && !params.is_array()) {
        reject(reply, id, ErrorCode::invalid_request, "\"params\" must be an object or an array");
        return;
    }
    const std::string_view name = method_field.as_string();
    const bool is_request = id.has_value();

    switch (lifecycle_.admit(name, is_request)) {
    case Admission::dispatch:
        break;
    case Admission::not_initialized:
        reject(reply, id,
               protocol() == Protocol::lsp ? ErrorCode::server_not_initialized
                                           : ErrorCode::invalid_request,
               std::string(name) + " before initialize");
        return;
    case Admission::already_initialized:
        reject(reply, id, ErrorCode::invalid_request, "initialize sent twice");
        return;
    case Admission::after_shutdown:
        reject(reply, id, ErrorCode::invalid_request, std::string(name) + " after shutdown");
        return;
    case Admission::drop:
        reply.skip();
        return;
    }

    if (name == cancel_method(protocol())) {
        if (is_request) {
            reject(reply, id, ErrorCode::invalid_request, std::string(name) + " is a notification");
            return;
        }
        cancel(params);
        reply.skip();
        return;
    }
    const auto found = methods_.find(std::string(name));
    const bool known =
        found != methods_.end() && (is_request ? static_cast<bool>(found->second.request)
                                               : static_cast<bool>(found->second.notification));
    if (!known) {
        if (is_request) {
            reject(reply, id, ErrorCode::method_not_found, "unknown method " + std::string(name));
            return;
        }
        log_.log(core::LogLevel::debug, "ignored notification " + std::string(name));
        reply.skip();
        return;
    }
    if (is_request) {
        dispatch_request(doc, found->second, *id, params, reply);
        return;
    }
    dispatch_notification(doc, found->first, found->second, params);
    reply.skip();
}

void Dispatcher::dispatch_request(const std::shared_ptr<const JsonDoc>& doc, const Method& method,
                                  RequestId id, const JsonValue& params, const Reply& reply) {
    if (method.options.exec == Exec::io_thread) {
        deliver(reply, run_request(method, id, params, std::stop_token{}));
        return;
    }
    Job job;
    try {
        job = routed(method, params);
    } catch (const core::ProtocolError& e) {
        reject(reply, id, ErrorCode::invalid_params, e.what());
        return;
    }
    std::stop_source stop;
    {
        const std::scoped_lock lock(mutex_);
        if (!in_flight_.try_emplace(id, stop).second) {
            reply.send(error_response(id, ErrorCode::invalid_request,
                                      "request id " + to_string(id) + " is already in flight"));
            return;
        }
    }
    job.run = [this, doc, &method, id = std::move(id), params, stop,
               reply](const std::stop_token& pool_stop) mutable {
        // Pool shutdown stops the request too; the client's cancel arrives on `stop`.
        const std::stop_callback link(pool_stop, [&stop] { stop.request_stop(); });
        auto response = run_request(method, id, params, stop.get_token());
        {
            // Before the client has the answer: it may use the id again at once.
            const std::scoped_lock lock(mutex_);
            in_flight_.erase(id);
        }
        deliver(reply, std::move(response));
    };
    submit(std::move(job));
}

void Dispatcher::dispatch_notification(const std::shared_ptr<const JsonDoc>& doc,
                                       std::string_view name, const Method& method,
                                       const JsonValue& params) {
    if (method.options.exec == Exec::io_thread) {
        run_notification(name, method, params);
        return;
    }
    Job job;
    try {
        job = routed(method, params);
    } catch (const core::ProtocolError& e) {
        log_.log(core::LogLevel::error, e.what());
        return;
    }
    job.run = [this, doc, name, &method, params](const std::stop_token& /*stop*/) {
        run_notification(name, method, params);
    };
    submit(std::move(job));
}

void Dispatcher::run_ahead(std::string_view name, std::function<void()> work) {
    Job job;
    if (queue_key_) {
        job.queue = queue_key_(name, JsonValue{});
    }
    job.ticket.ahead = true;
    job.run = [this, name, work = std::move(work)](const std::stop_token& /*stop*/) {
        const crash::Doing doing(&crash::Activity::request, name);
        try {
            work();
        } catch (const std::exception& e) {
            log_.log(core::LogLevel::error, std::string(name) + ": " + e.what(), {},
                     core::where_made(e));
        }
    };
    submit(std::move(job));
}

void Dispatcher::submit(Job job) {
    {
        const std::scoped_lock lock(mutex_);
        ++pending_;
        order_.add(std::move(job));
    }
    start_ready();
}

void Dispatcher::start_ready() {
    std::unique_lock lock(mutex_);
    if (starting_) {
        return;
    }
    starting_ = true;
    while (auto job = order_.next()) {
        lock.unlock();
        pool_.submit(
            job->queue, job->serial,
            [this, run = std::move(job->run), ticket = job->ticket](const std::stop_token& stop) {
                worker_job([&] {
                    run(stop);
                    finish_job(ticket);
                });
            });
        lock.lock();
    }
    starting_ = false;
}

std::optional<std::string> Dispatcher::run_request(const Method& method, const RequestId& id,
                                                   const JsonValue& params,
                                                   const std::stop_token& stop) noexcept {
    const crash::Doing doing(&crash::Activity::request, method.name);
    RequestContext context(protocol(), id, params, stop, sink_);
    std::string response;
    bool cancelled = false;
    const auto failed = [&](const std::exception& e) {
        log_.log(core::LogLevel::error, e.what(), to_string(id), core::where_made(e));
        const std::string_view bug = core::how_to_report(e);
        response =
            error_response(id, ErrorCode::internal_error,
                           std::string(e.what()).append(bug.empty() ? "" : "\n").append(bug));
    };
    try {
        context.throw_if_cancelled(); // cancelled while queued: the handler never starts
        MutVal result = method.request(context);
        if (result == nullptr) {
            throw core::InvariantError("rpc::Dispatcher", "handler returned a null MutVal",
                                       "return context.out().null() for a null result");
        }
        context.throw_if_cancelled();
        response = detail::result_response(context.out(), id, result);
    } catch (const core::Cancelled&) {
        cancelled = true;
    } catch (const RpcError& e) {
        response = error_response(id, e.rpc_code(), e.what());
    } catch (const core::ProtocolError& e) {
        response = error_response(id, ErrorCode::invalid_params, e.what());
    } catch (const core::BudgetExceeded& e) {
        if (stop.stop_requested()) {
            cancelled = true; // that is what cut the work short
        } else {
            failed(e);
        }
    } catch (const std::exception& e) {
        failed(e);
    }
    context.finish_progress();
    if (!cancelled) {
        return response;
    }
    if (protocol() == Protocol::mcp) {
        return std::nullopt; // MCP: a cancelled request gets no response
    }
    return error_response(id, ErrorCode::request_cancelled,
                          "request " + to_string(id) + " was cancelled");
}

void Dispatcher::run_notification(std::string_view name, const Method& method,
                                  const JsonValue& params) noexcept {
    const crash::Doing doing(&crash::Activity::request, method.name);
    try {
        method.notification(params);
    } catch (const std::exception& e) {
        // A notification has no response to carry the error; the log is all there is.
        log_.log(core::LogLevel::error, std::string(name) + ": " + e.what(), {},
                 core::where_made(e));
    }
}

Dispatcher::Job Dispatcher::routed(const Method& method, const JsonValue& params) const {
    Job job;
    if (queue_key_) {
        job.queue = queue_key_(method.name, params);
    }
    if (method.options.serial) {
        job.serial = method.options.serial(params);
    }
    job.ticket.shared = method.options.shared;
    return job;
}

void Dispatcher::set_queue_key(QueueKey key) {
    queue_key_ = std::move(key);
}

void Dispatcher::cancel(const JsonValue& params) {
    const std::optional<RequestId> id =
        detail::parse_request_id(params.field(cancel_id_field(protocol())));
    if (!id) {
        log_.log(core::LogLevel::warn, std::string(cancel_method(protocol())) +
                                           " without an integer or string request id");
        return;
    }
    const std::scoped_lock lock(mutex_);
    if (const auto found = in_flight_.find(*id); found != in_flight_.end()) {
        found->second.request_stop();
    }
}

void Dispatcher::cancel_all() {
    const std::scoped_lock lock(mutex_);
    for (auto& [id, stop] : in_flight_) {
        stop.request_stop();
    }
}

void Dispatcher::finish_job(const detail::MessageOrder::Ticket& ticket) {
    std::unique_lock lock(mutex_);
    order_.done(ticket);
    lock.unlock();
    start_ready(); // this job still counts, so the dispatcher outlives the call
    lock.lock();
    // The job counts until the callback has returned: the destructor waits for the
    // count, and what the callback uses may be destroyed right after the dispatcher.
    while (pending_ == 1 && on_idle_) {
        const auto idle = std::exchange(on_idle_, {});
        lock.unlock();
        idle();
        lock.lock();
    }
    if (pending_-- == max_pending && on_room_) {
        on_room_();
    }
    if (pending_ == 0) {
        idle_cv_.notify_all(); // under the lock: the destructor may be waiting
    }
}

void Dispatcher::when_idle(std::function<void()> idle) {
    {
        const std::scoped_lock lock(mutex_);
        if (pending_ != 0) {
            if (on_idle_) {
                throw core::InvariantError("rpc::Dispatcher::when_idle", "a waiter is registered",
                                           "register one when_idle callback at a time");
            }
            on_idle_ = std::move(idle);
            return;
        }
    }
    idle();
}

void Dispatcher::request_exit() const {
    if (exit_handler_) {
        exit_handler_();
    }
}

void Dispatcher::notify(std::string_view method, MutDoc& doc, MutVal params) const {
    MutVal message = doc.object();
    doc.set(message, "jsonrpc", doc.string("2.0"));
    doc.set(message, "method", doc.string(method));
    doc.set(message, "params", params);
    sink_(doc.write(message));
}

void Dispatcher::ask(std::string_view method) {
    MutDoc doc;
    MutVal message = doc.object();
    doc.set(message, "jsonrpc", doc.string("2.0"));
    doc.set(message, "id", doc.integer(asked_.fetch_add(1) + 1));
    doc.set(message, "method", doc.string(method));
    sink_(doc.write(message));
}

std::size_t Dispatcher::pending() const {
    const std::scoped_lock lock(mutex_);
    return pending_;
}

bool Dispatcher::full() const {
    return pending() >= max_pending;
}

void Dispatcher::reject(const Reply& reply, const std::optional<RequestId>& id, ErrorCode code,
                        const std::string& message) const {
    reply.send(error_response(id, code, message));
}

} // namespace ulsp::rpc
