#include "lsp/documents.hpp"

#include "analysis/extract/skip_policy.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/error.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/crash/activity.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/lsp/uri.hpp"
#include "lsp/locals.hpp"
#include "workspace/read_text.hpp"

#include <array>
#include <exception>
#include <memory_resource>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

namespace fs = std::filesystem;
using analysis::parse::InteractiveTree;
using analysis::parse::kMaxFileTime;
using analysis::parse::Language;
using analysis::parse::TimeLimit;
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
    const crash::Doing doing(&crash::Activity::language, language->id());
    TimeLimit limit(kMaxFileTime);
    auto tree = InteractiveTree::open(language->ts_language(), std::string(text), {});
    if (!tree) {
        if (limit.over()) {
            return std::nullopt; // text only, as the indexer has it
        }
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
                 std::optional<std::int64_t> version, std::string text, TreeHandle tree,
                 Languages registry)
    : uri_(std::move(uri)), path_(std::move(path)), language_(language), version_(version),
      text_(std::move(text)), content_(core::hash128(text_)), tree_(std::move(tree)),
      registry_(std::move(registry)), locator_(text_) {
    if (registry_ == nullptr) {
        throw core::InvariantError(std::string(seam), "a document view without languages",
                                   "pass the registry the document was parsed with");
    }
}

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
        TimeLimit limit(kMaxFileTime);
        auto extracted =
            analysis::extract::extract_from_tree(*language_, mine.get(), text_, context);
        if (!extracted) {
            if (!stop.stop_requested() && limit.over()) {
                facts_.language = std::string(language_->id());
                facts_.unparsed = true; // for good: the next request need not wait too
                return;
            }
            raise(extracted.error()); // the once-flag stays unset: the next caller retries
        }
        facts_ = std::move(extracted).value();
    });
    return facts_;
}

const analysis::parse::LocalNames* DocView::names(const std::stop_token& stop) const {
    names_once_.call([&] {
        names_query_ = tree_ ? language_->names_query() : nullptr;
        if (names_query_ == nullptr) {
            return;
        }
        const TreeHandle mine = tree();
        analysis::parse::RunResult result;
        TimeLimit limit(kMaxFileTime);
        auto names = analysis::parse::LocalNames::build(
            *names_query_, ts_tree_root_node(mine.get()), text_,
            // tree-sitter's maximum: it runs once a version, and may not miss a use.
            {.match_limit = 0xFFFF, .stop = stop, .locals = nullptr}, result);
        if (result.cancelled) {
            if (!stop.stop_requested() && limit.over()) {
                return; // for good: the next request need not wait too
            }
            throw core::Cancelled("lsp::DocView::names", "local names", "request again");
        }
        if (!result.exceeded_match_limit) {
            names_ = std::move(names);
        }
    });
    return names_ ? &*names_ : nullptr;
}

const DeclaredNames& DocView::declared(const std::stop_token& stop) const {
    declared_once_.call(
        [&] { declared_ = std::make_shared<const DeclaredNames>(facts(stop), names(stop)); });
    return *declared_;
}

ViewPtr edited(const DocView& view, std::string text, const std::stop_token& stop) {
    auto tree = analysis::parse::parse({.language = view.language()->ts_language(),
                                        .bytes = text,
                                        .old_tree = nullptr,
                                        .included_ranges = {}},
                                       stop);
    if (!tree) {
        raise(tree.error());
    }
    return std::make_shared<const DocView>(view.uri(), view.path(), view.language(),
                                           view.client_version(), std::move(text),
                                           std::move(tree).value(), view.languages());
}

std::string Documents::override_of(const std::optional<fs::path>& path) const {
    return path && overrides_ ? overrides_(*path) : std::string();
}

const Language* Documents::detect(const analysis::parse::LanguageRegistry& registry,
                                  const std::optional<fs::path>& path,
                                  const std::string& override_id, std::string_view language_id,
                                  std::string_view text) {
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

ViewPtr Documents::relabel(Live& live, std::int64_t version, std::string_view text,
                           Languages registry) {
    const ViewPtr& previous = live.view;
    const Language* language =
        detect(*registry, previous->path(), live.override_id, live.language_id, text);
    if (language == previous->language()) {
        live.registry = std::move(registry); // the same language object: its tree stands
        return nullptr;
    }
    live.registry = std::move(registry);
    std::string copy(text); // `text` may be the tree's own
    live.tree = parse_open(language, copy);
    auto view = std::make_shared<const DocView>(
        previous->uri(), previous->path(), live.tree ? language : nullptr, version, std::move(copy),
        live.tree ? live.tree->copy_tree() : TreeHandle{}, live.registry);
    const std::scoped_lock lock(mutex_);
    live.view = view;
    return view;
}

ViewPtr Documents::publish(Live& live, std::int64_t version) {
    const ViewPtr& previous = live.view;
    std::string text = live.tree ? std::string(live.tree->text()) : previous->text();
    auto view = std::make_shared<const DocView>(
        previous->uri(), previous->path(), previous->language(), version, std::move(text),
        live.tree ? live.tree->copy_tree() : TreeHandle{}, live.registry);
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
    Languages registry = languages_(path);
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
    entry->registry = std::move(registry);
    ViewPtr view = entry->view;
    const std::scoped_lock lock(mutex_);
    ++turns_;
    drop(uri);
    if (view->path()) {
        by_path_[*view->path()].emplace(uri);
    }
    live_.emplace(uri, std::move(entry));
    if (const auto lost = lost_.find(uri); lost != lost_.end()) {
        lost_.erase(lost);
    }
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
        if (ViewPtr relabeled = relabel(entry, version, text, entry.registry)) {
            return relabeled;
        }
        auto view =
            std::make_shared<const DocView>(entry.view->uri(), entry.view->path(), nullptr, version,
                                            std::move(text), TreeHandle{}, entry.registry);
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
    if (ViewPtr relabeled = relabel(entry, version, entry.tree->text(), entry.registry)) {
        return relabeled;
    }
    return publish(entry, version);
}

ViewPtr Documents::save(std::string_view uri) {
    Live& entry = live(uri);
    entry.override_id = override_of(entry.view->path());
    // A full reparse: with the folder's languages as they are now.
    if (ViewPtr relabeled = relabel(entry, entry.view->version(), entry.view->text(),
                                    languages_(entry.view->path()))) {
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
    const auto lost = lost_.find(uri);
    if (!live_.contains(uri) && lost == lost_.end()) {
        throw not_open(uri);
    }
    if (lost != lost_.end()) {
        lost_.erase(lost);
    }
    ++turns_;
    drop(uri);
}

void Documents::drop(std::string_view uri) {
    const auto found = live_.find(uri);
    if (found == live_.end()) {
        return;
    }
    if (const auto& path = found->second->view->path()) {
        const auto its = by_path_.find(*path);
        its->second.erase(std::string(uri));
        if (its->second.empty()) {
            by_path_.erase(its);
        }
    }
    live_.erase(found);
}

void Documents::lose(std::string_view uri) {
    std::optional<fs::path> path;
    try {
        path = uri_to_path(uri);
        path = path ? std::optional(fs::weakly_canonical(*path)) : path;
    } catch (const std::exception&) {
        path.reset(); // no file has it, and no folder: that is why it could not be opened
    }
    const std::scoped_lock lock(mutex_);
    lost_.insert_or_assign(std::string(uri), std::move(path));
}

Documents::Lost Documents::lost() const {
    const std::scoped_lock lock(mutex_);
    return lost_;
}

rpc::RpcError out_of_step(std::string_view uri) {
    return {rpc::ErrorCode::content_modified, std::string(seam),
            "a change of " + std::string(uri) + " could not be applied, and its text is not known",
            "send the whole text: close it and open it again"};
}

ViewPtr Documents::last(std::string_view uri) const {
    const std::scoped_lock lock(mutex_);
    const auto found = live_.find(uri);
    return found == live_.end() ? nullptr : found->second->view;
}

ViewPtr Documents::find(std::string_view uri) const {
    const std::scoped_lock lock(mutex_);
    const auto found = live_.find(uri);
    return found == live_.end() || lost_.contains(uri) ? nullptr : found->second->view;
}

std::uint64_t Documents::turns() const {
    const std::scoped_lock lock(mutex_);
    return turns_;
}

ViewPtr Documents::find_path(const fs::path& path) const {
    const std::scoped_lock lock(mutex_);
    const auto its = by_path_.find(path);
    if (its != by_path_.end()) {
        for (const auto& uri : its->second) {
            if (!lost_.contains(uri)) {
                return live_.find(uri)->second->view;
            }
        }
    }
    return nullptr;
}

std::vector<ViewPtr> Documents::all() const {
    const std::scoped_lock lock(mutex_);
    std::vector<ViewPtr> views;
    views.reserve(live_.size());
    for (const auto& [uri, entry] : live_) {
        if (!lost_.contains(uri)) {
            views.push_back(entry->view);
        }
    }
    return views;
}

ViewPtr Documents::view(std::string_view uri) const {
    {
        // Both at once: a whole text that comes between two looks is in neither, and the file on
        // the disk is none of the two.
        const std::scoped_lock lock(mutex_);
        if (lost_.contains(uri)) {
            throw out_of_step(uri);
        }
        if (const auto open = live_.find(uri); open != live_.end()) {
            return open->second->view;
        }
    }
    const fs::path path = uri_to_path(uri).value_or(fs::path{});
    const auto refuse = [&](const std::string& why) {
        return core::ProtocolError(std::string(seam), std::string(uri) + why,
                                   "send textDocument/didOpen with the document's text");
    };
    if (workspace::over_index_limit(path)) {
        throw refuse(" is not open, and over the limit of " +
                     std::to_string(workspace::max_index_bytes) + " bytes for a file");
    }
    // Which waits for no pipe, takes no more of one that grows meanwhile, and maps none: one that
    // is cut short while it is read is as long as it is by then.
    const auto file =
        core::MappedFile::open(path, std::pmr::new_delete_resource(), workspace::max_index_bytes);
    if (!file) {
        throw refuse(" is neither open nor a readable file");
    }
    const std::string text(file.value().view());
    const fs::path canonical = fs::weakly_canonical(path);
    Languages registry = languages_(canonical);
    const Language* language = detect(*registry, canonical, override_of(canonical), {}, text);
    std::optional<InteractiveTree> tree = parse_open(language, text);
    return std::make_shared<const DocView>(
        std::string(uri), canonical, tree ? language : nullptr, std::nullopt, text,
        tree ? tree->copy_tree() : TreeHandle{}, std::move(registry));
}

} // namespace ulsp::lsp::detail
