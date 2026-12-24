// yes, no, or not to be told from what is here.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_TRI_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_TRI_HPP

#include <cstdint>

namespace ulsp::analysis::resolve {

/// A three-valued answer, ordered no < maybe < yes.
enum class Tri : std::uint8_t { no, maybe, yes };

constexpr Tri tri_max(Tri a, Tri b) noexcept {
    return a < b ? b : a;
}

constexpr Tri tri_min(Tri a, Tri b) noexcept {
    return a < b ? a : b;
}

constexpr Tri tri_not(Tri a) noexcept {
    return a == Tri::yes ? Tri::no : a == Tri::no ? Tri::yes : Tri::maybe;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_TRI_HPP
