#include "engine/session/front_end.hpp"

#include "engine/cache/overlay.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/lsp/index_backend.hpp"
#include "engine/lsp/server.hpp"
#include "engine/lsp/uri.hpp"
#include "engine/mcp/code_tools.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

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

/// The root an LSP session is about: the first folder `initialize` named, else `cwd`.
fs::path first_folder(const lsp::LspServer& server, const fs::path& cwd) {
    const auto& folders = server.workspace_folders();
    return folders.empty() ? cwd : lsp::uri_to_path(folders.front().uri).value_or(cwd);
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
                mcp::code_tools(session_, clock,
                                mcp::CodeToolsOptions{context_.answer_deadline, context_.resumed}),
                [this] { index_after_an_update(); });
            return;
        case rpc::Protocol::lsp: {
            // One queue for the session, taken when it is first needed, once
            // `initialize` named the folders: a document's messages are ordered
            // within one queue only, so the key must never change under them.
            dispatcher.set_queue_key(
                [this, queue = std::optional<std::string>()](
                    std::string_view /*method*/, const rpc::JsonValue& /*params*/) mutable {
                    if (!queue) {
                        queue = queue_of(first_folder(*lsp_, session_.cwd()));
                    }
                    return *queue;
                });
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
    /// A repository is loaded when it is asked about (ADR 0015). One that was, before an update
    /// left it without an index, will be again: the background starts on it now, so that the
    /// first question after each release does not wait for the whole index.
    void index_after_an_update() {
        if (cache::index_before_update(session_.own_root().root,
                                       context_.registry->options().host.cache_env)) {
            session_.workspace({}).load();
        }
    }

    rpc::Dispatcher& dispatcher_;
    FrontEndContext context_;
    Session session_;
    std::optional<mcp::McpServer> mcp_;
    std::optional<lsp::LspServer> lsp_;
};

} // namespace

std::string queue_of(const fs::path& root) {
    fs::path key;
    for (const fs::path& part : root) {
        if (!part.empty() && part != ".") { // empty: after a trailing slash
            key /= part;
        }
    }
    return core::path_to_utf8(key);
}

std::unique_ptr<runner::FrontEnd> make_front_end(rpc::Dispatcher& dispatcher,
                                                 const FrontEndContext& context) {
    if (context.registry == nullptr || context.process == nullptr) {
        throw core::InvariantError("session::make_front_end", "registry and process are required",
                                   "fill FrontEndContext before serving a connection");
    }
    return std::make_unique<SessionFrontEnd>(dispatcher, context);
}

} // namespace ulsp::session
