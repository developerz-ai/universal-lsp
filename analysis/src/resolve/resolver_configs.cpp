// The resolver's side of the project files read as data: which class reads one, and
// what a change of one re-resolves.
#include "analysis/resolve/resolver.hpp"
#include "workspace.hpp"

namespace ulsp::analysis::resolve {

bool Resolver::is_config(std::string_view path) noexcept {
    return ProjectConfig::is_config(path) || CSharpProjects::is_config(path) ||
           CargoCrates::is_config(path);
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
    } else {
        ws_->config.remove(path);
    }
}

core::Result<bool> Resolver::restore_config(std::string_view path, std::string_view content) {
    return CSharpProjects::is_config(path) ? ws_->csharp.set(path, content)
           : CargoCrates::is_config(path)  ? ws_->cargo.set(path, content)
                                           : ws_->config.set(path, content);
}

} // namespace ulsp::analysis::resolve
