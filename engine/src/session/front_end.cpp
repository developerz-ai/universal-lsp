#include "engine/session/front_end.hpp"

#include "engine/lsp/index_backend.hpp"
#include "engine/lsp/server.hpp"
#include "engine/mcp/code_tools.hpp"

#include <optional>
#include <utility>

namespace ulsp::session {
namespace {

class SessionFrontEnd final : public runner::FrontEnd {
public:
    SessionFrontEnd(rpc::Dispatcher& dispatcher, FrontEndContext context)
        : dispatcher_(dispatcher), context_(std::move(context)),
          session_(*context_.registry, context_.cwd, *context_.process) {
        const core::Clock& clock = *context_.process->clock;
        switch (dispatcher.protocol()) {
        case rpc::Protocol::mcp:
            mcp_.emplace(
                dispatcher,
                mcp::code_tools(session_, clock, mcp::CodeToolsOptions{context_.answer_deadline}));
            return;
        case rpc::Protocol::lsp: {
            lsp::IndexBackendOptions options;
            options.clock = &clock;
            options.workspaces = &session_;
            lsp_.emplace(dispatcher, std::vector<lsp::LanguageTier>{},
                         lsp::make_index_backend(std::move(options)));
            return;
        }
        }
    }

    /// Drains first: handlers point into the servers and the session.
    ~SessionFrontEnd() override { dispatcher_.drain(); }

    SessionFrontEnd(const SessionFrontEnd&) = delete;
    SessionFrontEnd& operator=(const SessionFrontEnd&) = delete;
    SessionFrontEnd(SessionFrontEnd&&) = delete;
    SessionFrontEnd& operator=(SessionFrontEnd&&) = delete;

private:
    rpc::Dispatcher& dispatcher_;
    FrontEndContext context_;
    Session session_;
    std::optional<mcp::McpServer> mcp_;
    std::optional<lsp::LspServer> lsp_;
};

} // namespace

std::unique_ptr<runner::FrontEnd> make_front_end(rpc::Dispatcher& dispatcher,
                                                 const FrontEndContext& context) {
    if (context.registry == nullptr || context.process == nullptr) {
        throw core::InvariantError("session::make_front_end", "registry and process are required",
                                   "fill FrontEndContext before serving a connection");
    }
    return std::make_unique<SessionFrontEnd>(dispatcher, context);
}

} // namespace ulsp::session
