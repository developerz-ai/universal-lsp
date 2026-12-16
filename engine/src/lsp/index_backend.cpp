#include "engine/lsp/index_backend.hpp"

#include "lsp/diagnostics.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"

#include <memory>
#include <optional>

namespace ulsp::lsp {
namespace {

using detail::ViewPtr;

bool flag(const rpc::JsonValue& root, std::initializer_list<std::string_view> path) {
    rpc::JsonValue at = root;
    for (const std::string_view key : path) {
        if (!at.is_object()) {
            return false;
        }
        at = at.field(key);
    }
    return at.present() && !at.is_null() && at.as_bool();
}

class IndexBackend final : public Backend {
public:
    explicit IndexBackend(IndexBackendOptions options) : service_(std::move(options)) {}

    ~IndexBackend() override = default;
    IndexBackend(const IndexBackend&) = delete;
    IndexBackend& operator=(const IndexBackend&) = delete;
    IndexBackend(IndexBackend&&) = delete;
    IndexBackend& operator=(IndexBackend&&) = delete;

    std::vector<LanguageTier> tiers() const override { return service_.tiers(); }

    void register_methods(LspServer& server, rpc::Dispatcher& dispatcher) override {
        service_.attach(server);
        publisher_ = std::make_unique<detail::DiagnosticsPublisher>(
            *service_.options().clock, service_.options().diagnostics_delay,
            [this](const detail::DocView& view, const std::stop_token& stop) {
                publish(view, stop);
            });
        detail::register_syntax(service_, dispatcher);
        detail::register_semantic_tokens(service_, dispatcher);
        detail::register_navigation(service_, dispatcher);
        detail::register_rename(service_, dispatcher);
        detail::register_hierarchy(service_, dispatcher);
        detail::register_assist(service_, dispatcher);
        detail::register_links(service_, dispatcher);
        detail::register_types(service_, dispatcher);
        detail::register_extensions(service_, dispatcher);
    }

    void advertise(rpc::MutDoc& out, rpc::MutVal capabilities) const override {
        bool structure = false;
        for (const LanguageTier& language : service_.tiers()) {
            structure = structure || language.tier >= Tier::structure;
        }
        detail::advertise_syntax(out, capabilities);
        detail::advertise_semantic_tokens(out, capabilities);
        if (structure) { // no language past syntax: claim nothing that needs names
            detail::advertise_navigation(out, capabilities);
            detail::advertise_rename(out, capabilities);
            detail::advertise_hierarchy(out, capabilities);
            detail::advertise_assist(out, capabilities);
            detail::advertise_links(out, capabilities);
            detail::advertise_types(out, capabilities);
        }
        detail::advertise_extensions(out, capabilities);
    }

    void initialized(std::span<const WorkspaceFolder> folders,
                     const rpc::JsonValue& capabilities) override {
        detail::ClientFeatures& client = service_.client();
        const rpc::JsonValue document =
            capabilities.is_object() ? capabilities.field("textDocument") : rpc::JsonValue{};
        client.snippets = flag(document, {"completion", "completionItem", "snippetSupport"});
        client.hierarchical_symbols =
            !document.is_object() ||
            flag(document, {"documentSymbol", "hierarchicalDocumentSymbolSupport"});
        client.markdown = markdown_hover(document);
        for (const WorkspaceFolder& folder : folders) {
            service_.folders().add(folder);
        }
    }

    void folders_changed(std::span<const WorkspaceFolder> added,
                         std::span<const WorkspaceFolder> removed) override {
        for (const WorkspaceFolder& folder : removed) {
            service_.folders().remove(folder.uri);
        }
        for (const WorkspaceFolder& folder : added) {
            service_.folders().add(folder);
        }
    }

    void opened(std::string_view uri, std::string_view language_id, std::int64_t version,
                std::string_view text) override {
        const ViewPtr view = service_.documents().open(uri, language_id, version, text);
        wake(*view);
        interactive(*view, true);
        publisher_->schedule(view);
    }

    void changed(std::string_view uri, std::int64_t version,
                 std::span<const ByteEdit> edits) override {
        const ViewPtr view = service_.documents().change(uri, version, edits);
        wake(*view);
        publisher_->schedule(view);
    }

    void saved(std::string_view uri) override {
        const ViewPtr view = service_.documents().save(uri);
        wake(*view);
        publisher_->schedule(view);
    }

    void closed(std::string_view uri) override {
        const ViewPtr view = service_.documents().find(uri);
        service_.documents().close(uri);
        publisher_->forget(std::string(uri));
        service_.tokens().forget(std::string(uri));
        if (view) {
            interactive(*view, false);
            // A closed document's diagnostics are the client's to drop; clear ours.
            rpc::MutDoc out;
            rpc::MutVal params = out.object();
            out.set(params, "uri", out.string(uri));
            out.set(params, "diagnostics", out.array());
            service_.server().notify("textDocument/publishDiagnostics", out, params);
        }
    }

    void files_changed(std::span<const std::string> /*uris*/) override {
        // A hint: ask each index to integrate what its watcher has seen now.
        for (const detail::FolderPtr& folder : service_.folders().all()) {
            if (folder->host != nullptr) {
                folder->host->integrate_disk();
            }
        }
    }

private:
    static bool markdown_hover(const rpc::JsonValue& document) {
        if (!document.is_object()) {
            return true;
        }
        const rpc::JsonValue hover = document.field("hover");
        if (!hover.is_object() || !hover.field("contentFormat").is_array()) {
            return true;
        }
        for (const rpc::JsonValue& format : hover.require("contentFormat").elements()) {
            if (format.is_string() && format.as_string() == "markdown") {
                return true;
            }
        }
        return false;
    }

    /// The user works on `view`: its workspace is in use, and reloads now if it
    /// was evicted, so the next request finds it ready.
    void wake(const detail::DocView& view) {
        if (const auto& path = view.path()) {
            if (const auto hit = service_.folders().locate(*path)) {
                hit->folder->host->wake();
            }
        }
    }

    void interactive(const detail::DocView& view, bool open) {
        const std::optional<std::filesystem::path>& path = view.path();
        if (!path) {
            return;
        }
        const auto hit = service_.folders().locate(*path);
        if (hit && hit->folder->host) {
            hit->folder->host->set_interactive(hit->relative, open);
        }
    }

    void publish(const detail::DocView& view, const std::stop_token& stop) {
        if (service_.documents().find(view.uri()) == nullptr) {
            return; // closed while it waited: its diagnostics were cleared
        }
        if (service_.options().on_request) {
            service_.options().on_request("textDocument/publishDiagnostics", stop);
        }
        std::vector<detail::IndexDiagnostic> extra;
        if (const auto& path = view.path()) {
            if (const auto hit = service_.folders().locate(*path)) {
                if (const auto snap = hit->folder->snapshot_unasked(stop)) {
                    extra =
                        detail::layer_diagnostics(view, *snap, hit->folder->root, hit->relative);
                }
            }
        }
        rpc::MutDoc out;
        rpc::MutVal params = detail::diagnostics_params(out, view, service_.encoding(), extra);
        service_.server().notify("textDocument/publishDiagnostics", out, params);
    }

    detail::Service service_;
    std::unique_ptr<detail::DiagnosticsPublisher> publisher_; // last: stopped first
};

} // namespace

std::unique_ptr<Backend> make_index_backend(IndexBackendOptions options) {
    return std::make_unique<IndexBackend>(std::move(options));
}

} // namespace ulsp::lsp
