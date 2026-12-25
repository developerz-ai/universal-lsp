#include "analysis/rank/score.hpp"

#include <algorithm>
#include <cmath>

namespace ulsp::analysis::rank {
namespace {

constexpr float kSameFile = 1.5F;
// Room for the rounding of score()'s seven multiplications.
constexpr float kCeilingSlack = 1.0001F;

std::string_view dirname(std::string_view p) {
    const auto slash = p.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : p.substr(0, slash);
}

} // namespace

float kind_prior(graph::NodeKind kind) noexcept {
    using graph::NodeKind;
    switch (kind) {
    case NodeKind::class_:
    case NodeKind::struct_:
    case NodeKind::interface:
    case NodeKind::enum_:
        return 1.0F;
    case NodeKind::function:
    case NodeKind::method:
    case NodeKind::route:
        return 0.95F;
    case NodeKind::module:
    case NodeKind::type:
    case NodeKind::macro:
        return 0.9F;
    case NodeKind::constant:
    case NodeKind::enum_member:
        return 0.8F;
    case NodeKind::field:
        return 0.7F;
    case NodeKind::variable:
        return 0.6F;
    case NodeKind::section:
    case NodeKind::file:
        return 0.5F;
    }
    return 0.5F;
}

float proximity(std::string_view focus, std::string_view path) noexcept {
    if (focus.empty()) {
        return 1.0F;
    }
    if (focus == path) {
        return kSameFile;
    }
    return dirname(focus) == dirname(path) ? 1.25F : 1.0F;
}

float score(const Features& f) noexcept {
    const float pr = std::log1p(f.pagerank * static_cast<float>(f.symbol_count));
    const float provenance = f.provenance == graph::Provenance::resolved      ? 1.0F
                             : f.provenance == graph::Provenance::name_unique ? 0.95F
                                                                              : 0.85F;
    return f.name * kind_prior(f.kind) * (1.0F + pr) * f.proximity * (1.0F + f.bm25) * provenance *
           f.penalty;
}

// score() with every factor the row would have to be read for at its
// largest: kind prior, provenance and the path penalty 1, proximity the
// same file's.
float score_ceiling(float name, float bm25, float pagerank, std::uint32_t symbol_count,
                    bool focused) noexcept {
    const float pr = std::log1p(pagerank * static_cast<float>(symbol_count));
    return name * (1.0F + pr) * (focused ? kSameFile : 1.0F) * (1.0F + bm25) * kCeilingSlack;
}

float in_tier(unsigned tier, float score) noexcept {
    // Near a straight line for the scores there are, so their proportions stay.
    constexpr float half_way = 8.0F;
    return static_cast<float>(tier) + (1.0F - 1.0F / (1.0F + score / half_way));
}

} // namespace ulsp::analysis::rank
