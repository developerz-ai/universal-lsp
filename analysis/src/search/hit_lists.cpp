#include "hit_lists.hpp"

#include <algorithm>
#include <functional>
#include <utility>

namespace ulsp::analysis::search {
namespace {

bool better(const Hit& a, const Hit& b) noexcept {
    return a.score != b.score ? a.score > b.score : a.row < b.row;
}

} // namespace

void Best::add(const Hit& hit) {
    if (hits_.size() < limit_) {
        hits_.reserve(most_); // once: most queries fill one list of the three
        hits_.push_back(hit);
        std::ranges::push_heap(hits_, better);
    } else if (better(hit, hits_.front())) {
        std::ranges::pop_heap(hits_, better);
        hits_.back() = hit;
        std::ranges::push_heap(hits_, better);
    }
}

std::vector<Hit> Best::sorted() && {
    std::ranges::sort_heap(hits_, better);
    return std::move(hits_);
}

std::vector<Hit> code_first(std::vector<Hit> code, std::vector<Hit> beside,
                            std::optional<float> counts) {
    constexpr float trace = 0.3F;
    constexpr float half = 0.5F;
    if (!code.empty() && !beside.empty()) {
        const float best = beside.front().score;
        const float top = code.front().score;
        if (top >= counts.value_or(trace * best)) {
            const float down = std::min(1.0F, (counts ? 0.95F * *counts : half * top) / best);
            for (Hit& hit : beside) {
                hit.score *= down;
            }
        }
    }
    code.insert(code.end(), beside.begin(), beside.end());
    std::ranges::sort(code, better);
    return code;
}

void lead(const std::vector<SymbolSearch::Joined>& joined, std::vector<Hit>& hits) {
    if (joined.empty()) {
        return; // most queries; a stable sort allocates to find nothing out of place
    }
    constexpr float ahead = 1.25F;
    constexpr float close = 0.8F;
    const auto found = [&](index::Row row) { return std::ranges::find(hits, row, &Hit::row); };
    std::vector<Hit> named;
    for (const auto& [row, whole] : joined) {
        const auto hit = found(row);
        named.push_back({row, hit == hits.end() ? 0.0F : hit->score});
    }
    for (const auto& [row, whole] : joined) {
        if (const auto hit = found(row); hit != hits.end()) {
            hits.erase(hit);
        }
    }
    const float top = hits.empty() ? 1.0F : hits.front().score;
    for (std::size_t i = 0; i < named.size(); ++i) {
        named[i].score = std::max(named[i].score, top * (joined[i].whole ? ahead : close));
    }
    hits.insert(hits.begin(), named.begin(), named.end());
    std::ranges::stable_sort(hits, std::ranges::greater{}, &Hit::score);
}

} // namespace ulsp::analysis::search
