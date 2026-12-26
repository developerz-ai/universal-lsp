// The resolver's side of the project files read as data: which class reads one, and
// what a change of one re-resolves.
#include "analysis/resolve/resolver.hpp"
#include "workspace.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

/// The language whose lookup asks Autoload (ruby_autoload.cpp).
constexpr std::string_view kAutoloading = "ruby";

} // namespace

bool Resolver::is_config(std::string_view path) noexcept {
    return ProjectConfig::is_config(path) || CSharpProjects::is_config(path) ||
           CargoCrates::is_config(path) || GoModules::is_config(path);
}

core::Result<bool> Resolver::set_config(std::string_view path, std::string_view content) {
    auto set = restore_config(path, content);
    all_dirty_ = all_dirty_ || !set || set.value();
    return set;
}

void Resolver::remove_config(std::string_view path) {
    all_dirty_ = true;
    if (CSharpProjects::is_config(path)) {
        ws_->csharp.remove(path);
    } else if (CargoCrates::is_config(path)) {
        ws_->cargo.remove(path);
    } else if (GoModules::is_config(path)) {
        ws_->go.remove(path);
    } else {
        ws_->config.remove(path);
    }
}

core::Result<bool> Resolver::restore_config(std::string_view path, std::string_view content) {
    return CSharpProjects::is_config(path) ? ws_->csharp.set(path, content)
           : CargoCrates::is_config(path)  ? ws_->cargo.set(path, content)
           : GoModules::is_config(path)    ? ws_->go.set(path, content)
                                           : ws_->config.set(path, content);
}

void Resolver::read_autoload_settings(FileId file, const extract::FileFacts* facts) {
    auto& ws = *ws_;
    const auto change = ws.autoload.set(file, facts == nullptr ? Autoload::Settings{}
                                                               : Autoload::settings_of(*facts));
    autoload_moved_ = autoload_moved_ || change.roots;
    if (change.libraries.empty()) {
        return;
    }
    // A library more or less: what is of its module, and what has the module's name.
    FlatSet<FileId> dirty;
    for (FileId f = 0; f < file_end(); ++f) {
        if (!live(f) || ws.language(f) != kAutoloading) {
            continue;
        }
        const auto& defs = ws.records[f].surface().defs;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (defs.parent[d] != extract::kNone) {
                continue;
            }
            const auto whole = ws.records[f].surface().str(defs.qualified_name[d]);
            if (std::ranges::find(change.libraries,
                                  spelled_alike(whole.substr(0, whole.find(':')))) !=
                change.libraries.end()) {
                dirty.insert(f);
                ws.reverse.dependents_of_name(ws.records[f].def_name[d], dirty);
            }
        }
    }
    dirty_.insert(dirty_.end(), dirty.begin(), dirty.end());
}

void Resolver::check_autoload_marker(std::string_view path) {
    autoload_moved_ = autoload_moved_ || ws_->autoload.marks(path);
}

void Resolver::mark_autoloading_dirty() {
    const auto speech = ws_->languages.family(kAutoloading);
    for (FileId f = 0; f < file_end(); ++f) {
        if (live(f) && ws_->languages.family(ws_->language(f)) == speech) {
            dirty_.push_back(f);
        }
    }
}

} // namespace ulsp::analysis::resolve
