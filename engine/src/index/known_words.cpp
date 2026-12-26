#include "index/known_words.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/workspace/file_table.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace ulsp::indexer {

namespace {

/// Past so many names nearly every file has to be opened: of each word that it does not have its
/// code words say "maybe" once in fifty times. Asking them of 10,000 names for each of 10,000
/// files takes longer than reading those.
constexpr std::size_t most_names = 256;

} // namespace

KnownWords::KnownWords(const IndexSnapshot& snap, const NameScan& scan,
                       std::vector<std::string_view> names)
    : snap_(snap), names_(std::move(names)) {
    // An editor's buffer is what the file holds, whatever the disk says.
    if (!scan.indexed_words || scan.buffer || names_.size() > most_names ||
        snap.status().signatures == nullptr) {
        return;
    }
    if (auto root = workspace::detail::RootHandle::open(scan.root)) {
        root_.emplace(std::move(root.value()));
        looked_.resize(snap.files().size());
    }
}

bool KnownWords::may_have_one(std::uint32_t file) {
    if (!root_) {
        return true;
    }
    auto& known = looked_[file];
    if (!known) {
        known = look(*root_, file);
    }
    return *known;
}

bool KnownWords::look(const workspace::detail::RootHandle& root, std::uint32_t file) const {
    const auto& record = *snap_.files()[file];
    const auto words = record.extracted->beside().words;
    if (std::ranges::any_of(names_, [&](std::string_view name) {
            return analysis::extract::may_have(words, name);
        })) {
        return true;
    }
    const auto indexed = (*snap_.status().signatures)[file];
    if (indexed == 0) {
        return true;
    }
    const auto found = workspace::detail::stat_in(root, record.path);
    if (!found) {
        return true; // one that cannot be looked at is the reader's to find out about
    }
    const auto& there = found.value();
    return !there || workspace::signature_of(there->stat) != indexed;
}

} // namespace ulsp::indexer
