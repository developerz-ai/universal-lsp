#include "engine/lsp/index_backend.hpp"

#include "lsp/diagnostics.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <exception>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::lsp {
namespace {

using detail::ViewPtr;
using Told = detail::DiagnosticsPublisher::Told;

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
            [this](const detail::DocView& view, const Told* before, const std::stop_token& stop) {
                return publish(view, before, stop);
            });
        service_.folders().when_complete(publisher_->index_completed());
        detail::register_syntax(service_, dispatcher);
        detail::register_semantic_tokens(service_, dispatcher);
        detail::register_navigation(service_, dispatcher);
        detail::register_rename(service_, dispatcher);
        detail::register_file_renames(service_, dispatcher);
        detail::register_hierarchy(service_, dispatcher);
        detail::register_assist(service_, dispatcher);
        detail::register_completion(service_, dispatcher);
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
            detail::advertise_file_renames(service_, out, capabilities);
            detail::advertise_hierarchy(out, capabilities);
            detail::advertise_assist(out, capabilities);
            detail::advertise_completion(out, capabilities);
            detail::advertise_links(out, capabilities);
            detail::advertise_types(out, capabilities);
        }
        detail::advertise_extensions(out, capabilities);
    }

    void initialized(const rpc::JsonValue& capabilities) override {
        detail::ClientFeatures& client = service_.client();
        const rpc::JsonValue document =
            capabilities.is_object() ? capabilities.field("textDocument") : rpc::JsonValue{};
        client.snippets = flag(document, {"completion", "completionItem", "snippetSupport"});
        client.hierarchical_symbols =
            !document.is_object() ||
            flag(document, {"documentSymbol", "hierarchicalDocumentSymbolSupport"});
        client.markdown = markdown_hover(document);
        client.document_changes =
            flag(capabilities, {"workspace", "workspaceEdit", "documentChanges"});
    }

    void folders_changed(std::span<const WorkspaceFolder> added,
                         std::span<const WorkspaceFolder> removed) override {
        for (const WorkspaceFolder& folder : removed) {
            service_.folders().remove(folder.uri);
        }
        for (const WorkspaceFolder& folder : added) {
            service_.folders().add(folder);
        }
        service_.show_problems();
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
            const std::scoped_lock lock(sending_);
            closed_meanwhile_.emplace(uri);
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

    /// On the publisher's thread, one document at a time.
    std::optional<Told> publish(const detail::DocView& view, const Told* before,
                                const std::stop_token& stop) {
        {
            const std::scoped_lock lock(sending_);
            closed_meanwhile_.clear();
        }
        if (service_.documents().find(view.uri()).get() != &view) {
            // Closed while it waited, or changed: that version comes in its turn.
            return std::nullopt;
        }
        FromIndex index;
        step(view, stop, [&] { index = layers(view, stop); });
        std::optional<Told> owed;
        if (!index.whole) {
            owed = index.found;
        }
        if (before != nullptr && *before == index.found) {
            return owed; // told already
        }
        std::vector<detail::IndexDiagnostic> extra = std::move(index.found);
        step(view, stop, [&] {
            std::ranges::move(detail::type_diagnostics(view, stop), std::back_inserter(extra));
        });
        step(view, stop, [&] {
            rpc::MutDoc out;
            const rpc::MutVal params =
                detail::diagnostics_params(out, view, service_.encoding(), extra);
            const std::scoped_lock lock(sending_);
            if (!stop.stop_requested() && !closed_meanwhile_.contains(view.uri())) {
                service_.server().notify("textDocument/publishDiagnostics", out, params);
            }
        });
        return owed;
    }

    /// One step of a publish. A step that fails is logged and costs what it was to find:
    /// what the others found is published, and so is every document after this one.
    template <class F>
    void step(const detail::DocView& view, const std::stop_token& stop, F&& work) const {
        try {
            std::forward<F>(work)();
        } catch (const std::exception& e) {
            core::Logger* log = service_.options().workspaces->registry().options().host.log;
            if (log != nullptr && !stop.stop_requested()) {
                log->log(core::LogLevel::error, "diagnostics of " + view.uri() + ": " + e.what(),
                         {}, core::where_made(e));
            }
        }
    }

    struct FromIndex {
        Told found;
        /// Of a complete index, or there is none to wait for.
        bool whole = true;
    };

    FromIndex layers(const detail::DocView& view, const std::stop_token& stop) {
        if (service_.options().on_request) {
            service_.options().on_request("textDocument/publishDiagnostics", stop);
        }
        if (const auto& path = view.path()) {
            if (const auto hit = service_.folders().locate(*path)) {
                const auto snap = hit->folder->snapshot_unasked(stop);
                if (snap == nullptr) {
                    return {{}, false};
                }
                return {detail::layer_diagnostics(view, *snap, hit->folder->root, hit->relative),
                        snap->status().whole()};
            }
        }
        return {};
    }

    detail::Service service_;
    /// Held to send a document's diagnostics: none follow the empty list its close sent.
    std::mutex sending_;
    std::set<std::string, std::less<>> closed_meanwhile_;     // since the publish under way began
    std::unique_ptr<detail::DiagnosticsPublisher> publisher_; // last: stopped first
};

} // namespace

std::unique_ptr<Backend> make_index_backend(IndexBackendOptions options) {
    return std::make_unique<IndexBackend>(std::move(options));
}

} // namespace ulsp::lsp
