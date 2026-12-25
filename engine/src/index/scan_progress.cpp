#include "engine/index/scan_progress.hpp"

#include <utility>

namespace ulsp::indexer {

std::optional<std::vector<FoundUse>> ScanProgress::of(const Question& question,
                                                      const Reading& reading, std::string_view text,
                                                      std::uint64_t done) const {
    const std::scoped_lock lock(mutex_);
    if (!(question == last_)) {
        return std::nullopt;
    }
    const auto it = files_.find(reading);
    return it != files_.end() && it->second.done == done && it->second.text == core::hash128(text)
               ? std::optional(it->second.found)
               : std::nullopt;
}

void ScanProgress::add(const Question& question, const Reading& reading, std::string_view text,
                       std::uint64_t done, std::vector<FoundUse> found) {
    const auto hash = core::hash128(text);
    const std::scoped_lock lock(mutex_);
    if (!(question == last_)) {
        last_ = question;
        files_.clear();
    }
    files_.insert_or_assign(reading, Judged{hash, done, std::move(found)});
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
                    : nullptr) {
    if (progress_ != nullptr) {
        question_ = {
            .root = scan.root,
            .epoch = snap.status().epoch,
            .nodes = core::hash128(bytes_of(nodes)),
            .limit = scan.limit,
            .again = scan.again,
            .imports_told = scan.imports_told,
            .strings_count = scan.strings_count,
        };
    }
}

void ResumedScan::begin(std::string_view group) {
    group_ = core::hash64(group);
}

std::optional<std::vector<FoundUse>> ResumedScan::enter(std::uint32_t file, std::string_view text) {
    entered_ = done_;
    found_.clear();
    return progress_ == nullptr ? std::nullopt
                                : progress_->of(question_, {file, group_}, text, done_);
}

void ResumedScan::found(FoundUse use) {
    if (progress_ != nullptr) {
        found_.push_back(std::move(use));
    }
}

void ResumedScan::done_with(std::size_t symbol) {
    done_ ^= core::hash64(bytes_of(std::span<const std::size_t>(&symbol, 1)));
}

void ResumedScan::leave(std::uint32_t file, std::string_view text) {
    if (progress_ != nullptr) {
        progress_->add(question_, {file, group_}, text, entered_, std::move(found_));
    }
}

} // namespace ulsp::indexer
