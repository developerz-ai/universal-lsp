#include "reverse_names.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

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

/// The list of what a cache saved of `key`. A file in it twice would outlive its removal.
ShortList<FileId> listed(const std::vector<FileId>& files, std::string_view key) {
    ShortList<FileId> out;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (i != 0 && files[i - 1] >= files[i]) {
            throw core::InvariantError("resolve::ReverseNames",
                                       "file " + std::to_string(files[i]) + " after " +
                                           std::to_string(files[i - 1]) + " of those saved for '" +
                                           std::string(key) + "'",
                                       "give each file once, ascending (resolve::Saved)");
        }
        out.push_back(files[i]);
    }
    return out;
}

} // namespace

void ReverseNames::bring_name(Sid name) {
    if (saved_ == nullptr || !brought_names_.insert(name).second) {
        return;
    }
    std::vector<FileId> files;
    saved_->add_consulting(strings_.str(name), files);
    if (!files.empty()) {
        names_[name] = listed(files, strings_.str(name));
    }
}

void ReverseNames::bring_stem(std::string_view stem) {
    if (saved_ == nullptr || brought_stems_.contains(stem)) {
        return;
    }
    brought_stems_.emplace(stem);
    std::vector<FileId> files;
    saved_->add_waiting(stem, files);
    if (!files.empty()) {
        stems_[std::string(stem)] = listed(files, stem);
    }
}

void ReverseNames::update(FileId file, std::span<const Sid> before, std::span<const Sid> after) {
    std::vector<Sid> gone;
    std::ranges::set_difference(before, after, std::back_inserter(gone));
    for (const auto name : gone) {
        bring_name(name);
        erase(names_, name, file);
    }
    std::vector<Sid> added;
    std::ranges::set_difference(after, before, std::back_inserter(added));
    for (const auto name : added) {
        bring_name(name);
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
        bring_stem(stem);
        erase(stems_, stem, file);
    }
    for (const auto stem : added) {
        bring_stem(stem);
        if (const auto it = stems_.find(stem); it != stems_.end()) {
            insert(it->second, file);
        } else {
            insert(stems_[std::string(stem)], file);
        }
    }
}

void ReverseNames::dependents_of_name(Sid name, FlatSet<FileId>& out) {
    bring_name(name);
    if (const auto it = names_.find(name); it != names_.end()) {
        const auto files = it->second.rows();
        out.insert(files.begin(), files.end());
    }
}

void ReverseNames::dependents_of_stem(std::string_view stem, FlatSet<FileId>& out) {
    bring_stem(stem);
    if (const auto it = stems_.find(stem); it != stems_.end()) {
        const auto files = it->second.rows();
        out.insert(files.begin(), files.end());
    }
}

} // namespace ulsp::analysis::resolve
