#include "analysis/search/fuzzy.hpp"

#include "analysis/search/query_parse.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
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

// a-z -> 0..25, 0-9 -> 26..35: a normalized character's slot.
unsigned slot(char c) {
    return static_cast<unsigned>(digit(c) ? 26 + (c - '0') : c - 'a');
}

// The head of a name: its first kMaxName normalized characters, and for
// match() where each letter occurs and which positions start a segment, as
// bit sets over those positions.
struct Word {
    std::array<char, kMaxName> chars;
    std::size_t size = 0;
    /// Normalized length of the whole name, past the head too.
    std::size_t full = 0;
    std::uint64_t heads = 0;
    std::array<std::uint64_t, 36> at{};
};

// `positions` off: the normalized spelling only (what typo() compares).
void shape(std::string_view name, Word& w, bool positions) {
    char prev = 0;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (!(lower(c) || upper(c) || digit(c))) {
            prev = 0;
            continue;
        }
        ++w.full;
        if (w.size == kMaxName) {
            if (!positions) {
                continue; // only the length is still wanted
            }
            break;
        }
        const char low = upper(c) ? static_cast<char>(c - 'A' + 'a') : c;
        if (positions) {
            const bool head =
                prev == 0 || (upper(c) && lower(prev)) || digit(c) != digit(prev) ||
                (upper(c) && upper(prev) && i + 1 < name.size() && lower(name[i + 1]));
            w.heads |= std::uint64_t{head ? 1U : 0U} << w.size;
            w.at[slot(low)] |= std::uint64_t{1} << w.size;
        }
        w.chars[w.size] = low;
        ++w.size;
        prev = c;
    }
}

/// `pattern`, normalized, in the name `w`: the best of the places it stands at.
Match held(std::string_view pattern, const Word& w) {
    const std::string_view name(w.chars.data(), w.size);
    auto at = name.find(pattern);
    if (at == std::string_view::npos) {
        return Match::letters;
    }
    if (at == 0) {
        return Match::start;
    }
    for (; at != std::string_view::npos; at = name.find(pattern, at + 1)) {
        if (((w.heads >> at) & 1U) != 0) {
            return Match::word;
        }
    }
    return Match::inside;
}

// Optimal-string-alignment distance (Damerau-Levenshtein with adjacent
// transpositions) of `a` to each prefix of `b`, where it is at most `k`:
// out[j] is the distance to b[0, j), or k + 1 for anything larger. Only the
// band |i - j| <= k is filled — an alignment that leaves it costs more than k.
void banded_distances(std::string_view a, std::string_view b, std::size_t k,
                      std::array<std::uint8_t, kMaxName + 2>& out) {
    const auto inf = static_cast<std::uint8_t>(k + 1);
    std::array<std::uint8_t, kMaxName + 2> rows[3];
    auto* prev2 = &rows[0];
    auto* prev = &rows[1];
    auto* cur = &rows[2];
    for (std::size_t j = 0; j <= b.size(); ++j) {
        (*prev)[j] = static_cast<std::uint8_t>(std::min<std::size_t>(j, inf));
    }
    for (std::size_t i = 1; i <= a.size(); ++i) {
        const std::size_t lo = i > k ? i - k : 0;
        const std::size_t hi = std::min(b.size(), i + k);
        if (lo > hi) {
            out.fill(inf); // every prefix of b is more than k shorter
            return;
        }
        if (lo == 0) {
            (*cur)[0] = static_cast<std::uint8_t>(std::min<std::size_t>(i, inf));
        } else {
            (*cur)[lo - 1] = inf;
        }
        for (std::size_t j = std::max<std::size_t>(lo, 1); j <= hi; ++j) {
            const unsigned cost = a[i - 1] == b[j - 1] ? 0 : 1;
            unsigned v = std::min({(*prev)[j] + 1U, (*cur)[j - 1] + 1U, (*prev)[j - 1] + cost});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) {
                v = std::min(v, (*prev2)[j - 2] + 1U);
            }
            (*cur)[j] = static_cast<std::uint8_t>(std::min<unsigned>(v, inf));
        }
        if (hi < b.size()) {
            (*cur)[hi + 1] = inf;
        }
        auto* recycled = prev2;
        prev2 = prev;
        prev = cur;
        cur = recycled;
    }
    out.fill(inf);
    const std::size_t lo = a.size() > k ? a.size() - k : 0;
    for (std::size_t j = lo; j <= std::min(b.size(), a.size() + k); ++j) {
        out[j] = (*prev)[j];
    }
}

} // namespace

FuzzyPattern::FuzzyPattern(std::string_view pattern) : norm_(normalize(pattern)) {}

// The table of the textbook DP — best score with pattern char i matched at
// name[j] — is almost all "no match": only the positions where the name has
// that very letter can hold a score. Each row is kept as the list of those
// positions, read off the letter's bit set, and a row is built by one walk
// along the previous row's list. The scores are the dense table's, bit for bit.
std::optional<FuzzyPattern::Found> FuzzyPattern::match(std::string_view name) const {
    const auto p = std::string_view(norm_).substr(0, kMaxPattern);
    Word w;
    shape(name, w, true);
    const auto m = p.size();
    const auto n = w.size;
    if (m == 0 || m > n) {
        return std::nullopt;
    }
    if (m == n && std::equal(p.begin(), p.end(), w.chars.begin())) {
        return Found{1.0F, Match::same};
    }

    struct Cell {
        std::uint8_t at = 0;
        float score = 0;
    };

    std::array<Cell, kMaxName> rows[2];
    auto* prev = &rows[0];
    auto* row = &rows[1];
    std::size_t prev_size = 0;
    // Pattern char i can only sit in name[i, i + n - m]: before it there is
    // no room for the chars matched so far, after it none for the rest.
    const auto window = ~std::uint64_t{0} >> (63 - (n - m));
    for (auto bits = w.at[slot(p[0])] & window; bits != 0; bits &= bits - 1) {
        const auto j = static_cast<unsigned>(std::countr_zero(bits));
        const bool head = ((w.heads >> j) & 1U) != 0;
        (*prev)[prev_size++] = {static_cast<std::uint8_t>(j),
                                kBase + (head ? kHeadBonus : 0.0F) + (j == 0 ? kStartBonus : 0.0F)};
    }
    for (std::size_t i = 1; i < m && prev_size != 0; ++i) {
        std::size_t size = 0;
        std::size_t k = 0;
        float best_before = kNegative; // max of the previous row before j - 1
        for (auto bits = (w.at[slot(p[i])] >> i) & window; bits != 0; bits &= bits - 1) {
            const auto j = static_cast<unsigned>(i) + static_cast<unsigned>(std::countr_zero(bits));
            for (; k < prev_size && (*prev)[k].at + 2U <= j; ++k) {
                best_before = std::max(best_before, (*prev)[k].score);
            }
            const bool head = ((w.heads >> j) & 1U) != 0;
            const float here = kBase + (head ? kHeadBonus : 0.0F);
            float best = kNegative;
            if (k < prev_size && (*prev)[k].at + 1U == j) {
                best = (*prev)[k].score + here + kConsecutiveBonus;
            }
            if (best_before > kNegative) {
                best = std::max(best, best_before + here - (head ? 0.0F : kGapPenalty));
            }
            if (best > kNegative) {
                (*row)[size++] = {static_cast<std::uint8_t>(j), best};
            }
        }
        std::swap(prev, row);
        prev_size = size;
    }
    if (prev_size == 0) {
        return std::nullopt; // not a subsequence
    }
    float raw = kNegative;
    for (std::size_t k = 0; k < prev_size; ++k) {
        raw = std::max(raw, (*prev)[k].score);
    }
    const auto mf = static_cast<float>(m);
    const float ideal = mf * (kBase + kConsecutiveBonus) + kHeadBonus + kStartBonus;
    const float quality = std::clamp(raw / ideal, 0.0F, 1.0F);
    const float coverage = 0.6F + 0.4F * mf / static_cast<float>(n);
    return Found{std::min(0.99F, quality * coverage), held(norm_, w)};
}

std::optional<float> FuzzyPattern::typo(std::string_view name) const {
    Word w;
    shape(name, w, false);
    if (norm_.size() < 4 || w.size == 0) {
        return std::nullopt;
    }
    const std::size_t allowed = norm_.size() >= 8 ? 2 : 1;
    const auto p = std::string_view(norm_).substr(0, kMaxName);
    std::array<std::uint8_t, kMaxName + 2> distance;
    banded_distances(p, std::string_view(w.chars.data(), w.size), allowed, distance);
    std::size_t best = distance[w.size];
    // A typo inside the leading part of a longer name: `parseConfg` -> parseConfigFile.
    for (const auto len : {norm_.size() - 1, norm_.size(), norm_.size() + 1}) {
        if (len < w.full) {
            best = std::min<std::size_t>(best, distance[std::min(len, kMaxName)]);
        }
    }
    if (best > allowed) {
        return std::nullopt;
    }
    const auto pf = static_cast<float>(norm_.size());
    const float similarity = 1.0F - static_cast<float>(best) / (pf + 1.0F);
    const float coverage = 0.6F + 0.4F * std::min(1.0F, pf / static_cast<float>(w.full));
    return 0.8F * similarity * coverage;
}

std::optional<float> fuzzy_match(std::string_view pattern, std::string_view name) {
    const auto found = FuzzyPattern(pattern).match(name);
    return found ? std::optional(found->score) : std::nullopt;
}

std::optional<float> typo_match(std::string_view pattern, std::string_view name) {
    return FuzzyPattern(pattern).typo(name);
}

} // namespace ulsp::analysis::search
