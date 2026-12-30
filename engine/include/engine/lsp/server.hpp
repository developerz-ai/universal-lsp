// The LSP front-end: lifecycle and text sync (plan 101 slice 15).
//
// `initialize` negotiates `positionEncoding` (utf-8, then utf-32, else the
// mandatory utf-16), captures the workspace folders, and advertises
// capabilities built from the per-language tier table — a language claims
// only what its tier answers (spec §6.1). It is answered before the folders are
// open: opening one reads the disk, so a worker does, and what the client sends
// next waits for it in order (rpc::Dispatcher::run_ahead). In the daemon one I/O
// thread serves every session. `shutdown` / `exit` follow LSP 3.17:
// the exit code is 0 only after a shutdown. `didOpen` / `didChange`
// (incremental) / `didSave` / `didClose` maintain the open-document text
// store, one lane per document URI so a document's edits apply in order.
//
// Everything past text sync — symbols, navigation, tokens, diagnostics — is a
// `Backend`: it parses and reads the index, which live above the engine
// (ulsp_index links analysis; the engine cannot), so the binary hands one in
// the way it hands the MCP server its tools. Without one the server is text
// sync alone.
#ifndef ULSP_ENGINE_LSP_SERVER_HPP
#define ULSP_ENGINE_LSP_SERVER_HPP

#include "engine/lsp/document_store.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/text/position.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp {

/// ADR 0005: what a language's plugin can answer.
enum class Tier : std::uint8_t { syntax, structure, semantics };

std::string_view to_string(Tier tier) noexcept;

struct LanguageTier {
    std::string language_id;
    Tier tier;
};

struct WorkspaceFolder {
    std::string uri;
    std::string name;
};

/// The `capabilities` of the `initialize` result. Text sync is always on; the
/// tier table is published under `experimental.ulsp.languages`; a backend
/// adds the providers it answers.
rpc::MutVal build_capabilities(rpc::MutDoc& out, text::PositionEncoding encoding,
                               std::span<const LanguageTier> tiers);

/// Serial key of a `textDocument/*` message: its document URI. Text sync and
/// requests on one document run one at a time, in arrival order (the
/// document's lane), so a request always sees every edit sent before it.
std::uint32_t document_lane(const rpc::JsonValue& params);

class LspServer;

/// The analysis behind the methods past text sync. Document hooks run on the
/// document's lane after the store applied the notification, so one
/// document's events arrive in order.
class Backend {
public:
    Backend() = default;
    virtual ~Backend() = default;
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    Backend(Backend&&) = delete;
    Backend& operator=(Backend&&) = delete;

    /// The per-language tier table `initialize` publishes.
    virtual std::vector<LanguageTier> tiers() const = 0;
    /// Registers the requests it answers; once, from the server's constructor.
    virtual void register_methods(LspServer& server, rpc::Dispatcher& dispatcher) = 0;
    /// Adds its providers to the `initialize` capabilities (I/O thread).
    virtual void advertise(rpc::MutDoc& out, rpc::MutVal capabilities) const = 0;
    /// The client capabilities `initialize` named (I/O thread: no disk; before
    /// any other hook; borrowed for the call).
    virtual void initialized(const rpc::JsonValue& capabilities) = 0;
    /// The folders `initialize` named, then each `workspace/didChangeWorkspaceFolders`:
    /// on a worker, one at a time and in order, done before any message sent
    /// after it is handled.
    virtual void folders_changed(std::span<const WorkspaceFolder> added,
                                 std::span<const WorkspaceFolder> removed) = 0;
    /// The whole text of a document, which may be open already.
    virtual void opened(std::string_view uri, std::string_view language_id, std::int64_t version,
                        std::string_view text) = 0;
    /// The text that the backend has of `uri` is not the editor's any more, and what it is nobody
    /// knows (DocumentStore): until `opened` gives the whole of it nothing may be said of the
    /// document, and nothing that would have to say something of it.
    virtual void lost(std::string_view uri) = 0;
    /// The edits the store applied, in order, in internal byte offsets.
    virtual void changed(std::string_view uri, std::int64_t version,
                         std::span<const ByteEdit> edits) = 0;
    virtual void saved(std::string_view uri) = 0;
    virtual void closed(std::string_view uri) = 0;
    /// `workspace/didChangeWatchedFiles`: a hint only — the index's own
    /// watcher and the disk are the truth (docs/engine/filesystem-changes.md).
    virtual void files_changed(std::span<const std::string> uris) = 0;
};

class LspServer {
public:
    /// Registers the LSP methods on `dispatcher`, which must speak
    /// `Protocol::lsp`. With a backend, its tier table replaces `tiers`.
    LspServer(rpc::Dispatcher& dispatcher, std::vector<LanguageTier> tiers,
              std::unique_ptr<Backend> backend = nullptr);
    /// Drains the dispatcher: its queued handlers point into this object.
    ~LspServer();
    LspServer(const LspServer&) = delete;
    LspServer& operator=(const LspServer&) = delete;
    LspServer(LspServer&&) = delete;
    LspServer& operator=(LspServer&&) = delete;

    text::PositionEncoding encoding() const noexcept { return encoding_.load(); }

    /// Captured at `initialize`; read on the I/O thread or after it.
    const std::vector<WorkspaceFolder>& workspace_folders() const noexcept { return folders_; }

    const DocumentStore& documents() const noexcept { return documents_; }

    /// Server-to-client notification (`textDocument/publishDiagnostics`).
    void notify(std::string_view method, rpc::MutDoc& doc, rpc::MutVal params) const {
        dispatcher_.notify(method, doc, params);
    }

    /// Server-to-client request (`workspace/diagnostic/refresh`), no matter what it answers.
    void ask(std::string_view method) const { dispatcher_.ask(method); }

private:
    rpc::MutVal initialize(rpc::RequestContext& context);
    void did_open(const rpc::JsonValue& params);
    /// Runs `read` for the text that a message has of `document`: when it throws, the document is
    /// out of step, and the user is told so once.
    void keep_in_step(const rpc::JsonValue& document, bool opens,
                      const std::function<void(std::string_view uri)>& read);
    void did_change(const rpc::JsonValue& params);
    void did_save(const rpc::JsonValue& params);
    void did_close(const rpc::JsonValue& params);
    void did_change_folders(const rpc::JsonValue& params);
    void did_change_watched(const rpc::JsonValue& params);
    /// Has the backend open and drop folders ahead of what the client sends next.
    void change_folders(std::string_view method, std::vector<WorkspaceFolder> added,
                        std::vector<WorkspaceFolder> removed);

    rpc::Dispatcher& dispatcher_;
    std::vector<LanguageTier> tiers_;
    std::vector<WorkspaceFolder> folders_;
    // Written once at initialize on the I/O thread, read by text-sync workers.
    std::atomic<text::PositionEncoding> encoding_{text::PositionEncoding::utf16};
    DocumentStore documents_;
    std::unique_ptr<Backend> backend_;
};

} // namespace ulsp::lsp

#endif // ULSP_ENGINE_LSP_SERVER_HPP
