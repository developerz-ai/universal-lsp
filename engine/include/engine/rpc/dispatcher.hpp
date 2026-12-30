// JSON-RPC 2.0 dispatch for one session (spec §6.4).
//
// The I/O thread calls `receive` with each framed body. It parses, classifies,
// applies the session lifecycle, and either answers at once (protocol errors,
// lifecycle methods registered `Exec::io_thread`) or hands the message to the
// interactive pool. Handlers run on workers; each serialises its own response
// and passes the bytes to the `Sink`, which frames and writes them on the I/O
// strand. The I/O thread itself never runs analysis.
//
// Scheduling (ADR 0023): each worker message is queued under the workspace its
// queue key names, in the pool shared by every session; workspaces take turns
// and one holds at most half the workers. Messages of one queue with the same
// serial key run one at a time in arrival order — text sync for one document
// can never overtake itself. Others run concurrently, but for two rules
// (message_order.hpp), and what they hold back waits in the session, on no worker:
// a request that reads what other messages write (`Shared`; LSP: every open
// document) starts after those that came before it, and work every later message
// depends on (LSP: opening the workspace folders) runs with `run_ahead`.
//
// Cancellation: `$/cancelRequest` (LSP) and `notifications/cancelled` (MCP)
// fire the in-flight request's stop token. A cancelled LSP request answers
// RequestCancelled; a cancelled MCP request gets no response (MCP: the
// receiver SHOULD NOT respond). A request cancelled before it started never
// reaches its handler.
//
// Lifetime: the pool must outlive the dispatcher. Destruction drains: it
// cancels every in-flight request and waits for all queued work to finish.
#ifndef ULSP_ENGINE_RPC_DISPATCHER_HPP
#define ULSP_ENGINE_RPC_DISPATCHER_HPP

#include "engine/core/interactive_pool.hpp"
#include "engine/core/log.hpp"
#include "engine/rpc/json.hpp"
#include "engine/rpc/message.hpp"
#include "engine/rpc/message_order.hpp"
#include "engine/rpc/session.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace ulsp::rpc {

/// Receives each outgoing message body (unframed). Called from any thread;
/// the implementation serialises writes (the I/O strand).
using Sink = std::function<void(std::string body)>;

enum class Exec : std::uint8_t {
    /// Runs on the I/O thread during `receive`: only bookkeeping that must be
    /// ordered with admission (initialize, shutdown, exit, ping) or that hands its
    /// work to `run_ahead`. In the daemon the thread is every session's: no disk,
    /// and no lock a worker may hold for long.
    io_thread,
    /// Runs on the interactive pool, queued under its workspace (`QueueKey`).
    worker,
};

/// Serial key for `Exec::worker`: messages of one queue with equal keys run
/// one at a time, in arrival order. Nullopt: this one is in no such order.
using SerialKey = std::function<std::optional<std::uint32_t>(const JsonValue& params)>;

/// The workspace a worker message is about (ADR 0023): the pool's queue for
/// it. Runs on the I/O thread for every worker message, so it must be cheap
/// and must not block; it never throws for bad params — the handler reports those.
using QueueKey = std::function<std::string(std::string_view method, const JsonValue& params)>;

struct MethodOptions {
    Exec exec = Exec::worker;
    /// Empty: no ordering with other messages, so independent requests spread.
    SerialKey serial;
    /// For `Exec::worker`.
    Shared shared = Shared::untouched;
};

namespace detail {
class Batch;

/// Where a response goes: straight to the sink, or into a batch's array. Each
/// incoming message produces exactly one `send` or `skip`.
class Reply {
public:
    explicit Reply(const Sink& sink) : sink_(&sink) {}

    explicit Reply(std::shared_ptr<Batch> batch);

    void send(std::string body) const;
    void skip() const;

private:
    const Sink* sink_ = nullptr;
    std::shared_ptr<Batch> batch_;
};
} // namespace detail

/// A request as its handler sees it. The handler builds its result in `out()`.
class RequestContext {
public:
    RequestContext(Protocol protocol, RequestId id, JsonValue params, std::stop_token stop,
                   const Sink& sink);

    const RequestId& id() const noexcept { return id_; }

    const JsonValue& params() const noexcept { return params_; }

    MutDoc& out() noexcept { return out_; }

    const std::stop_token& stop() const noexcept { return stop_; }

    /// Throws `core::Cancelled` once the client cancelled. Call between units of work.
    void throw_if_cancelled() const;

    /// Reports progress when the client asked for it (LSP `workDoneToken`, MCP
    /// `_meta.progressToken`); a no-op otherwise. MCP requires `done` to grow.
    void progress(std::uint32_t done, std::optional<std::uint32_t> total, std::string_view message);

    /// Ends LSP work-done progress the handler began. The dispatcher calls it.
    void finish_progress();

private:
    void notify(std::string_view method, MutDoc& doc, MutVal params) const;

    Protocol protocol_;
    RequestId id_;
    JsonValue params_;
    std::stop_token stop_;
    const Sink& sink_;
    MutDoc out_;
    std::optional<RequestId> progress_token_;
    bool progress_begun_ = false;
    std::uint32_t last_done_ = 0;
};

using RequestHandler = std::function<MutVal(RequestContext& context)>;
using NotificationHandler = std::function<void(const JsonValue& params)>;

/// The most messages one JSON-RPC batch may hold: its answers leave together, so they
/// all wait in memory for the last one. A larger batch is answered with one error.
inline constexpr std::size_t max_batch = 256;

/// The messages of one session that may wait or run at a time before its connection
/// reads no more of them (`Dispatcher::full`).
inline constexpr std::size_t max_pending = 256;

class Dispatcher {
public:
    Dispatcher(Protocol protocol, core::InteractivePool& pool, Sink sink, core::Logger& log);
    ~Dispatcher();
    Dispatcher(const Dispatcher&) = delete;
    Dispatcher& operator=(const Dispatcher&) = delete;
    Dispatcher(Dispatcher&&) = delete;
    Dispatcher& operator=(Dispatcher&&) = delete;

    /// Registration happens before the first `receive`; a duplicate, or the
    /// protocol's cancel method, is an `InvariantError`.
    void add_request(std::string method, RequestHandler handler, MethodOptions options = {});
    void add_notification(std::string method, NotificationHandler handler,
                          MethodOptions options = {});

    /// Set before the first `receive`. Unset: every message is queued under "".
    /// A session whose messages carry serial keys must keep one queue per
    /// session: order holds within a queue only.
    void set_queue_key(QueueKey key);

    /// I/O thread: one unframed message body.
    void receive(std::string_view body);

    /// I/O thread, during `receive`: runs `work` on a worker, queued like a
    /// message. No worker message received after it starts before `work` is done;
    /// they keep their order. What it throws is logged under `name`, which
    /// outlives this, and the messages go on.
    void run_ahead(std::string_view name, std::function<void()> work);

    Lifecycle& lifecycle() noexcept { return lifecycle_; }

    Protocol protocol() const noexcept { return lifecycle_.protocol(); }

    /// Calls `idle` once nothing is queued or running — at once if that is now,
    /// otherwise from the worker that finishes last. One waiter at a time. The
    /// destructor waits for that call to return, so it must not destroy this.
    void when_idle(std::function<void()> idle);

    /// Fires every in-flight request's stop token.
    void cancel_all();

    /// Cancels everything in flight and waits until nothing is queued or
    /// running. A front-end whose handlers capture it calls this from its
    /// destructor, so no handler outlives the object it runs on.
    void drain();

    /// The protocol's `exit` handler calls `request_exit`; the owner of the
    /// transport decides what exiting means.
    void on_exit(std::function<void()> handler) { exit_handler_ = std::move(handler); }

    void request_exit() const;

    /// Sends a server-initiated notification (`params` built in `doc`). Any thread.
    void notify(std::string_view method, MutDoc& doc, MutVal params) const;

    /// Sends the client a request without params, whose answer says nothing that is waited for:
    /// `workspace/diagnostic/refresh`. Any thread.
    void ask(std::string_view method);

    std::size_t pending() const;

    /// `max_pending` messages are waiting or running. Any thread.
    bool full() const;

    /// `room` runs each time one that was full no longer is. It is called on a worker
    /// under this object's lock, so it only posts. Set before the first `receive`.
    void on_room(std::function<void()> room) { on_room_ = std::move(room); }

private:
    struct Method {
        RequestHandler request;
        NotificationHandler notification;
        MethodOptions options;
        std::string_view name; // its key in `methods_`
    };

    void add(std::string method, Method entry);
    void handle(const std::shared_ptr<const JsonDoc>& doc, const JsonValue& message,
                const detail::Reply& reply);
    void dispatch_request(const std::shared_ptr<const JsonDoc>& doc, const Method& method,
                          RequestId id, const JsonValue& params, const detail::Reply& reply);
    void dispatch_notification(const std::shared_ptr<const JsonDoc>& doc, std::string_view name,
                               const Method& method, const JsonValue& params);
    /// The response; nullopt when there must be none.
    std::optional<std::string> run_request(const Method& method, const RequestId& id,
                                           const JsonValue& params,
                                           const std::stop_token& stop) noexcept;
    void run_notification(std::string_view name, const Method& method,
                          const JsonValue& params) noexcept;

    using Job = detail::MessageOrder::Job;

    /// Where and when a worker message runs. Throws ProtocolError from a serial key.
    Job routed(const Method& method, const JsonValue& params) const;
    /// I/O thread: counts `job` in `pending_` and starts it when its order allows.
    void submit(Job job);
    /// Gives the pool every job that may start.
    void start_ready();
    void cancel(const JsonValue& params);
    void finish_job(const detail::MessageOrder::Ticket& ticket);
    void reject(const detail::Reply& reply, const std::optional<RequestId>& id, ErrorCode code,
                const std::string& message) const;

    Lifecycle lifecycle_;
    core::InteractivePool& pool_;
    Sink sink_;
    core::Logger& log_;
    std::unordered_map<std::string, Method> methods_;
    std::function<void()> exit_handler_;
    QueueKey queue_key_;
    std::atomic<std::int64_t> asked_{0}; // the id of the last; the client's own are its own

    mutable std::mutex mutex_;
    std::condition_variable idle_cv_;
    std::map<RequestId, std::stop_source> in_flight_;
    std::size_t pending_ = 0;
    std::function<void()> on_idle_;
    std::function<void()> on_room_;
    detail::MessageOrder order_;
    /// A thread is giving jobs to the pool, one by one and not under the lock, which
    /// a pool that stops would take again; it finds what others make ready meanwhile.
    bool starting_ = false;
};

/// `{"jsonrpc":"2.0","id":…,"error":{"code":…,"message":…}}`; `id` null when unknown.
std::string error_response(const std::optional<RequestId>& id, ErrorCode code,
                           std::string_view message);

} // namespace ulsp::rpc

#endif // ULSP_ENGINE_RPC_DISPATCHER_HPP
