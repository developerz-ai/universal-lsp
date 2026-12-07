#include "engine/lsp/server.hpp"

#include "engine/version.h"

#include <functional>
#include <utility>

namespace ulsp::lsp {
namespace {

/// LSP `TextDocumentSyncKind.Incremental`.
constexpr std::int64_t sync_incremental = 2;

std::string_view document_uri(const rpc::JsonValue& params) {
    return params.require("textDocument").require("uri").as_string();
}

/// Text sync for one document runs on one worker, in order.
std::uint32_t lane_of_document(const rpc::JsonValue& params) {
    return static_cast<std::uint32_t>(std::hash<std::string_view>{}(document_uri(params)));
}

text::WirePosition wire_position(const rpc::JsonValue& position) {
    return {position.require("line").as_uint32(), position.require("character").as_uint32()};
}

text::PositionEncoding negotiate(const rpc::JsonValue& params) {
    const rpc::JsonValue offered =
        params.field("capabilities").field("general").field("positionEncodings");
    if (!offered.present()) {
        return text::PositionEncoding::utf16;
    }
    std::vector<std::string_view> names;
    for (const rpc::JsonValue& name : offered.elements()) {
        names.push_back(name.as_string());
    }
    return text::negotiate_position_encoding(names);
}

std::vector<WorkspaceFolder> parse_workspace_folders(const rpc::JsonValue& params) {
    std::vector<WorkspaceFolder> folders;
    const rpc::JsonValue listed = params.field("workspaceFolders");
    if (listed.present() && !listed.is_null()) {
        for (const rpc::JsonValue& folder : listed.elements()) {
            folders.push_back({std::string(folder.require("uri").as_string()),
                               std::string(folder.require("name").as_string())});
        }
        return folders;
    }
    // Pre-3.6 clients send only rootUri (deprecated, still common).
    const rpc::JsonValue root = params.field("rootUri");
    if (root.is_string()) {
        folders.push_back({std::string(root.as_string()), {}});
    }
    return folders;
}

} // namespace

std::string_view to_string(Tier tier) noexcept {
    switch (tier) {
    case Tier::syntax:
        return "syntax";
    case Tier::structure:
        return "structure";
    case Tier::semantics:
        return "semantics";
    }
    return "unknown";
}

rpc::MutVal build_capabilities(rpc::MutDoc& out, text::PositionEncoding encoding,
                               std::span<const LanguageTier> tiers) {
    rpc::MutVal sync = out.object();
    out.set(sync, "openClose", out.boolean(true));
    out.set(sync, "change", out.integer(sync_incremental));

    rpc::MutVal folders = out.object();
    out.set(folders, "supported", out.boolean(true));
    out.set(folders, "changeNotifications", out.boolean(false));
    rpc::MutVal workspace = out.object();
    out.set(workspace, "workspaceFolders", folders);

    rpc::MutVal languages = out.array();
    for (const LanguageTier& language : tiers) {
        rpc::MutVal entry = out.object();
        out.set(entry, "languageId", out.string(language.language_id));
        out.set(entry, "tier", out.string(to_string(language.tier)));
        out.push(languages, entry);
    }
    rpc::MutVal ulsp = out.object();
    out.set(ulsp, "languages", languages);
    rpc::MutVal experimental = out.object();
    out.set(experimental, "ulsp", ulsp);

    rpc::MutVal capabilities = out.object();
    out.set(capabilities, "positionEncoding", out.string(text::wire_name(encoding)));
    out.set(capabilities, "textDocumentSync", sync);
    out.set(capabilities, "workspace", workspace);
    out.set(capabilities, "experimental", experimental);
    return capabilities;
}

LspServer::LspServer(rpc::Dispatcher& dispatcher, std::vector<LanguageTier> tiers)
    : dispatcher_(dispatcher), tiers_(std::move(tiers)) {
    if (dispatcher_.protocol() != rpc::Protocol::lsp) {
        throw core::InvariantError("lsp::LspServer", "dispatcher speaks MCP",
                                   "construct the dispatcher with rpc::Protocol::lsp");
    }
    const rpc::MethodOptions io{rpc::Exec::io_thread, {}};
    const rpc::MethodOptions per_document{rpc::Exec::worker, lane_of_document};
    rpc::Lifecycle& lifecycle = dispatcher_.lifecycle();

    dispatcher_.add_request(
        "initialize", [this](rpc::RequestContext& context) { return initialize(context); }, io);
    dispatcher_.add_notification(
        "initialized", [&lifecycle](const rpc::JsonValue& /*params*/) { lifecycle.initialized(); },
        io);
    dispatcher_.add_request(
        "shutdown",
        [&lifecycle](rpc::RequestContext& context) {
            lifecycle.shutdown();
            return context.out().null();
        },
        io);
    dispatcher_.add_notification(
        "exit",
        [this, &lifecycle](const rpc::JsonValue& /*params*/) {
            lifecycle.exit();
            dispatcher_.request_exit();
        },
        io);
    dispatcher_.add_notification(
        "textDocument/didOpen", [this](const rpc::JsonValue& params) { did_open(params); },
        per_document);
    dispatcher_.add_notification(
        "textDocument/didChange", [this](const rpc::JsonValue& params) { did_change(params); },
        per_document);
    dispatcher_.add_notification(
        "textDocument/didClose", [this](const rpc::JsonValue& params) { did_close(params); },
        per_document);
}

LspServer::~LspServer() {
    dispatcher_.drain();
}

rpc::MutVal LspServer::initialize(rpc::RequestContext& context) {
    const rpc::JsonValue& params = context.params();
    const text::PositionEncoding encoding = negotiate(params);
    std::vector<WorkspaceFolder> folders = parse_workspace_folders(params);

    rpc::MutDoc& out = context.out();
    rpc::MutVal info = out.object();
    out.set(info, "name", out.string("ulsp"));
    out.set(info, "version", out.string(version_string()));
    rpc::MutVal result = out.object();
    out.set(result, "capabilities", build_capabilities(out, encoding, tiers_));
    out.set(result, "serverInfo", info);

    encoding_.store(encoding);
    folders_ = std::move(folders);
    dispatcher_.lifecycle().initialize_answered();
    return result;
}

void LspServer::did_open(const rpc::JsonValue& params) {
    const rpc::JsonValue document = params.require("textDocument");
    documents_.open(std::string(document.require("uri").as_string()),
                    std::string(document.require("languageId").as_string()),
                    document.require("version").as_int(),
                    std::string(document.require("text").as_string()));
}

void LspServer::did_change(const rpc::JsonValue& params) {
    const rpc::JsonValue document = params.require("textDocument");
    std::vector<ContentChange> changes;
    for (const rpc::JsonValue& change : params.require("contentChanges").elements()) {
        ContentChange parsed{std::nullopt, std::string(change.require("text").as_string())};
        const rpc::JsonValue range = change.field("range");
        if (range.present()) {
            parsed.range = WireRange{wire_position(range.require("start")),
                                     wire_position(range.require("end"))};
        }
        changes.push_back(std::move(parsed));
    }
    documents_.change(document.require("uri").as_string(), document.require("version").as_int(),
                      changes, encoding_.load());
}

void LspServer::did_close(const rpc::JsonValue& params) {
    documents_.close(document_uri(params));
}

} // namespace ulsp::lsp
