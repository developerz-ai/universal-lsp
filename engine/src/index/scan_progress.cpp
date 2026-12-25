#include "engine/index/scan_progress.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::indexer {

std::optional<NameUses> ScanProgress::of(const Question& question, std::uint32_t file,
                                         std::string_view text) const {
    const std::scoped_lock lock(mutex_);
    if (!(question == last_)) {
        return std::nullopt;
    }
    const auto it = files_.find(file);
    return it != files_.end() && it->second.text == core::hash128(text)
               ? std::optional(it->second.found)
               : std::nullopt;
}

void ScanProgress::add(const Question& question, std::uint32_t file, std::string_view text,
                       NameUses found) {
    const auto hash = core::hash128(text);
    const std::scoped_lock lock(mutex_);
    if (!(question == last_)) {
        last_ = question;
        files_.clear();
    }
    files_.insert_or_assign(file, Judged{hash, std::move(found)});
}

std::size_t ScanProgress::files() const {
    const std::scoped_lock lock(mutex_);
    return files_.size();
}

namespace {

/// The lists a file adds to.
constexpr std::array kLists{&NameUses::unexplained, &NameUses::along, &NameUses::again,
                            &NameUses::quoted};

} // namespace

ResumedScan::ResumedScan(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                         const NameScan& scan)
    : progress_(nodes.size() == 1 && !scan.settled && !scan.only &&
                        scan.most_parsed == NameScan{}.most_parsed
                    ? scan.progress
                    : nullptr) {
    static_assert(kLists.size() == std::tuple_size_v<decltype(had_)>);
    if (progress_ != nullptr) {
        question_ = {scan.root,  snap.status().epoch, nodes.front(),
                     scan.limit, scan.again,          scan.imports_told};
    }
}

bool ResumedScan::knows(std::uint32_t file, std::string_view text, NameUses& out) const {
    auto known = progress_ == nullptr ? std::nullopt : progress_->of(question_, file, text);
    if (!known) {
        return false;
    }
    for (const auto list : kLists) {
        std::ranges::move((*known).*list, std::back_inserter(out.*list));
    }
    return true;
}

void ResumedScan::enter(const NameUses& out) {
    std::ranges::transform(kLists, had_.begin(), [&](auto list) { return (out.*list).size(); });
}

void ResumedScan::leave(std::uint32_t file, std::string_view text, const NameUses& out) const {
    if (progress_ == nullptr) {
        return;
    }
    NameUses found;
    for (std::size_t i = 0; i < kLists.size(); ++i) {
        const auto& all = out.*kLists[i];
        (found.*kLists[i]).assign(all.begin() + static_cast<std::ptrdiff_t>(had_[i]), all.end());
    }
    progress_->add(question_, file, text, std::move(found));
}

} // namespace ulsp::indexer
