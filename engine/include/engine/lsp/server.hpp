// The LSP front-end, wave L1 + text sync (plan 101 slice 15).
//
// `initialize` negotiates `positionEncoding` (utf-8, then utf-32, else the
// mandatory utf-16), captures the workspace folders, and advertises
// capabilities built from the per-language tier table — a language claims
// only what its tier answers (spec §6.1). `shutdown` / `exit` follow LSP 3.17:
// the exit code is 0 only after a shutdown. `didOpen` / `didChange`
// (incremental) / `didClose` maintain the open-document text store, one lane
// per document URI so a document's edits apply in order.
#ifndef ULSP_ENGINE_LSP_SERVER_HPP
#define ULSP_ENGINE_LSP_SERVER_HPP

#include "engine/lsp/document_store.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/text/position.hpp"

#include <atomic>
#include <cstdint>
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
/// tier table is published under `experimental.ulsp.languages` and grows the
/// feature providers as their methods land.
rpc::MutVal build_capabilities(rpc::MutDoc& out, text::PositionEncoding encoding,
                               std::span<const LanguageTier> tiers);

class LspServer {
public:
    /// Registers the LSP methods on `dispatcher`, which must speak `Protocol::lsp`.
    LspServer(rpc::Dispatcher& dispatcher, std::vector<LanguageTier> tiers);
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

private:
    rpc::MutVal initialize(rpc::RequestContext& context);
    void did_open(const rpc::JsonValue& params);
    void did_change(const rpc::JsonValue& params);
    void did_close(const rpc::JsonValue& params);

    rpc::Dispatcher& dispatcher_;
    std::vector<LanguageTier> tiers_;
    std::vector<WorkspaceFolder> folders_;
    // Written once at initialize on the I/O thread, read by text-sync workers.
    std::atomic<text::PositionEncoding> encoding_{text::PositionEncoding::utf16};
    DocumentStore documents_;
};

} // namespace ulsp::lsp

#endif // ULSP_ENGINE_LSP_SERVER_HPP
