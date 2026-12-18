#include "analysis/resolve/resolver.hpp"
#include "records.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

void Resolver::resolve(const EdgeSink& sink, const std::function<void()>& imports_ready) {
    ws_->reexport_targets.clear();
    ws_->export_walks.clear();
    ws_->cpp_units.clear();
    ws_->cpp_functions.clear();
    if (all_dirty_) {
        all_dirty_ = false;
        for (FileId f = 0; f < file_end(); ++f) {
            dirty_.push_back(f);
        }
    }
    std::ranges::sort(dirty_);
    const auto dup = std::ranges::unique(dirty_);
    dirty_.erase(dup.begin(), dup.end());
    const auto files = std::move(dirty_);
    dirty_.clear();
    // Every file's imports first: a reference can be resolved through another
    // file's scope (a type a callee there declares, Tier 3 member paths), and
    // that lookup must not depend on which file happened to come first.
    std::vector<std::vector<std::string>> stems(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (live(files[i])) {
            stems[i] = resolve_imports(files[i]);
        }
    }
    if (imports_ready) {
        imports_ready();
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (live(files[i])) {
            resolve_file(files[i], std::move(stems[i]));
            sink(files[i], ws_->records[files[i]].edges);
        }
    }
}

} // namespace ulsp::analysis::resolve
