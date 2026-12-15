#include "analysis/rank/score.hpp"

#include <algorithm>
#include <cmath>

namespace ulsp::analysis::rank {
namespace {

constexpr float kNameFloor = 0.15F;
constexpr float kPenalty = 0.6F;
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
    case NodeKind::trait:
    case NodeKind::type:
    case NodeKind::enum_:
        return 1.0F;
    case NodeKind::function:
    case NodeKind::method:
    case NodeKind::route:
        return 0.95F;
    case NodeKind::module:
    case NodeKind::namespace_:
    case NodeKind::type_alias:
    case NodeKind::macro:
        return 0.9F;
    case NodeKind::constant:
    case NodeKind::enum_member:
    case NodeKind::test:
        return 0.8F;
    case NodeKind::field:
    case NodeKind::property:
        return 0.7F;
    case NodeKind::variable:
        return 0.6F;
    case NodeKind::doc_section:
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
    const float name = f.bm25 > 0 ? std::max(f.name, kNameFloor) : f.name;
    const float pr = std::log1p(f.pagerank * static_cast<float>(f.symbol_count));
    const float provenance = f.provenance == graph::Provenance::resolved      ? 1.0F
                             : f.provenance == graph::Provenance::name_unique ? 0.95F
                                                                              : 0.85F;
    return name * kind_prior(f.kind) * (1.0F + pr) * f.proximity * (1.0F + f.bm25) * provenance *
           (f.deprioritized ? kPenalty : 1.0F);
}

// score() with every factor the row would have to be read for at its
// largest: kind prior, provenance and the path penalty 1, proximity the
// same file's.
float score_ceiling(float name_score, float bm25, float pagerank, std::uint32_t symbol_count,
                    bool focused) noexcept {
    const float name = bm25 > 0 ? std::max(name_score, kNameFloor) : name_score;
    const float pr = std::log1p(pagerank * static_cast<float>(symbol_count));
    return name * (1.0F + pr) * (focused ? kSameFile : 1.0F) * (1.0F + bm25) * kCeilingSlack;
}

} // namespace ulsp::analysis::rank
