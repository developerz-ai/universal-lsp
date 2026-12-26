#include "engine/index/scan_progress.hpp"

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace ulsp::indexer {

std::optional<ScanProgress::Judged> ScanProgress::of(const Question& question,
                                                     const Reading& reading, std::string_view text,
                                                     std::uint64_t done) const {
    const std::scoped_lock lock(mutex_);
    if (!(question == last_)) {
        return std::nullopt;
    }
    const auto it = files_.find(reading);
    return it != files_.end() && it->second.done == done && it->second.text == core::hash128(text)
               ? std::optional(it->second.judged)
               : std::nullopt;
}

void ScanProgress::add(const Question& question, const Reading& reading, std::string_view text,
                       std::uint64_t done, Judged judged) {
    const auto hash = core::hash128(text);
    const std::scoped_lock lock(mutex_);
    if (!(question == last_)) {
        last_ = question;
        files_.clear();
    }
    files_.insert_or_assign(reading, Kept{hash, done, std::move(judged)});
}

std::size_t ScanProgress::files() const {
    const std::scoped_lock lock(mutex_);
    return files_.size();
}

namespace {

template <class T>
std::string_view bytes_of(std::span<const T> values) {
    return {reinterpret_cast<const char*>(values.data()), values.size_bytes()};
}

} // namespace

ResumedScan::ResumedScan(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                         const NameScan& scan)
    : progress_(!scan.settled && !scan.only && scan.most_parsed == NameScan{}.most_parsed
                    ? scan.progress
                    : nullptr),
      question_{.root = scan.root,
                .epoch = snap.status().epoch,
                .nodes = core::hash128(bytes_of(nodes)),
                .limit = scan.limit,
                .again = scan.again,
                .imports_told = scan.imports_told,
                .strings_count = scan.strings_count} {}

void ResumedScan::begin(std::string_view group) {
    group_ = core::hash64(group);
}

bool ResumedScan::counts(const FoundUse& use) const {
    return use.list == &NameUses::unexplained ||
           (question_.strings_count && use.list == &NameUses::quoted);
}

std::optional<std::vector<FoundUse>>
ResumedScan::enter(std::uint32_t file, std::string_view text,
                   const std::function<std::size_t(std::size_t)>& so_far) {
    entered_ = done_;
    judged_ = {};
    auto known =
        progress_ == nullptr ? std::nullopt : progress_->of(question_, {file, group_}, text, done_);
    if (!known) {
        return std::nullopt;
    }
    if (!known->ended.empty()) {
        // An earlier file may have had more then than it has now: a symbol that does not reach the
        // limit here again has places after it that nobody judged.
        std::unordered_map<std::size_t, std::size_t> here;
        for (const FoundUse& use : known->found) {
            here[use.symbol] += counts(use) ? 1U : 0U;
        }
        if (std::ranges::any_of(known->ended, [&](std::size_t symbol) {
                return so_far(symbol) + here[symbol] < question_.limit;
            })) {
            return std::nullopt;
        }
    }
    return std::move(known->found);
}

void ResumedScan::found(FoundUse use) {
    if (progress_ != nullptr) {
        judged_.found.push_back(std::move(use));
    }
}

void ResumedScan::done_with(std::size_t symbol) {
    done_ ^= core::hash64(bytes_of(std::span<const std::size_t>(&symbol, 1)));
    judged_.ended.push_back(symbol);
}

void ResumedScan::leave(std::uint32_t file, std::string_view text) {
    if (progress_ != nullptr) {
        progress_->add(question_, {file, group_}, text, entered_, std::move(judged_));
    }
}

} // namespace ulsp::indexer
