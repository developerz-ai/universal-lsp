#include "reverse_names.hpp"

#include <algorithm>
#include <iterator>

namespace ulsp::analysis::resolve {
namespace {

void insert(ShortList<FileId>& files, FileId file) {
    const auto rows = files.rows();
    const auto at = std::ranges::lower_bound(rows, file);
    if (at == rows.end() || *at != file) {
        files.insert(static_cast<std::size_t>(at - rows.begin()), file);
    }
}

/// Removes `file` from `map[key]`, and the key once nobody is left.
template <class Map, class Key>
void erase(Map& map, const Key& key, FileId file) {
    if (const auto it = map.find(key); it != map.end()) {
        const auto rows = it->second.rows();
        const auto at = std::ranges::lower_bound(rows, file);
        if (at != rows.end() && *at == file) {
            it->second.erase(static_cast<std::size_t>(at - rows.begin()));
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
    std::vector<Sid> added;
    std::ranges::set_difference(after, before, std::back_inserter(added));
    for (const auto name : added) {
        insert(names_[name], file);
    }
}

void ReverseNames::update_stems(FileId file, std::span<const std::string> before,
                                std::span<const std::string> after) {
    // Only what changed touches the postings: a stem every file imports has a
    // posting as long as the workspace, and re-resolving them all must not
    // shift it once per file.
    std::vector<std::string_view> was(before.begin(), before.end());
    std::vector<std::string_view> now(after.begin(), after.end());
    for (auto* stems : {&was, &now}) { // a file may import one stem twice: a set, not a multiset
        std::ranges::sort(*stems);
        const auto dup = std::ranges::unique(*stems);
        stems->erase(dup.begin(), dup.end());
    }
    std::vector<std::string_view> gone;
    std::vector<std::string_view> added;
    std::ranges::set_difference(was, now, std::back_inserter(gone));
    std::ranges::set_difference(now, was, std::back_inserter(added));
    for (const auto stem : gone) {
        erase(stems_, stem, file);
    }
    for (const auto stem : added) {
        if (const auto it = stems_.find(stem); it != stems_.end()) {
            insert(it->second, file);
        } else {
            insert(stems_[std::string(stem)], file);
        }
    }
}

void ReverseNames::dependents_of_name(Sid name, FlatSet<FileId>& out) const {
    if (const auto it = names_.find(name); it != names_.end()) {
        const auto files = it->second.rows();
        out.insert(files.begin(), files.end());
    }
}

void ReverseNames::dependents_of_stem(std::string_view stem, FlatSet<FileId>& out) const {
    if (const auto it = stems_.find(stem); it != stems_.end()) {
        const auto files = it->second.rows();
        out.insert(files.begin(), files.end());
    }
}

} // namespace ulsp::analysis::resolve
