#include "engine/session/front_end.hpp"

#include "engine/lsp/index_backend.hpp"
#include "engine/lsp/server.hpp"
#include "engine/mcp/code_tools.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

/// The interactive pool's queue for a workspace root (ADR 0023). Lexical: the
/// I/O thread computes it for every message and never waits on the disk, so a
/// root named through a symlink is a queue of its own.
std::string queue_of(const fs::path& root) {
    fs::path normal = root.lexically_normal();
    if (!normal.has_filename() && normal.has_relative_path()) {
        normal = normal.parent_path(); // "/a/b/" is "/a/b"
    }
    return normal.string();
}

/// A `tools/call`'s `projectPath` when it is a string; "" (the session's root)
/// otherwise, the handler answering for a malformed one.
std::string_view project_path_of(std::string_view method, const rpc::JsonValue& params) {
    if (method != "tools/call" || !params.is_object()) {
        return {};
    }
    const rpc::JsonValue arguments = params.field("arguments");
    if (!arguments.present() || !arguments.is_object()) {
        return {};
    }
    const rpc::JsonValue path = arguments.field("projectPath");
    return path.present() && path.is_string() ? path.as_string() : std::string_view{};
}

class SessionFrontEnd final : public runner::FrontEnd {
public:
    SessionFrontEnd(rpc::Dispatcher& dispatcher, FrontEndContext context)
        : dispatcher_(dispatcher), context_(std::move(context)),
          session_(*context_.registry, context_.cwd, *context_.process) {
        const core::Clock& clock = *context_.process->clock;
        switch (dispatcher.protocol()) {
        case rpc::Protocol::mcp:
            // Each call is queued under the workspace it names.
            dispatcher.set_queue_key([this](std::string_view method, const rpc::JsonValue& params) {
                return queue_of(session_.named_root(project_path_of(method, params)));
            });
            mcp_.emplace(
                dispatcher,
                mcp::code_tools(session_, clock, mcp::CodeToolsOptions{context_.answer_deadline}));
            return;
        case rpc::Protocol::lsp: {
            // One queue for the session: a document's messages are ordered
            // within one queue only, so the key must never change under them.
            dispatcher.set_queue_key([queue = queue_of(session_.default_root())](
                                         std::string_view /*method*/,
                                         const rpc::JsonValue& /*params*/) { return queue; });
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
