#include "engine/render/budget.hpp"

#include "engine/core/utf8.hpp"

#include <algorithm>
#include <numeric>

namespace ulsp::render {

BudgetTier tier_for(std::size_t indexed_files) noexcept {
    constexpr std::size_t small_repo = 150;
    constexpr std::size_t medium_repo = 500;
    if (indexed_files < small_repo) {
        return {13000, 4};
    }
    if (indexed_files < medium_repo) {
        return {18000, 5};
    }
    return {max_budget_chars, 8};
}

std::size_t resolve_budget(std::optional<std::size_t> requested, const BudgetTier& tier) noexcept {
    return std::clamp(requested.value_or(tier.chars), min_budget_chars, max_budget_chars);
}

std::size_t estimate_tokens(std::size_t bytes) noexcept {
    // ceil(bytes / 3.6) in integers: ceil(bytes * 5 / 18).
    return (bytes * 5 + 17) / 18;
}

namespace {

/// Those of `items`, best `worth(i)` first, that still fit; `first` whatever it takes.
template <class Worth>
std::vector<std::size_t> fill(const std::vector<Candidate>& items, std::size_t capacity, bool first,
                              const Worth& worth) {
    std::vector<std::size_t> order(items.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return worth(a) > worth(b); });
    std::vector<std::size_t> chosen;
    std::size_t used = 0;
    for (const std::size_t i : order) {
        if (used + items[i].chars <= capacity || (first && chosen.empty())) {
            used += items[i].chars;
            chosen.push_back(i);
        }
    }
    std::sort(chosen.begin(), chosen.end());
    return chosen;
}

} // namespace

std::vector<std::size_t> greedy_fill(const std::vector<Candidate>& items, std::size_t capacity) {
    return fill(items, capacity, false, [&](std::size_t i) {
        return items[i].score / static_cast<double>(std::max<std::size_t>(
                                    estimate_tokens(items[i].chars), std::size_t{1}));
    });
}

std::vector<std::size_t> best_fill(const std::vector<Candidate>& items, std::size_t capacity) {
    return fill(items, capacity, true, [&](std::size_t i) { return items[i].score; });
}

std::string enforce_cap(std::string text, std::size_t cap) {
    if (text.size() <= cap) {
        return text;
    }
    const auto marker = [&](std::size_t kept) {
        return "[truncated: " + std::to_string(text.size() - kept) +
               " more chars over the answer budget; page or narrow the query]\n";
    };
    // The marker's own length depends on the count; its widest form bounds it.
    const std::size_t reserve = marker(0).size();
    std::size_t keep = cap > reserve ? cap - reserve : 0;
    const auto nl = text.rfind('\n', keep == 0 ? 0 : keep - 1);
    keep = nl == std::string::npos ? 0 : nl + 1;
    std::string out = text.substr(0, keep) + marker(keep);
    return std::string(core::utf8::head(out, cap));
}

} // namespace ulsp::render
