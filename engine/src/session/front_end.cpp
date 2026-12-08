#include "engine/session/front_end.hpp"

#include "engine/lsp/server.hpp"
#include "engine/mcp/code_tools.hpp"

#include <optional>
#include <utility>

namespace ulsp::session {
namespace {

namespace fs = std::filesystem;

int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/// `file:///a%20b` -> `/a b`; nullopt for any other scheme or a bad escape.
std::optional<fs::path> file_uri_path(std::string_view uri) {
    constexpr std::string_view scheme = "file://";
    if (!uri.starts_with(scheme)) {
        return std::nullopt;
    }
    uri.remove_prefix(scheme.size());
    std::string out;
    for (std::size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] != '%') {
            out += uri[i];
            continue;
        }
        if (i + 2 >= uri.size() || hex_value(uri[i + 1]) < 0 || hex_value(uri[i + 2]) < 0) {
            return std::nullopt;
        }
        out += static_cast<char>(hex_value(uri[i + 1]) * 16 + hex_value(uri[i + 2]));
        i += 2;
    }
#if defined(_WIN32)
    if (out.size() > 2 && out[0] == '/' && out[2] == ':') {
        out.erase(0, 1); // file:///C:/x
    }
#endif
    return fs::path(out);
}

class SessionFrontEnd final : public runner::FrontEnd {
public:
    SessionFrontEnd(rpc::Dispatcher& dispatcher, FrontEndContext context)
        : dispatcher_(dispatcher), context_(std::move(context)),
          session_(*context_.registry, context_.cwd, *context_.process) {
        switch (dispatcher.protocol()) {
        case rpc::Protocol::mcp:
            mcp_.emplace(dispatcher,
                         mcp::code_tools(session_, *context_.process->clock,
                                         mcp::CodeToolsOptions{context_.answer_deadline}));
            return;
        case rpc::Protocol::lsp:
            lsp_.emplace(dispatcher, std::vector<lsp::LanguageTier>{});
            dispatcher.add_request(
                "ulsp/status", [this](rpc::RequestContext& request) { return status(request); });
            dispatcher.add_request(
                "ulsp/settle", [this](rpc::RequestContext& request) { return settle(request); });
            return;
        }
    }

    /// Drains first: handlers point into the servers and the session.
    ~SessionFrontEnd() override { dispatcher_.drain(); }

    SessionFrontEnd(const SessionFrontEnd&) = delete;
    SessionFrontEnd& operator=(const SessionFrontEnd&) = delete;
    SessionFrontEnd(SessionFrontEnd&&) = delete;
    SessionFrontEnd& operator=(SessionFrontEnd&&) = delete;

private:
    /// Leases the initialize folders on the first request that needs them.
    std::vector<WorkspaceHost*> folders() {
        std::vector<WorkspaceHost*> out;
        if (!lsp_) {
            return out;
        }
        bool first = true;
        for (const auto& folder : lsp_->workspace_folders()) {
            const auto path = file_uri_path(folder.uri);
            if (!path) {
                continue;
            }
            if (first) {
                session_.set_default_root(*path);
                first = false;
            }
            out.push_back(&session_.workspace(path->string()));
        }
        return out;
    }

    rpc::MutVal status(rpc::RequestContext& request) {
        folders();
        rpc::MutDoc& out = request.out();
        const auto list = out.array();
        for (const auto& host : session_.registry().hosts()) {
            const HostStatus s = host->status();
            const auto item = out.object();
            out.set(item, "root", out.string(s.root));
            out.set(item, "state", out.string(to_string(s.state)));
            out.set(item, "cacheRole", out.string(to_string(s.role)));
            out.set(item, "filesDone", out.integer(static_cast<std::int64_t>(s.files_done)));
            out.set(item, "filesPending", out.integer(static_cast<std::int64_t>(s.files_pending)));
            out.set(item, "complete", out.boolean(s.complete));
            out.set(item, "memoryBytes", out.integer(static_cast<std::int64_t>(s.memory_bytes)));
            out.set(item, "sessions", out.integer(static_cast<std::int64_t>(s.sessions)));
            out.push(list, item);
        }
        const auto result = out.object();
        out.set(result, "text", out.string(render_status(session_.registry(), session_.process())));
        out.set(result, "workspaces", list);
        return result;
    }

    rpc::MutVal settle(rpc::RequestContext& request) {
        rpc::MutDoc& out = request.out();
        const auto list = out.array();
        for (WorkspaceHost* host : folders()) {
            const Answerable answer = host->settle(request.stop(), context_.settle_deadline);
            const auto item = out.object();
            out.set(item, "root", out.string(host->root().string()));
            out.set(item, "settled", out.boolean(!answer.timed_out));
            const auto pending = answer.snapshot ? answer.snapshot->status().pending.size() : 0;
            out.set(item, "pendingFiles", out.integer(static_cast<std::int64_t>(pending)));
            out.push(list, item);
        }
        const auto result = out.object();
        out.set(result, "workspaces", list);
        return result;
    }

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
