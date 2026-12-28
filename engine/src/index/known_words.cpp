#include "index/known_words.hpp"

#include "analysis/extract/code_words.hpp"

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
    : snap_(snap), root_(scan.root), names_(std::move(names)) {
    // An editor's buffer is what the file holds, whatever the disk says.
    if (!scan.indexed_words || scan.buffer || names_.size() > most_names ||
        snap.status().signatures == nullptr) {
        return;
    }
    looks_ = scan.looks != nullptr ? scan.looks : &own_;
    known_.resize(snap.files().size());
}

bool KnownWords::may_have_one(std::uint32_t file) {
    if (looks_ == nullptr) {
        return true;
    }
    auto& known = known_[file];
    if (!known) {
        known = look(file);
    }
    return *known;
}

bool KnownWords::look(std::uint32_t file) const {
    const auto words = snap_.files()[file]->extracted->beside().words;
    return std::ranges::any_of(
               names_,
               [&](std::string_view name) { return analysis::extract::may_have(words, name); }) ||
           !looks_->as_indexed(snap_, root_, file);
}

} // namespace ulsp::indexer
