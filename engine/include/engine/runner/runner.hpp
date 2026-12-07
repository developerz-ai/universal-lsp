// Runner mode (ADR 0013): the engine in-process, one session over a byte
// stream, gone when the stream or the parent is. No socket, no detached
// process, no file outside the cache dir.
#ifndef ULSP_ENGINE_RUNNER_RUNNER_HPP
#define ULSP_ENGINE_RUNNER_RUNNER_HPP

#include "engine/core/log.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/rpc/session.hpp"

#include <functional>
#include <memory>

namespace ulsp::runner {

/// A session's protocol front-end: registers its methods on the dispatcher
/// it is made for, and drains that dispatcher before it is destroyed.
class FrontEnd {
public:
    FrontEnd() = default;
    virtual ~FrontEnd() = default;
    FrontEnd(const FrontEnd&) = delete;
    FrontEnd& operator=(const FrontEnd&) = delete;
    FrontEnd(FrontEnd&&) = delete;
    FrontEnd& operator=(FrontEnd&&) = delete;
};

/// Builds the front-end for one session's dispatcher (engine/session/front_end.hpp).
using FrontEndFactory = std::function<std::unique_ptr<FrontEnd>(rpc::Dispatcher& dispatcher)>;

#if !defined(_WIN32)
/// Serves one session over `input_fd` / `output_fd` (duplicated; the caller
/// keeps its own) on the calling thread, until input EOF with nothing in
/// flight, LSP `exit`, or a framing error. Returns the process exit code:
/// the protocol's (LSP: 0 only after `shutdown`), or 1 after a framing error.
int run_session(rpc::Protocol protocol, int input_fd, int output_fd, core::Logger& log,
                const FrontEndFactory& front_end);
#endif

/// `ulsp serve --<protocol> --no-daemon`: `run_session` over stdin/stdout,
/// also ending on SIGTERM / SIGINT / SIGHUP and on parent death.
int run_stdio(rpc::Protocol protocol, const FrontEndFactory& front_end);

} // namespace ulsp::runner

#endif // ULSP_ENGINE_RUNNER_RUNNER_HPP
