#include "engine/index/scan_progress.hpp"

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace ulsp::indexer {

std::vector<ScanProgress::Asked>::iterator ScanProgress::find(const Question& question) {
    return std::ranges::find(asked_, question, &Asked::question);
}

void ScanProgress::ask(const Question& question) {
    const std::scoped_lock lock(mutex_);
    const auto same_root = [&](const Asked& each) { return each.question.root == question.root; };
    std::erase_if(asked_, [&](const Asked& each) {
        const bool over = same_root(each) && each.question.epoch < question.epoch;
        kept_ -= over ? each.bytes : 0;
        return over;
    });
    if (const auto known = find(question); known != asked_.end()) {
        std::rotate(known, known + 1, asked_.end());
        return;
    }
    if (std::ranges::any_of(asked_, [&](const Asked& each) {
            return same_root(each) && each.question.epoch > question.epoch;
        })) {
        return;
    }
    if (asked_.size() == most_questions) {
        kept_ -= asked_.front().bytes;
        asked_.erase(asked_.begin());
    }
    asked_.push_back({question, {}, 0});
}

std::size_t ScanProgress::bytes_of(const Kept& kept) {
    constexpr std::size_t node = 4 * sizeof(void*); // of a std::map
    std::size_t out =
        node + sizeof(Reading) + sizeof(Kept) + kept.judged.ended.size() * sizeof(std::size_t);
    for (const FoundUse& each : kept.judged.found) {
        out += sizeof(FoundUse) + each.use.code.size();
    }
    return out;
}

std::optional<ScanProgress::Kept> ScanProgress::of(const Question& question, const Reading& reading,
                                                   const core::Hash128& text) const {
    const std::scoped_lock lock(mutex_);
    const auto known = std::ranges::find(asked_, question, &Asked::question);
    if (known == asked_.end()) {
        return std::nullopt;
    }
    const auto it = known->files.find(reading);
    return it != known->files.end() && it->second.text == text ? std::optional(it->second)
                                                               : std::nullopt;
}

void ScanProgress::add(const Question& question, const Reading& reading, Kept judged) {
    const std::scoped_lock lock(mutex_);
    const auto known = find(question);
    if (known == asked_.end()) {
        return; // dropped meanwhile, or never kept: a newer index was asked about
    }
    const auto [held, fresh] = known->files.try_emplace(reading);
    const auto before = fresh ? 0 : bytes_of(held->second);
    const auto now = bytes_of(judged);
    held->second = std::move(judged);
    known->bytes += now - before;
    kept_ += now - before;
    while (kept_ > most_ && asked_.size() > 1) {
        const auto oldest = std::ranges::find_if(
            asked_, [&](const Asked& each) { return !(each.question == question); });
        kept_ -= oldest->bytes;
        asked_.erase(oldest);
    }
}

std::size_t ScanProgress::files() const {
    const std::scoped_lock lock(mutex_);
    std::size_t out = 0;
    for (const Asked& each : asked_) {
        out += each.files.size();
    }
    return out;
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
                .as_one = scan.as_one,
                .imports_told = scan.imports_told,
                .modules_told = scan.modules_told,
                .strings_count = scan.strings_count} {
    if (progress_ != nullptr) {
        progress_->ask(question_);
    }
}

void ResumedScan::begin(std::string_view group) {
    group_ = core::hash64(group);
}

bool ResumedScan::counts(const FoundUse& use) const {
    return use.list == &NameUses::unexplained ||
           (question_.strings_count && use.list == &NameUses::quoted);
}

std::optional<std::vector<FoundUse>>
ResumedScan::enter(std::optional<ScanProgress::Kept> kept,
                   const std::function<std::size_t(std::size_t)>& so_far) {
    entered_ = done_;
    judged_ = {};
    if (!kept || kept->done != done_) {
        return std::nullopt;
    }
    auto& [found, ended] = kept->judged;
    if (!ended.empty()) {
        // An earlier file may have had more then than it has now: a symbol that does not reach the
        // limit here again has places after it that nobody judged.
        std::unordered_map<std::size_t, std::size_t> here;
        for (const FoundUse& use : found) {
            here[use.symbol] += counts(use) ? 1U : 0U;
        }
        if (std::ranges::any_of(ended, [&](std::size_t symbol) {
                return so_far(symbol) + here[symbol] < question_.limit;
            })) {
            return std::nullopt;
        }
    }
    return std::move(found);
}

void ResumedScan::found(const FoundUse& use) {
    if (progress_ != nullptr) {
        judged_.found.push_back(use);
    }
}

void ResumedScan::done_with(std::size_t symbol) {
    done_ ^= core::hash64(bytes_of(std::span<const std::size_t>(&symbol, 1)));
    judged_.ended.push_back(symbol);
}

void ResumedScan::leave(std::uint32_t file, const core::Hash128& text) {
    if (progress_ != nullptr) {
        progress_->add(question_, {file, group_}, {text, entered_, std::move(judged_)});
    }
}

} // namespace ulsp::indexer
