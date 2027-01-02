// The open-document overlay: what an editor's buffers hold, parsed. For an
// open file its buffer — not the disk, not the index — is the truth.
//
// Each open document keeps an InteractiveTree on its lane (edits reparse
// incrementally; every Nth edit and every save reparse in full, the safety
// net against incremental drift) and publishes an immutable `DocView` after
// every change. A request reads one DocView for its whole answer; another
// document's lane may read it too — the view hands each thread its own tree
// copy, and extracts the file's facts once, on first need.
//
// A document is parsed with the languages of the workspace folder it is in
// (the official ones and what that folder's ulsp.lock installs), and keeps
// those — alive through its views — until it is parsed afresh: a save, or a
// relabel. A ulsp.lock change in between replaces the folder's languages, not
// the ones its open documents' trees were made with.
#ifndef ULSP_ENGINE_SRC_LSP_DOCUMENTS_HPP
#define ULSP_ENGINE_SRC_LSP_DOCUMENTS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/local_names.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/once.hpp"
#include "engine/lsp/document_store.hpp"
#include "engine/lsp/highlight.hpp"
#include "engine/rpc/message.hpp"
#include "lsp/wire.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {
struct FileRecord;
} // namespace ulsp::indexer

namespace ulsp::lsp::detail {

class Compared;       // compared.hpp
struct DeclaredNames; // locals.hpp
struct RenamedDefs;   // renamed_defs.hpp

/// Throws `error` as its typed class (`Result::value()` throws the base,
/// which the dispatcher could not tell from a bug: a cancelled parse must
/// answer RequestCancelled).
[[noreturn]] void raise(const core::Error& error);

using Languages = std::shared_ptr<const analysis::parse::LanguageRegistry>;

class DocView {
public:
    /// `language` is one of `registry`'s, or null. `version` is the client's: nullopt
    /// for a file it did not open.
    DocView(std::string uri, std::optional<std::filesystem::path> path,
            const analysis::parse::Language* language, std::optional<std::int64_t> version,
            std::string text, analysis::parse::TreeHandle tree, Languages registry);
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

    std::int64_t version() const noexcept { return version_.value_or(0); }

    const std::optional<std::int64_t>& client_version() const noexcept { return version_; }

    const std::string& text() const noexcept { return text_; }

    /// Of the text: a file of the index that has the same is this text.
    const core::Hash128& content() const noexcept { return content_; }

    /// A tree for the calling thread (tree-sitter trees are not shared
    /// across threads; copies are cheap). Null when unparsed.
    analysis::parse::TreeHandle tree() const;

    /// The document's facts, extracted on first call. Empty when unparsed.
    /// Throws `Cancelled` when `stop` fires first (the next caller retries).
    const analysis::extract::FileFacts& facts(const std::stop_token& stop) const;

    /// The document's locals and their uses, collected on first call. Null
    /// when unparsed, when the language has no locals query, and when a run of it
    /// had to drop matches: what is missing would be a wrong answer.
    const analysis::parse::LocalNames* names(const std::stop_token& stop) const;

    /// Where it declares its names, read on first call.
    const DeclaredNames& declared(const std::stop_token& stop) const;

    /// The document beside `record`, which is another text of it: read once for this version and
    /// the last record that was asked about.
    std::shared_ptr<const Compared>
    compared(const std::shared_ptr<const indexer::FileRecord>& record,
             const std::stop_token& stop) const;

    /// What the document calls otherwise than `record` does, another text of it: read once, as
    /// compared() is.
    std::shared_ptr<const RenamedDefs>
    renamed(const std::shared_ptr<const indexer::FileRecord>& record,
            const std::stop_token& stop) const;

    /// What a highlight request reads of the whole document, once for this version.
    const HighlightScan& highlight_scan() const noexcept { return highlight_scan_; }

    const Locator& locator() const noexcept { return locator_; }

    /// The languages the document was parsed with: what an injection names.
    const analysis::parse::LanguageRegistry& registry() const noexcept { return *registry_; }

    const Languages& languages() const noexcept { return registry_; }

private:
    std::string uri_;
    std::optional<std::filesystem::path> path_;
    const analysis::parse::Language* language_;
    std::optional<std::int64_t> version_;
    std::string text_;
    core::Hash128 content_;
    analysis::parse::TreeHandle tree_;
    Languages registry_;
    Locator locator_;
    mutable core::Once facts_once_;
    mutable analysis::extract::FileFacts facts_;
    mutable core::Once names_once_;
    mutable std::shared_ptr<const analysis::parse::CompiledQuery> names_query_; // names_ borrows it
    mutable std::optional<analysis::parse::LocalNames> names_;
    mutable core::Once declared_once_;
    mutable std::shared_ptr<const DeclaredNames> declared_; // borrows facts_ and names_
    mutable std::mutex compared_mutex_;
    mutable std::shared_ptr<const Compared> compared_; // borrows facts_; under compared_mutex_
    // The same.
    mutable std::pair<std::shared_ptr<const indexer::FileRecord>,
                      std::shared_ptr<const RenamedDefs>>
        renamed_;
    HighlightScan highlight_scan_;
};

using ViewPtr = std::shared_ptr<const DocView>;

/// `view`'s document as it would be with `text`, parsed afresh in its language: what
/// an answer checks an edit on. No open document changes. `view` has a language.
ViewPtr edited(const DocView& view, std::string text, const std::stop_token& stop);

class Documents {
public:
    /// The `[languages]` override for a canonical path, "" for none.
    using Overrides = std::function<std::string(const std::filesystem::path&)>;
    /// The languages of the workspace a canonical path is in; the official
    /// ones for no path (`untitled:`) or one outside every workspace.
    using LanguagesOf = std::function<Languages(const std::optional<std::filesystem::path>&)>;

    Documents(LanguagesOf languages, Overrides overrides)
        : languages_(std::move(languages)), overrides_(std::move(overrides)) {}

    // The text-sync hooks, each on the document's lane.
    ViewPtr open(std::string_view uri, std::string_view language_id, std::int64_t version,
                 std::string_view text);
    ViewPtr change(std::string_view uri, std::int64_t version, std::span<const ByteEdit> edits);
    /// The editor saved: a full reparse.
    ViewPtr save(std::string_view uri);
    void close(std::string_view uri);
    /// The text here is not the editor's any more: until `open` gives the whole of it nobody finds
    /// the document.
    void lose(std::string_view uri);

    /// The open document, or null.
    ViewPtr find(std::string_view uri) const;
    ViewPtr find_path(const std::filesystem::path& path) const;

    /// How often one was opened or closed. Who reads the documents more than once asks before and
    /// after: one that was closed and opened again may have the text and the version that it had,
    /// and the file on the disk was the document in between.
    std::uint64_t turns() const;
    /// By URI.
    std::vector<ViewPtr> all() const;
    /// What an open one was last, lost or not; null for one that was lost before it had a text.
    ViewPtr last(std::string_view uri) const;
    /// Those that were lost, by URI, with their paths.
    using Lost = std::map<std::string, std::optional<std::filesystem::path>, std::less<>>;
    Lost lost() const;

    /// The open document, else a one-off view of the file on disk (a request
    /// on a document the client never opened). Throws `ProtocolError` when
    /// it is neither open nor a readable file, and `ContentModified` for one
    /// that was lost.
    ViewPtr view(std::string_view uri) const;

private:
    struct Live {
        std::optional<analysis::parse::InteractiveTree> tree;
        ViewPtr view;
        std::string language_id; // the client's
        std::string override_id; // the workspace's, as of the last open or save
        Languages registry;      // what `tree` was parsed with, as of the last open or save
    };

    /// The language the index gives the same path and text, else the client's
    /// `languageId`; null when neither names one.
    static const analysis::parse::Language*
    detect(const analysis::parse::LanguageRegistry& registry,
           const std::optional<std::filesystem::path>& path, const std::string& override_id,
           std::string_view language_id, std::string_view text);
    std::string override_of(const std::optional<std::filesystem::path>& path) const;
    /// The text, the configuration or `registry` names another language than
    /// the view has (a first `class` in a `.h`, a plugin installed): the view
    /// parsed afresh with `registry`, which `live` keeps. Null: it does not.
    ViewPtr relabel(Live& live, std::int64_t version, std::string_view text, Languages registry);
    ViewPtr publish(Live& live, std::int64_t version);
    Live& live(std::string_view uri);
    /// Takes `uri` out of `live_`, under the lock.
    void drop(std::string_view uri);

    LanguagesOf languages_;
    Overrides overrides_;
    // Guards the map's shape and each entry's `view` pointer; an entry's tree
    // is touched only by its document's lane, outside the lock.
    mutable std::mutex mutex_;
    std::map<std::string, std::unique_ptr<Live>, std::less<>> live_;
    /// The URIs of `live_` by the file that they name, for an answer asks at each file that it
    /// comes to whether that is open. A client may spell one file in two ways.
    std::map<std::filesystem::path, std::set<std::string>> by_path_;
    Lost lost_;
    std::uint64_t turns_ = 0;
};

/// Why nothing is said of document `uri`, whose text here is not the editor's.
rpc::RpcError out_of_step(std::string_view uri);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_DOCUMENTS_HPP
