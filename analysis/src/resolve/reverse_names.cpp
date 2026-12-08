#include "reverse_names.hpp"

namespace ulsp::analysis::resolve {

void ReverseNames::update(FileId file, const FlatSet<Sid>& before, const FlatSet<Sid>& after) {
    for (const auto name : before) {
        if (after.contains(name)) {
            continue;
        }
        if (const auto it = names_.find(name); it != names_.end()) {
            it->second.erase(file);
            if (it->second.empty()) {
                names_.erase(it);
            }
        }
    }
    for (const auto name : after) {
        names_[name].insert(file);
    }
}

void ReverseNames::update_stems(FileId file, std::span<const std::string> before,
                                std::span<const std::string> after) {
    for (const auto& stem : before) {
        if (const auto it = stems_.find(stem); it != stems_.end()) {
            it->second.erase(file);
            if (it->second.empty()) {
                stems_.erase(it);
            }
        }
    }
    for (const auto& stem : after) {
        stems_[stem].insert(file);
    }
}

void ReverseNames::dependents_of_name(Sid name, FlatSet<FileId>& out) const {
    if (const auto it = names_.find(name); it != names_.end()) {
        out.insert(it->second.begin(), it->second.end());
    }
}

void ReverseNames::dependents_of_stem(std::string_view stem, FlatSet<FileId>& out) const {
    if (const auto it = stems_.find(stem); it != stems_.end()) {
        out.insert(it->second.begin(), it->second.end());
    }
}

} // namespace ulsp::analysis::resolve
