#include "engine/session/workspace_languages.hpp"

#include "analysis/grammars.hpp"
#include "analysis/parse/plugin_languages.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/store.hpp"
#include "workspace/read_text.hpp"

#include <utility>

namespace ulsp::session {

namespace {

/// `base` and the plugins `lock_text`, the bytes of `lockfile`, pins: parsed
/// from exactly those bytes, never from a second read of the disk.
std::shared_ptr<const analysis::parse::LanguageRegistry>
languages_from(const std::filesystem::path& lockfile, const std::optional<std::string>& lock_text,
               const std::filesystem::path& store, const analysis::parse::LanguageRegistry& base) {
    if (!lock_text.has_value()) {
        return analysis::parse::borrowed(base);
    }
    plugin::LoadOptions options;
    for (const analysis::Grammar& grammar : analysis::grammars()) {
        options.official_grammars.emplace_back(grammar.id);
    }
    const std::string source = lockfile.generic_string();
    std::vector<plugin::Plugin> installed;
    for (const plugin::LockedPlugin& pin : plugin::parse_lockfile(*lock_text, source).plugins) {
        installed.push_back(plugin::load_stored_plugin(store, pin, options, source));
    }
    if (installed.empty()) {
        return analysis::parse::borrowed(base);
    }
    return analysis::parse::with_plugins(base, std::move(installed), options.budget);
}

} // namespace

std::shared_ptr<const analysis::parse::LanguageRegistry>
load_workspace_languages(const std::filesystem::path& root, const std::filesystem::path& store,
                         const analysis::parse::LanguageRegistry& base) {
    const std::filesystem::path lockfile = root / plugin::lockfile_name;
    return languages_from(lockfile, workspace::read_own_config(root, plugin::lockfile_name), store,
                          base);
}

WorkspaceLanguages::WorkspaceLanguages(const std::filesystem::path& root,
                                       std::filesystem::path store, Base base)
    : lockfile_(root / plugin::lockfile_name), store_(std::move(store)), base_(std::move(base)) {}

std::shared_ptr<const analysis::parse::LanguageRegistry> WorkspaceLanguages::current() {
    const std::scoped_lock lock(mutex_);
    // Identity first, then the bytes: a write after the stat moves the identity
    // again, and the next call reads it.
    const auto now = core::identify(lockfile_);
    if (current_ != nullptr && now == seen_) {
        return current_; // the one stat a call costs
    }
    std::optional<std::string> bytes =
        workspace::read_own_config(lockfile_.parent_path(), lockfile_.filename());
    if (current_ != nullptr && bytes == bytes_) {
        seen_ = now; // touched, or written again with the same pins
        return current_;
    }
    current_.reset(); // never an answer from languages the lockfile no longer names
    if (official_ == nullptr) {
        official_ = &base_();
    }
    current_ = languages_from(lockfile_, bytes, store_, *official_);
    seen_ = now;
    bytes_ = std::move(bytes);
    return current_;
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
