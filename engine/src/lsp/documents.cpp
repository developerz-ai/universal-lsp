#include "lsp/documents.hpp"

#include "analysis/extract/skip_policy.hpp"
#include "engine/core/error.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/lsp/uri.hpp"

#include <array>
#include <fstream>
#include <sstream>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

namespace fs = std::filesystem;
using analysis::parse::InteractiveTree;
using analysis::parse::Language;
using analysis::parse::TreeHandle;

constexpr std::string_view seam = "lsp::Documents";

/// LSP language identifiers that differ from this registry's ids.
constexpr std::array<std::pair<std::string_view, std::string_view>, 4> client_ids{{
    {"typescriptreact", "tsx"},
    {"javascriptreact", "javascript"},
    {"shellscript", "bash"},
    {"jsonc", "json"},
}};

core::ProtocolError not_open(std::string_view uri) {
    return {std::string(seam), std::string(uri) + " is not open",
            "send textDocument/didOpen first"};
}

std::optional<InteractiveTree> parse_open(const Language* language, std::string_view text) {
    if (language == nullptr ||
        analysis::extract::classify(text) != analysis::extract::SkipReason::none) {
        return std::nullopt; // too large, minified or binary: text only, like the indexer
    }
    auto tree = InteractiveTree::open(language->ts_language(), std::string(text), {});
    if (!tree) {
        raise(tree.error()); // nothing stops a notification's parse: a bug if reached
    }
    return std::move(tree).value();
}

} // namespace

void raise(const core::Error& error) {
    switch (error.code()) {
    case core::ErrorCode::invariant:
        throw core::InvariantError(error.seam(), error.problem(), error.fix());
    case core::ErrorCode::config:
        throw core::ConfigError(error.seam(), error.problem(), error.fix());
    case core::ErrorCode::protocol:
        throw core::ProtocolError(error.seam(), error.problem(), error.fix());
    case core::ErrorCode::io:
        throw core::IoError(error.seam(), error.problem(), error.fix());
    case core::ErrorCode::plugin:
        throw core::PluginError(error.seam(), error.problem(), error.fix());
    case core::ErrorCode::budget_exceeded:
        throw core::BudgetExceeded(error.seam(), error.problem(), error.fix());
    case core::ErrorCode::cancelled:
        throw core::Cancelled(error.seam(), error.problem(), error.fix());
    case core::ErrorCode::integrity:
        throw core::IntegrityError(error.seam(), error.problem(), error.fix());
    }
    throw error;
}

DocView::DocView(std::string uri, std::optional<fs::path> path, const Language* language,
                 std::int64_t version, std::string text, TreeHandle tree,
                 const analysis::parse::LanguageRegistry& registry)
    : uri_(std::move(uri)), path_(std::move(path)), language_(language), version_(version),
      text_(std::move(text)), tree_(std::move(tree)), registry_(&registry), locator_(text_) {}

TreeHandle DocView::tree() const {
    return tree_ ? TreeHandle{ts_tree_copy(tree_.get())} : TreeHandle{};
}

const analysis::extract::FileFacts& DocView::facts(const std::stop_token& stop) const {
    std::call_once(facts_once_, [&] {
        if (!tree_) {
            facts_.language = language_ != nullptr ? std::string(language_->id()) : "";
            facts_.unparsed = true;
            return;
        }
        const TreeHandle mine = tree();
        analysis::extract::ExtractContext context;
        context.registry = registry_;
        context.stop = stop;
        // A DocView is a snapshot; its tree copy is also the full parse to
        // compare a later incremental tree against.
        context.reparse_kind = analysis::parse::ReparseKind::full;
        context.full_parse_snapshot = mine.get();
        auto extracted =
            analysis::extract::extract_from_tree(*language_, mine.get(), text_, context);
        if (!extracted) {
            raise(extracted.error()); // the once-flag stays unset: the next caller retries
        }
        facts_ = std::move(extracted).value();
        // An extraction over a copied tree can still spot divergence from the
        // full snapshot. Ask the owner (if any) to discard the incremental
        // history so the next edit/save reparses from the text alone.
        notify_divergence(context.diverged);
    });
    return facts_;
}

const analysis::parse::LocalsIndex* DocView::locals(const std::stop_token& stop) const {
    std::call_once(locals_once_, [&] {
        if (!tree_) {
            return;
        }
        const auto queries = language_->queries();
        if (const auto* query = queries.scope_query()) {
            const auto mine = tree();
            analysis::parse::RunResult result;
            auto locals = analysis::parse::LocalsIndex::build(
                *query, ts_tree_root_node(mine.get()), text_,
                {.match_limit = language_->rules().match_limit, .stop = stop}, result);
            if (result.cancelled) {
                throw core::Cancelled("lsp::DocView::locals", "local scopes", "request again");
            }
            if (!result.exceeded_match_limit) {
                locals_ = std::move(locals);
            }
        }
    });
    return locals_ ? &*locals_ : nullptr;
}

std::string Documents::override_of(const std::optional<fs::path>& path) const {
    return path && overrides_ ? overrides_(*path) : std::string();
}

const Language* Documents::detect(const std::optional<fs::path>& path,
                                  const std::string& override_id, std::string_view language_id,
                                  std::string_view text) const {
    if (path) {
        try {
            if (const Language* found = indexer::detect_language(registry_, path->generic_string(),
                                                                 override_id, text)) {
                return found;
            }
        } catch (const core::ConfigError&) {
            return nullptr; // plain text, as it is to the index, which reports the bad override
        }
    }
    for (const auto& [client, ours] : client_ids) {
        if (language_id == client) {
            return registry_.find(ours);
        }
    }
    return language_id.empty() ? nullptr : registry_.find_by_name(language_id);
}

void Documents::watch_divergence(const ViewPtr& view, const std::shared_ptr<Live>& live) {
    // A published view must not keep its Live entry alive; a callback fired
    // after close must not touch a released tree.
    std::weak_ptr<Live> token = live;
    view->set_divergence_callback([token] {
        // InteractiveTree is lane-confined: LSP dispatch routes every handler
        // for this URI to one sticky worker, and facts() extraction runs there
        // too, so forcing the flag from this callback stays on that lane.
        // The weak token keeps a published view from extending the entry's
        // lifetime or touching a tree after close.
        if (std::shared_ptr<Live> owner = token.lock(); owner && owner->tree) {
            owner->tree->force_full_reparse();
        }
    });
}

ViewPtr Documents::relabel(Live& live, std::int64_t version, std::string_view text) {
    const ViewPtr& previous = live.view;
    const Language* language = detect(previous->path(), live.override_id, live.language_id, text);
    if (language == previous->language()) {
        return nullptr;
    }
    std::string copy(text); // `text` may be the tree's own
    live.tree = parse_open(language, copy);
    auto view = std::make_shared<const DocView>(
        previous->uri(), previous->path(), live.tree ? language : nullptr, version, std::move(copy),
        live.tree ? live.tree->copy_tree() : TreeHandle{}, registry_);
    watch_divergence(view, live.shared_from_this());
    const std::scoped_lock lock(mutex_);
    live.view = view;
    return view;
}

ViewPtr Documents::publish(Live& live, std::int64_t version) {
    const ViewPtr& previous = live.view;
    std::string text = live.tree ? std::string(live.tree->text()) : previous->text();
    auto view = std::make_shared<const DocView>(
        previous->uri(), previous->path(), previous->language(), version, std::move(text),
        live.tree ? live.tree->copy_tree() : TreeHandle{}, registry_);
    watch_divergence(view, live.shared_from_this());
    const std::scoped_lock lock(mutex_);
    live.view = view;
    return view;
}

Documents::Live& Documents::live(std::string_view uri) {
    const std::scoped_lock lock(mutex_);
    const auto found = live_.find(uri);
    if (found == live_.end()) {
        throw not_open(uri);
    }
    return *found->second;
}

ViewPtr Documents::open(std::string_view uri, std::string_view language_id, std::int64_t version,
                        std::string_view text) {
    std::optional<fs::path> path = uri_to_path(uri);
    if (path) {
        path = fs::weakly_canonical(*path);
    }
    const std::string override_id = override_of(path);
    const Language* language = detect(path, override_id, language_id, text);
    std::optional<InteractiveTree> tree = parse_open(language, text);
    TreeHandle copy = tree ? tree->copy_tree() : TreeHandle{};
    auto entry = std::make_shared<Live>();
    entry->view = std::make_shared<const DocView>(std::string(uri), std::move(path),
                                                  tree ? language : nullptr, version,
                                                  std::string(text), std::move(copy), registry_);
    watch_divergence(entry->view, entry);
    entry->tree = std::move(tree);
    entry->language_id = language_id;
    entry->override_id = override_id;
    ViewPtr view = entry->view;
    const std::scoped_lock lock(mutex_);
    live_.insert_or_assign(std::string(uri), std::move(entry));
    return view;
}

ViewPtr Documents::change(std::string_view uri, std::int64_t version,
                          std::span<const ByteEdit> edits) {
    Live& entry = live(uri);
    if (!entry.tree) {
        std::string text = entry.view->text();
        for (const ByteEdit& edit : edits) {
            text.replace(edit.begin, edit.end - edit.begin, edit.text);
        }
        if (ViewPtr relabeled = relabel(entry, version, text)) {
            return relabeled;
        }
        auto view =
            std::make_shared<const DocView>(entry.view->uri(), entry.view->path(), nullptr, version,
                                            std::move(text), TreeHandle{}, registry_);
        const std::scoped_lock lock(mutex_);
        entry.view = view;
        return view;
    }
    for (const ByteEdit& edit : edits) {
        auto reparsed = entry.tree->apply({edit.begin, edit.end, edit.text}, {});
        if (!reparsed) {
            raise(reparsed.error());
        }
    }
    if (ViewPtr relabeled = relabel(entry, version, entry.tree->text())) {
        return relabeled;
    }
    return publish(entry, version);
}

ViewPtr Documents::save(std::string_view uri) {
    Live& entry = live(uri);
    entry.override_id = override_of(entry.view->path());
    if (ViewPtr relabeled = relabel(entry, entry.view->version(), entry.view->text())) {
        return relabeled;
    }
    if (!entry.tree) {
        return find(uri);
    }
    auto reparsed = entry.tree->save({});
    if (!reparsed) {
        raise(reparsed.error());
    }
    return publish(entry, entry.view->version());
}

void Documents::close(std::string_view uri) {
    const std::scoped_lock lock(mutex_);
    const auto found = live_.find(uri);
    if (found == live_.end()) {
        throw not_open(uri);
    }
    live_.erase(found);
}

ViewPtr Documents::find(std::string_view uri) const {
    const std::scoped_lock lock(mutex_);
    const auto found = live_.find(uri);
    return found == live_.end() ? nullptr : found->second->view;
}

ViewPtr Documents::find_path(const fs::path& path) const {
    const std::scoped_lock lock(mutex_);
    for (const auto& [uri, entry] : live_) {
        if (entry->view->path() == path) {
            return entry->view;
        }
    }
    return nullptr;
}

std::vector<ViewPtr> Documents::all() const {
    const std::scoped_lock lock(mutex_);
    std::vector<ViewPtr> views;
    views.reserve(live_.size());
    for (const auto& [uri, entry] : live_) {
        views.push_back(entry->view);
    }
    return views;
}

ViewPtr Documents::view(std::string_view uri) const {
    if (ViewPtr open = find(uri)) {
        return open;
    }
    const fs::path path = uri_to_path(uri).value_or(fs::path{});
    std::ifstream in(path, std::ios::binary);
    if (path.empty() || !in) {
        throw core::ProtocolError(std::string(seam),
                                  std::string(uri) + " is neither open nor a readable file",
                                  "send textDocument/didOpen with the document's text");
    }
    std::ostringstream bytes;
    bytes << in.rdbuf();
    const std::string text = std::move(bytes).str();
    const fs::path canonical = fs::weakly_canonical(path);
    const Language* language = detect(canonical, override_of(canonical), {}, text);
    std::optional<InteractiveTree> tree = parse_open(language, text);
    return std::make_shared<const DocView>(std::string(uri), canonical, tree ? language : nullptr,
                                           0, text, tree ? tree->copy_tree() : TreeHandle{},
                                           registry_);
}

} // namespace ulsp::lsp::detail
