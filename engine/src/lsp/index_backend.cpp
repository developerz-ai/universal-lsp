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

/// What `root` has at `path`; an absent value where it has not all of that.
rpc::JsonValue value_at(const rpc::JsonValue& root, std::initializer_list<std::string_view> path) {
    rpc::JsonValue at = root;
    for (const std::string_view key : path) {
        if (!at.is_object()) {
            return {};
        }
        at = at.field(key);
    }
    return at;
}

bool flag(const rpc::JsonValue& root, std::initializer_list<std::string_view> path) {
    const auto at = value_at(root, path);
    return at.present() && !at.is_null() && at.as_bool();
}

/// Whether the list at `path` has `word`.
bool lists(const rpc::JsonValue& root, std::initializer_list<std::string_view> path,
           std::string_view word) {
    const auto at = value_at(root, path);
    if (!at.present() || !at.is_array()) {
        return false;
    }
    const auto all = at.elements();
    return std::ranges::any_of(all, [&](const rpc::JsonValue& each) {
        return each.is_string() && each.as_string() == word;
    });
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
        detail::register_diagnostics(service_, dispatcher, *publisher_);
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
        detail::advertise_diagnostics(out, capabilities);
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
        client.renames_files =
            lists(capabilities, {"workspace", "workspaceEdit", "resourceOperations"}, "rename");
        client.pulls_diagnostics = document.is_object() && document.field("diagnostic").is_object();
        client.refreshes_diagnostics =
            client.pulls_diagnostics &&
            flag(capabilities, {"workspace", "diagnostics", "refreshSupport"});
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
        push(view);
    }

    void lost(std::string_view uri) override {
        service_.documents().lose(uri);
        publisher_->forget(std::string(uri));
        service_.tokens().forget(std::string(uri));
        const std::scoped_lock lock(sending_);
        gone_meanwhile_.emplace(uri); // what is under way is of a text that is not the editor's
    }

    void changed(std::string_view uri, std::int64_t version,
                 std::span<const ByteEdit> edits) override {
        const ViewPtr view = service_.documents().change(uri, version, edits);
        wake(*view);
        push(view);
    }

    void saved(std::string_view uri) override {
        const ViewPtr view = service_.documents().save(uri);
        wake(*view);
        push(view);
        if (service_.client().pulls_diagnostics) {
            publisher_->look_again();
        }
    }

    void closed(std::string_view uri) override {
        const ViewPtr view = service_.documents().last(uri);
        service_.documents().close(uri);
        publisher_->forget(std::string(uri));
        service_.tokens().forget(std::string(uri));
        if (view) {
            interactive(*view, false);
        }
        if (view && !service_.client().pulls_diagnostics) {
            // A closed document's diagnostics are the client's to drop; clear ours.
            rpc::MutDoc out;
            rpc::MutVal params = out.object();
            out.set(params, "uri", out.string(uri));
            out.set(params, "diagnostics", out.array());
            const std::scoped_lock lock(sending_);
            gone_meanwhile_.emplace(uri);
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

    /// What `view` has to say is told, unless the client asks for that itself.
    void push(const ViewPtr& view) {
        if (!service_.client().pulls_diagnostics) {
            publisher_->schedule(view);
        }
    }

    /// The document of `was`, which a client asked about, as it is now; null: it was closed, or is
    /// a file that nobody opened and that is gone.
    ViewPtr now(const detail::DocView& was) {
        ViewPtr open = service_.documents().find(was.uri());
        if (open != nullptr || was.client_version()) {
            return open;
        }
        try {
            return service_.documents().view(was.uri());
        } catch (const std::exception&) {
            return nullptr; // who asks for it again is told why
        }
    }

    /// Has a client that was told `before` of the document of `was` ask again when the index says
    /// something else of it as it is now. Of a file that it did not open that is once, for no event
    /// says when it is no longer shown.
    std::optional<Told> refresh(const detail::DocView& was, const Told& before,
                                const std::stop_token& stop) {
        const ViewPtr view = now(was);
        if (view == nullptr) {
            return std::nullopt;
        }
        detail::FromIndex index{.found = {}, .whole = false};
        detail::attempt(service_, *view, stop,
                        [&] { index = detail::from_index(service_, *view, stop); });
        if (!index.whole) {
            return before;
        }
        if (index.found == before) {
            return was.client_version() ? std::optional(before) : std::nullopt;
        }
        publisher_->forget_all(); // it asks for every document it shows
        service_.server().ask("workspace/diagnostic/refresh");
        return std::nullopt;
    }

    /// On the publisher's thread, one document at a time.
    std::optional<Told> publish(const detail::DocView& view, const Told* before,
                                const std::stop_token& stop) {
        if (service_.client().pulls_diagnostics) {
            return before == nullptr ? std::nullopt : refresh(view, *before, stop);
        }
        {
            const std::scoped_lock lock(sending_);
            gone_meanwhile_.clear();
        }
        if (service_.documents().find(view.uri()).get() != &view) {
            // Closed while it waited, or changed: that version comes in its turn.
            return std::nullopt;
        }
        detail::FromIndex index;
        detail::attempt(service_, view, stop, [&] {
            if (service_.options().on_request) {
                service_.options().on_request("textDocument/publishDiagnostics", stop);
            }
            index = detail::from_index(service_, view, stop);
        });
        std::optional<Told> owed;
        if (!index.whole) {
            owed = index.found;
        }
        if (before != nullptr && *before == index.found) {
            return owed; // told already
        }
        std::vector<detail::IndexDiagnostic> extra = std::move(index.found);
        detail::attempt(service_, view, stop, [&] {
            std::ranges::move(detail::type_diagnostics(view, stop), std::back_inserter(extra));
        });
        detail::attempt(service_, view, stop, [&] {
            rpc::MutDoc out;
            const rpc::MutVal params =
                detail::diagnostics_params(out, view, service_.encoding(), extra);
            const std::scoped_lock lock(sending_);
            if (!stop.stop_requested() && !gone_meanwhile_.contains(view.uri())) {
                service_.server().notify("textDocument/publishDiagnostics", out, params);
            }
        });
        return owed;
    }

    detail::Service service_;
    /// Held to send a document's diagnostics: none follow the empty list its close sent, nor the
    /// change after which its text here is not the editor's.
    std::mutex sending_;
    /// Closed, or lost, since the publish under way began.
    std::set<std::string, std::less<>> gone_meanwhile_;
    std::unique_ptr<detail::DiagnosticsPublisher> publisher_; // last: stopped first
};

} // namespace

std::unique_ptr<Backend> make_index_backend(IndexBackendOptions options) {
    return std::make_unique<IndexBackend>(std::move(options));
}

} // namespace ulsp::lsp
