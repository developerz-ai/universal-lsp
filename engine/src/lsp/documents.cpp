#include "lsp/documents.hpp"

#include "analysis/extract/skip_policy.hpp"
#include "engine/core/error.hpp"
#include "engine/crash/activity.hpp"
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
using analysis::parse::LanguageRegistry;
using analysis::parse::TreeHandle;

using RegistryPtr = std::shared_ptr<const LanguageRegistry>;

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

/// The process registry as an owning handle. `builtin()` is itself a static,
/// so a no-op deleter keeps it alive for as long as any view needs it.
RegistryPtr builtin() {
    static const RegistryPtr registry(&LanguageRegistry::builtin(), [](const LanguageRegistry*) {});
    return registry;
}

std::optional<InteractiveTree> parse_open(const Language* language, std::string_view text) {
    if (language == nullptr ||
        analysis::extract::classify(text) != analysis::extract::SkipReason::none) {
        return std::nullopt; // too large, minified or binary: text only, like the indexer
    }
    const crash::Doing doing(&crash::Activity::language, language->id());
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
        throw core::InvariantError(error.seam(), error.problem(), error.fix(), error.where());
    case core::ErrorCode::config:
        throw core::ConfigError(error.seam(), error.problem(), error.fix(), error.where());
    case core::ErrorCode::protocol:
        throw core::ProtocolError(error.seam(), error.problem(), error.fix(), error.where());
    case core::ErrorCode::io:
        throw core::IoError(error.seam(), error.problem(), error.fix(), error.where());
    case core::ErrorCode::plugin:
        throw core::PluginError(error.seam(), error.problem(), error.fix(), error.where());
    case core::ErrorCode::budget_exceeded:
        throw core::BudgetExceeded(error.seam(), error.problem(), error.fix(), error.where());
    case core::ErrorCode::cancelled:
        throw core::Cancelled(error.seam(), error.problem(), error.fix(), error.where());
    case core::ErrorCode::integrity:
        throw core::IntegrityError(error.seam(), error.problem(), error.fix(), error.where());
    }
    throw error;
}

DocView::DocView(std::string uri, std::optional<fs::path> path, const Language* language,
                 std::int64_t version, std::string text, TreeHandle tree, RegistryPtr registry)
    : uri_(std::move(uri)), path_(std::move(path)), language_(language), version_(version),
      text_(std::move(text)), tree_(std::move(tree)), registry_(std::move(registry)),
      locator_(text_) {}

TreeHandle DocView::tree() const {
    return tree_ ? TreeHandle{ts_tree_copy(tree_.get())} : TreeHandle{};
}

const analysis::extract::FileFacts& DocView::facts(const std::stop_token& stop) const {
    facts_once_.call([&] {
        if (!tree_) {
            facts_.language = language_ != nullptr ? std::string(language_->id()) : "";
            facts_.unparsed = true;
            return;
        }
        const TreeHandle mine = tree();
        analysis::extract::ExtractContext context;
        context.registry = registry_.get();
        context.stop = stop;
        auto extracted =
            analysis::extract::extract_from_tree(*language_, mine.get(), text_, context);
        if (!extracted) {
            raise(extracted.error()); // the once-flag stays unset: the next caller retries
        }
        facts_ = std::move(extracted).value();
    });
    return facts_;
}

const analysis::parse::LocalsIndex* DocView::locals(const std::stop_token& stop) const {
    locals_once_.call([&] {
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

const LanguageRegistry& Documents::builtin_registry() noexcept {
    return LanguageRegistry::builtin();
}

RegistryPtr Documents::registry_for(const std::optional<fs::path>& path) const {
    if (path && registry_) {
        if (RegistryPtr owned = registry_(*path)) {
            return owned;
        }
    }
    return builtin();
}

const Language* Documents::detect(const LanguageRegistry& registry,
                                  const std::optional<fs::path>& path,
                                  const std::string& override_id, std::string_view language_id,
                                  std::string_view text) const {
    if (path) {
        try {
            if (const Language* found =
                    indexer::detect_language(registry, path->generic_string(), override_id, text)) {
                return found;
            }
        } catch (const core::ConfigError&) {
            return nullptr; // plain text, as it is to the index, which reports the bad override
        }
    }
    for (const auto& [client, ours] : client_ids) {
        if (language_id == client) {
            return registry.find(ours);
        }
    }
    return language_id.empty() ? nullptr : registry.find_by_name(language_id);
}

ViewPtr Documents::relabel(Live& live, std::int64_t version, std::string_view text) {
    const ViewPtr& previous = live.view;
    const RegistryPtr registry = registry_for(previous->path());
    const Language* language =
        detect(*registry, previous->path(), live.override_id, live.language_id, text);
    if (language == previous->language()) {
        return nullptr;
    }
    std::string copy(text); // `text` may be the tree's own
    live.tree = parse_open(language, copy);
    auto view = std::make_shared<const DocView>(
        previous->uri(), previous->path(), live.tree ? language : nullptr, version, std::move(copy),
        live.tree ? live.tree->copy_tree() : TreeHandle{}, registry);
    const std::scoped_lock lock(mutex_);
    live.view = view;
    return view;
}

ViewPtr Documents::publish(Live& live, std::int64_t version) {
    const ViewPtr& previous = live.view;
    std::string text = live.tree ? std::string(live.tree->text()) : previous->text();
    auto view = std::make_shared<const DocView>(
        previous->uri(), previous->path(), previous->language(), version, std::move(text),
        live.tree ? live.tree->copy_tree() : TreeHandle{}, previous->shared_registry());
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
    const RegistryPtr registry = registry_for(path);
    const Language* language = detect(*registry, path, override_id, language_id, text);
    std::optional<InteractiveTree> tree = parse_open(language, text);
    TreeHandle copy = tree ? tree->copy_tree() : TreeHandle{};
    auto entry = std::make_unique<Live>();
    entry->view = std::make_shared<const DocView>(std::string(uri), std::move(path),
                                                  tree ? language : nullptr, version,
                                                  std::string(text), std::move(copy), registry);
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
        auto view = std::make_shared<const DocView>(entry.view->uri(), entry.view->path(), nullptr,
                                                    version, std::move(text), TreeHandle{},
                                                    entry.view->shared_registry());
        const std::scoped_lock lock(mutex_);
        entry.view = view;
        return view;
    }
    const crash::Doing doing(&crash::Activity::language, entry.view->language()->id());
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
    const RegistryPtr registry = registry_for(canonical);
    const Language* language = detect(*registry, canonical, override_of(canonical), {}, text);
    std::optional<InteractiveTree> tree = parse_open(language, text);
    return std::make_shared<const DocView>(std::string(uri), canonical, tree ? language : nullptr,
                                           0, text, tree ? tree->copy_tree() : TreeHandle{},
                                           registry);
}

} // namespace ulsp::lsp::detail
