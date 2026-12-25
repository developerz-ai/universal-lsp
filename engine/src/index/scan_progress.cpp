#include "engine/index/scan_progress.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::indexer {

std::optional<ScanProgress::Added> ScanProgress::of(const Question& question, std::uint32_t file,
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
                       Added found) {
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
                            &NameUses::taken, &NameUses::quoted};

/// Whether the question is asked until it is answered: that of one symbol, and a rename's of a
/// family. A change of a thousand is asked about once, and would take the place of such a one.
bool asked_again(std::span<const std::uint32_t> nodes, const NameScan& scan) {
    return nodes.size() == 1 || (!nodes.empty() && scan.again);
}

} // namespace

ResumedScan::ResumedScan(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                         const NameScan& scan)
    : progress_(asked_again(nodes, scan) && !scan.settled && !scan.only &&
                        scan.most_parsed == NameScan{}.most_parsed
                    ? scan.progress
                    : nullptr) {
    static_assert(kLists.size() == std::tuple_size_v<decltype(had_)::value_type>);
    if (progress_ != nullptr) {
        question_ = {scan.root,  snap.status().epoch, {nodes.begin(), nodes.end()},
                     scan.limit, scan.again,          scan.imports_told};
    }
}

bool ResumedScan::knows(std::uint32_t file, std::string_view text,
                        std::vector<NameUses>& out) const {
    auto known = progress_ == nullptr ? std::nullopt : progress_->of(question_, file, text);
    if (!known) {
        return false;
    }
    for (auto& [n, found] : *known) {
        for (const auto list : kLists) {
            std::ranges::move(found.*list, std::back_inserter(out[n].*list));
        }
    }
    return true;
}

void ResumedScan::enter(const std::vector<NameUses>& out) {
    had_.resize(out.size());
    for (std::size_t n = 0; n < out.size(); ++n) {
        std::ranges::transform(kLists, had_[n].begin(),
                               [&](auto list) { return (out[n].*list).size(); });
    }
}

void ResumedScan::leave(std::uint32_t file, std::string_view text,
                        const std::vector<NameUses>& out) const {
    if (progress_ == nullptr) {
        return;
    }
    ScanProgress::Added found;
    for (std::size_t n = 0; n < out.size(); ++n) {
        NameUses added;
        bool any = false;
        for (std::size_t i = 0; i < kLists.size(); ++i) {
            const auto& all = out[n].*kLists[i];
            (added.*kLists[i])
                .assign(all.begin() + static_cast<std::ptrdiff_t>(had_[n][i]), all.end());
            any = any || all.size() != had_[n][i];
        }
        if (any) {
            found.emplace_back(n, std::move(added));
        }
    }
    progress_->add(question_, file, text, std::move(found));
}

} // namespace ulsp::indexer
