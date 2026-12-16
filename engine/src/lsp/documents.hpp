// The open-document overlay: what an editor's buffers hold, parsed. For an
// open file its buffer — not the disk, not the index — is the truth.
//
// Each open document keeps an InteractiveTree on its lane (edits reparse
// incrementally; every Nth edit and every save reparse in full, the safety
// net against incremental drift) and publishes an immutable `DocView` after
// every change. A request reads one DocView for its whole answer; another
// document's lane may read it too — the view hands each thread its own tree
// copy, and extracts the file's facts once, on first need.
#ifndef ULSP_ENGINE_SRC_LSP_DOCUMENTS_HPP
#define ULSP_ENGINE_SRC_LSP_DOCUMENTS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/locals.hpp"
#include "engine/lsp/document_store.hpp"
#include "lsp/wire.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

/// Throws `error` as its typed class (`Result::value()` throws the base,
/// which the dispatcher could not tell from a bug: a cancelled parse must
/// answer RequestCancelled).
[[noreturn]] void raise(const core::Error& error);

class DocView {
public:
    DocView(std::string uri, std::optional<std::filesystem::path> path,
            const analysis::parse::Language* language, std::int64_t version, std::string text,
            analysis::parse::TreeHandle tree, const analysis::parse::LanguageRegistry& registry);
    ~DocView() = default;
    // The locator borrows text_.
    DocView(const DocView&) = delete;
    DocView& operator=(const DocView&) = delete;
    DocView(DocView&&) = delete;
    DocView& operator=(DocView&&) = delete;

    const std::string& uri() const noexcept { return uri_; }

    /// The local path; nullopt for a non-file URI (`untitled:`).
    const std::optional<std::filesystem::path>& path() const noexcept { return path_; }

    /// Null when no language claims the document (plain text): no syntax.
    const analysis::parse::Language* language() const noexcept { return language_; }

    std::int64_t version() const noexcept { return version_; }

    const std::string& text() const noexcept { return text_; }

    /// A tree for the calling thread (tree-sitter trees are not shared
    /// across threads; copies are cheap). Null when unparsed.
    analysis::parse::TreeHandle tree() const;

    /// The document's facts, extracted on first call. Empty when unparsed.
    /// Throws `Cancelled` when `stop` fires first (the next caller retries).
    const analysis::extract::FileFacts& facts(const std::stop_token& stop) const;

    /// Installs the notification used when extraction reports that this
    /// snapshot's tree disagreed with the full parse it was compared against.
    /// The owning document sets it so the next edit can reparse in full on the
    /// document's own lane (InteractiveTree is not thread-safe). A DocView is a
    /// published snapshot that may outlive the document, so the callback must
    /// not capture the owner by raw pointer. Set before publishing the view.
    void set_divergence_callback(std::function<void()> callback) const {
        const std::scoped_lock lock(divergence_mutex_);
        divergence_callback_ = std::move(callback);
    }

    /// Called by facts() after extraction. On divergence, ask the owner to
    /// reparse in full so results never depend on the edits that led here.
    void notify_divergence(bool diverged) const {
        std::function<void()> callback;
        {
            // Never run the owner's lane-confined work under this lock.
            const std::scoped_lock lock(divergence_mutex_);
            if (diverged) {
                callback = divergence_callback_;
            }
        }
        if (callback) {
            callback();
        }
    }

    /// Scope bindings collected on demand from this immutable buffer.
    const analysis::parse::LocalsIndex* locals(const std::stop_token& stop) const;

    const Locator& locator() const noexcept { return locator_; }

private:
    std::string uri_;
    std::optional<std::filesystem::path> path_;
    const analysis::parse::Language* language_;
    std::int64_t version_;
    std::string text_;
    analysis::parse::TreeHandle tree_;
    const analysis::parse::LanguageRegistry* registry_;
    Locator locator_;
    mutable std::once_flag facts_once_;
    mutable analysis::extract::FileFacts facts_;
    mutable std::mutex divergence_mutex_;
    mutable std::function<void()> divergence_callback_;
    mutable std::once_flag locals_once_;
    mutable std::optional<analysis::parse::LocalsIndex> locals_;
};

using ViewPtr = std::shared_ptr<const DocView>;

class Documents {
public:
    /// The `[languages]` override for a canonical path, "" for none.
    using Overrides = std::function<std::string(const std::filesystem::path&)>;

    Documents(const analysis::parse::LanguageRegistry& registry, Overrides overrides)
        : registry_(registry), overrides_(std::move(overrides)) {}

    // The text-sync hooks, each on the document's lane.
    ViewPtr open(std::string_view uri, std::string_view language_id, std::int64_t version,
                 std::string_view text);
    ViewPtr change(std::string_view uri, std::int64_t version, std::span<const ByteEdit> edits);
    /// The editor saved: a full reparse.
    ViewPtr save(std::string_view uri);
    void close(std::string_view uri);

    /// The open document, or null.
    ViewPtr find(std::string_view uri) const;
    ViewPtr find_path(const std::filesystem::path& path) const;
    std::vector<ViewPtr> all() const;

    /// The open document, else a one-off view of the file on disk (a request
    /// on a document the client never opened). Throws `ProtocolError` when
    /// it is neither open nor a readable file.
    ViewPtr view(std::string_view uri) const;

    const analysis::parse::LanguageRegistry& registry() const noexcept { return registry_; }

private:
    struct Live : std::enable_shared_from_this<Live> {
        std::optional<analysis::parse::InteractiveTree> tree;
        ViewPtr view;
        std::string language_id; // the client's
        std::string override_id; // the workspace's, as of the last open or save
    };

    /// The language the index gives the same path and text, else the client's
    /// `languageId`; null when neither names one.
    const analysis::parse::Language* detect(const std::optional<std::filesystem::path>& path,
                                            const std::string& override_id,
                                            std::string_view language_id,
                                            std::string_view text) const;
    std::string override_of(const std::optional<std::filesystem::path>& path) const;
    /// The text or the configuration names another language than the view has
    /// (a first `class` in a `.h`): the view parsed afresh. Null: it does not.
    ViewPtr relabel(Live& live, std::int64_t version, std::string_view text);
    ViewPtr publish(Live& live, std::int64_t version);
    /// Install the divergence notification on a view before it is published.
    /// The view keeps only a weak token: it can outlive the entry (close, or a
    /// replacement at the same URI), and must never touch a released tree.
    static void watch_divergence(const ViewPtr& view, const std::shared_ptr<Live>& owner);
    Live& live(std::string_view uri);

    const analysis::parse::LanguageRegistry& registry_;
    Overrides overrides_;
    // Guards the map's shape and each entry's `view` pointer; an entry's tree
    // is touched only by its document's lane, outside the lock. Entries are
    // shared so a published view can hold a weak token to its owning tree.
    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<Live>, std::less<>> live_;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_DOCUMENTS_HPP
