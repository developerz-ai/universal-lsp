#include "engine/session/workspace_languages.hpp"

#include "analysis/grammars.hpp"
#include "analysis/parse/plugin_languages.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/store.hpp"
#include "workspace/read_text.hpp"

#include <utility>

namespace ulsp::session {

std::shared_ptr<const analysis::parse::LanguageRegistry>
load_workspace_languages(const std::filesystem::path& root, const std::filesystem::path& store,
                         const analysis::parse::LanguageRegistry& base) {
    plugin::LoadOptions options;
    for (const analysis::Grammar& grammar : analysis::grammars()) {
        options.official_grammars.emplace_back(grammar.id);
    }
    std::vector<plugin::Plugin> installed = plugin::load_locked_plugins(root, store, options);
    if (installed.empty()) {
        return analysis::parse::borrowed(base);
    }
    return analysis::parse::with_plugins(base, std::move(installed), options.budget);
}

WorkspaceLanguages::WorkspaceLanguages(std::filesystem::path root, std::filesystem::path store,
                                       Base base)
    : root_(std::move(root)), lockfile_(root_ / plugin::lockfile_name), store_(std::move(store)),
      base_(std::move(base)) {}

void WorkspaceLanguages::load() {
    current_.reset();
    seen_ = identify(lockfile_);
    bytes_ = workspace::read_text_if_exists(lockfile_);
    if (official_ == nullptr) {
        official_ = &base_();
    }
    current_ = load_workspace_languages(root_, store_, *official_);
}

std::shared_ptr<const analysis::parse::LanguageRegistry> WorkspaceLanguages::current() {
    const std::scoped_lock lock(mutex_);
    if (current_ == nullptr) {
        load();
    }
    return current_;
}

bool WorkspaceLanguages::refresh() {
    const std::scoped_lock lock(mutex_);
    if (current_ == nullptr) {
        load();
        return true;
    }
    const auto now = identify(lockfile_);
    if (now == seen_) {
        return false; // the one stat a tick costs
    }
    if (workspace::read_text_if_exists(lockfile_) == bytes_) {
        seen_ = now; // touched, or written again with the same pins
        return false;
    }
    load();
    return true;
}

void WorkspaceLanguages::drop_queries() noexcept {
    const std::scoped_lock lock(mutex_);
    if (current_ == nullptr) {
        return;
    }
    for (const auto& language : current_->languages()) {
        if (official_->find(language->id()) != language.get()) {
            language->drop_queries();
        }
    }
}

} // namespace ulsp::session
