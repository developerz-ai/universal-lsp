// The ranking formula (plan slice 11), one place:
//
//   score = name × kind prior × (1 + log(1 + PR·N)) × proximity × (1 + BM25)
//           × provenance × path penalty
//
// name      fuzzy/exact name match in [0, 1], at least kNameFloor when BM25 matched;
//           or how much of a question the definition answers;
// PR·N      PageRank scaled so the average symbol is 1;
// proximity 1.5 same file as the focus, 1.25 same directory, else 1;
// BM25      normalized to [0, 1] over the candidate set;
// penalty   tests, vendored and generated code, and the keys of data files × 0.6
//           unless the query asks for tests, or names the file; the last two × 0.15
//           in answer to a question, where they come after code; what the owner of the code
//           ranks lower × 0.001, × 0.3 in answer to a question.
//
// That is the whole score of an answer to a question. Of names typed it orders what matches
// alike: how a name holds what was typed comes first (in_tier), so that no amount of use
// lifts `delete` over `let`.
#ifndef ULSP_ANALYSIS_RANK_SCORE_HPP
#define ULSP_ANALYSIS_RANK_SCORE_HPP

#include "analysis/graph/vocabulary.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::analysis::rank {

struct Features {
    float name = 0;
    float bm25 = 0;
    /// Raw PageRank (sums to 1 over the graph); 0 when not computed.
    float pagerank = 0;
    std::uint32_t symbol_count = 1;
    float proximity = 1;
    graph::NodeKind kind = graph::NodeKind::function;
    graph::Provenance provenance = graph::Provenance::resolved;
    /// What the path takes off: 1, kBeside, kTestAnswer, kBelow.
    float penalty = 1;
};

/// The name score of what only BM25 found for a name typed.
inline constexpr float kNameFloor = 0.15F;

/// Tests; and for a name typed, vendored code and data files.
inline constexpr float kBeside = 0.6F;
/// Tests, for a question: a test's name spells out the behaviour asked about.
inline constexpr float kTestAnswer = 0.3F;
/// Vendored code and data files, for a question.
inline constexpr float kBelow = 0.15F;

/// Files their owner ranks lower (`index.rank_lower`), for a name typed: no use of one lifts it
/// over what matches alike elsewhere (30 callers against none do, with 0.6).
inline constexpr float kLowered = 0.001F;
/// The same for a question. Weaker than kBelow: with 0.3 as with 0.15 such a file never kept
/// the first place in the evals' questions, and an answer that is in one was shown more often.
inline constexpr float kLoweredAnswer = 0.3F;

float kind_prior(graph::NodeKind kind) noexcept;
float proximity(std::string_view focus, std::string_view path) noexcept;
float score(const Features& f) noexcept;
/// The most score() can give a symbol with this name score, BM25 score and
/// PageRank, whatever its kind, provenance and path (`focused`: a focus path
/// was given). Search turns a candidate away on this bound before reading
/// the rest of its row; score() must never exceed it.
float score_ceiling(float name, float bm25, float pagerank, std::uint32_t symbol_count,
                    bool focused) noexcept;

/// `score` (0 or more) within `tier`: above whatever a lower tier holds, below whatever a
/// higher one does, and in the order of the scores among its own. Every step of it keeps the
/// order in floating point too: a bound of a score stays one.
float in_tier(unsigned tier, float score) noexcept;

} // namespace ulsp::analysis::rank

#endif // ULSP_ANALYSIS_RANK_SCORE_HPP
