#include "analysis/search/fuzzy.hpp"

#include "analysis/search/query_parse.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace ulsp::analysis::search {
namespace {

// Long names and patterns are scored on their head: matching quality is
// decided in the first few dozen characters, and the DP stays O(32 x 64).
constexpr std::size_t kMaxPattern = 32;
constexpr std::size_t kMaxName = 64;

constexpr float kNegative = -1e9F;
constexpr float kBase = 1.0F;
constexpr float kHeadBonus = 1.5F;
constexpr float kConsecutiveBonus = 1.5F;
constexpr float kStartBonus = 1.0F;
constexpr float kGapPenalty = 0.5F;

bool lower(char c) {
    return c >= 'a' && c <= 'z';
}

bool upper(char c) {
    return c >= 'A' && c <= 'Z';
}

bool digit(char c) {
    return c >= '0' && c <= '9';
}

struct Word {
    std::array<char, kMaxName> chars{};
    std::array<bool, kMaxName> head{};
    std::size_t size = 0;
};

Word shape(std::string_view name) {
    Word w;
    char prev = 0;
    for (std::size_t i = 0; i < name.size() && w.size < kMaxName; ++i) {
        const char c = name[i];
        if (!(lower(c) || upper(c) || digit(c))) {
            prev = 0;
            continue;
        }
        w.head.at(w.size) = prev == 0 || (upper(c) && lower(prev)) || digit(c) != digit(prev) ||
                            (upper(c) && upper(prev) && i + 1 < name.size() && lower(name[i + 1]));
        w.chars.at(w.size) = upper(c) ? static_cast<char>(c - 'A' + 'a') : c;
        ++w.size;
        prev = c;
    }
    return w;
}

// Optimal-string-alignment distance, i.e. Damerau-Levenshtein with adjacent
// transpositions.
std::size_t edit_distance(std::string_view a, std::string_view b) {
    a = a.substr(0, kMaxName);
    b = b.substr(0, kMaxName);
    std::array<std::size_t, kMaxName + 1> prev2{};
    std::array<std::size_t, kMaxName + 1> prev{};
    std::array<std::size_t, kMaxName + 1> cur{};
    for (std::size_t j = 0; j <= b.size(); ++j) {
        prev[j] = j;
    }
    for (std::size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) {
                cur[j] = std::min(cur[j], prev2[j - 2] + 1);
            }
        }
        std::swap(prev2, prev);
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

} // namespace

std::optional<float> fuzzy_match(std::string_view pattern, std::string_view name) {
    std::string p = normalize(pattern);
    if (p.size() > kMaxPattern) {
        p.resize(kMaxPattern);
    }
    const auto w = shape(name);
    const auto m = p.size();
    const auto n = w.size;
    if (m == 0 || m > n) {
        return std::nullopt;
    }
    if (m == n && std::equal(p.begin(), p.end(), w.chars.begin())) {
        return 1.0F;
    }
    // row[j]: best score with the current pattern char matched at name[j].
    std::array<float, kMaxName> prev{};
    std::array<float, kMaxName> row{};
    prev.fill(kNegative);
    for (std::size_t j = 0; j < n; ++j) {
        if (w.chars.at(j) == p[0]) {
            prev.at(j) = kBase + (w.head.at(j) ? kHeadBonus : 0.0F) + (j == 0 ? kStartBonus : 0.0F);
        }
    }
    for (std::size_t i = 1; i < m; ++i) {
        row.fill(kNegative);
        float best_before = kNegative; // max prev[k] for k < j - 1
        for (std::size_t j = i; j < n; ++j) {
            if (j >= 2) {
                best_before = std::max(best_before, prev.at(j - 2));
            }
            if (w.chars.at(j) != p[i]) {
                continue;
            }
            const float here = kBase + (w.head.at(j) ? kHeadBonus : 0.0F);
            const float consecutive = prev.at(j - 1) + here + kConsecutiveBonus;
            const float jump = best_before + here - (w.head.at(j) ? 0.0F : kGapPenalty);
            row.at(j) = std::max(consecutive, jump);
        }
        prev = row;
    }
    float raw = kNegative;
    for (std::size_t j = 0; j < n; ++j) {
        raw = std::max(raw, prev.at(j));
    }
    if (raw <= kNegative / 2) {
        return std::nullopt;
    }
    const auto mf = static_cast<float>(m);
    const float ideal = mf * (kBase + kConsecutiveBonus) + kHeadBonus + kStartBonus;
    const float quality = std::clamp(raw / ideal, 0.0F, 1.0F);
    const float coverage = 0.6F + 0.4F * mf / static_cast<float>(n);
    return std::min(0.99F, quality * coverage);
}

std::optional<float> typo_match(std::string_view pattern, std::string_view name) {
    const auto p = normalize(pattern);
    const auto w = normalize(name);
    if (p.size() < 4 || w.empty()) {
        return std::nullopt;
    }
    const std::size_t allowed = p.size() >= 8 ? 2 : 1;
    std::size_t best = edit_distance(p, w);
    // A typo inside the leading part of a longer name: `parseConfg` -> parseConfigFile.
    for (const auto len : {p.size() - 1, p.size(), p.size() + 1}) {
        if (len < w.size()) {
            best = std::min(best, edit_distance(p, std::string_view(w).substr(0, len)));
        }
    }
    if (best > allowed) {
        return std::nullopt;
    }
    const auto pf = static_cast<float>(p.size());
    const float similarity = 1.0F - static_cast<float>(best) / (pf + 1.0F);
    const float coverage = 0.6F + 0.4F * std::min(1.0F, pf / static_cast<float>(w.size()));
    return 0.8F * similarity * coverage;
}

} // namespace ulsp::analysis::search
