// Answer size: flat, tiered by repo size, under the host's inline limit
// (~25k chars). More is reached by paging, never by a bigger answer.
// Tiers are codegraph's (13k / 18k / 24k chars at 4 / 5 / 8 files below 150 /
// 500 / above indexed files): dz is tuned to them (ADR 0012).
#ifndef ULSP_ENGINE_RENDER_BUDGET_HPP
#define ULSP_ENGINE_RENDER_BUDGET_HPP

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::render {

struct BudgetTier {
    std::size_t chars = 0;
    std::size_t files = 0;
};

/// Never exceeded, whatever `budget_chars` asks: hosts inline ~25k.
inline constexpr std::size_t max_budget_chars = 24000;
inline constexpr std::size_t min_budget_chars = 2000;

/// Monotonic in `indexed_files` (both fields).
BudgetTier tier_for(std::size_t indexed_files) noexcept;

/// `requested` clamped to [min_budget_chars, max_budget_chars]; the tier's
/// chars when absent.
std::size_t resolve_budget(std::optional<std::size_t> requested, const BudgetTier& tier) noexcept;

/// Tokens a text of `bytes` costs: ceil(bytes / 3.6).
std::size_t estimate_tokens(std::size_t bytes) noexcept;

struct Candidate {
    double score = 0;
    std::size_t chars = 0;
};

/// Indices of `items` chosen greedily by score per estimated token until
/// `capacity` chars are used; an item that does not fit is skipped, a later
/// smaller one may still fit. Returned in input order.
std::vector<std::size_t> greedy_fill(const std::vector<Candidate>& items, std::size_t capacity);

/// Indices of `items`, the best scored first until `capacity` chars are used: the best one even
/// when it alone is more, of the others those that fit. Returned in input order.
std::vector<std::size_t> best_fill(const std::vector<Candidate>& items, std::size_t capacity);

/// `text` when it fits `cap`; otherwise cut at a line end with a marker line
/// saying how much was dropped, the whole result within `cap`.
std::string enforce_cap(std::string text, std::size_t cap);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_BUDGET_HPP
