#include "reverse_names.hpp"

#include <algorithm>
#include <iterator>

namespace ulsp::analysis::resolve {
namespace {

void insert(std::vector<FileId>& files, FileId file) {
    const auto at = std::ranges::lower_bound(files, file);
    if (at == files.end() || *at != file) {
        files.insert(at, file);
    }
}

/// Removes `file` from `map[key]`, and the key once nobody is left.
template <class Map, class Key>
void erase(Map& map, const Key& key, FileId file) {
    if (const auto it = map.find(key); it != map.end()) {
        const auto at = std::ranges::lower_bound(it->second, file);
        if (at != it->second.end() && *at == file) {
            it->second.erase(at);
        }
        if (it->second.empty()) {
            map.erase(it);
        }
    }
}

} // namespace

void ReverseNames::update(FileId file, std::span<const Sid> before, std::span<const Sid> after) {
    std::vector<Sid> gone;
    std::ranges::set_difference(before, after, std::back_inserter(gone));
    for (const auto name : gone) {
        erase(names_, name, file);
    }
    for (const auto name : after) {
        insert(names_[name], file);
    }
}

void ReverseNames::update_stems(FileId file, std::span<const std::string> before,
                                std::span<const std::string> after) {
    for (const auto& stem : before) {
        erase(stems_, stem, file);
    }
    for (const auto& stem : after) {
        insert(stems_[stem], file);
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
