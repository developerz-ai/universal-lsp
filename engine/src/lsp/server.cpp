#include "engine/lsp/server.hpp"

#include "engine/lsp/uri.hpp"
#include "engine/version.h"

#include <exception>
#include <functional>
#include <utility>
#include <variant>

namespace ulsp::lsp {
namespace {

/// LSP `TextDocumentSyncKind.Incremental`.
constexpr std::int64_t sync_incremental = 2;

std::string_view document_uri(const rpc::JsonValue& params) {
    return params.require("textDocument").require("uri").as_string();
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

/// Refuses a malformed URI while the client is still waiting for an answer: the
/// folder is opened later, on a worker.
WorkspaceFolder checked_folder(std::string_view uri, std::string_view name) {
    (void)uri_to_path(uri);
    return {std::string(uri), std::string(name)};
}

std::vector<WorkspaceFolder> folder_list(const rpc::JsonValue& listed) {
    std::vector<WorkspaceFolder> folders;
    for (const rpc::JsonValue& folder : listed.elements()) {
        folders.push_back(
            checked_folder(folder.require("uri").as_string(), folder.require("name").as_string()));
    }
    return folders;
}

std::vector<WorkspaceFolder> parse_workspace_folders(const rpc::JsonValue& params) {
    std::vector<WorkspaceFolder> folders;
    const rpc::JsonValue listed = params.field("workspaceFolders");
    if (listed.present() && !listed.is_null()) {
        return folder_list(listed);
    }
    // Pre-3.6 clients send only rootUri (deprecated, still common).
    const rpc::JsonValue root = params.field("rootUri");
    if (root.is_string()) {
        folders.push_back(checked_folder(root.as_string(), {}));
    }
    return folders;
}

} // namespace

std::uint32_t document_lane(const rpc::JsonValue& params) {
    return static_cast<std::uint32_t>(std::hash<std::string_view>{}(document_uri(params)));
}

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
    out.set(sync, "save", out.boolean(true)); // a save reparses in full

    rpc::MutVal folders = out.object();
    out.set(folders, "supported", out.boolean(true));
    out.set(folders, "changeNotifications", out.boolean(true));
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

LspServer::LspServer(rpc::Dispatcher& dispatcher, std::vector<LanguageTier> tiers,
                     std::unique_ptr<Backend> backend)
    : dispatcher_(dispatcher), tiers_(std::move(tiers)), backend_(std::move(backend)) {
    if (dispatcher_.protocol() != rpc::Protocol::lsp) {
        throw core::InvariantError("lsp::LspServer", "dispatcher speaks MCP",
                                   "construct the dispatcher with rpc::Protocol::lsp");
    }
    const rpc::MethodOptions io{rpc::Exec::io_thread, {}};
    const rpc::MethodOptions text_sync{rpc::Exec::worker, document_lane, rpc::Shared::writes};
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
        text_sync);
    dispatcher_.add_notification(
        "textDocument/didChange", [this](const rpc::JsonValue& params) { did_change(params); },
        text_sync);
    dispatcher_.add_notification(
        "textDocument/didSave", [this](const rpc::JsonValue& params) { did_save(params); },
        text_sync);
    dispatcher_.add_notification(
        "textDocument/didClose", [this](const rpc::JsonValue& params) { did_close(params); },
        text_sync);
    dispatcher_.add_notification(
        "workspace/didChangeWorkspaceFolders",
        [this](const rpc::JsonValue& params) { did_change_folders(params); }, io);
    dispatcher_.add_notification(
        "workspace/didChangeWatchedFiles",
        [this](const rpc::JsonValue& params) { did_change_watched(params); });
    if (backend_) {
        tiers_ = backend_->tiers();
        backend_->register_methods(*this, dispatcher_);
    }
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
    rpc::MutVal capabilities = build_capabilities(out, encoding, tiers_);
    if (backend_) {
        backend_->advertise(out, capabilities);
    }
    out.set(result, "capabilities", capabilities);
    out.set(result, "serverInfo", info);

    encoding_.store(encoding);
    folders_ = std::move(folders);
    if (backend_) {
        backend_->initialized(params.field("capabilities"));
    }
    change_folders("initialize", folders_, {});
    dispatcher_.lifecycle().initialize_answered();
    return result;
}

void LspServer::keep_in_step(const rpc::JsonValue& document, bool opens,
                             const std::function<void(std::string_view uri)>& read) {
    const std::string_view uri = document.require("uri").as_string();
    try {
        read(uri);
    } catch (const std::exception& error) {
        const rpc::JsonValue language = document.field("languageId");
        const bool now = opens ? documents_.lose_unread(std::string(uri), language.is_string()
                                                                              ? language.as_string()
                                                                              : std::string_view{})
                               : documents_.lose(uri);
        if (now) {
            if (backend_) {
                backend_->lost(uri);
            }
            constexpr std::int64_t warning = 2;
            rpc::MutDoc out;
            rpc::MutVal params = out.object();
            out.set(params, "type", out.integer(warning));
            out.set(params, "message",
                    out.string("ulsp: a change of " + std::string(uri) + " could not be applied (" +
                               error.what() +
                               "). Nothing is answered of it, and no rename goes through, until "
                               "its whole text comes: close it and open it again"));
            notify("window/showMessage", out, params);
        }
        throw;
    }
}

void LspServer::did_open(const rpc::JsonValue& params) {
    const rpc::JsonValue document = params.require("textDocument");
    keep_in_step(document, true, [&](std::string_view uri) {
        const std::string_view language_id = document.require("languageId").as_string();
        const std::int64_t version = document.require("version").as_int();
        const std::string_view text = document.require("text").as_string();
        documents_.open(std::string(uri), std::string(language_id), version, std::string(text));
        if (backend_) {
            backend_->opened(uri, language_id, version, text);
        }
    });
}

void LspServer::did_change(const rpc::JsonValue& params) {
    const rpc::JsonValue document = params.require("textDocument");
    keep_in_step(document, false, [&](std::string_view uri) {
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
        const std::int64_t version = document.require("version").as_int();
        const auto changed = documents_.change(uri, version, changes, encoding_.load());
        if (!backend_) {
            return;
        }
        if (const auto* whole = std::get_if<WholeText>(&changed)) {
            backend_->opened(uri, whole->language_id, version, whole->text);
        } else {
            backend_->changed(uri, version, std::get<std::vector<ByteEdit>>(changed));
        }
    });
}

void LspServer::did_save(const rpc::JsonValue& params) {
    const std::string_view uri = document_uri(params);
    if (!documents_.version(uri)) {
        throw core::ProtocolError("lsp::LspServer",
                                  "didSave for " + std::string(uri) + ", which is not open",
                                  "send textDocument/didOpen first");
    }
    if (backend_ && documents_.in_step(uri)) {
        backend_->saved(uri);
    }
}

void LspServer::did_close(const rpc::JsonValue& params) {
    documents_.close(document_uri(params));
    if (backend_) {
        backend_->closed(document_uri(params));
    }
}

void LspServer::did_change_folders(const rpc::JsonValue& params) {
    const rpc::JsonValue event = params.require("event");
    change_folders("workspace/didChangeWorkspaceFolders", folder_list(event.require("added")),
                   folder_list(event.require("removed")));
}

void LspServer::change_folders(std::string_view method, std::vector<WorkspaceFolder> added,
                               std::vector<WorkspaceFolder> removed) {
    if (!backend_ || (added.empty() && removed.empty())) {
        return;
    }
    // Opening one reads the disk and takes locks workers hold; the I/O thread is
    // every session's, so it hands that over and goes on.
    dispatcher_.run_ahead(method, [this, added = std::move(added), removed = std::move(removed)] {
        backend_->folders_changed(added, removed);
    });
}

void LspServer::did_change_watched(const rpc::JsonValue& params) {
    std::vector<std::string> uris;
    for (const rpc::JsonValue& change : params.require("changes").elements()) {
        uris.emplace_back(change.require("uri").as_string());
    }
    if (backend_) {
        backend_->files_changed(uris);
    }
}

} // namespace ulsp::lsp
